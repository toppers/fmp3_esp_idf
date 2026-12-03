/*
 *  Cardputer ADV デモ：M5（C++）を C から使うための薄いラッパ
 *
 *  M5 の C++ オブジェクト（描画・内部 I2C）に触るのは PRC1 の表示タスクだけ
 *  （m5 シムは「単一タスクから触る」前提で排他を省いている）。
 */
#ifndef CARDPUTER_M5_H
#define CARDPUTER_M5_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CP_FONT_BUILTIN	0		/* 6x8 内蔵 */
#define CP_FONT_TERM	1		/* 端末用（拡大しないビットマップ） */
#define CP_FONT_LABEL	2		/* ロゴ下の 1 行など */

int		cp_m5_begin(void);					/* M5.begin。戻り値は M5GFX の board 番号 */
int		cp_m5_width(void);
int		cp_m5_height(void);
void	cp_m5_fill(uint16_t c);
void	cp_m5_fill_rect(int x, int y, int w, int h, uint16_t c);
void	cp_m5_set_font(int f);
int		cp_m5_text_width(const char *s);
int		cp_m5_font_height(void);
void	cp_m5_draw_text(int x, int y, int w, int h, const char *s, int n,
						uint16_t fg, uint16_t bg);
void	cp_m5_push_image(int x, int y, int w, int h, const uint16_t *d);
void	cp_m5_backlight(bool on);
bool	cp_m5_i2c_probe(uint8_t addr);
bool	cp_m5_i2c_read(uint8_t addr, uint8_t reg, uint8_t *buf, int n);
bool	cp_m5_i2c_write(uint8_t addr, uint8_t reg, uint8_t val);

#ifdef __cplusplus
}
#endif

#endif /* CARDPUTER_M5_H */
