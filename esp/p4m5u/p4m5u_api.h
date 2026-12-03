/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5: M5 facade への C の入口（段T7）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  この層は「M5 の API を 1 対 1 で通す」だけで、**判定を持たない**。
 *  判定（期待値との突合せ）はアプリ側（`app/m5u_probe`）にある——
 *  判定器と被判定物を同じファイルに置かない。
 *  段T5 の `p4gfx_api.h` と同じ方針である。
 */

#ifndef P4M5U_API_H
#define P4M5U_API_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 *  ----------------------------------------------------------------
 *  M5.begin()
 *  ----------------------------------------------------------------
 *  戻り値 0 = 成功。負値は落ちた段（`p4m5u_m5.hpp` の `begin_rc_t`）:
 *    -1  `p4disp_fb` が NULL（段v-2 の display_init を先に通していない）
 *    -2  パネルへの attach 失敗
 *    -3  `LGFX_Device::init()` が false
 *    -4  初期化後の寸法読み返しが期待と違う
 *    -5  ITouch::init() が false（タッチが読めない）
 *    -6  `m5::Touch_Class` に device が張れていない
 */
int		p4m5u_begin(void);
/*  `begin()` がどこまで進んだか（診断。0 = まだ呼ばれていない）  */
int		p4m5u_begin_stage(void);

/*  M5.update()  */
void	p4m5u_update(void);

/*  ----------------------------------------------------------------
 *  M5.Display の読み返し（判定 U7-1b）
 *  ---------------------------------------------------------------- */
int		p4m5u_width(void);
int		p4m5u_height(void);
int		p4m5u_color_depth_raw(void);	/* lgfx の color_depth_t の生値 */
unsigned int	p4m5u_line_count(void);

/*  M5.getBoard() の生値（22 = board_M5Tab5）  */
int		p4m5u_board(void);

/*  ----------------------------------------------------------------
 *  M5.Display 経由の描画（段T5 の `p4gfx_*` と同じ並び・同じ意味）
 *  ---------------------------------------------------------------- */
void	p4m5u_fill_screen(uint16_t color);
void	p4m5u_fill_rect(int x, int y, int w, int h, uint16_t color);
void	p4m5u_draw_fast_hline(int x, int y, int w, uint16_t color);
void	p4m5u_draw_fast_vline(int x, int y, int h, uint16_t color);
void	p4m5u_set_text_color(uint16_t fg, uint16_t bg);
void	p4m5u_set_text_size(int size);
void	p4m5u_draw_string(const char *s, int x, int y);

/*  ----------------------------------------------------------------
 *  M5.Touch
 *  ---------------------------------------------------------------- */
int		p4m5u_touch_enabled(void);
int		p4m5u_touch_count(void);
/*  index 番目の `getDetail()`。読めなければ 0 を返す  */
int		p4m5u_touch_x(int index);
int		p4m5u_touch_y(int index);
int		p4m5u_touch_state(void);			/* touch_state_t の生値 */
int		p4m5u_touch_was_pressed(int index);
int		p4m5u_touch_was_released(int index);
int		p4m5u_touch_is_pressed(int index);
int		p4m5u_touch_click_count(int index);

/*
 *  positive control（AC U7-3pc）: 合成した 1 点を `ITouch` の口へ注入する。
 *  注入中は実機の I2C を読まない。`on=0` で解除。
 *  **これが無ければ「無タッチで 0 点」は何も言っていない**
 *  （繋がっていなくても 0 点になる）。
 */
void	p4m5u_touch_inject(int x, int y, int on);

/*  診断カウンタ  */
unsigned int	p4m5u_touch_getraw_calls(void);
unsigned int	p4m5u_touch_read_fail(void);
unsigned int	p4m5u_touch_wakeup_calls(void);
unsigned int	p4m5u_touch_sleep_calls(void);

/*  ----------------------------------------------------------------
 *  ユーザー目視用の画面（§ユーザー確認待ち）
 *  ---------------------------------------------------------------- */
void	p4m5u_touch_screen(void);
void	p4m5u_touch_mark(int index, int x, int y, int state);
void	p4m5u_touch_screen_secs(unsigned int secs, unsigned int events);

/*
 *  ==========================================================================
 *  ここから下は**ファイル末尾に足すこと**（段T6 §3 の事故の再発防止）
 *  ==========================================================================
 *  P4 の `app_xip.bin` は ELF 全体の sha256 を `app_desc.app_elf_sha256` に
 *  持つ。ヘッダの途中に行を挿すと DWARF の行番号が動き、機械語が 1 バイトも
 *  変わっていなくても golden の sha256 が動く。
 */

/*  ----------------------------------------------------------------
 *  `M5.Power` の**読み取り専用の一部だけ**（段T8・2026-08-18）
 *  ----------------------------------------------------------------
 *  判定基準 `非公開作業記録/20260818-tab5-m5-consolidation/AC.md` W3。
 *
 *  **IO エキスパンダ 0x44 には読みも書きも行かない。** 相手は INA226 @0x41
 *  だけである（上流 `Power_Class.cpp:1486-1487` 等が電池関連で
 *  `Ina226.*` しか呼ばないことが根拠。詳細は `p4m5u_m5.hpp` の
 *  `Power_Tab5` 冒頭）。**INA226 の較正レジスタも書かない**（読みだけ）。
 *
 *  **`getBatteryVoltage` とは名乗らない**（意図的）。この個体・この給電で
 *  測った Bus 生値は 2S Li-Po の電圧に見えず、「これが電池電圧である」ことは
 *  **未確認**である。測ったものの名前で名乗る。
 *
 *  戻り値: 1 = 読めた（`*out` を書いた）／ 0 = 読めなかった（触らない）。
 */
int		p4m5u_power_bus_mv(int32_t *mv);		/* Bus 電圧 [mV]・符号なし由来 */
int		p4m5u_power_shunt_uv(int32_t *uv);		/* Shunt 電圧 [uV]・**符号つき** */
int		p4m5u_power_shunt_ua(int32_t *ua);		/* Shunt 電流 [uA]・**符号つき** */

/*
 *  同定の読み返し（**判別力の実演のための口**）。
 *  Manufacturer ID(0xFE) = 0x5449 / Die ID(0xFF) = 0x2260 が期待値
 *  （段T2 で同定・`tab5_kit.h:111-118`）。期待値との突合せは probe 側。
 */
int		p4m5u_power_ids(uint16_t *manufacturer, uint16_t *die);

/*
 *  生値の読み（**1 回の I2C 読みで 1 標本**）と、**純関数の換算**。
 *  分けてあるのは、probe が「同じ 1 標本」に対して換算を検算できるように
 *  するためである——最初の probe は API の返り値と別に読んだ生値を比べており、
 *  **シャントが LSB 単位で揺れるせいで別標本になって不合格になった**
 *  （実装ではなく判定器の欠陥。段T8 の 1 回目の実機 run）。
 *  純関数なら **合成した生値**（0x8000/0xFFFF 等）も通せるので、
 *  実機では通らない**符号の枝**まで実演できる。
 */
int		p4m5u_power_bus_raw(uint16_t *raw);
int		p4m5u_power_shunt_raw(uint16_t *raw);
int32_t	p4m5u_power_bus_mv_from_raw(uint16_t raw);
int32_t	p4m5u_power_shunt_uv_from_raw(uint16_t raw);
int32_t	p4m5u_power_shunt_ua_from_raw(uint16_t raw);

#ifdef __cplusplus
}
#endif

#endif /* P4M5U_API_H */
