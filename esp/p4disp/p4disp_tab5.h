/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — M5Stack Tab5 の最小表示（素の esp_lcd）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

#ifndef P4DISP_TAB5_H
#define P4DISP_TAB5_H

#include <stdint.h>
#include <stdbool.h>

/*  段階ごとの戻り値（0=成功／負値は段階番号。`p4disp_tab5_rc` にも残る）  */
int		p4disp_tab5_display_init(void);

/*  フレームバッファ（`esp_lcd_dpi_panel_get_frame_buffer` の結果）  */
extern void	   *p4disp_fb;
extern uint32_t	p4disp_fb_bytes;

/*  画面いっぱいを 1 色で塗る（RGB565）。書き戻し（msync）まで行う  */
void	p4disp_fill_rgb565(uint16_t color);
/*  縦のカラーバー（8 色）を書く  */
void	p4disp_color_bars(void);
/*  フレームバッファの読み戻し検査（書いた値と一致するか）  */
bool	p4disp_fb_verify_fill(uint16_t color);
bool	p4disp_fb_verify_bars(void);

/*  バックライト（GPIO22 直結。PWM は使わない）  */
void	p4disp_backlight(bool on);
/*  INA226(0x41) のシステム電流生値（バックライトの客観証拠に使う）  */
bool	p4disp_ina226_read(uint16_t *shunt_uv_raw, uint16_t *bus_raw);

/*  DSI 内蔵テストパターン（FB 非依存の切り分け）  */
int		p4disp_set_pattern(int pattern);

/*  診断  */
extern volatile int			p4disp_tab5_rc;
extern volatile uint32_t	p4disp_n_refresh_done;	/* フレーム完了コールバック */
extern volatile uint32_t	p4disp_exp_before[8];	/* 0x43 の書込み前 */
extern volatile uint32_t	p4disp_exp_after[8];	/* 0x43 の書込み後 */
extern volatile uint32_t	p4disp_exp44_before[8];	/* 0x44（**書かない**） */
extern volatile uint32_t	p4disp_exp44_after[8];
extern volatile uint32_t	p4disp_n_stub_hit;
extern volatile uint32_t	p4disp_n_task_delay;

void	p4disp_report(void);

#endif /* P4DISP_TAB5_H */
