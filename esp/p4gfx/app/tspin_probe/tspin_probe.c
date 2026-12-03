/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — target 層 UART スピン修正の実機検証（段P4TS）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  何を測るか（判定は `非公開作業記録/20260817-p4-target-uart-spin/AC.md` §2）
 *  ============================================================================
 *  段BLUE（`非公開作業記録/20260817-tab5-blue-alternation/`）で、Tab5 の
 *  「表示が青い画面と交互になる」の真因は
 *    「同期出力が CPU ロック中に UART TX FIFO の空き待ちで最大 24.8 ms/文字
 *      スピンし、フレーム毎 DMA 貼り直し割込みを秒単位で止める」
 *  と分かった。段BLUE は**呼び手**（`esp/p4shim/p4shim_misc.c`）だけを直した。
 *  本段は**呼ばれる側**（`fmp3/target/m5stamp_esp32p4_gcc/target_kernel_impl.c`
 *  の `polafire_soc_kit_uart_fput`）を直す。
 *
 *  本 probe は毎秒 1 回、**`loc_cpu()` を保持したまま target 層の出力経路
 *  （`target_fput_log()` 直呼び）で TSPIN_EMIT_LEN 文字を出し**、
 *    (1) その区間の所要時間（us）
 *    (2) その区間に完了した DSI フレーム数
 *  を測る。値は最悪値としても保持するので、**採取を切っている間（ホストが
 *  drain していない＝ユーザーが画面を見ている条件）に起きたことを、
 *  あとで繋ぎ直してから読める**（段BLUE U2 と同じ「観測者効果を避ける」作法）。
 *
 *  期待（**先に書く**。後から辻褄を合わせない）:
 *    修正後（既定ビルド）        … ホスト不在でも emit_dt は数 ms 止まり、
 *                                  ループ周期は 1.00 s/iter・実効 57.2fps を保つ
 *    修正前（TARGET_FPUT_LEGACY_SPIN=1 でビルドした negative control）
 *                                … ホスト不在で emit_dt が秒オーダーになり、
 *                                  その区間の完了フレームは 1 枚で止まる
 *
 *  **画面に何が見えたかは主張しない。** 目視はユーザーへ依頼する。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>

#include <stdint.h>
#include <stddef.h>

#include "p4shim.h"
#include "p4disp_i2c.h"
#include "p4disp_tab5.h"
#include "p4gfx_api.h"
#include "esp_shim_intr_clic.h"
#include "tspin_probe.h"

extern void		target_fput_log(char c);
extern int64_t	esp_timer_get_time(void);

/*
 *  target 層の観測点（段P4TS で新設）。
 *  `target_fput_host_gone` は「ホストが居ない」のラッチ、
 *  `target_fput_n_dropped` は上限到達で捨てた文字数。
 *  **negative control ビルド（TARGET_FPUT_LEGACY_SPIN=1）でも定義は在る**
 *  （旧実装がそれらを更新しないだけ）ので、同じ台本で両方を採れる。
 */
extern volatile bool_t		target_fput_host_gone;
extern volatile uint32_t	target_fput_n_dropped;

/*  ------------------------------------------------------------------ */
/*  出力（同期・p4shim 経由。こちらは段BLUE で「待たない」形に直済み）   */
/*  ------------------------------------------------------------------ */
static void
tp_puts(const char *s)
{
	p4shim_puts(s);
}

/*  ------------------------------------------------------------------ */
/*  CLIC スロットから ISR 回数を引く（段T5/段BLUE と同じ）                */
/*  ------------------------------------------------------------------ */
#define DSI_BRG_SRC		86
#define DSI_GDMA_SRC	24

static uint32_t
isr_count_of(int want_src)
{
	int			i, src, line;
	uint32_t	nisr, ncall;
	int			ns = esp_shim_clic_intr_nslot();

	for (i = 0; i < ns; i++) {
		if (esp_shim_clic_intr_slot_info(i, &src, &line, &nisr, &ncall)) {
			if (src == want_src) {
				return nisr;
			}
		}
	}
	return 0xFFFFFFFFU;		/* 見つからない＝配線されていない */
}

/*  ------------------------------------------------------------------ */
/*  被検査区間: loc_cpu 保持中に target 層経路で 1 行出す                 */
/*  ------------------------------------------------------------------ */
/*
 *  **段BLUE の生存ループ 4 行（約 120 文字）と同じ長さ**にしてある。
 *  内容が固定なので、ホストが drain している採取ログでは
 *  この行がそのまま見える（V2-a の照合対象）。
 */
static const char	tspin_emit_str[] =
	"TSPIN emit ................................................"
	"................................................ end";

#define TSPIN_EMIT_LEN	((uint32_t)(sizeof(tspin_emit_str) - 1U))

typedef struct {
	uint32_t	dt_us;		/* loc_cpu 保持区間の実測長さ（us） */
	uint32_t	d_frame;	/* その区間に完了した DSI フレーム数 */
	uint32_t	dropped;	/* その区間に target 層が捨てた文字数 */
} emit_t;

static void
emit_locked(emit_t *e)
{
	int64_t		t0, t1;
	uint32_t	f0, p0;
	const char	*s;

	f0 = p4disp_n_refresh_done;
	p0 = target_fput_n_dropped;

	(void) loc_cpu();
	t0 = esp_timer_get_time();
	for (s = tspin_emit_str; *s != '\0'; s++) {
		target_fput_log(*s);
	}
	target_fput_log('\n');
	t1 = esp_timer_get_time();
	(void) unl_cpu();

	e->dt_us = (uint32_t) (t1 - t0);
	e->d_frame = p4disp_n_refresh_done - f0;
	e->dropped = target_fput_n_dropped - p0;
}

/*  ------------------------------------------------------------------ */
/*  本体                                                                */
/*  ------------------------------------------------------------------ */
void
tspin_probe_task(EXINF exinf)
{
	int			rc, i;
	uint8_t		id43 = 0U;
	emit_t		e;
	uint32_t	worst_dt = 0U;
	uint32_t	worst_df = 0U;
	uint32_t	worst_at = 0U;
	uint32_t	worst_drop = 0U;

	(void) exinf;

	tp_puts("TSPIN begin");
	p4shim_psram_report();

	if (p4shim_psram_rc != 0) {
		tp_puts("TSPIN PSRAM が立っていない。[TTSP_RESULT: FAIL(psram)]");
		return;
	}

	/*  ---- 段T5/段BLUE と同じ立ち上げ（無改変で流用）---- */
	p4disp_i2c_init(31, 32);
	(void) p4disp_i2c_read_reg(0x43, 0x01, &id43);
	p4shim_put_kv("TSPIN i2c id43(期待 0xa0=160)", (uint32_t) id43);

	rc = p4disp_tab5_display_init();
	p4shim_put_kv("TSPIN display_init rc(0=OK)", (uint32_t) rc);
	if (rc != 0) {
		tp_puts("TSPIN done. [TTSP_RESULT: FAIL(display_init)]");
		return;
	}

	rc = p4gfx_init();
	p4shim_put_kv("TSPIN p4gfx_init rc(0=OK)", (uint32_t) rc);
	if (rc != 0) {
		tp_puts("TSPIN done. [TTSP_RESULT: FAIL(p4gfx_init)]");
		return;
	}

	p4gfx_test_screen();
	p4disp_backlight(true);

	p4shim_put_kv("TSPIN emit_len", TSPIN_EMIT_LEN);
	p4shim_put_kv("TSPIN isr slot brg(src86)", isr_count_of(DSI_BRG_SRC));
	p4shim_put_kv("TSPIN isr slot gdma(src24)", isr_count_of(DSI_GDMA_SRC));

	dly_tsk(500000U);

	/*
	 *  ================================================================
	 *  S1 — ホストが drain している条件での対照（negative control）
	 *  ================================================================
	 *  ここは採取中に必ず通るので、健全側の値がログに残る。
	 *  期待: dt は数百 us、その間フレームは進む（d_frame >= 1）。
	 */
	emit_locked(&e);
	p4shim_put_kv("TSPIN S1 emit_dt_us(ホスト drain 中)", e.dt_us);
	p4shim_put_kv("TSPIN S1 emit_dframe", e.d_frame);
	p4shim_put_kv("TSPIN S1 emit_dropped", e.dropped);
	p4shim_put_kv("TSPIN S1 tfput_dropped_total", target_fput_n_dropped);
	p4shim_put_kv("TSPIN S1 tfput_host_gone", (uint32_t) target_fput_host_gone);

	tp_puts("TSPIN done. [TTSP_RESULT: PASS]");

	/*
	 *  ================================================================
	 *  生存ループ（段BLUE の blue_probe と**同じ形**＋被検査区間）
	 *  ================================================================
	 *  worst_* は**採取を切っている間に起きた最悪値**を持ち越すためにある。
	 *  繋ぎ直したときに読めば、観測者効果を避けて「見ていないとき何が
	 *  起きていたか」が分かる（段BLUE U2 と同じ考え方）。
	 */
	for (i = 0; ; i++) {
		dly_tsk(1000000U);
		p4gfx_test_screen_secs((unsigned int) (i + 1));

		emit_locked(&e);
		if (e.dt_us > worst_dt) {
			worst_dt = e.dt_us;
			worst_df = e.d_frame;
			worst_at = (uint32_t) (i + 1);
			worst_drop = e.dropped;
		}

		p4shim_put_kv("TSPIN alive_sec", (uint32_t) (i + 1));
		p4shim_put_kv("TSPIN alive_refresh", p4disp_n_refresh_done);
		p4shim_put_kv("TSPIN emit_dt_us", e.dt_us);
		p4shim_put_kv("TSPIN emit_dframe", e.d_frame);
		p4shim_put_kv("TSPIN worst_dt_us", worst_dt);
		p4shim_put_kv("TSPIN worst_dframe", worst_df);
		p4shim_put_kv("TSPIN worst_at_sec", worst_at);
		p4shim_put_kv("TSPIN worst_dropped", worst_drop);
		p4shim_put_kv("TSPIN tfput_dropped_total", target_fput_n_dropped);
		p4shim_put_kv("TSPIN tfput_host_gone", (uint32_t) target_fput_host_gone);
		p4shim_put_kv("TSPIN p4shim_tx_dropped", p4shim_n_tx_dropped);
	}
}
