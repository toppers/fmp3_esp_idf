/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — M5Stack Tab5: M5Unified の API
 *  （`M5.begin()` / `M5.Display` / `M5.Touch`）の実機 probe（段T7）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  判定基準は `非公開作業記録/20260818-tab5-t7-m5unified/AC.md`（**着手前に固定**）。
 *
 *  このファイルは**判定器**である。被判定物（`esp/p4m5u/p4m5u_*.cpp`）とは
 *  別ファイルに置いてある——片方を直すと両方が動く形を避けるため。
 *
 *  参照画像・CRC・比較器は段T5 の `gfx_probe.c` と**同じ式**である
 *  （`M5.Display` 経由で描いても段T5 と同じ絵になることを見るのが U7-2 の
 *   目的なので、比較の物差しは同じでなければならない）。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>

#include <stdint.h>
#include <stddef.h>

#include "p4shim.h"
#include "p4disp_i2c.h"
#include "p4disp_tab5.h"
#include "p4touch_st7123.h"
#if defined(P4TOUCH_IRQ)
#include "p4touch_irq.h"
#endif
#include "p4m5u_api.h"
#include "esp_shim_intr_clic.h"
#include "m5u_probe.h"

extern void		target_fput_log(char c);
extern int64_t	esp_timer_get_time(void);

#define GFX_W		720U
#define GFX_H		1280U

/*  無タッチ観測の反復回数と間隔（AC U7-3a）  */
#define POLL_N		200
#define POLL_US		10000U

#define DSI_BRG_SRC		86		/* ブリッジ割込み＝ underrun（段T5/段BLUE） */

static int	mp_pass, mp_fail;

/*  ------------------------------------------------------------------ */
/*  出力（同期・target_fput_log 直呼び）                                 */
/*  ------------------------------------------------------------------ */
static void
mp_puts(const char *s)
{
	while (*s != '\0') {
		target_fput_log(*s++);
	}
	target_fput_log('\n');
}

static void
mp_judge(const char *name, int ok)
{
	const char *p = name;

	while (*p != '\0') {
		target_fput_log(*p++);
	}
	target_fput_log(' ');
	if (ok) {
		target_fput_log('P'); target_fput_log('A');
		target_fput_log('S'); target_fput_log('S');
	}
	else {
		target_fput_log('F'); target_fput_log('A');
		target_fput_log('I'); target_fput_log('L');
	}
	target_fput_log('\n');
	if (ok) {
		mp_pass++;
	}
	else {
		mp_fail++;
	}
}

static void
mp_hex_line(const char *tag, const uint8_t *b, int n)
{
	static const char	hx[] = "0123456789abcdef";
	const char		   *p = tag;
	int					i;

	while (*p != '\0') {
		target_fput_log(*p++);
	}
	for (i = 0; i < n; i++) {
		target_fput_log(' ');
		target_fput_log(hx[(b[i] >> 4) & 0x0F]);
		target_fput_log(hx[b[i] & 0x0F]);
	}
	target_fput_log('\n');
}

static uint32_t
isr_count_of(int want_src)
{
	int			i, src, line;
	uint32_t	nisr, ncall;
	int			ns = esp_shim_clic_intr_nslot();

	for (i = 0; i < ns; i++) {
		if (esp_shim_clic_intr_slot_info(i, &src, &line, &nisr, &ncall)) {
			if (src == want_src) {
				return nisr;
			}
		}
	}
	return 0xFFFFFFFFU;
}

/*  ------------------------------------------------------------------ */
/*  CRC32（段T5 の gfx_probe.c と同じ式）                                */
/*  ------------------------------------------------------------------ */
static const uint32_t	crc_tab[16] = {
	0x00000000U, 0x1DB71064U, 0x3B6E20C8U, 0x26D930ACU,
	0x76DC4190U, 0x6B6B51F4U, 0x4DB26158U, 0x5005713CU,
	0xEDB88320U, 0xF00F9344U, 0xD6D6A3E8U, 0xCB61B38CU,
	0x9B64C2B0U, 0x86D3D2D4U, 0xA00AE278U, 0xBDBDF21CU
};

static inline uint32_t
crc32_byte(uint32_t crc, uint8_t b)
{
	crc ^= b;
	crc = (crc >> 4) ^ crc_tab[crc & 0x0FU];
	crc = (crc >> 4) ^ crc_tab[crc & 0x0FU];
	return crc;
}

static inline uint32_t
crc32_u16(uint32_t crc, uint16_t v)
{
	crc = crc32_byte(crc, (uint8_t) (v & 0xFFU));
	crc = crc32_byte(crc, (uint8_t) (v >> 8));
	return crc;
}

/*  ------------------------------------------------------------------ */
/*  参照画像（**式で決まるものだけ**。段T5 と同一）                     */
/*  ------------------------------------------------------------------ */
typedef enum {
	REF_SOLID = 0,
	REF_RECT,
	REF_FRAME
} ref_kind_t;

typedef struct {
	ref_kind_t	kind;
	uint16_t	a, b;
	uint32_t	rx, ry, rw, rh;
} ref_t;

static uint16_t
ref_pixel(const ref_t *r, uint32_t x, uint32_t y)
{
	switch (r->kind) {
	case REF_SOLID:
		return r->a;

	case REF_RECT:
		if (x >= r->rx && x < r->rx + r->rw
				&& y >= r->ry && y < r->ry + r->rh) {
			return r->b;
		}
		return r->a;

	case REF_FRAME:
	default:
		if (x == GFX_W - 1U) {
			return 0x07E0U;
		}
		if (y == GFX_H - 1U) {
			return 0xF800U;
		}
		if (x == 0U || y == 0U) {
			return 0xFFFFU;
		}
		return 0x0000U;
	}
}

static int
fb_compare(const ref_t *r, int32_t corrupt_at,
		   uint32_t *crc_fb_out, uint32_t *crc_ref_out,
		   uint32_t *first_bad, uint16_t *got, uint16_t *want)
{
	const uint16_t *fb = (const uint16_t *) p4disp_fb;
	uint32_t	crc_fb = 0xFFFFFFFFU;
	uint32_t	crc_ref = 0xFFFFFFFFU;
	uint32_t	bad_idx = 0xFFFFFFFFU;
	uint16_t	bad_got = 0U, bad_want = 0U;
	uint32_t	x, y, i = 0U;

	if (fb == NULL) {
		return 0;
	}

	for (y = 0U; y < GFX_H; y++) {
		for (x = 0U; x < GFX_W; x++, i++) {
			uint16_t	v = fb[i];
			uint16_t	w = ref_pixel(r, x, y);

			if ((int32_t) i == corrupt_at) {
				w = (uint16_t) (w ^ 0x0001U);
			}
			crc_fb = crc32_u16(crc_fb, v);
			crc_ref = crc32_u16(crc_ref, w);
			if (v != w && bad_idx == 0xFFFFFFFFU) {
				bad_idx = i;
				bad_got = v;
				bad_want = w;
			}
		}
	}

	*crc_fb_out = crc_fb ^ 0xFFFFFFFFU;
	*crc_ref_out = crc_ref ^ 0xFFFFFFFFU;
	*first_bad = bad_idx;
	*got = bad_got;
	*want = bad_want;

	return (bad_idx == 0xFFFFFFFFU) && (crc_fb == crc_ref);
}

static uint32_t
check(const char *name, const ref_t *r, int32_t corrupt_at, int expect_match)
{
	uint32_t	cf, cr, bad;
	uint16_t	got, want;
	int			same = fb_compare(r, corrupt_at, &cf, &cr, &bad, &got, &want);

	p4shim_put_kv("M5UPROBE crc_fb", cf);
	p4shim_put_kv("M5UPROBE crc_ref", cr);
	if (bad != 0xFFFFFFFFU) {
		p4shim_put_kv("M5UPROBE first_bad_index", bad);
		p4shim_put_kv("M5UPROBE   got", (uint32_t) got);
		p4shim_put_kv("M5UPROBE   want", (uint32_t) want);
	}
	mp_judge(name, (same != 0) == (expect_match != 0));
	return cf;
}

/*  ------------------------------------------------------------------ */
/*  本体                                                                */
/*  ------------------------------------------------------------------ */
void
m5u_probe_task(EXINF exinf)
{
	int			rc, i;
	uint8_t		id43 = 0U;
	uint32_t	brg0;
	ref_t		r;
	volatile uint32_t	e44b[8], e44a[8];
	static const uint8_t regs44[8] = {0x01,0x03,0x05,0x07,0x09,0x0B,0x0D,0x0F};

	(void) exinf;

	mp_puts("M5UPROBE begin");
	p4shim_psram_report();

	if (p4shim_psram_rc != 0) {
		mp_puts("M5UPROBE PSRAM が立っていない。"
				" [TTSP_RESULT: FAIL(psram)]");
		return;
	}

	/*  ---- 段v-2 の DSI 立ち上げ（M5GFX の下は既存の実証済み実装）---- */
	p4disp_i2c_init(31, 32);
	(void) p4disp_i2c_read_reg(0x43, 0x01, &id43);
	p4shim_put_kv("M5UPROBE i2c id43(期待 0xa0=160)", (uint32_t) id43);

	/*
	 *  ================================================================
	 *  U7-1e — **0x44 に触れないこと**（`M5.begin()` の前後で読み比べる）
	 *  ================================================================
	 *  構造（リンクされていない）だけでは、間接的に 0x44 が変わる経路を
	 *  見逃す。実機の読み比べだけがそれを捕まえる（AC §3 の注記）。
	 */
	for (i = 0; i < 8; i++) {
		uint8_t	v;
		e44b[i] = p4disp_i2c_read_reg(0x44, regs44[i], &v) ? v : 0xFFFFFFFFU;
	}
	mp_hex_line("M5UPROBE exp44_regs:", regs44, 8);

	rc = p4disp_tab5_display_init();
	p4shim_put_kv("M5UPROBE display_init rc(0=OK)", (uint32_t) rc);
	mp_judge("M5UPROBE D-a display_init", rc == 0);
	if (rc != 0) {
		p4shim_put_kv("M5UPROBE pass", (uint32_t) mp_pass);
		p4shim_put_kv("M5UPROBE fail", (uint32_t) mp_fail);
		mp_puts("M5UPROBE done. [TTSP_RESULT: FAIL(display_init)]");
		return;
	}

	/*
	 *  ================================================================
	 *  U7-1 — M5.begin()
	 *  ================================================================
	 */
	rc = p4m5u_begin();
	p4shim_put_kv("M5UPROBE m5_begin rc(0=OK)", (uint32_t) rc);
	p4shim_put_kv("M5UPROBE m5_begin_stage", (uint32_t) p4m5u_begin_stage());
	mp_judge("M5UPROBE U7-1a m5_begin", rc == 0);
	if (rc != 0) {
		/*
		 *  negative control 構成（`A1_P4_M5U_NC_NOTOUCH=ON`）はここへ来る。
		 *  **黙って成功にしない**ことの実演なので、そのまま終える。
		 */
		p4shim_put_kv("M5UPROBE pass", (uint32_t) mp_pass);
		p4shim_put_kv("M5UPROBE fail", (uint32_t) mp_fail);
		mp_puts("M5UPROBE done. [TTSP_RESULT: FAIL(m5_begin)]");
		return;
	}

	/*  U7-1e: begin の後で 0x44 を読み直す  */
	{
		int	same = 1;

		for (i = 0; i < 8; i++) {
			uint8_t	v;
			e44a[i] = p4disp_i2c_read_reg(0x44, regs44[i], &v) ? v : 0xFFFFFFFFU;
		}
		for (i = 0; i < 7; i++) {		/* 入力状態(0x0F)は外部要因で動く */
			if (e44b[i] != e44a[i]) {
				same = 0;
			}
		}
		{
			uint8_t	bb[8], aa[8];

			for (i = 0; i < 8; i++) {
				bb[i] = (uint8_t) (e44b[i] & 0xFFU);
				aa[i] = (uint8_t) (e44a[i] & 0xFFU);
			}
			mp_hex_line("M5UPROBE exp44_before:", bb, 8);
			mp_hex_line("M5UPROBE exp44_after :", aa, 8);
		}
		mp_judge("M5UPROBE U7-1e exp44_untouched", same);
	}

	/*  U7-1b: M5.Display の読み返し  */
	p4shim_put_kv("M5UPROBE width", (uint32_t) p4m5u_width());
	p4shim_put_kv("M5UPROBE height", (uint32_t) p4m5u_height());
	p4shim_put_kv("M5UPROBE color_depth_raw", (uint32_t) p4m5u_color_depth_raw());
	mp_judge("M5UPROBE U7-1b display_geometry",
			 p4m5u_width() == (int) GFX_W && p4m5u_height() == (int) GFX_H
			 && p4m5u_color_depth_raw() == 272);

	/*  U7-1c: M5.Touch が device に張られている  */
	mp_judge("M5UPROBE U7-1c touch_enabled", p4m5u_touch_enabled() != 0);

	/*  U7-1d: M5.getBoard()  */
	p4shim_put_kv("M5UPROBE board(22=board_M5Tab5)", (uint32_t) p4m5u_board());
	mp_judge("M5UPROBE U7-1d board_is_tab5", p4m5u_board() == 22);

	brg0 = isr_count_of(DSI_BRG_SRC);
	p4shim_put_kv("M5UPROBE isr_brg_at_start", brg0);

	/*
	 *  ================================================================
	 *  U7-2 — M5.Display 経由の描画（**positive control を先に撃つ**）
	 *  ================================================================
	 */
	{
		int32_t	pc_at = (int32_t) (777 * (int32_t) GFX_W + 333);

		p4m5u_fill_screen(0xF800U);
		r.kind = REF_SOLID; r.a = 0xF800U;
		p4shim_put_kv("M5UPROBE pc_corrupt_index", (uint32_t) pc_at);
		(void) check("M5UPROBE U7-2pc checker_detects_1pixel", &r, pc_at, 0);
	}

	/*  U7-2a: fillScreen（赤）＝段T5 の crc 283611203 と同値のはず  */
	p4m5u_fill_screen(0xF800U);
	r.kind = REF_SOLID; r.a = 0xF800U;
	(void) check("M5UPROBE U7-2a fill_red", &r, -1, 1);

	/*  U7-2b: fillScreen（緑）  */
	p4m5u_fill_screen(0x07E0U);
	r.kind = REF_SOLID; r.a = 0x07E0U;
	(void) check("M5UPROBE U7-2b fill_green", &r, -1, 1);

	/*  U7-2c: fillRect（青）を緑の上に  */
	p4m5u_fill_rect(100, 200, 300, 400, 0x001FU);
	r.kind = REF_RECT; r.a = 0x07E0U; r.b = 0x001FU;
	r.rx = 100U; r.ry = 200U; r.rw = 300U; r.rh = 400U;
	(void) check("M5UPROBE U7-2c fill_rect", &r, -1, 1);

	/*  U7-2n: negative control（参照の矩形を 1 画素ずらす）  */
	r.rx = 101U;
	(void) check("M5UPROBE U7-2n rect_shifted_1px", &r, -1, 0);
	r.rx = 100U;

	/*  U7-2d: 4 本の直線（描いた順に後勝ち）  */
	p4m5u_fill_screen(0x0000U);
	p4m5u_draw_fast_hline(0, 0, (int) GFX_W, 0xFFFFU);
	p4m5u_draw_fast_vline(0, 0, (int) GFX_H, 0xFFFFU);
	p4m5u_draw_fast_hline(0, (int) GFX_H - 1, (int) GFX_W, 0xF800U);
	p4m5u_draw_fast_vline((int) GFX_W - 1, 0, (int) GFX_H, 0x07E0U);
	r.kind = REF_FRAME;
	(void) check("M5UPROBE U7-2d lines_frame", &r, -1, 1);

	/*
	 *  ================================================================
	 *  U7-3pc — **先に撃つ**: 合成した 1 点を注入して
	 *           `m5::Touch_Class` の状態機械が動くことを実演する
	 *  ================================================================
	 *  これが無ければ「無タッチで 0 点」は何も言っていない
	 *  （繋がっていなくても 0 点になる）。
	 */
	{
		const int	inj_x = 291;		/* 0x123 */
		const int	inj_y = 1110;		/* 0x456 */
		int			n1, x1, y1, wp;
		int			n2, wr;

		/*  注入前は 0 点であること（土台の確認）  */
		p4m5u_update();
		p4shim_put_kv("M5UPROBE pc_count_before", (uint32_t) p4m5u_touch_count());

		p4m5u_touch_inject(inj_x, inj_y, 1);
		/*
		 *  `Touch_Class::update()` は 4ms 以内の再入を間引くので、
		 *  必ず間を空けてから撃つ。
		 */
		dly_tsk(20000U);
		p4m5u_update();
		n1 = p4m5u_touch_count();
		x1 = p4m5u_touch_x(0);
		y1 = p4m5u_touch_y(0);
		wp = p4m5u_touch_was_pressed(0);

		p4shim_put_kv("M5UPROBE pc_count(期待 1)", (uint32_t) n1);
		p4shim_put_kv("M5UPROBE pc_x(期待 291)", (uint32_t) x1);
		p4shim_put_kv("M5UPROBE pc_y(期待 1110)", (uint32_t) y1);
		p4shim_put_kv("M5UPROBE pc_state", (uint32_t) p4m5u_touch_state());
		mp_judge("M5UPROBE U7-3pc touch_chain_counts_one_point",
				 n1 == 1 && wp == 1);
		/*
		 *  座標は `Panel_Device::convertRawXY`（**上流のアフィン変換**）を
		 *  通ってくる。`offset_rotation=0` かつ x_max/y_max がパネル寸法 -1
		 *  なので恒等になるはず——**それを実測で確かめる**（式は書いていない）。
		 */
		mp_judge("M5UPROBE U7-3pc2 affine_is_identity",
				 x1 == inj_x && y1 == inj_y);

		/*  注入を止めると離される（状態機械が戻ることの確認）  */
		p4m5u_touch_inject(0, 0, 0);
		dly_tsk(20000U);
		p4m5u_update();
		wr = p4m5u_touch_was_released(0);
		n2 = p4m5u_touch_count();
		p4shim_put_kv("M5UPROBE pc_release_count", (uint32_t) n2);
		p4shim_put_kv("M5UPROBE pc_release_state", (uint32_t) p4m5u_touch_state());
		mp_judge("M5UPROBE U7-3pc3 touch_release_observed", wr == 1);

		dly_tsk(20000U);
		p4m5u_update();
		mp_judge("M5UPROBE U7-3pc4 back_to_zero", p4m5u_touch_count() == 0);
		p4shim_put_kv("M5UPROBE pc_after1_count", (uint32_t) p4m5u_touch_count());
		p4shim_put_kv("M5UPROBE pc_after1_state",
					  (uint32_t) p4m5u_touch_state());

		/*
		 *  U7-3pc5 — **U7-3pc4 は run1 で外れた（実測 1）。期待値は
		 *  書き換えない**（段T5 の H1-h と同じ扱い）。外れた理由は
		 *  上流のコードを読めば導ける:
		 *
		 *    `Touch_Class::update_detail(det, msec)`（2 引数版・
		 *    `Touch_Class.cpp:123-146`）は、**入口の state が none で
		 *    なければ必ず true を返す**。`touch_end` の点は
		 *    「state を none にして true を返す」ので、**離した次の 1 回は
		 *    まだ数えられる**。0 に戻るのは**その次**である。
		 *
		 *  ⇒ 「2 回で 0 に戻る」は観測に合わせた後付けではなく、
		 *     上流の実装から導かれる値である。それをここで確かめる。
		 */
		dly_tsk(20000U);
		p4m5u_update();
		p4shim_put_kv("M5UPROBE pc_after2_count", (uint32_t) p4m5u_touch_count());
		mp_judge("M5UPROBE U7-3pc5 zero_after_two_updates",
				 p4m5u_touch_count() == 0);
	}

	/*
	 *  ================================================================
	 *  U7-3 — 無タッチで N 回まわす
	 *  ================================================================
	 */
	{
		uint32_t	nack0 = p4disp_i2c_n_nack;
		uint32_t	fail0 = p4m5u_touch_read_fail();
		uint32_t	call0 = p4m5u_touch_getraw_calls();
		uint32_t	brg_before = isr_count_of(DSI_BRG_SRC);
		int			n_nonzero = 0;
		int			n_fwmismatch = 0;
		int			k;

		for (k = 0; k < POLL_N; k++) {
			p4touch_info_t	info;

			p4m5u_update();
			if (p4m5u_touch_count() != 0) {
				n_nonzero++;
			}
			/*  I2C が化けていないことを毎回確かめる（段T6 K3-c と同じ）  */
			info.fw_version = 0xFFU;
			if (!p4touch_read_info(&info) || info.fw_version != 1U) {
				n_fwmismatch++;
			}
			dly_tsk(POLL_US);
		}

		p4shim_put_kv("M5UPROBE poll_iterations", (uint32_t) POLL_N);
		p4shim_put_kv("M5UPROBE poll_getraw_calls",
					  p4m5u_touch_getraw_calls() - call0);
		p4shim_put_kv("M5UPROBE poll_read_fail",
					  p4m5u_touch_read_fail() - fail0);
		p4shim_put_kv("M5UPROBE poll_nonzero_count", (uint32_t) n_nonzero);
		p4shim_put_kv("M5UPROBE poll_fw_mismatch", (uint32_t) n_fwmismatch);
		p4shim_put_kv("M5UPROBE poll_nack_delta", p4disp_i2c_n_nack - nack0);
		p4shim_put_kv("M5UPROBE isr_brg_after_poll", isr_count_of(DSI_BRG_SRC));

		mp_judge("M5UPROBE U7-3a zero_points_always", n_nonzero == 0);
		mp_judge("M5UPROBE U7-3b no_read_failure",
				 (p4m5u_touch_read_fail() - fail0) == 0U);
		mp_judge("M5UPROBE U7-3c fw_stable", n_fwmismatch == 0);
		mp_judge("M5UPROBE U7-3d no_nack",
				 (p4disp_i2c_n_nack - nack0) == 0U);
		mp_judge("M5UPROBE U7-3e no_dsi_underrun",
				 isr_count_of(DSI_BRG_SRC) == brg_before);
		/*
		 *  `Touch_Class::update()` は 4ms 以内の再入を間引く。10ms 間隔なので
		 *  **毎回**実機を読んでいるはず——読んでいなければ「0 点」は
		 *  「読んでいないから 0」かもしれない。ここを別立てで確かめる。
		 */
		mp_judge("M5UPROBE U7-3f getraw_actually_called",
				 (p4m5u_touch_getraw_calls() - call0) >= (uint32_t) POLL_N);
		/*
		 *  U7-3f2 — **U7-3f は run1 で外れた（実測 199 / 期待 200）。
		 *  期待値は書き換えない。** 外れた理由も上流から導ける:
		 *
		 *    `Touch_Class::update()`（`Touch_Class.cpp:10`）は
		 *    `msec - _last_msec <= 4` の再入をハード読みなしで捌く。
		 *    本ループの周期は 10 ms なので、**間引かれ得るのは
		 *    「直前の update がこのループの外に在る」1 回目だけ**である
		 *    （2 回目以降は必ず 10 ms 以上空く）。
		 *    ⇒ 導かれる下限は POLL_N ではなく **POLL_N - 1**。
		 *
		 *  この下限は観測値に合わせたのではなく、実装から導いたものである。
		 */
		mp_judge("M5UPROBE U7-3f2 getraw_called_at_least_n_minus_1",
				 (p4m5u_touch_getraw_calls() - call0)
					>= (uint32_t) (POLL_N - 1));
	}

	/*
	 *  ================================================================
	 *  段T8 W2 — 割込み経路の判別力（**W1 の測定より先に撃つ**）
	 *  ================================================================
	 *  判定基準 `非公開作業記録/20260818-tab5-m5-consolidation/AC.md` §2。
	 *
	 *  なぜこの順か: W1 は「無タッチのとき読まない」ことを測る。だが
	 *  **「読まない」は経路が死んでいても得られる**。先に「経路が生きている」
	 *  ことを示さなければ、W1 の 0 は何も言っていない。
	 *
	 *  段T6 §6-4 は「指が無いと『上がらない ISR』と『登録されていない ISR』が
	 *  区別できない」としてイベント駆動化を見送った。本段は**割込みの種別を
	 *  変える**ことでこれを解く——GPIO23 は無タッチ中 High で一定なので、
	 *    HIGH_LEVEL にすれば**線が実際に High だから**上がり、
	 *    LOW_LEVEL  にすれば**線が実際に High だから**上がらない。
	 *  **両方が期待どおりでなければ合格にしない**（片方だけなら
	 *  「常に上がる」「常に上がらない」と区別がつかない）。
	 *  **ピンを 1 本も出力にしない**（極性も駆動方式も断定できていない相手の
	 *  出力段へ、こちらから線を叩きに行く根拠が無い）。
	 */
#if defined(P4TOUCH_IRQ)
	{
		p4touch_point_t	pts[P4TOUCH_MAX_POINTS];
		uint32_t		n0, d_soft, d_high, d_low, d_masked, r0;
		int				lvl, guard;

		p4shim_put_kv("M5UPROBE irq_built", 1U);
		p4shim_put_kv("M5UPROBE irq_ready", (uint32_t) p4touch_irq_ready());
		p4shim_put_kv("M5UPROBE irq_alloc_rc", (uint32_t) p4touch_irq_alloc_rc);
		p4shim_put_kv("M5UPROBE irq_line", (uint32_t) p4touch_irq_line);
		p4shim_put_kv("M5UPROBE irq_map", p4touch_irq_map);
		p4shim_put_kv("M5UPROBE irq_src", (uint32_t) SRC_GPIO_INTR0);
		p4shim_put_kv("M5UPROBE irq_n_isr", p4touch_irq_n_isr);

		/*
		 *  W2-a: 確保できていること。**書いた側の主張ではなく
		 *  割込みマトリクスの MAP レジスタの読み返し**で確かめる。
		 */
		mp_judge("M5UPROBE W2-a irq_alloc_and_map_readback",
				 (p4touch_irq_ready() != 0) && (p4touch_irq_line > 0)
				 && (p4touch_irq_map == (uint32_t) p4touch_irq_line));

		/*
		 *  W2-b（positive control・ソフト注入）:
		 *  `GPIO_STATUS_W1TS` に GPIO23 のビットを立てる。pad には触らない。
		 *  配線・CLIC 線・ISR の登録までが生きていれば ISR がちょうど 1 回入る。
		 */
		n0 = p4touch_irq_n_isr;
		p4touch_irq_pc_inject();
		d_soft = p4touch_irq_n_isr - n0;
		p4shim_put_kv("M5UPROBE W2_isr_at_s1_after_inject", p4touch_irq_n_isr);
		p4shim_put_kv("M5UPROBE W2b_delta_soft_inject", d_soft);
		p4shim_put_kv("M5UPROBE W2b_pending_after",
					  (uint32_t) p4touch_irq_pending());
		mp_judge("M5UPROBE W2-b pc_soft_inject_fires_once", d_soft == 1U);
		mp_judge("M5UPROBE W2-b2 pc_soft_inject_sets_pending",
				 p4touch_irq_pending() != 0);

		/*
		 *  W1-pc: **保留が立っているときは実際に I2C を読む**こと。
		 *  これが無いと、W1 の「イベント駆動は 0 回」は
		 *  「関数が壊れて何もしていない」と区別がつかない。
		 */
		r0 = p4touch_n_i2c_read;
		(void) p4touch_poll_event(pts, P4TOUCH_MAX_POINTS, NULL, NULL, NULL);
		p4shim_put_kv("M5UPROBE W1pc_reads_after_inject",
					  p4touch_n_i2c_read - r0);
		mp_judge("M5UPROBE W1-pc event_poll_reads_when_pending",
				 (p4touch_n_i2c_read - r0) >= 1U);

		/*
		 *  W1-c: 読み切ったあと INT が High なら保留を立て直さない。
		 *  （Low のときに立て直すことは無タッチでは実演できない
		 *   ——**指が要る**ので §ユーザー確認へ回す。ここで見るのは
		 *   「High なのに立て直す」＝取りこぼし対策が暴発していない側だけ。）
		 */
		p4shim_put_kv("M5UPROBE W1c_int_level_after_read",
					  (uint32_t) p4touch_int_level());
		p4shim_put_kv("M5UPROBE W1c_relatch_count", p4touch_irq_n_relatch);
		mp_judge("M5UPROBE W1-c no_relatch_when_int_high",
				 (p4touch_int_level() == 1) && (p4touch_irq_pending() == 0));

		/*
		 *  W2-c / W2-d: **実際の線のレベル**で駆動されていることの実演。
		 */
		lvl = p4touch_int_level();
		p4shim_put_kv("M5UPROBE W2_int_level_before_pc", (uint32_t) lvl);

		/*
		 *  **各段の直後に総数を出す。** delta だけを見ると、実演の
		 *  「後始末」（`p4t_pin_intr_default()`）の中で上がった 1 回を
		 *  取りこぼす——実際 run2 では合計 3 回のうち 1 回が
		 *  どの delta にも現れず、どこで上がったか分からなかった。
		 */
		p4shim_put_kv("M5UPROBE W2_isr_at_s2_before_high", p4touch_irq_n_isr);
		d_high = p4touch_irq_pc_level(P4TOUCH_INTR_HIGH_LEVEL, 1000U);
		p4shim_put_kv("M5UPROBE W2_isr_at_s3_after_high", p4touch_irq_n_isr);
		d_low = p4touch_irq_pc_level(P4TOUCH_INTR_LOW_LEVEL, 1000U);
		p4shim_put_kv("M5UPROBE W2_isr_at_s4_after_low", p4touch_irq_n_isr);
		d_masked = p4touch_irq_nc_masked_inject();
		p4shim_put_kv("M5UPROBE W2_isr_at_s5_after_masked", p4touch_irq_n_isr);

		p4shim_put_kv("M5UPROBE W2c_delta_high_level", d_high);
		p4shim_put_kv("M5UPROBE W2d_delta_low_level", d_low);
		p4shim_put_kv("M5UPROBE W2e_delta_masked_inject", d_masked);

		mp_judge("M5UPROBE W2-c pc_real_high_level_fires",
				 (lvl == 1) && (d_high == 1U));
		mp_judge("M5UPROBE W2-d nc_real_low_level_silent",
				 (lvl == 1) && (d_low == 0U));
		mp_judge("M5UPROBE W2-e nc_masked_inject_silent", d_masked == 0U);

		/*  実演で立った保留を消化してから W1 の測定に入る  */
		for (guard = 0; guard < 4 && p4touch_irq_pending() != 0; guard++) {
			(void) p4touch_poll_event(pts, P4TOUCH_MAX_POINTS, NULL, NULL, NULL);
		}
		p4shim_put_kv("M5UPROBE W1_drain_pending_left",
					  (uint32_t) p4touch_irq_pending());
		p4shim_put_kv("M5UPROBE W2_isr_after_controls", p4touch_irq_n_isr);
		p4shim_put_kv("M5UPROBE W2_hit_after_controls", p4touch_irq_n_hit);
		p4shim_put_kv("M5UPROBE W2_other_after_controls", p4touch_irq_n_other);
	}

	/*
	 *  ================================================================
	 *  段T8 W1 — 無タッチ時の I2C 読み回数（**同じバイナリの中で A/B**）
	 *  ================================================================
	 *  別ビルドの数字を並べるのではなく、**同じ run の中で**
	 *  ポーリングとイベント駆動を同じ回数・同じ間隔でまわして比べる
	 *  （ツリーも creds も温度も同じ。差の帰属が曖昧にならない）。
	 *
	 *  物差しは `p4touch_n_i2c_read`（`p4touch_read_at()` の入口で必ず 1 増える）。
	 *  無タッチ時の `p4touch_poll()` は 0x0010 を 1 バイト読むだけなので、
	 *  相 P の期待は「ちょうど POLL_N 回」である。
	 */
	{
		p4touch_point_t	pts[P4TOUCH_MAX_POINTS];
		uint32_t		r0, n_poll, n_evt;
		int				k;

		r0 = p4touch_n_i2c_read;
		for (k = 0; k < POLL_N; k++) {
			(void) p4touch_poll(pts, P4TOUCH_MAX_POINTS, NULL, NULL, NULL);
			dly_tsk(POLL_US);
		}
		n_poll = p4touch_n_i2c_read - r0;
		p4shim_put_kv("M5UPROBE W1_isr_after_phaseP", p4touch_irq_n_isr);

		r0 = p4touch_n_i2c_read;
		for (k = 0; k < POLL_N; k++) {
			(void) p4touch_poll_event(pts, P4TOUCH_MAX_POINTS, NULL, NULL, NULL);
			dly_tsk(POLL_US);
		}
		n_evt = p4touch_n_i2c_read - r0;

		p4shim_put_kv("M5UPROBE W1_iterations", (uint32_t) POLL_N);
		p4shim_put_kv("M5UPROBE W1_i2c_reads_polling", n_poll);
		p4shim_put_kv("M5UPROBE W1_i2c_reads_event", n_evt);
		p4shim_put_kv("M5UPROBE W1_irq_n_isr_after", p4touch_irq_n_isr);
		p4shim_put_kv("M5UPROBE W1_irq_n_hit_after", p4touch_irq_n_hit);
		p4shim_put_kv("M5UPROBE W1_irq_n_other_after", p4touch_irq_n_other);
		p4shim_put_kv("M5UPROBE W1_irq_pending_after",
					  (uint32_t) p4touch_irq_pending());

		mp_judge("M5UPROBE W1-a polling_reads_every_time",
				 n_poll >= (uint32_t) POLL_N);
		mp_judge("M5UPROBE W1-b event_reads_reduced_90pct",
				 n_evt <= (uint32_t) (POLL_N / 10));
	}
#else
	/*
	 *  ポーリング版（`-DA1_P4_TOUCH_IRQ=OFF`）。**回帰の比較対象として残す。**
	 *  この構成では W1/W2 の判定を撃たない（撃てば always-pass の飾りになる）。
	 */
	p4shim_put_kv("M5UPROBE irq_built", 0U);
	{
		p4touch_point_t	pts[P4TOUCH_MAX_POINTS];
		uint32_t		r0;
		int				k;

		r0 = p4touch_n_i2c_read;
		for (k = 0; k < POLL_N; k++) {
			(void) p4touch_poll(pts, P4TOUCH_MAX_POINTS, NULL, NULL, NULL);
			dly_tsk(POLL_US);
		}
		p4shim_put_kv("M5UPROBE W1_iterations", (uint32_t) POLL_N);
		p4shim_put_kv("M5UPROBE W1_i2c_reads_polling", p4touch_n_i2c_read - r0);
	}
#endif /* P4TOUCH_IRQ */

	/*
	 *  ================================================================
	 *  段T8 W3 — `M5.Power` の**読みだけで済む 1 件**（INA226 @0x41）
	 *  ================================================================
	 *  判定基準 `非公開作業記録/20260818-tab5-m5-consolidation/AC.md` W3-b。
	 *  仕分け表（どの機能を提供し、どれを恒久的に提供しないか）は
	 *  同ディレクトリ `README.md` §3 が正本である。
	 *
	 *  ここで確かめるのは 4 つ:
	 *    (a) 相手が本当に INA226 であること（ID の読み返し＝positive control）
	 *    (b) 読み口に判別力があること（居ないアドレスでは読めない＝NC）
	 *    (c) 換算が API と独立に再現できること（符号の扱いを含む）
	 *    (d) **この読みの前後で 0x44 の 8 レジスタが 1 ビットも動かないこと**
	 */
	{
		static const uint8_t	e44[8] = {
			0x01U, 0x03U, 0x05U, 0x07U, 0x09U, 0x0BU, 0x0DU, 0x0FU
		};
		uint8_t		b0[8], b1[8];
		uint16_t	mfr = 0U, die = 0U, shunt_raw = 0U, bus_raw = 0U;
		int32_t		bus_mv = 0, sh_uv = 0, sh_ua = 0;
		int32_t		dummy_mv = 0, dummy_uv = 0, dummy_ua = 0;
		int32_t		exp_uv, exp_ua, exp_mv;
		int			npc, pc_ok = 1;
		int			ok_ids, ok_bus, ok_uv, ok_ua, ok_raw, nc_ok;
		int			i, same44 = 1;
		uint16_t	dummy = 0U;

		/*  (d-1) 0x44 の 8 レジスタを読む（**読むだけ**）  */
		for (i = 0; i < 8; i++) {
			b0[i] = 0U;
			(void) p4disp_i2c_read_reg(0x44U, e44[i], &b0[i]);
		}

		ok_ids = p4m5u_power_ids(&mfr, &die);
		/*
		 *  **生値は 1 回だけ読む。** 換算は純関数へ通す。
		 *  1 回目の run では「API の返り値」と「別に読んだ生値からの計算」を
		 *  比べており、シャントが LSB 単位で揺れるせいで**別の標本**になり
		 *  不合格になった（実装ではなく判定器の欠陥）。ここは 1 標本で閉じる。
		 */
		ok_raw = (p4m5u_power_bus_raw(&bus_raw) && p4m5u_power_shunt_raw(&shunt_raw))
					? 1 : 0;
		bus_mv = p4m5u_power_bus_mv_from_raw(bus_raw);
		sh_uv = p4m5u_power_shunt_uv_from_raw(shunt_raw);
		sh_ua = p4m5u_power_shunt_ua_from_raw(shunt_raw);
		/*  読み口そのもの（M5 の API 面）も生きていることを別に確かめる  */
		ok_bus = p4m5u_power_bus_mv(&dummy_mv);
		ok_uv = p4m5u_power_shunt_uv(&dummy_uv);
		ok_ua = p4m5u_power_shunt_ua(&dummy_ua);

		/*  (d-2) 読み比べ  */
		for (i = 0; i < 8; i++) {
			b1[i] = 0U;
			(void) p4disp_i2c_read_reg(0x44U, e44[i], &b1[i]);
			/*  0x0F は入力レジスタ＝外部要因で動く（段T2 で実測）ので除く  */
			if (e44[i] != 0x0FU && b0[i] != b1[i]) {
				same44 = 0;
			}
		}

		/*
		 *  (b) negative control: **居ないアドレス 0x42** へ同じ 16bit 読みを
		 *  撃つ。段T6 の ACK マップ（10 個）に 0x42 は無い。
		 *  0x41 の隣を選ぶのは、アドレスの 1 ビットずれを捕まえるため。
		 */
		nc_ok = p4disp_i2c_read_reg16(0x42U, 0xFEU, &dummy) ? 1 : 0;

		p4shim_put_kv("M5UPROBE W3_ina226_mfr", (uint32_t) mfr);
		p4shim_put_kv("M5UPROBE W3_ina226_die", (uint32_t) die);
		p4shim_put_kv("M5UPROBE W3_shunt_raw", (uint32_t) shunt_raw);
		p4shim_put_kv("M5UPROBE W3_bus_raw", (uint32_t) bus_raw);
		p4shim_put_kv("M5UPROBE W3_bus_mv", (uint32_t) bus_mv);
		p4shim_put_kv("M5UPROBE W3_shunt_uv_asu32", (uint32_t) sh_uv);
		p4shim_put_kv("M5UPROBE W3_shunt_ua_asu32", (uint32_t) sh_ua);
		p4shim_put_kv("M5UPROBE W3_nc_read_0x42_ok", (uint32_t) nc_ok);
		mp_hex_line("M5UPROBE W3_exp44_regs :", e44, 8);
		mp_hex_line("M5UPROBE W3_exp44_before:", b0, 8);
		mp_hex_line("M5UPROBE W3_exp44_after :", b1, 8);

		mp_judge("M5UPROBE W3-a ina226_identified",
				 ok_ids && mfr == 0x5449U && die == 0x2260U);
		mp_judge("M5UPROBE W3-b nc_absent_addr_unreadable", nc_ok == 0);
		mp_judge("M5UPROBE W3-c power_reads_ok",
				 ok_bus && ok_uv && ok_ua && ok_raw);

		/*
		 *  (c) 換算を**probe 側で独立に**組み立てて突き合わせる。
		 *      LSB: Bus = 1.25 mV / Shunt = 2.5 uV。R39 = 5 mΩ。
		 *      **符号つき 16bit として読む**——段v-2 は同じレジスタを
		 *      `uint16_t` のまま比較して偽 PASS を 1 回出した。
		 */
		exp_mv = ((int32_t) bus_raw * 5) / 4;
		exp_uv = ((int32_t) (int16_t) shunt_raw * 5) / 2;
		exp_ua = exp_uv * 200;
		mp_judge("M5UPROBE W3-d conversion_matches_independent",
				 (bus_mv == exp_mv) && (sh_uv == exp_uv) && (sh_ua == exp_ua));

		/*
		 *  符号の道が生きていることの positive control。
		 *  **実機の生値は 0 付近なので、符号の枝は実機では通らない。**
		 *  ⇒ **合成した生値**を純関数へ通す（I2C を触らないので通せる）。
		 *  期待値は probe 側で独立に組み立てる（API の出力を写さない）。
		 *    0x0000 ->      0 uV        0x0001 ->      2 uV（5/2 の切捨て）
		 *    0x7FFF ->  81917 uV        0xFFFF ->     -2 uV
		 *    0x8000 -> -81920 uV（最も負・**符号を落とすと +81920 になる**）
		 */
		{
			static const uint16_t	pc_raw[5] = {
				0x0000U, 0x0001U, 0x7FFFU, 0xFFFFU, 0x8000U
			};
			static const int32_t	pc_want_uv[5] = {
				0, 2, 81917, -2, -81920
			};

			for (npc = 0; npc < 5; npc++) {
				int32_t	got = p4m5u_power_shunt_uv_from_raw(pc_raw[npc]);

				p4shim_put_kv("M5UPROBE W3pc_synth_uv_asu32", (uint32_t) got);
				if (got != pc_want_uv[npc]
						|| p4m5u_power_shunt_ua_from_raw(pc_raw[npc])
							!= pc_want_uv[npc] * 200) {
					pc_ok = 0;
				}
			}
			mp_judge("M5UPROBE W3-pc sign_path_synth_5_cases", pc_ok != 0);
		}

		/*
		 *  (d) **この構成の絶対条件**: 0x44 へ 1 ビットも書いていないこと。
		 *  静的な監査（`cmake/a1_p4_m5u_exp44_audit.py`）は
		 *  「間接的に値が変わる」経路を捕まえられない。見ているのはここだけ。
		 */
		mp_judge("M5UPROBE W3-e exp44_untouched_by_power_read", same44 != 0);
	}

	/*  呼ばれないはずの口（黙る no-op を作っていないことの確認）  */
	p4shim_put_kv("M5UPROBE touch_wakeup_calls", p4m5u_touch_wakeup_calls());
	p4shim_put_kv("M5UPROBE touch_sleep_calls", p4m5u_touch_sleep_calls());

	/*  ---- 判定はここまで。以降はユーザー目視のための画面 ---- */
	p4shim_put_kv("M5UPROBE pass", (uint32_t) mp_pass);
	p4shim_put_kv("M5UPROBE fail", (uint32_t) mp_fail);
	if (mp_fail == 0) {
		mp_puts("M5UPROBE done. [TTSP_RESULT: PASS]");
	}
	else {
		mp_puts("M5UPROBE done. [TTSP_RESULT: FAIL]");
	}

	p4m5u_touch_screen();
	p4disp_backlight(true);

	/*
	 *  ================================================================
	 *  待機ループ（ユーザーが触るのを待つ）
	 *  ================================================================
	 *  20 ms ごとに `M5.update()`。触られたら画面に印と UART に座標を出す。
	 *  1 秒ごとに生存カウンタ（経過秒 / 触られた回数）を出す
	 *  ——数字が増え続けるなら再起動していない（段T5 §6-5 の道具）。
	 */
	{
		unsigned int	secs = 0U, events = 0U;
		int				tick = 0;
		int				was_touching = 0;

		for (;;) {
			int	n;

			p4m5u_update();
			n = p4m5u_touch_count();
			if (n > 0) {
				int	j;

				for (j = 0; j < n && j < 2; j++) {
					int	x = p4m5u_touch_x(j);
					int	y = p4m5u_touch_y(j);

					p4m5u_touch_mark(j, x, y, p4m5u_touch_state());
					if (p4m5u_touch_was_pressed(j)) {
						events++;
						p4shim_put_kv("M5UPROBE touch x", (uint32_t) x);
						p4shim_put_kv("M5UPROBE touch y", (uint32_t) y);
						p4shim_put_kv("M5UPROBE touch id", (uint32_t) j);
						p4shim_put_kv("M5UPROBE touch clicks",
									  (uint32_t) p4m5u_touch_click_count(j));
					}
				}
				was_touching = 1;
			}
			else if (was_touching) {
				was_touching = 0;
				p4shim_put_kv("M5UPROBE touch released events",
							  (uint32_t) events);
			}

			dly_tsk(20000U);
			tick++;
			if (tick >= 50) {			/* 50 * 20ms = 1 s */
				tick = 0;
				secs++;
				p4m5u_touch_screen_secs(secs, events);
				p4shim_put_kv("M5UPROBE alive_sec", secs);
				p4shim_put_kv("M5UPROBE alive_touch_events", events);
				p4shim_put_kv("M5UPROBE alive_isr_brg_underrun",
							  isr_count_of(DSI_BRG_SRC));
				p4shim_put_kv("M5UPROBE alive_int_level",
							  (uint32_t) p4touch_int_level());
#if defined(P4TOUCH_IRQ)
				/*
				 *  W2-f: **storm を残していないこと**。無タッチの間は
				 *  この 3 つが動かないはずである（触れば n_isr と n_hit が
				 *  伸びる——それがユーザー確認の見どころでもある）。
				 */
				p4shim_put_kv("M5UPROBE alive_irq_n_isr", p4touch_irq_n_isr);
				p4shim_put_kv("M5UPROBE alive_irq_n_hit", p4touch_irq_n_hit);
				p4shim_put_kv("M5UPROBE alive_irq_relatch",
							  p4touch_irq_n_relatch);
				p4shim_put_kv("M5UPROBE alive_i2c_reads", p4touch_n_i2c_read);
#endif
				p4shim_put_kv("M5UPROBE alive_refresh", p4disp_n_refresh_done);
			}
		}
	}
}
