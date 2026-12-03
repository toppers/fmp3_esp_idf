/*
 *  Tab5 sample1 デモ専用に足す M5GFX の口（C から呼ぶ）
 *
 *  既存の esp/p4m5u/p4m5u_api.{h,cpp} は seam-p4-tab5-m5u の golden 構成が
 *  コンパイルするので触らず，デモ構成でだけリンクする本ファイルに置く。
 */
#ifndef P4M5U_EXT_H
#define P4M5U_EXT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 画面の回転（lgfx の setRotation と同じ値 0..3） */
void	p4m5u_ext_set_rotation(int r);

/* RGB565（非スワップの uint16_t）の画像を (x,y) へ転送する */
void	p4m5u_ext_push_image(int x, int y, int w, int h, const uint16_t *data);

/*
 *  フォントの選択（拡大しないビットマップフォント。2026-11-16 にシャギー対策で導入）
 *    P4M5U_FONT_BUILTIN … 6x8 内蔵（p4m5u_set_text_size の倍率が効く）
 *    P4M5U_FONT_TERM    … lgfxJapanGothic_32（ASCII は等幅）
 *    P4M5U_FONT_KEY     … DejaVu40
 *    P4M5U_FONT_LABEL   … DejaVu24
 *  選ぶと文字の倍率は 1 に戻る。
 */
#define P4M5U_FONT_BUILTIN	0
#define P4M5U_FONT_TERM		1
#define P4M5U_FONT_KEY		2
#define P4M5U_FONT_LABEL	3
void	p4m5u_ext_set_font(int font);
int		p4m5u_ext_text_width(const char *s);	/* 今のフォントでの幅（px） */
int		p4m5u_ext_font_height(void);			/* 今のフォントの行の高さ（px） */

/*
 *  n 文字を (x,y) から描く。先に (x,y,w,h) を bg で塗ってから fg で描く
 *  （端末の 1 行の描き直し用。w/h は塗る範囲）。
 */
void	p4m5u_ext_draw_text_row(int x, int y, int w, int h, const char *s, int n,
								uint16_t fg, uint16_t bg);

#ifdef __cplusplus
}
#endif

#endif /* P4M5U_EXT_H */
