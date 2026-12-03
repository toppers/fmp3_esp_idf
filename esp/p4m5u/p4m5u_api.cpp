/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5: M5 facade への C の入口（実装・段T7）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  **ここでは `M5.begin()` / `M5.Display` / `M5.Touch` という綴りで書く。**
 *  それがこの段の目的（M5Unified の API の形で Tab5 を動かす）だからである。
 *  `M5` の実体が上流 `m5::M5Unified` ではないことと、その理由は
 *  `p4m5u_m5.hpp` の冒頭に書いてある。
 */

#include "p4m5u_m5.hpp"
#include "p4m5u_api.h"

/*  ------------------------------------------------------------------ */
/*  begin / update                                                      */
/*  ------------------------------------------------------------------ */

extern "C" int
p4m5u_begin(void)
{
	return M5.begin();
}

extern "C" int
p4m5u_begin_stage(void)
{
	return M5.beginStage();
}

extern "C" void
p4m5u_update(void)
{
	M5.update();
}

/*  ------------------------------------------------------------------ */
/*  M5.Display の読み返し                                                */
/*  ------------------------------------------------------------------ */

extern "C" int
p4m5u_width(void)
{
	return (int) M5.Display.width();
}

extern "C" int
p4m5u_height(void)
{
	return (int) M5.Display.height();
}

extern "C" int
p4m5u_color_depth_raw(void)
{
	lgfx::v1::Panel_Device *p = M5.Display.getPanel();

	if (p == nullptr) {
		return -1;
	}
	return (int) p->getWriteDepth();
}

extern "C" unsigned int
p4m5u_line_count(void)
{
	return (unsigned int) M5.Display.height();
}

extern "C" int
p4m5u_board(void)
{
	return (int) M5.getBoard();
}

/*  ------------------------------------------------------------------ */
/*  M5.Display 経由の描画（1 対 1 で通すだけ）                           */
/*  ------------------------------------------------------------------ */

extern "C" void
p4m5u_fill_screen(uint16_t color)
{
	M5.Display.fillScreen(color);
}

extern "C" void
p4m5u_fill_rect(int x, int y, int w, int h, uint16_t color)
{
	M5.Display.fillRect(x, y, w, h, color);
}

extern "C" void
p4m5u_draw_fast_hline(int x, int y, int w, uint16_t color)
{
	M5.Display.drawFastHLine(x, y, w, color);
}

extern "C" void
p4m5u_draw_fast_vline(int x, int y, int h, uint16_t color)
{
	M5.Display.drawFastVLine(x, y, h, color);
}

extern "C" void
p4m5u_set_text_color(uint16_t fg, uint16_t bg)
{
	M5.Display.setTextColor(fg, bg);
}

extern "C" void
p4m5u_set_text_size(int size)
{
	M5.Display.setTextSize((float) size);
}

extern "C" void
p4m5u_draw_string(const char *s, int x, int y)
{
	if (s != nullptr) {
		M5.Display.drawString(s, x, y);
	}
}

/*  ------------------------------------------------------------------ */
/*  M5.Touch                                                            */
/*  ------------------------------------------------------------------ */

extern "C" int
p4m5u_touch_enabled(void)
{
	return M5.Touch.isEnabled() ? 1 : 0;
}

extern "C" int
p4m5u_touch_count(void)
{
	return (int) M5.Touch.getCount();
}

extern "C" int
p4m5u_touch_x(int index)
{
	if (index < 0 || index >= (int) M5.Touch.getCount()) {
		return 0;
	}
	return (int) M5.Touch.getDetail((size_t) index).x;
}

extern "C" int
p4m5u_touch_y(int index)
{
	if (index < 0 || index >= (int) M5.Touch.getCount()) {
		return 0;
	}
	return (int) M5.Touch.getDetail((size_t) index).y;
}

extern "C" int
p4m5u_touch_state(void)
{
	if (M5.Touch.getCount() == 0U) {
		return 0;
	}
	return (int) M5.Touch.getDetail(0).state;
}

extern "C" int
p4m5u_touch_was_pressed(int index)
{
	if (index < 0 || index >= (int) M5.Touch.getCount()) {
		return 0;
	}
	return M5.Touch.getDetail((size_t) index).wasPressed() ? 1 : 0;
}

extern "C" int
p4m5u_touch_was_released(int index)
{
	if (index < 0 || index >= (int) M5.Touch.getCount()) {
		return 0;
	}
	return M5.Touch.getDetail((size_t) index).wasReleased() ? 1 : 0;
}

extern "C" int
p4m5u_touch_is_pressed(int index)
{
	if (index < 0 || index >= (int) M5.Touch.getCount()) {
		return 0;
	}
	return M5.Touch.getDetail((size_t) index).isPressed() ? 1 : 0;
}

extern "C" int
p4m5u_touch_click_count(int index)
{
	if (index < 0 || index >= (int) M5.Touch.getCount()) {
		return 0;
	}
	return (int) M5.Touch.getDetail((size_t) index).getClickCount();
}

extern "C" void
p4m5u_touch_inject(int x, int y, int on)
{
	p4m5u::Touch_Tab5::inject(x, y, on != 0);
}

extern "C" unsigned int
p4m5u_touch_getraw_calls(void)
{
	return p4m5u::n_touch_getraw_call;
}

extern "C" unsigned int
p4m5u_touch_read_fail(void)
{
	return p4m5u::n_touch_read_fail;
}

extern "C" unsigned int
p4m5u_touch_wakeup_calls(void)
{
	return p4m5u::n_touch_wakeup_call;
}

extern "C" unsigned int
p4m5u_touch_sleep_calls(void)
{
	return p4m5u::n_touch_sleep_call;
}

/*  ------------------------------------------------------------------ */
/*  ユーザー目視用の画面                                                 */
/*  ------------------------------------------------------------------ */
#define TC_BLACK	0x0000U
#define TC_RED		0xF800U
#define TC_GREEN	0x07E0U
#define TC_BLUE		0x001FU
#define TC_YELLOW	0xFFE0U
#define TC_WHITE	0xFFFFU

/*  itoa（newlib の sprintf を実機の判定経路へ持ち込まない。段T5 と同じ）  */
static void
u32_to_str(unsigned int v, char *buf, int buflen)
{
	char	tmp[12];
	int		k = 0, n = 0;

	if (v == 0U) {
		tmp[k++] = '0';
	}
	while (v != 0U && k < 11) {
		tmp[k++] = (char) ('0' + (v % 10U));
		v /= 10U;
	}
	while (k > 0 && n < buflen - 1) {
		buf[n++] = tmp[--k];
	}
	buf[n] = '\0';
}

extern "C" void
p4m5u_touch_screen(void)
{
	M5.Display.fillScreen(TC_BLACK);

	M5.Display.setTextColor(TC_WHITE, TC_BLACK);
	M5.Display.setTextSize(4);
	M5.Display.drawString("M5.begin() / M5.Display", 40, 60);
	M5.Display.drawString("/ M5.Touch  on FMP3", 40, 110);

	M5.Display.setTextSize(3);
	M5.Display.setTextColor(TC_GREEN, TC_BLACK);
	M5.Display.drawString("TOUCH THE SCREEN", 40, 200);
	M5.Display.setTextColor(TC_WHITE, TC_BLACK);
	M5.Display.drawString("1 finger : a box follows it", 40, 250);
	M5.Display.drawString("4 corners: check orientation", 40, 290);
	M5.Display.drawString("2 fingers: 2 boxes", 40, 330);
	M5.Display.drawString("tap twice: click count grows", 40, 370);

	/*  四隅の目印（向き・鏡像の確認用。段T5 の画面と同じ配色）  */
	M5.Display.fillRect(10, 10, 60, 60, TC_RED);
	M5.Display.fillRect(650, 10, 60, 60, TC_GREEN);
	M5.Display.fillRect(10, 1210, 60, 60, TC_BLUE);
	M5.Display.fillRect(650, 1210, 60, 60, TC_YELLOW);

	M5.Display.setTextColor(TC_WHITE, TC_BLACK);
	M5.Display.setTextSize(3);
	M5.Display.drawString("uptime / touch events:", 40, 1100);
	p4m5u_touch_screen_secs(0U, 0U);
}

extern "C" void
p4m5u_touch_mark(int index, int x, int y, int state)
{
	static const uint16_t	col[2] = { TC_GREEN, TC_BLUE };
	uint16_t	c = col[(index & 1)];
	int			sz = 40;

	/*  ホールド中は色を変える（`Touch_Class` の状態が効いていることが見える）  */
	if ((state & 0x04) != 0) {		/* mask_holding */
		c = TC_YELLOW;
	}
	if ((state & 0x08) != 0) {		/* mask_moving（フリック／ドラッグ） */
		c = TC_RED;
	}
	M5.Display.fillRect(x - sz / 2, y - sz / 2, sz, sz, c);
}

extern "C" void
p4m5u_touch_screen_secs(unsigned int secs, unsigned int events)
{
	char	buf[16];
	char	line[40];
	int		n = 0, i;

	u32_to_str(secs, buf, sizeof(buf));
	for (i = 0; buf[i] != '\0' && n < 36; i++) {
		line[n++] = buf[i];
	}
	line[n++] = ' ';
	line[n++] = '/';
	line[n++] = ' ';
	u32_to_str(events, buf, sizeof(buf));
	for (i = 0; buf[i] != '\0' && n < 38; i++) {
		line[n++] = buf[i];
	}
	line[n] = '\0';

	M5.Display.fillRect(40, 1140, 500, 50, TC_BLACK);
	M5.Display.setTextColor(TC_WHITE, TC_BLACK);
	M5.Display.setTextSize(4);
	M5.Display.drawString(line, 40, 1140);
}

/*  ------------------------------------------------------------------ */
/*  `M5.Power` の読み取り専用の一部（段T8・2026-08-18）                  */
/*  ------------------------------------------------------------------ */
/*
 *  **この層は判定を持たない。** 期待値との突合せは probe 側にある。
 *  戻り値の約束: 1 = 読めた（`*out` を書いた）／ 0 = 読めなかった（触らない）。
 *  相手は INA226 @0x41 だけで、**IO エキスパンダ 0x44 には触れない**。
 */
extern "C" int
p4m5u_power_bus_mv(int32_t *mv)
{
	return M5.Power.getBusMilliVolt(mv) ? 1 : 0;
}

extern "C" int
p4m5u_power_shunt_uv(int32_t *uv)
{
	return M5.Power.getShuntMicroVolt(uv) ? 1 : 0;
}

extern "C" int
p4m5u_power_shunt_ua(int32_t *ua)
{
	return M5.Power.getShuntMicroAmp(ua) ? 1 : 0;
}

extern "C" int
p4m5u_power_ids(uint16_t *manufacturer, uint16_t *die)
{
	return M5.Power.readIds(manufacturer, die) ? 1 : 0;
}

extern "C" int
p4m5u_power_bus_raw(uint16_t *raw)
{
	return M5.Power.readBusRaw(raw) ? 1 : 0;
}

extern "C" int
p4m5u_power_shunt_raw(uint16_t *raw)
{
	return M5.Power.readShuntRaw(raw) ? 1 : 0;
}

extern "C" int32_t
p4m5u_power_bus_mv_from_raw(uint16_t raw)
{
	return p4m5u::Power_Tab5::busMvFromRaw(raw);
}

extern "C" int32_t
p4m5u_power_shunt_uv_from_raw(uint16_t raw)
{
	return p4m5u::Power_Tab5::shuntUvFromRaw(raw);
}

extern "C" int32_t
p4m5u_power_shunt_ua_from_raw(uint16_t raw)
{
	return p4m5u::Power_Tab5::shuntUaFromRaw(raw);
}
