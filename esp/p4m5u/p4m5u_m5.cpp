/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5: M5 facade の実装（段T7）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  設計の意図（**なぜ上流 `m5::M5Unified` をそのまま使わないか**）は
 *  `p4m5u_m5.hpp` の冒頭を参照。要点だけ再掲する:
 *    上流の `begin()` は Tab5 で IO エキスパンダ **0x44** へ 5 レジスタ書く
 *    （`Power_Class.cpp` の `reg_array_0x44`。bit4 = PWROFF_PLUSE を出力に
 *      設定する）。config で切れない。⇒ リンクしない。
 */

#include <new>

#include "p4m5u_m5.hpp"

extern "C" {
#include "p4disp_tab5.h"
#include "p4disp_i2c.h"
#include "p4touch_st7123.h"
}

extern "C" int64_t	esp_timer_get_time(void);

namespace p4m5u
{

/*  Tab5 のパネル（段v-2 の DPI 設定と同じ。**縦長**）  */
#define P4M5U_W		720U
#define P4M5U_H		1280U

/*
 *  negative control（AC U7-1n）: ITouch を張らずに `begin()` を撃つ構成。
 *  「タッチが無くても黙って成功にしない」ことの実演にだけ使う（既定 OFF）。
 */
#if defined(P4M5U_NC_NOTOUCH)
#define P4M5U_ATTACH_TOUCH		0
#else
#define P4M5U_ATTACH_TOUCH		1
#endif

int
M5Tab5::begin(void)
{
	_stage = 1;

	if (p4disp_fb == nullptr || p4disp_fb_bytes == 0U) {
		return BEGIN_NO_FB;
	}

	_stage = 2;
	if (!_panel.attach(p4disp_fb, p4disp_fb_bytes, P4M5U_W, P4M5U_H)) {
		return BEGIN_PANEL_ATTACH;
	}

	/*
	 *  ---- タッチを**パネルへ**張る（上流の継ぎ目）----
	 *  設定値は上流 `M5GFX.cpp:2704-2723` の Tab5 用のものをそのまま写す
	 *  （§AC 1-4）。`setTouch()` は `touchCalibrate()` -> `setCalibrate()` を
	 *  呼び、`_affine[6]` を作る——**座標変換の式は上流が持つ**。
	 *
	 *  `setTouch()` は `_cfg.panel_width/panel_height` を読むので、
	 *  **`attach()`（＝ config を入れる）より後**でなければならない。
	 */
#if P4M5U_ATTACH_TOUCH
	{
		lgfx::v1::ITouch::config_t	tcfg = _touch.config();

		tcfg.pin_rst = -1;
		tcfg.pin_int = P4TOUCH_INT_GPIO;	/* GPIO23 */
		tcfg.freq = 400000;
		tcfg.x_min = 0;
		tcfg.x_max = (uint16_t) (P4M5U_W - 1U);		/* 719 */
		tcfg.y_min = 0;
		tcfg.y_max = (uint16_t) (P4M5U_H - 1U);		/* 1279 */
		tcfg.i2c_addr = P4TOUCH_ADDR;
		tcfg.bus_shared = false;
		tcfg.offset_rotation = 0;
		_touch.config(tcfg);

		_panel.setTouch(&_touch);
	}
#endif

	/*
	 *  ---- Display ----
	 *  `Panel_Device::init()` の中で `initTouch()` ＝ `_touch->init()` が
	 *  呼ばれる（`Panel_Device.cpp:116-123`）。**タッチの初期化も
	 *  上流の順序に乗せる**（自分で好きなときに呼ばない）。
	 */
	_stage = 3;
	Display.setPanel(&_panel);
	if (!Display.init()) {
		return BEGIN_DISPLAY_INIT;
	}

	/*
	 *  「init が true を返した」だけでは信じない（段T5 と同じ）。
	 */
	_stage = 4;
	if (Display.width() != (int32_t) P4M5U_W
			|| Display.height() != (int32_t) P4M5U_H
			|| _panel.lineCount() != P4M5U_H) {
		return BEGIN_GEOMETRY;
	}

	_stage = 5;
#if P4M5U_ATTACH_TOUCH
	if (!_touch.isEnable()) {
		return BEGIN_TOUCH_INIT;
	}
#else
	/*  negative control: タッチを張っていないので必ずここで落ちる  */
	return BEGIN_TOUCH_INIT;
#endif

	/*  ---- M5.Touch（上流 `m5::Touch_Class`・無改変）を device へ張る ---- */
	_stage = 6;
	Touch.begin(&Display);
	if (!Touch.isEnabled()) {
		return BEGIN_TOUCH_BIND;
	}

	_stage = 7;
	return BEGIN_OK;
}

void
M5Tab5::update(void)
{
	if (Touch.isEnabled()) {
		/*
		 *  `Touch_Class::update()` は msec を受け取る（ホールド／フリックの
		 *  時間判定に使う）。FMP3 側の時刻源は `esp_timer_get_time()`（us）。
		 */
		Touch.update((uint32_t) (esp_timer_get_time() / 1000));
	}
}

lgfx::board_t
M5Tab5::getBoard(void) const
{
	/*
	 *  **ビルド時に決まっている値を返す**（`p4m5u_m5.hpp` に申告済み）。
	 *  上流は GPIO32 を読んで判定するが、それは `m5gfx::pinMode` を要求し、
	 *  本構成は `A1_P4_BOARD=tab5` 専用にビルドされる。
	 */
	return lgfx::boards::board_M5Tab5;
}

/*  ------------------------------------------------------------------ */
/*  `M5.Power` の読み取り専用の一部（段T8）                              */
/*  ------------------------------------------------------------------ */
/*
 *  **0x44 には 1 バイトも触れない**（読みも書きもしない）。相手は
 *  INA226 @0x41 だけである。根拠は `p4m5u_m5.hpp` の `Power_Tab5` の冒頭。
 *  I2C は既存のビットバン（`esp/p4disp/p4disp_i2c.c`）を共用する
 *  ——上流 `I2C_Class` は `lgfx::v1::i2c` を要求し、それをリンクすると
 *  M5GFX の autodetect が 0x44 へ到達できてしまう（段T7 の監査 (A) が
 *  `_ZN4lgfx2v13i2c` を 0 件で要求しているのはこのため）。
 */
#define P4M5U_INA226_ADDR		0x41		/* 段T2 で同定（Manufacturer 0x5449） */
#define P4M5U_INA226_REG_SHUNT	0x01
#define P4M5U_INA226_REG_BUS	0x02
#define P4M5U_INA226_REG_MFR	0xFE
#define P4M5U_INA226_REG_DIE	0xFF

/*  ---- 換算（**純関数**。I2C を触らない＝合成した生値も通せる） ---- */

int32_t
Power_Tab5::busMvFromRaw(uint16_t raw)
{
	/*
	 *  Bus 電圧は**符号なし**（0..40.96 V / 1.25 mV LSB）。
	 *  1.25 mV = 5/4 mV なので整数のまま raw * 5 / 4 で出す。
	 */
	return ((int32_t) raw * 5) / 4;
}

int32_t
Power_Tab5::shuntUvFromRaw(uint16_t raw)
{
	/*
	 *  **符号つき 16bit として読む。** 段v-2 は同じレジスタを `uint16_t` の
	 *  まま比較して偽 PASS を 1 回出した（`display-v2/README.md:259-279`）。
	 *  2.5 uV LSB なので uv = (int16)raw * 5 / 2。
	 *  （C の整数除算は 0 方向へ丸めるので、負側は -5/2 = -2 になる。
	 *    これは意図した挙動である——**片側だけ丸め方が違う**式にしない。）
	 */
	return ((int32_t) (int16_t) raw * 5) / 2;
}

int32_t
Power_Tab5::shuntUaFromRaw(uint16_t raw)
{
	/*
	 *  R39 = 5 mΩ ⇒ I[uA] = V[uV] / 0.005[Ω] = V[uV] * 200。
	 *  （1 LSB = 2.5 uV / 5 mΩ = 500 uA と一致する。）
	 */
	return shuntUvFromRaw(raw) * 200;
}

/*  ---- 生値の読み（**1 回の I2C 読みで 1 標本**） ---- */

bool
Power_Tab5::readBusRaw(uint16_t *raw) const
{
	if (raw == nullptr) {
		return false;
	}
	return p4disp_i2c_read_reg16(P4M5U_INA226_ADDR, P4M5U_INA226_REG_BUS, raw);
}

bool
Power_Tab5::readShuntRaw(uint16_t *raw) const
{
	if (raw == nullptr) {
		return false;
	}
	return p4disp_i2c_read_reg16(P4M5U_INA226_ADDR, P4M5U_INA226_REG_SHUNT, raw);
}

/*  ---- 便宜（読み ＋ 換算を 1 回で） ---- */

bool
Power_Tab5::getBusMilliVolt(int32_t *mv) const
{
	uint16_t	raw;

	if (mv == nullptr || !readBusRaw(&raw)) {
		return false;
	}
	*mv = busMvFromRaw(raw);
	return true;
}

bool
Power_Tab5::getShuntMicroVolt(int32_t *uv) const
{
	uint16_t	raw;

	if (uv == nullptr || !readShuntRaw(&raw)) {
		return false;
	}
	*uv = shuntUvFromRaw(raw);
	return true;
}

bool
Power_Tab5::getShuntMicroAmp(int32_t *ua) const
{
	uint16_t	raw;

	if (ua == nullptr || !readShuntRaw(&raw)) {
		return false;
	}
	*ua = shuntUaFromRaw(raw);
	return true;
}

bool
Power_Tab5::readIds(uint16_t *manufacturer, uint16_t *die) const
{
	bool	a, b;

	if (manufacturer == nullptr || die == nullptr) {
		return false;
	}
	a = p4disp_i2c_read_reg16(P4M5U_INA226_ADDR, P4M5U_INA226_REG_MFR,
							  manufacturer);
	b = p4disp_i2c_read_reg16(P4M5U_INA226_ADDR, P4M5U_INA226_REG_DIE, die);
	return a && b;
}

/*  ------------------------------------------------------------------ */
/*  グローバル（静的コンストラクタを作らない。段T5 と同じ規律）          */
/*  ------------------------------------------------------------------ */
alignas(8) static unsigned char	s_m5_store[sizeof(M5Tab5)];
static M5Tab5				   *s_m5 = nullptr;

M5Tab5 &
m5(void)
{
	if (s_m5 == nullptr) {
		s_m5 = new (s_m5_store) M5Tab5();
	}
	return *s_m5;
}

} /* namespace p4m5u */
