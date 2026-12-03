/*
 *  Tab5 sample1 デモ専用の M5GFX の口。説明は p4m5u_ext.h。
 */
#include "p4m5u_m5.hpp"
#include "p4m5u_ext.h"

extern "C" void
p4m5u_ext_set_rotation(int r)
{
	M5.Display.setRotation((uint_fast8_t) r);
}

extern "C" void
p4m5u_ext_push_image(int x, int y, int w, int h, const uint16_t *data)
{
	M5.Display.pushImage(x, y, w, h, (const lgfx::rgb565_t *) data);
}

extern "C" void
p4m5u_ext_set_font(int font)
{
	switch (font) {
	case P4M5U_FONT_TERM:
		M5.Display.setFont(&lgfx::fonts::lgfxJapanGothic_32);
		break;
	case P4M5U_FONT_KEY:
		M5.Display.setFont(&lgfx::fonts::DejaVu40);
		break;
	case P4M5U_FONT_LABEL:
		M5.Display.setFont(&lgfx::fonts::DejaVu24);
		break;
	default:
		M5.Display.setFont(&lgfx::fonts::Font0);
		break;
	}
	M5.Display.setTextSize(1);
}

extern "C" int
p4m5u_ext_text_width(const char *s)
{
	return (int) M5.Display.textWidth(s);
}

extern "C" int
p4m5u_ext_font_height(void)
{
	return (int) M5.Display.fontHeight();
}

extern "C" void
p4m5u_ext_draw_text_row(int x, int y, int w, int h, const char *s, int n,
						uint16_t fg, uint16_t bg)
{
	char	buf[160];

	if (n < 0) {
		n = 0;
	}
	if (n > (int) sizeof(buf) - 1) {
		n = (int) sizeof(buf) - 1;
	}
	for (int i = 0; i < n; i++) {
		buf[i] = s[i];
	}
	buf[n] = '\0';
	M5.Display.fillRect(x, y, w, h, bg);
	M5.Display.setTextColor(fg);
	M5.Display.drawString(buf, x, y);
}
