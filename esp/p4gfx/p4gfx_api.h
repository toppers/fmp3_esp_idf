/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5: M5GFX(LovyanGFX) への C の入口（段T5）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  なぜ C の入口を挟むか
 *  ============================================================================
 *  判定アプリ（`esp/p4gfx/app/gfx_probe`）は FMP3 のタスクであり、cfg・
 *  `kernel.h`・`t_syslog.h` を使う C である。C++ の M5GFX を C から直接は
 *  呼べないので、**呼ぶ側を C のまま保つ**ための薄い層を置く。
 *
 *  この層は「描画 API を 1 対 1 で通す」だけで、**判定を持たない**。
 *  判定（期待値との突合せ）はアプリ側にある——判定器と被判定物を同じ
 *  ファイルに置かない（片方を直すと両方が動く形を避ける）。
 */

#ifndef P4GFX_API_H
#define P4GFX_API_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 *  ----------------------------------------------------------------
 *  初期化
 *  ----------------------------------------------------------------
 *  戻り値 0 = 成功。負値は失敗した段階の番号（`p4gfx_rc` にも残る）:
 *    -1  `p4disp_fb` が NULL（段 v-2 の display_init を先に通していない）
 *    -2  パネルへの attach 失敗（FB が小さい・寸法が 0）
 *    -3  `init()` が false（M5GFX 側の初期化が完走しなかった）
 *    -4  初期化後の寸法読み返しが期待と違う
 */
int		p4gfx_init(void);

extern volatile int				p4gfx_rc;
/*
 *  パネルへコマンドを送る系が呼ばれた回数。
 *  AC H1-h は合計 0 を期待したが**外れた**（実測 2＝どちらも setInvert）。
 *  内訳が分かるよう 3 本に分けてある。
 */
unsigned int	p4gfx_setinvert_calls(void);
unsigned int	p4gfx_setsleep_calls(void);
unsigned int	p4gfx_setpowersave_calls(void);
/*  `lgfx::v1::pinMode` が呼ばれた回数（0 が期待）  */
unsigned int	p4gfx_pinmode_calls(void);

/*  初期化後の読み返し（判定 H1-d/H1-e に使う）  */
int		p4gfx_width(void);
int		p4gfx_height(void);
int		p4gfx_color_depth_raw(void);	/* lgfx の color_depth_t の生値 */
/*  行頭ポインタの張り具合（判定用）  */
unsigned int	p4gfx_line_count(void);
const void	   *p4gfx_line_top(unsigned int y);

/*  どのクラスで描いているか（1 = M5GFX クラス / 0 = lgfx::LGFX_Device）  */
int		p4gfx_uses_m5gfx_class(void);

/*
 *  ----------------------------------------------------------------
 *  描画（M5GFX / LovyanGFX の API をそのまま通す）
 *  ----------------------------------------------------------------
 *  色は RGB565 の生値で渡す（`lgfx::color565()` を通さない）。
 *  判定側が期待画素値を式で決められるようにするため。
 */
void	p4gfx_fill_screen(uint16_t color);
void	p4gfx_fill_rect(int x, int y, int w, int h, uint16_t color);
void	p4gfx_draw_fast_hline(int x, int y, int w, uint16_t color);
void	p4gfx_draw_fast_vline(int x, int y, int h, uint16_t color);
void	p4gfx_set_text_color(uint16_t fg, uint16_t bg);
void	p4gfx_set_text_size(int size);
void	p4gfx_draw_string(const char *s, int x, int y);
/*  1 画素の読み出し（M5GFX 経由。FB の直読みとは別経路）  */
uint16_t	p4gfx_read_pixel(int x, int y);

/*
 *  ----------------------------------------------------------------
 *  ユーザー目視用のテスト画面（AC §7）
 *  ----------------------------------------------------------------
 *  四隅の色つき正方形＋文字、中央の RGB 帯（ラベルつき）、経過秒。
 */
void	p4gfx_test_screen(void);
void	p4gfx_test_screen_secs(unsigned int secs);

#ifdef __cplusplus
}
#endif

#endif /* P4GFX_API_H */
