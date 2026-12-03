/*
 *  Cardputer ADV sample1 展示デモ：表示タスク
 *
 *  sample1 と logtask はシリアルポート 2（仮想コンソール esp/console）を使う。
 *  本タスク（PRC1）だけが M5（描画・内部 I2C）に触れる。
 *
 *  DEMO_SELFTEST_KEYS が定義されていれば，起動 2 秒後にその文字列をポート 2 へ入力する。
 */
#include <kernel.h>
#include <stdint.h>
#include <t_syslog.h>
#include "kernel_cfg.h"
#include "target_syssvc.h"
#include "console_sio.h"
#include "cardputer_m5.h"
#include "cardputer_sample1.h"
#include "term_model.h"
#include "logo_cp_rgb565.h"
#include "tca8418.h"
#include "cardputer_keymap.h"
#include "demo_restart_s3.h"

#define SCR_W			240
#define SCR_H			135
#define TERM_MAX_COLS	64
#define COL_BLACK		0x0000U
#define COL_WHITE		0xFFFFU
#define COL_TERM_FG		0xC618U
#define LOGO_SHOW_MS	3000U
#define KBD_CHECK_MS	1000U		/* TCA8418 の健康診断の周期 */
#define KBD_FAIL_LIMIT	2			/* I2C 失敗がこの回数続いたら RWDT に任せる */

static char		term_cells[TERM_MAX_COLS * TERM_MAX_ROWS];
static term_t	term;
static int		term_cols, term_rows, term_ch_h;

extern void	esp_run_init_array(void);	/* m5/compat/cxx_runtime.cpp */

static void
tee_and_feed_term(void)
{
	char	buf[128];
	int		n, i;

	while ((n = console_pop_output(buf, (int) sizeof(buf))) > 0) {
		for (i = 0; i < n; i++) {
			target_fput_log(buf[i]);		/* USB へ写す（裏での調査用） */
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
	cp_m5_set_font(CP_FONT_TERM);
	for (r = 0; r < term_rows; r++) {
		if ((mask & (1U << r)) != 0U) {
			cp_m5_draw_text(0, r * term_ch_h, SCR_W, term_ch_h,
							term_row(&term, r), term_cols, COL_TERM_FG, COL_BLACK);
		}
	}
}

/*
 *  ロゴ画面（白背景・中央にロゴ・その下に理由行）
 */
static void
show_logo(const char *reason_line)
{
	int		lx = (SCR_W - LOGO_CP_W) / 2;
	int		ly = (SCR_H - LOGO_CP_H) / 2 - 12;
	int		n = 0;

	cp_m5_fill(COL_WHITE);
	cp_m5_push_image(lx, ly, LOGO_CP_W, LOGO_CP_H, logo_cp_rgb565);
	if (reason_line != NULL) {
		while (reason_line[n] != '\0') {
			n++;
		}
		cp_m5_set_font(CP_FONT_TERM);
		cp_m5_draw_text((SCR_W - cp_m5_text_width(reason_line)) / 2, ly + LOGO_CP_H + 14,
						cp_m5_text_width(reason_line), cp_m5_font_height(),
						reason_line, n, COL_BLACK, COL_WHITE);
	}
}

/*
 *  キーボード: FIFO のイベントを文字にしてポート 2 へ入力する
 */
static cp_kstate_t	kstate;

static void
handle_keys(void)
{
	uint8_t	ev[10];
	int		i, c, n = tca8418_read_events(ev, 10);

	for (i = 0; i < n; i++) {
#ifdef CP_KEYPROBE
		syslog(LOG_NOTICE, "CPKEY %s code=%u",
			   (ev[i] & TCA8418_EV_PRESS) ? "press" : "release",
			   (unsigned int) TCA8418_EV_CODE(ev[i]));
#endif /* CP_KEYPROBE */
		c = cp_key_event(&kstate, ev[i]);
		if (c != 0) {
#ifdef CP_KEYPROBE
			syslog(LOG_NOTICE, "CPKEY char=%c", c);
#endif /* CP_KEYPROBE */
			(void) console_push_input((char) c);
		}
	}
}

static void
show_term_screen(void)
{
	cp_m5_fill(COL_BLACK);
	cp_m5_set_font(CP_FONT_TERM);
	term_cols = SCR_W / cp_m5_text_width("0");
	term_ch_h = cp_m5_font_height();
	term_rows = SCR_H / term_ch_h;
	if (term_cols > TERM_MAX_COLS) {
		term_cols = TERM_MAX_COLS;
	}
	if (term_rows > TERM_MAX_ROWS) {
		term_rows = TERM_MAX_ROWS;
	}
	syslog(LOG_NOTICE, "CPDEMO term %dx%d", term_cols, term_rows);
	term_init(&term, term_cells, term_cols, term_rows);
	draw_term_dirty();
}

/*
 *  初期化の失敗: 餌やりをやめて RWDT のリセットを待つ（黒画面のまま餌を与え続けない）
 */
static void
init_failed(const char *what)
{
	const char	*p = "CPDEMO init failed; waiting for the watchdog reset: ";

	/*  syslog はこのタスクが USB へ写すので，ここで止まると出ない。直接書く。 */
	while (*p != '\0') {
		target_fput_log(*p++);
	}
	while (*what != '\0') {
		target_fput_log(*what++);
	}
	target_fput_log('\n');
	for (;;) {
		dly_tsk(1000000U);
	}
}

void
demo_task(EXINF exinf)
{
	int			board;
#ifdef DEMO_NC_STALL_AFTER_MS
	uint32_t	stall_elapsed = 0U;
#endif /* DEMO_NC_STALL_AFTER_MS */
	uint32_t	kbd_check_elapsed = 0U;
	int			kbd_fail = 0, rc;
#ifdef DEMO_NC_KBD_RESET
	uint32_t	nc_kbd_elapsed = 0U;
#endif /* DEMO_NC_KBD_RESET */
#ifdef DEMO_SELFTEST_KEYS
	uint32_t	elapsed = 0U;
	bool		keys_sent = false;
#endif /* DEMO_SELFTEST_KEYS */

	(void) exinf;
	/*  初期化より前に RWDT を起動する。失敗したら餌やりをやめて RWDT に任せる。 */
	demo_wdt_start(DEMO_WDT_TIMEOUT_MS);
	/*  C++ のグローバルコンストラクタを走らせてから M5 を触る（M5.In_I2C 等の
	 *  参照メンバはここで初期化される。忘れると this=NULL で落ちる）。 */
	esp_run_init_array();
	board = cp_m5_begin();
#ifdef DEMO_NC_INIT_FAIL
	board = -99;		/* 試験用: 初期化の失敗を装う */
#endif /* DEMO_NC_INIT_FAIL */
	syslog(LOG_NOTICE, "CPDEMO board=%d %dx%d", board, cp_m5_width(), cp_m5_height());
	if (board != 24) {			/* board_M5CardputerADV */
		init_failed("m5_begin");
	}
	demo_wdt_feed();
	show_logo(demo_reset_reason_str());
	cp_m5_backlight(true);		/* GPIO38（m5 シムの LEDC は ON/OFF で代替） */
	syslog(LOG_NOTICE, "CPDEMO boot: %s", demo_reset_reason_str());
	if (!tca8418_init()) {
		init_failed("tca8418");
	}
	demo_wdt_feed();
	dly_tsk(LOGO_SHOW_MS * 1000U);
	show_term_screen();
	{
		/*  ロゴ表示中に押されたキーは捨てる（溜めて後から入力しない） */
		uint8_t	ev[10];
		while (tca8418_read_events(ev, 10) > 0) {
		}
	}

	for (;;) {
#ifdef DEMO_NC_STALL_AFTER_MS
		if (stall_elapsed >= (uint32_t) DEMO_NC_STALL_AFTER_MS) {
			syslog(LOG_NOTICE, "CPDEMO nc_stall: stop feeding the watchdog");
			for (;;) {
				dly_tsk(1000000U);
			}
		}
		stall_elapsed += DEMO_PERIOD_MS;
#endif /* DEMO_NC_STALL_AFTER_MS */
		/*
		 *  キーボードの健康診断（レビュー指摘 I-1）: TCA8418 だけがリセットされて
		 *  設定が消えたら設定し直す。I2C が通らない状態が続いたら餌やりをやめて
		 *  RWDT に任せる（キーが効かないまま動き続ける状態を作らない）。
		 */
		kbd_check_elapsed += DEMO_PERIOD_MS;
		if (kbd_check_elapsed >= KBD_CHECK_MS) {
			kbd_check_elapsed = 0U;
			rc = tca8418_check();
			if (rc == TCA8418_CHECK_REINIT) {
				syslog(LOG_NOTICE, "CPDEMO keyboard re-initialized");
				kbd_fail = 0;
			}
			else if (rc == TCA8418_CHECK_FAIL) {
				if (++kbd_fail >= KBD_FAIL_LIMIT) {
					init_failed("tca8418 at runtime");
				}
			}
			else {
				kbd_fail = 0;
			}
		}
#ifdef DEMO_NC_KBD_RESET
		/*  試験用: 起動から約 5 秒後に TCA8418 のキー走査設定を消す（チップだけのリセットを装う） */
		nc_kbd_elapsed += DEMO_PERIOD_MS;
		if (nc_kbd_elapsed >= 5000U && nc_kbd_elapsed < 5000U + DEMO_PERIOD_MS) {
			(void) cp_m5_i2c_write(TCA8418_ADDR, 0x01U, 0x00U);
			(void) cp_m5_i2c_write(TCA8418_ADDR, 0x1DU, 0x00U);
			syslog(LOG_NOTICE, "CPDEMO nc: cleared the TCA8418 keypad config");
		}
#endif /* DEMO_NC_KBD_RESET */
		demo_wdt_feed();
		console_service();
		tee_and_feed_term();
		draw_term_dirty();
		handle_keys();
#ifdef DEMO_SELFTEST_KEYS
		if (!keys_sent && elapsed >= 2000U) {
			const char	*k = DEMO_SELFTEST_KEYS;
			while (*k != '\0') {
				(void) console_push_input(*k++);
			}
			keys_sent = true;
			syslog(LOG_NOTICE, "CPDEMO selftest keys pushed");
		}
		elapsed += DEMO_PERIOD_MS;
#endif /* DEMO_SELFTEST_KEYS */
		dly_tsk(DEMO_PERIOD_MS * 1000U);
	}
}
