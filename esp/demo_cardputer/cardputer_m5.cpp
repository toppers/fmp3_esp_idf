/*
 *  Cardputer ADV デモ：M5（C++）の C ラッパ。説明は cardputer_m5.h。
 */
#include <M5Unified.h>
#include "cardputer_m5.h"

extern "C" {

int
cp_m5_begin(void)
{
	auto cfg = M5.config();

	M5.begin(cfg);
	return (int) M5.getBoard();
}

int		cp_m5_width(void)  { return (int) M5.Display.width(); }
int		cp_m5_height(void) { return (int) M5.Display.height(); }
void	cp_m5_fill(uint16_t c) { M5.Display.fillScreen(c); }

void
cp_m5_fill_rect(int x, int y, int w, int h, uint16_t c)
{
	M5.Display.fillRect(x, y, w, h, c);
}

void
cp_m5_set_font(int f)
{
	switch (f) {
	case CP_FONT_TERM:
		M5.Display.setFont(&lgfx::fonts::lgfxJapanGothic_12);
		break;
	case CP_FONT_LABEL:
		M5.Display.setFont(&lgfx::fonts::DejaVu12);
		break;
	default:
		M5.Display.setFont(&lgfx::fonts::Font0);
		break;
	}
	M5.Display.setTextSize(1);
}

int	cp_m5_text_width(const char *s) { return (int) M5.Display.textWidth(s); }
int	cp_m5_font_height(void) { return (int) M5.Display.fontHeight(); }

void
cp_m5_draw_text(int x, int y, int w, int h, const char *s, int n,
				uint16_t fg, uint16_t bg)
{
	char	buf[96];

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

void
cp_m5_push_image(int x, int y, int w, int h, const uint16_t *d)
{
	M5.Display.pushImage(x, y, w, h, (const lgfx::rgb565_t *) d);
}

void
cp_m5_backlight(bool on)
{
	M5.Display.setBrightness(on ? 128 : 0);
}

bool
cp_m5_i2c_probe(uint8_t addr)
{
	return M5.In_I2C.start(addr, false, 100000) && M5.In_I2C.stop();
}

bool
cp_m5_i2c_read(uint8_t addr, uint8_t reg, uint8_t *buf, int n)
{
	return M5.In_I2C.readRegister(addr, reg, buf, (size_t) n, 400000);
}

bool
cp_m5_i2c_write(uint8_t addr, uint8_t reg, uint8_t val)
{
	return M5.In_I2C.writeRegister8(addr, reg, val, 400000);
}

}	/* extern "C" */
