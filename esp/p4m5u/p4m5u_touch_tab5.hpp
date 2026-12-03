/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — M5Stack Tab5: 段T6 のタッチドライバを
 *  M5GFX/M5Unified の `lgfx::ITouch` 継ぎ目へ橋渡しする（段T7）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  なぜこの形なのか（判定基準 `非公開作業記録/20260818-tab5-t7-m5unified/AC.md` §1-3）
 *  ============================================================================
 *  上流 `m5::Touch_Class`（M5Unified の `M5.Touch` の実体）が外部に要求するのは
 *  **たった 2 つ**である（`Touch_Class.cpp` を全行読んで確認した）:
 *
 *      _gfx->getTouchRaw(tp, count)     ← 生の点を貰う
 *      _gfx->convertRawXY(tp, count)    ← 画面座標へ変換する
 *
 *  どちらも `LGFX_Device` -> `Panel_Device` -> **`ITouch`** と降りる。
 *  `ITouch`（`m5/M5GFX/src/lgfx/v1/Touch.hpp`）は純粋仮想 4 本
 *  （`init`/`wakeup`/`sleep`/`getTouchRaw`）＋ `config_t` だけの
 *  インタフェースで、**段T5 の `Panel_FrameBufferBase` と同じ形の継ぎ目**である。
 *
 *  ⇒ 本ファイルは上流の層を捨てて自作するのではなく、**上流が持っている
 *     継ぎ目をそのまま使う**。座標変換（回転・反転・アフィン）は
 *     `Panel_Device::convertRawXY` / `setCalibrate` が行う——
 *     **本 repo は変換の式を 1 行も書かない。**
 *
 *  上流 `Touch_ST7123`（`platforms/esp32p4/Touch_ST7123.cpp`）を使わない理由:
 *    それは `lgfx::v1::i2c`（ESP-IDF の i2c ドライバ）を要求する。本 repo は
 *    段v-2/段T6 で**ビットバン I2C**（`esp/p4disp/p4disp_i2c.c`）を実機で
 *    通しており、同じバスに 2 つ目のマスタを載せる形になる。さらに
 *    `lgfx::v1::i2c` を実装すると `M5GFX` の Tab5 autodetect が
 *    **IO エキスパンダ 0x44 へ書ける**ようになる（`M5GFX.cpp` の
 *    `reg_data_io2`）——本プロジェクトの絶対条件に反する。
 *
 *  【本ファイルが上流と違う点（申告）】
 *   - 生の点の取得は `esp/p4touch`（段T6・実機で 200 回の無タッチ安定を実測）。
 *   - `wakeup`/`sleep` は**何もしない**（黙る no-op にはせず、呼ばれたら数える）。
 *   - positive control のための**点の注入**口を持つ（既定は無効）。
 */

#ifndef P4M5U_TOUCH_TAB5_HPP
#define P4M5U_TOUCH_TAB5_HPP

#include "lgfx/v1/Touch.hpp"

namespace p4m5u
{

/*  呼ばれたら数える（黙る no-op を作らない。段T5 と同じ作法）  */
extern volatile unsigned int	n_touch_wakeup_call;
extern volatile unsigned int	n_touch_sleep_call;
/*  実機の読みが何回走り、何回失敗したか  */
extern volatile unsigned int	n_touch_getraw_call;
extern volatile unsigned int	n_touch_read_fail;

class Touch_Tab5 : public lgfx::v1::ITouch
{
public:
	/*
	 *  段T6 の `p4touch_reset()`（TP_RST = IO エキスパンダ 0x43 の P5 のみを
	 *  read-modify-write。**0x44 には触れない**）を撃ち、FW version を
	 *  読めたら true。**「reset を呼んだ」ではなく「読めた」で判定する。**
	 */
	bool	init(void) override;

	void	wakeup(void) override;
	void	sleep(void) override;
	bool	isEnable(void) override { return _inited; }

	/*
	 *  `count` 点まで生の点を返す。戻り値 = 実際の点数。
	 *  座標は**生のまま**返す（変換は `Panel_Device::convertRawXY` の仕事）。
	 */
	uint_fast8_t
			getTouchRaw(lgfx::v1::touch_point_t *tp,
						uint_fast8_t count) override;

	/*
	 *  ---- positive control（AC U7-3pc）----
	 *  指が無いので「0 点」しか測れない。**0 点は繋がっていなくても 0 点**
	 *  なので、それだけでは判定にならない。合成した 1 点をここへ注入して
	 *  `m5::Touch_Class` の状態機械が動くこと（getCount()==1・wasPressed()）
	 *  を実演する。
	 *  注入中は**実機の I2C を読まない**（実機の値と混ざらないようにする）。
	 */
	static void	inject(int x, int y, bool on);
	static bool	injecting(void);
};

} /* namespace p4m5u */

#endif /* P4M5U_TOUCH_TAB5_HPP */
