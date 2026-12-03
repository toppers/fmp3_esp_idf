/*
 *  Tab5 sample1 展示デモ：表示タスク
 *
 *  画面（縦置き 720x1280）の上部 800px に sample1 の出力（ポート 2 の仮想コンソール），
 *  下部 480px にタッチキーボードを描き，押されたキーをポート 2 へ入力する。
 *  描画（M5GFX）はこのタスクだけが行う（M5GFX はスレッドセーフでないため）。
 *  起動時は白背景にロゴを約 3 秒出してから操作画面へ移る。
 *
 *  DEMO_SELFTEST_KEYS が定義されていれば，起動 2 秒後（操作画面に移ったあと）
 *  にその文字列をポート 2 へ入力する（実機テスト用）。
 */
#include <kernel.h>
#include <t_syslog.h>
#include "kernel_cfg.h"
#include "target_syssvc.h"
#include "p4shim.h"
#include "p4disp_i2c.h"
#include "p4disp_tab5.h"
#include "p4m5u_api.h"
#include "p4m5u_ext.h"
#include "console_sio.h"
#include "term_model.h"
#include "kbd_layout.h"
#include "logo_rgb565.h"
#include "demo_restart.h"
#include "tab5_sample1.h"

/*
 *  画面の寸法と色（RGB565）
 */
#define SCR_W			720
#define SCR_H			1280
#define TERM_X			4
#define TERM_Y			4
#define TERM_W			(SCR_W - 2 * TERM_X)
#define TERM_H			(KBD_Y0 - 2 * TERM_Y)
#define TERM_MAX_COLS	80			/* 桁数・行数はフォントから実行時に決める */

#define COL_BLACK		0x0000U
#define COL_WHITE		0xFFFFU
#define COL_TERM_FG		0xC618U		/* 薄い灰色 */
#define COL_KEY_BG		0x31A6U		/* 濃い灰色 */
#define COL_KEY_EDGE	0x0000U
#define COL_KEY_FG		0xFFFFU
#define COL_KEY_HIT		0xFFE0U		/* 押した瞬間（黄） */
#define COL_SHIFT_ON	0x041FU		/* Shift 有効（青） */
#define COL_SEP			0x4208U		/* 上下の境界線 */

#define LOGO_SHOW_MS	3000U
#define KEY_FLASH_MS	100U

/*
 *  回転（lgfx の setRotation の値）。縦置きなので 0 か 2（パネルの素の向きは縦長）。
 *  実機でユーザーに向きを確かめて決める（README の Task 6 参照）。
 */
#ifndef DEMO_ROTATION
#define DEMO_ROTATION	0
#endif /* DEMO_ROTATION */

volatile bool	kbd_enabled;

static char			term_cells[TERM_MAX_COLS * TERM_MAX_ROWS];
static term_t		term;
static int			term_cols, term_rows, term_ch_h;
static kbd_state_t	kstate;
static int			flash_key = -1;		/* 反転表示中のキー（kbd_key_at の添字） */
static uint32_t		flash_left_ms;

static void
tee_and_feed_term(void)
{
	char	buf[128];
	int		n, i;

	while ((n = console_pop_output(buf, (int) sizeof(buf))) > 0) {
		for (i = 0; i < n; i++) {
			target_fput_log(buf[i]);		/* USB へも写す（裏での調査用） */
			term_putc(&term, buf[i]);
		}
	}
}

static void
draw_term_dirty(void)
{
	uint32_t	mask;
	bool		scrolled;
	int			r;

	if (!term_take_dirty(&term, &mask, &scrolled)) {
		return;
	}
	p4m5u_ext_set_font(P4M5U_FONT_TERM);
	for (r = 0; r < term_rows; r++) {
		if ((mask & (1U << r)) != 0U) {
			p4m5u_ext_draw_text_row(TERM_X, TERM_Y + r * term_ch_h, TERM_W, term_ch_h,
						term_row(&term, r), term_cols, COL_TERM_FG, COL_BLACK);
		}
	}
}

static int
key_index(const kbd_key_t *k)
{
	int		i;

	for (i = 0; i < kbd_key_count(); i++) {
		if (kbd_key_at(i) == k) {
			return i;
		}
	}
	return -1;
}

static void
draw_key(int i, bool hit)
{
	const kbd_key_t	*k = kbd_key_at(i);
	uint16_t		bg;
	char			label[8];
	int				tw, th;

	if (k == NULL) {
		return;
	}
	bg = hit ? COL_KEY_HIT : ((k->is_shift && kstate.shift) ? COL_SHIFT_ON : COL_KEY_BG);
	p4m5u_fill_rect(k->x, k->y, k->w, k->h, COL_KEY_EDGE);
	p4m5u_fill_rect(k->x + 3, k->y + 3, k->w - 6, k->h - 6, bg);
	if (k->is_shift) {
		label[0] = 'S'; label[1] = 'h'; label[2] = '\0';
		p4m5u_ext_set_font(P4M5U_FONT_LABEL);
	}
	else {
		label[0] = kstate.shift ? k->shifted : k->normal;
		label[1] = '\0';
		p4m5u_ext_set_font(P4M5U_FONT_KEY);
	}
	tw = p4m5u_ext_text_width(label);
	th = p4m5u_ext_font_height();
	p4m5u_set_text_color(hit ? COL_BLACK : COL_KEY_FG, bg);
	p4m5u_draw_string(label, k->x + (k->w - tw) / 2, k->y + (k->h - th) / 2);
}

static void
draw_keyboard(void)
{
	int		i;

	for (i = 0; i < kbd_key_count(); i++) {
		draw_key(i, false);
	}
}

/*
 *  ロゴ画面（白背景・中央にロゴ・その下に理由行）
 */
void
demo_show_logo(const char *reason_line)
{
	int		lx = (SCR_W - LOGO_W) / 2;
	int		ly = (SCR_H - LOGO_H) / 2 - 40;
	int		n = 0;

	p4m5u_fill_screen(COL_WHITE);
	p4m5u_ext_push_image(lx, ly, LOGO_W, LOGO_H, logo_rgb565);
	if (reason_line != NULL) {
		while (reason_line[n] != '\0') {
			n++;
		}
		p4m5u_ext_set_font(P4M5U_FONT_LABEL);
		p4m5u_ext_draw_text_row((SCR_W - p4m5u_ext_text_width(reason_line)) / 2,
								ly + LOGO_H + 60, p4m5u_ext_text_width(reason_line),
								p4m5u_ext_font_height(), reason_line, n,
								COL_BLACK, COL_WHITE);
	}
}

/*
 *  終了フックから呼ばれる（カーネル停止後。タスクも割込みも動かない）
 *
 *  ここで文言を描いても画面には出ない: Tab5 の DSI は 1 フレームごとに DMA の
 *  完了割込みで送出を貼り直しており，カーネル停止で割込みが止まると表示が
 *  固まるか崩れる（非公開作業記録/20260817-tab5-blue-alternation/README.md F1）。
 *  そこでバックライトを消して画面を暗くするだけにする。再起動の理由は
 *  次の起動のロゴの下に出る（demo_reset_reason_str）。レビュー指摘 1。
 */
void
demo_show_restart_message(void)
{
	p4disp_backlight(false);
}

/*
 *  初期化の失敗: 餌やりをやめて RWDT のリセットを待つ
 */
static void
init_failed(const char *what)
{
	(void) what;
	p4shim_put_kv("DEMO init failed; waiting for the watchdog reset", 1U);
	for (;;) {
		dly_tsk(1000000U);
	}
}

static void
show_main_screen(void)
{
	p4m5u_fill_screen(COL_BLACK);
	p4m5u_draw_fast_hline(0, KBD_Y0 - 2, SCR_W, COL_SEP);
	p4m5u_ext_set_font(P4M5U_FONT_TERM);
	term_cols = TERM_W / p4m5u_ext_text_width("0");
	term_ch_h = p4m5u_ext_font_height();
	term_rows = TERM_H / term_ch_h;
	if (term_cols > TERM_MAX_COLS) {
		term_cols = TERM_MAX_COLS;
	}
	if (term_rows > TERM_MAX_ROWS) {
		term_rows = TERM_MAX_ROWS;
	}
	p4shim_put_kv("DEMO term_cols", (uint32_t) term_cols);
	p4shim_put_kv("DEMO term_rows", (uint32_t) term_rows);
	term_init(&term, term_cells, term_cols, term_rows);
	draw_keyboard();
	draw_term_dirty();
}

static void
handle_touch(void)
{
	int		c, i, x, y;
	bool	shift_before = kstate.shift;
	const kbd_key_t	*k;

	p4m5u_update();
	if (!kbd_enabled || p4m5u_touch_count() <= 0
						|| !p4m5u_touch_was_pressed(0)) {
		return;
	}
	x = p4m5u_touch_x(0);
	y = p4m5u_touch_y(0);
	k = kbd_hit(x, y);
	c = kbd_on_touch(&kstate, true, x, y);
	p4shim_put_kv("DEMO touch x", (uint32_t) x);
	p4shim_put_kv("DEMO touch y", (uint32_t) y);
	p4shim_put_kv("DEMO touch key", (uint32_t) c);
	if (k == NULL) {
		return;
	}
	if (c != 0) {
		(void) console_push_input((char) c);
	}
	if (kstate.shift != shift_before) {
		draw_keyboard();				/* ラベルの大小が切り替わる */
	}
	i = key_index(k);
	if (i >= 0 && !k->is_shift) {
		draw_key(i, true);
		flash_key = i;
		flash_left_ms = KEY_FLASH_MS;
	}
}

static void
tick_flash(void)
{
	if (flash_key < 0) {
		return;
	}
	if (flash_left_ms > DEMO_PERIOD_MS) {
		flash_left_ms -= DEMO_PERIOD_MS;
		return;
	}
	draw_key(flash_key, false);
	flash_key = -1;
}

void
demo_task(EXINF exinf)
{
	int			rc;
#ifdef DEMO_SELFTEST_KEYS
	uint32_t	elapsed = 0U;
	bool		keys_sent = false;
	bool		lat_reported = false;
	HRTCNT		t_prev = 0U, t_now;
	uint32_t	max_period_us = 0U;
#endif /* DEMO_SELFTEST_KEYS */

#ifdef DEMO_NC_STALL_AFTER_MS
	uint32_t	stall_elapsed = 0U;
#endif /* DEMO_NC_STALL_AFTER_MS */

	(void) exinf;
	kbd_enabled = false;
	/*
	 *  初期化より前に RWDT を起動する。初期化のどこかで失敗したら餌やりを
	 *  やめ，RWDT のリセットでやり直す（黒画面やキー無反応のまま餌を与え
	 *  続けて「電源の入れ直しが要る」状態にしないため。レビュー指摘 2）。
	 */
	demo_wdt_start(DEMO_WDT_TIMEOUT_MS);
	p4shim_psram_report();
	if (p4shim_psram_rc != 0) {
		p4shim_put_kv("DEMO psram rc", (uint32_t) p4shim_psram_rc);
		init_failed("psram");
	}
	p4disp_i2c_init(31, 32);
	demo_wdt_feed();
	rc = p4disp_tab5_display_init();
#ifdef DEMO_NC_INIT_FAIL
	rc = -99;		/* 試験用: 初期化の失敗を装う */
#endif /* DEMO_NC_INIT_FAIL */
	p4shim_put_kv("DEMO display_init rc(0=OK)", (uint32_t) rc);
	if (rc != 0) {
		init_failed("display_init");
	}
	demo_wdt_feed();
	rc = p4m5u_begin();
	p4shim_put_kv("DEMO m5_begin rc(0=OK)", (uint32_t) rc);
	if (rc != 0) {
		init_failed("m5_begin");
	}
	demo_wdt_feed();
	p4m5u_ext_set_rotation(DEMO_ROTATION);
	p4shim_put_kv("DEMO rotation", (uint32_t) DEMO_ROTATION);
	p4shim_put_kv("DEMO width", (uint32_t) p4m5u_width());
	p4shim_put_kv("DEMO height", (uint32_t) p4m5u_height());

	demo_show_logo(demo_reset_reason_str());
	p4shim_put_kv("DEMO wdt_timeout_ms", DEMO_WDT_TIMEOUT_MS);
	syslog(LOG_NOTICE, "DEMO boot: %s", demo_reset_reason_str());
	p4disp_backlight(true);		/* 最初の絵を描いてから点ける（既存 probe と同じ順） */
	dly_tsk(LOGO_SHOW_MS * 1000U);
	show_main_screen();
	kbd_enabled = true;

	for (;;) {
#ifdef DEMO_NC_STALL_AFTER_MS
		/*
		 *  negative control（ウォッチドッグの実演）: 指定時間のあと表示タスクが
		 *  永久に眠る＝餌が途絶える。RWDT がリセットするはず。
		 */
		if (stall_elapsed >= (uint32_t) DEMO_NC_STALL_AFTER_MS) {
			p4shim_put_kv("DEMO nc_stall: stop feeding the watchdog", 1U);
			for (;;) {
				dly_tsk(1000000U);
			}
		}
		stall_elapsed += DEMO_PERIOD_MS;
#endif /* DEMO_NC_STALL_AFTER_MS */
		demo_wdt_feed();
		console_service();
		tee_and_feed_term();
		handle_touch();
		tick_flash();
		draw_term_dirty();
#ifdef DEMO_SELFTEST_KEYS
		if (!keys_sent && elapsed >= 2000U) {
			const char	*k = DEMO_SELFTEST_KEYS;
			while (*k != '\0') {
				(void) console_push_input(*k++);
			}
			keys_sent = true;
			p4shim_put_kv("DEMO selftest keys pushed", 1U);
		}
		/*
		 *  自己テスト時だけ: キー投入後 10 秒間の，表示タスクの 1 周の最大時間
		 *  （出力の洪水中もキーに反応できるかの目安。周期 30ms＋描画時間）。
		 */
		t_now = fch_hrt();
		if (keys_sent && t_prev != 0U && (t_now - t_prev) > max_period_us) {
			max_period_us = t_now - t_prev;
		}
		t_prev = t_now;
		if (keys_sent && !lat_reported && elapsed >= 12000U) {
			p4shim_put_kv("DEMO max_loop_period_us", max_period_us);
			lat_reported = true;
		}
		elapsed += DEMO_PERIOD_MS;
#endif /* DEMO_SELFTEST_KEYS */
		dly_tsk(DEMO_PERIOD_MS * 1000U);
	}
}
