/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5: `lgfx::ITouch` の実装（段T7）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  設計の意図と上流との対応は `p4m5u_touch_tab5.hpp` の冒頭を参照。
 */

#include "p4m5u_touch_tab5.hpp"

extern "C" {
#include "p4touch_st7123.h"
#if defined(P4TOUCH_IRQ)
#include "p4touch_irq.h"
#endif
}

#if defined(P4TOUCH_IRQ)
/*
 *  ==========================================================================
 *  マクロの取り違えを**リンク時に**落とすための証人（段T8・2026-08-18）
 *  ==========================================================================
 *  `p4gfx_objs`（この TU が属するターゲット）は `FMP3_COMPILE_DEFS` を
 *  受け取らない。`P4TOUCH_IRQ` を CMake が明示的に渡し忘れると、下の
 *  `#if defined(P4TOUCH_IRQ)` が**黙って落ちる**——ビルドもリンクも通り、
 *  実機で「割込みが一度も立ち上がらない」だけになる。**実際に踏んだ。**
 *
 *  そこで `esp/p4touch/p4touch_irq.c`（C 側・`FMP3_COMPILE_DEFS` を受け取る）
 *  にこの記号への参照を置いた。片側だけ `P4TOUCH_IRQ` が立っていると
 *  **undefined reference でリンクが落ちる**＝ fail-closed。
 *  「リンカが消してくれるはず」に頼らない（`--gc-sections` は未定義参照を
 *  救わない）。
 */
extern "C" const char	p4m5u_touch_uses_irq = 1;
#endif

namespace p4m5u
{

volatile unsigned int	n_touch_wakeup_call = 0U;
volatile unsigned int	n_touch_sleep_call = 0U;
volatile unsigned int	n_touch_getraw_call = 0U;
volatile unsigned int	n_touch_read_fail = 0U;

/*  ------------------------------------------------------------------ */
/*  positive control のための注入（既定は無効）                          */
/*  ------------------------------------------------------------------ */
static bool	s_inject_on = false;
static int	s_inject_x = 0;
static int	s_inject_y = 0;

void
Touch_Tab5::inject(int x, int y, bool on)
{
	s_inject_x = x;
	s_inject_y = y;
	s_inject_on = on;
}

bool
Touch_Tab5::injecting(void)
{
	return s_inject_on;
}

/*  ------------------------------------------------------------------ */
/*  ITouch の実装                                                        */
/*  ------------------------------------------------------------------ */

bool
Touch_Tab5::init(void)
{
	p4touch_info_t	info;

	if (_inited) {
		return true;
	}

	/*
	 *  段T6 の `p4touch_reset()` は TP_RST（IO エキスパンダ 0x43 の **P5 だけ**）を
	 *  read-modify-write する。**0x44 には 1 バイトも書かない。**
	 *  戻り値が非 0 でもここでは止めない——リセット無しでも読める場合が
	 *  あるので、**「読めたか」で判定する**（呼んだことを成功と呼ばない）。
	 */
	(void) p4touch_reset();

	/*  INT 線（GPIO23）は入力にするだけ。**駆動しない**  */
	p4touch_int_input();

	info.fw_version = 0xFFU;
	info.res_x = 0U;
	info.res_y = 0U;
	if (!p4touch_read_info(&info)) {
		_inited = false;
		return false;
	}

	/*
	 *  「0x55 が ACK した」より強い確認: **解像度がパネルの寸法と一致する**。
	 *  段T6 §2-2 と同じ根拠。合わなければタッチとして使わない。
	 */
	if (info.res_x != (uint16_t) (_cfg.x_max + 1)
			|| info.res_y != (uint16_t) (_cfg.y_max + 1)) {
		_inited = false;
		return false;
	}

	_inited = true;

#if defined(P4TOUCH_IRQ)
	/*
	 *  段T8: **タッチ IC が読めることを確かめた後で**割込みを立ち上げる。
	 *  失敗しても `init()` は落とさない——落とすと `M5.begin()` ごと失敗して
	 *  「タッチが読めない」と区別がつかなくなる。代わりに
	 *  `p4touch_irq_ready()` が 0 のままになり、`getTouchRaw()` は
	 *  **ポーリングへ落ちる**（黙って動かなくなる形にしない）。
	 *  判定は probe 側（`p4m5u_irq_ready()` を見る）。
	 */
	(void) p4touch_irq_init();
#endif
	return true;
}

void
Touch_Tab5::wakeup(void)
{
	/*  ST712x の低消費モードは本 repo では扱っていない。呼ばれたら数える  */
	n_touch_wakeup_call++;
}

void
Touch_Tab5::sleep(void)
{
	n_touch_sleep_call++;
}

uint_fast8_t
Touch_Tab5::getTouchRaw(lgfx::v1::touch_point_t *tp, uint_fast8_t count)
{
	p4touch_point_t	pts[P4TOUCH_MAX_POINTS];
	int				n, i, lim;
	uint8_t			adv = 0U;

	n_touch_getraw_call++;

	if (tp == nullptr || count == 0U) {
		return 0U;
	}

	/*  positive control（注入中は実機を読まない）  */
	if (s_inject_on) {
		tp[0].x = (int16_t) s_inject_x;
		tp[0].y = (int16_t) s_inject_y;
		tp[0].size = 1U;
		tp[0].id = 0U;
		return 1U;
	}

	if (!_inited) {
		return 0U;
	}

	/*
	 *  段T8: 割込みが立っている構成では**保留が在るときだけ I2C を読む**。
	 *  立ち上げに失敗していれば（`ready()==0`）従来どおりポーリングする
	 *  ——「割込みが取れなかったので触っても反応しない」を作らないため。
	 */
#if defined(P4TOUCH_IRQ)
	if (p4touch_irq_ready() != 0) {
		n = p4touch_poll_event(pts, P4TOUCH_MAX_POINTS, &adv, nullptr, nullptr);
	}
	else {
		n = p4touch_poll(pts, P4TOUCH_MAX_POINTS, &adv, nullptr, nullptr);
	}
#else
	n = p4touch_poll(pts, P4TOUCH_MAX_POINTS, &adv, nullptr, nullptr);
#endif
	if (n < 0) {
		n_touch_read_fail++;
		return 0U;
	}

	lim = (int) count;
	if (n < lim) {
		lim = n;
	}
	if (lim > P4TOUCH_MAX_POINTS) {
		lim = P4TOUCH_MAX_POINTS;
	}
	for (i = 0; i < lim; i++) {
		tp[i].x = (int16_t) pts[i].x;
		tp[i].y = (int16_t) pts[i].y;
		tp[i].size = (uint16_t) pts[i].area;
		tp[i].id = (uint16_t) pts[i].id;
	}
	return (uint_fast8_t) lim;
}

} /* namespace p4m5u */
