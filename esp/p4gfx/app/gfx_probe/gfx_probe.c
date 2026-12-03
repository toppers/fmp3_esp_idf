/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5 M5GFX 統合の実機 probe（段T5）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  何を測るか（判定は `非公開作業記録/20260816-tab5-t5-m5gfx/AC.md` §3）
 *  ============================================================================
 *  H1 M5GFX の初期化完走（段階ごとに同期出力）
 *  H2 描画 API を通した後のフレームバッファが**独立に計算した参照画像**と一致
 *     （**目視に依存しない**。CRC32 と、食い違った最初の位置の両方を出す）
 *  H3 描画性能（数字を出すだけ。良し悪しは言わない）
 *  H7 段v-2 から持ち越した「ループ制御」の確認
 *     ——**ブリッジ割込み(src=86)の n_isr を周期的に読む**。
 *       IDF `esp_lcd_panel_dpi.c:105-109` は underrun でこの割込みを上げ、
 *       コメントに「**underrun が起きると LCD は既に青くなっている**」と書いている。
 *       段v-2 はこのカウンタを**初期化直後に 1 回しか読んでいない**（描画より前）
 *       ので、後から始まった underrun を見ていない。ここを直す。
 *
 *  **「画面に何が見えたか」は主張しない。** 目視はユーザーへ依頼する（AC §7）。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>

#include <stdint.h>
#include <stddef.h>

#include "p4shim.h"
#include "p4disp_i2c.h"
#include "p4disp_tab5.h"
#include "p4gfx_api.h"
#include "esp_shim_intr_clic.h"
#include "gfx_probe.h"

extern void		target_fput_log(char c);
extern int64_t	esp_timer_get_time(void);

#define GFX_W		720U
#define GFX_H		1280U
#define GFX_PIX		(GFX_W * GFX_H)

static int	gp_pass, gp_fail;

/*  ------------------------------------------------------------------ */
/*  出力（同期・target_fput_log 直呼び）                                 */
/*  ------------------------------------------------------------------ */
static void
gp_puts(const char *s)
{
	(void) loc_cpu();
	while (*s != '\0') {
		target_fput_log(*s++);
	}
	target_fput_log('\n');
	(void) unl_cpu();
}

static void
gp_judge(const char *name, int ok)
{
	(void) loc_cpu();
	while (*name != '\0') {
		target_fput_log(*name++);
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
	(void) unl_cpu();
	if (ok) {
		gp_pass++;
	}
	else {
		gp_fail++;
	}
}

/*  ------------------------------------------------------------------ */
/*  CRC32（IEEE 802.3・反転形。16 エントリ表）                          */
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
/*  参照画像（**式で決まるものだけ**）                                  */
/*  ------------------------------------------------------------------ */
/*
 *  M5GFX が書いた FB と比べる相手。ここで大事なのは
 *  **「M5GFX の出力を写して期待値にしない」**ことである。
 *  写した瞬間、判定は「自分自身と一致する」ことしか言わなくなる。
 */
typedef enum {
	REF_SOLID = 0,		/* 全面 a */
	REF_RECT,			/* 背景 a ＋ 矩形 b */
	REF_FRAME			/* 黒地に上下左右の 4 本 */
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
		/*
		 *  描いた順は 上H(白) → 左V(白) → 下H(赤) → 右V(緑) なので、
		 *  **後から描いた方が勝つ**。逆順に判定する。
		 */
		if (x == GFX_W - 1U) {
			return 0x07E0U;					/* 緑（右端・最後） */
		}
		if (y == GFX_H - 1U) {
			return 0xF800U;					/* 赤（下端） */
		}
		if (x == 0U || y == 0U) {
			return 0xFFFFU;					/* 白（左端・上端） */
		}
		return 0x0000U;
	}
}

/*
 *  FB と参照を突き合わせる。
 *    - crc_fb / crc_ref を両方返す（片方だけ見ると壊れた比較に気付けない）
 *    - 最初に食い違った位置と両者の値を返す（**どこがどう違うか**まで言う）
 *  戻り値: 一致なら 1
 *
 *  `corrupt_at` に 0 以上を渡すと、**参照側の**その画素を 1 だけずらす
 *  ＝ positive control（判定器が実際に落ちること・位置を当てることの実演）。
 */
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

static int
check(const char *name, const ref_t *r, int32_t corrupt_at, int expect_match)
{
	uint32_t	cf, cr, bad;
	uint16_t	got, want;
	int			same = fb_compare(r, corrupt_at, &cf, &cr, &bad, &got, &want);

	p4shim_put_kv("GFXPROBE crc_fb", cf);
	p4shim_put_kv("GFXPROBE crc_ref", cr);
	if (!same) {
		p4shim_put_kv("GFXPROBE first_bad_index", bad);
		p4shim_put_kv("GFXPROBE first_bad_got", (uint32_t) got);
		p4shim_put_kv("GFXPROBE first_bad_want", (uint32_t) want);
	}
	gp_judge(name, (same != 0) == (expect_match != 0));
	return same;
}

/*  矩形の内側／外側の生画素値（CRC とは独立の第 2 の目）  */
static uint16_t
px(uint32_t x, uint32_t y)
{
	const uint16_t *fb = (const uint16_t *) p4disp_fb;

	if (fb == NULL || x >= GFX_W || y >= GFX_H) {
		return 0xDEADU;
	}
	return fb[y * GFX_W + x];
}

/*  ------------------------------------------------------------------ */
/*  ブリッジ割込み（＝ underrun）の観測                                  */
/*  ------------------------------------------------------------------ */
/*
 *  DSI は 2 本の割込みを使う: ブリッジ(src=86) と DW-GDMA(src=24)。
 *  rev v1.3 はブリッジの VSYNC イベントを持たない（`mipi_dsi_brg_ll.h:20-24`）
 *  ので、**ブリッジ割込みが上がる理由は underrun しか無い**
 *  （`esp_lcd_panel_dpi.c:105`）。⇒ このカウンタ＝ underrun 回数と読める。
 */
#define DSI_BRG_SRC		86
#define DSI_GDMA_SRC	24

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
	return 0xFFFFFFFFU;		/* 見つからない＝配線されていない */
}


/*  ------------------------------------------------------------------ */
/*  H7-g: DSI 内蔵テストパターンが「本当に消えるか」をレジスタで読む      */
/*  ------------------------------------------------------------------ */
/*
 *  段v-2 の残件 4「`esp_lcd_dpi_panel_set_pattern` の効果をレジスタで
 *  読み返していない（rc=0 までしか見ていない）」を埋める。
 *
 *  なぜここを疑うか（一次資料）:
 *    `esp_lcd_panel_dpi.c:598-621` の `esp_lcd_dpi_panel_set_pattern` は
 *      pattern != NONE のとき  ブリッジの DPI 出力を **止め**、ホストの vpg_en を立てる
 *      pattern == NONE のとき  ホストの vpg_en を倒し、ブリッジを **再開**する
 *    ——つまり「内蔵パターン」と「FB の映像」は**別々の 2 つのスイッチ**で
 *    切り替わる。片方だけが期待どおりでないと、両方が出る／どちらも出ない
 *    という状態があり得る。ユーザーの観測「水色とカラーバーが交互」は
 *    この形と辻褄が合う（**推測**。ここで実測して確かめる）。
 *
 *  読むレジスタ（`soc/mipi_dsi_host_reg.h` / `soc/mipi_dsi_bridge_reg.h`）:
 *    DSI_HOST_VID_MODE_CFG_REG   = DR_REG_DSI_HOST_BASE + 0x38  bit16 = vpg_en
 *    DSI_BRG_DPI_MISC_CONFIG_REG = DR_REG_DSI_BRG_BASE  + 0x40  bit0  = dpi_en
 *    DR_REG_HPPERIPH0_BASE = 0x50000000（reg_base.h）
 */
#define P4GFX_HPPERIPH0			0x50000000U
#define P4GFX_DSI_HOST_BASE		(P4GFX_HPPERIPH0 + 0xA0000U)
#define P4GFX_DSI_BRG_BASE		(P4GFX_HPPERIPH0 + 0xA0800U)
#define P4GFX_VID_MODE_CFG		(P4GFX_DSI_HOST_BASE + 0x38U)
#define P4GFX_DPI_MISC_CONFIG	(P4GFX_DSI_BRG_BASE + 0x40U)

static uint32_t
rd32(uint32_t addr)
{
	return *((volatile uint32_t *) (uintptr_t) addr);
}

static void
pattern_regs(const char *tag)
{
	uint32_t	vm = rd32(P4GFX_VID_MODE_CFG);
	uint32_t	dm = rd32(P4GFX_DPI_MISC_CONFIG);

	(void) loc_cpu();
	while (*tag != '\0') {
		target_fput_log(*tag++);
	}
	target_fput_log('\n');
	(void) unl_cpu();
	p4shim_put_kv("GFXPROBE   vpg_en(host bit16)", (vm >> 16) & 1U);
	p4shim_put_kv("GFXPROBE   dpi_en(brg bit0)", dm & 1U);
	p4shim_put_kv("GFXPROBE   vid_mode_cfg_raw", vm);
	p4shim_put_kv("GFXPROBE   dpi_misc_raw", dm);
}

/*  ------------------------------------------------------------------ */
/*  本体                                                                */
/*  ------------------------------------------------------------------ */
void
gfx_probe_task(EXINF exinf)
{
	int			rc, i;
	uint8_t		id43 = 0U;
	ref_t		r;
	uint32_t	brg0, gdma0;

	(void) exinf;

	gp_puts("GFXPROBE begin");
	p4shim_psram_report();

	if (p4shim_psram_rc != 0) {
		gp_puts("GFXPROBE PSRAM が立っていない。表示はやらない。"
				" [TTSP_RESULT: FAIL(psram)]");
		return;
	}

	/*  ---- H1-a: 段v-2 の DSI 立ち上げ（**そのまま流用**）---- */
	p4disp_i2c_init(31, 32);
	(void) p4disp_i2c_read_reg(0x43, 0x01, &id43);
	p4shim_put_kv("GFXPROBE i2c id43(期待 0xa0=160)", (uint32_t) id43);

	rc = p4disp_tab5_display_init();
	p4shim_put_kv("GFXPROBE display_init rc(0=OK)", (uint32_t) rc);
	gp_judge("GFXPROBE H1-a display_init", rc == 0);

	/*  0x44（C6 電源・PWROFF）に触れていないこと（段v-2 の B-0 を続ける）  */
	{
		int	same = 1;

		for (i = 0; i < 7; i++) {		/* 入力状態(0x0F)は外部要因で動く */
			if (p4disp_exp44_before[i] != p4disp_exp44_after[i]) {
				same = 0;
			}
		}
		gp_judge("GFXPROBE AC-0e exp44_untouched", same);
	}

	if (rc != 0) {
		p4shim_put_kv("GFXPROBE pass", (uint32_t) gp_pass);
		p4shim_put_kv("GFXPROBE fail", (uint32_t) gp_fail);
		gp_puts("GFXPROBE done. [TTSP_RESULT: FAIL(display_init)]");
		return;
	}

	p4shim_put_kv("GFXPROBE fb_bytes", p4disp_fb_bytes);
	p4shim_put_kv("GFXPROBE fb_addr", (uint32_t) (uintptr_t) p4disp_fb);

	/*  ---- H1-b/c: M5GFX の初期化 ---- */
	{
		int64_t	t0 = esp_timer_get_time();

		rc = p4gfx_init();
		p4shim_put_kv("GFXPROBE p4gfx_init rc(0=OK)", (uint32_t) rc);
		p4shim_put_kv("GFXPROBE p4gfx_init us",
					  (uint32_t) (esp_timer_get_time() - t0));
		p4shim_put_kv("GFXPROBE uses_m5gfx_class",
					  (uint32_t) p4gfx_uses_m5gfx_class());
		gp_judge("GFXPROBE H1-bc m5gfx_init", rc == 0);
	}

	if (rc != 0) {
		p4shim_put_kv("GFXPROBE pass", (uint32_t) gp_pass);
		p4shim_put_kv("GFXPROBE fail", (uint32_t) gp_fail);
		gp_puts("GFXPROBE done. [TTSP_RESULT: FAIL(p4gfx_init)]");
		return;
	}

	/*  ---- H1-d/e: 読み返し ---- */
	p4shim_put_kv("GFXPROBE width", (uint32_t) p4gfx_width());
	p4shim_put_kv("GFXPROBE height", (uint32_t) p4gfx_height());
	p4shim_put_kv("GFXPROBE color_depth_raw", (uint32_t) p4gfx_color_depth_raw());
	p4shim_put_kv("GFXPROBE line_count", p4gfx_line_count());
	gp_judge("GFXPROBE H1-d size_720x1280",
			 p4gfx_width() == 720 && p4gfx_height() == 1280);
	/*
	 *  色深度は上流 Panel_DSI と同じ `rgb565_nonswapped` でなければならない。
	 *  lgfx の enum の生値は「下位バイト＝ビット数」なので **16** が要件。
	 *  （`rgb565_2Byte` = 0x0110・`rgb565_nonswapped` = 0x0510 のように
	 *   上位バイトが属性。ここでは**ビット数だけ**を条件にし、生値そのものは
	 *   記録にとどめる——上流の enum 値を写して期待値にすると、上流が値を
	 *   変えたときに「一致した」と嘘を言う判定になる。）
	 */
	gp_judge("GFXPROBE H1-e depth_16bit",
			 (p4gfx_color_depth_raw() & 0xFF) == 16);
	/*  行頭ポインタが FB の中を指していること（先頭・末尾・ピッチ）  */
	{
		uintptr_t	l0 = (uintptr_t) p4gfx_line_top(0U);
		uintptr_t	l1 = (uintptr_t) p4gfx_line_top(1U);
		uintptr_t	le = (uintptr_t) p4gfx_line_top(GFX_H - 1U);
		uintptr_t	fb = (uintptr_t) p4disp_fb;

		p4shim_put_kv("GFXPROBE line_pitch", (uint32_t) (l1 - l0));
		gp_judge("GFXPROBE H1-f lines_map_fb",
				 l0 == fb && (l1 - l0) == GFX_W * 2U
				 && le == fb + (uintptr_t) (GFX_H - 1U) * GFX_W * 2U);
	}

	brg0 = isr_count_of(DSI_BRG_SRC);
	gdma0 = isr_count_of(DSI_GDMA_SRC);
	p4shim_put_kv("GFXPROBE isr_brg_at_start", brg0);
	p4shim_put_kv("GFXPROBE isr_gdma_at_start", gdma0);

	/*
	 *  ================================================================
	 *  H2 — 描画 API を通した後の FB を、参照画像と突き合わせる
	 *  ================================================================
	 *  **positive control を先に撃つ。** 「全画素一致」は比較器が壊れていても
	 *  得られるので、まず**壊した参照**に対して判定器が落ちること、
	 *  そして**壊した位置を当てること**を実演する（段v-2 A-5pc と同じ作法）。
	 */
	{
		const int32_t	pc_at = (int32_t) (777U * GFX_W + 333U);

		p4gfx_fill_screen(0xF800U);
		p4shim_put_kv("GFXPROBE pc_corrupt_index", (uint32_t) pc_at);
		r.kind = REF_SOLID; r.a = 0xF800U;
		/*  期待は「一致しない」＝ expect_match=0  */
		(void) check("GFXPROBE H2-pc checker_detects_1pixel", &r, pc_at, 0);
	}

	/*  H2-a: fillScreen（赤）  */
	r.kind = REF_SOLID; r.a = 0xF800U;
	(void) check("GFXPROBE H2-a fill_red", &r, -1, 1);
	p4shim_put_kv("GFXPROBE px_topleft", (uint32_t) px(0U, 0U));
	p4shim_put_kv("GFXPROBE px_botright", (uint32_t) px(GFX_W - 1U, GFX_H - 1U));
	p4shim_put_kv("GFXPROBE px_center", (uint32_t) px(GFX_W / 2U, GFX_H / 2U));
	gp_judge("GFXPROBE H2-a2 corners_are_red",
			 px(0U, 0U) == 0xF800U && px(GFX_W - 1U, 0U) == 0xF800U
			 && px(0U, GFX_H - 1U) == 0xF800U
			 && px(GFX_W - 1U, GFX_H - 1U) == 0xF800U);
	dly_tsk(500000U);

	/*  H2-b: fillScreen（緑）  */
	p4gfx_fill_screen(0x07E0U);
	r.kind = REF_SOLID; r.a = 0x07E0U;
	(void) check("GFXPROBE H2-b fill_green", &r, -1, 1);
	dly_tsk(500000U);

	/*  H2-c: fillRect（青）を緑の上に  */
	p4gfx_fill_rect(100, 200, 300, 400, 0x001FU);
	r.kind = REF_RECT; r.a = 0x07E0U; r.b = 0x001FU;
	r.rx = 100U; r.ry = 200U; r.rw = 300U; r.rh = 400U;
	(void) check("GFXPROBE H2-c fill_rect", &r, -1, 1);
	p4shim_put_kv("GFXPROBE px_rect_in_tl", (uint32_t) px(100U, 200U));
	p4shim_put_kv("GFXPROBE px_rect_in_br", (uint32_t) px(399U, 599U));
	p4shim_put_kv("GFXPROBE px_rect_out_l", (uint32_t) px(99U, 400U));
	p4shim_put_kv("GFXPROBE px_rect_out_r", (uint32_t) px(400U, 400U));
	gp_judge("GFXPROBE H2-c2 rect_edges",
			 px(100U, 200U) == 0x001FU && px(399U, 599U) == 0x001FU
			 && px(99U, 400U) == 0x07E0U && px(400U, 400U) == 0x07E0U
			 && px(250U, 199U) == 0x07E0U && px(250U, 600U) == 0x07E0U);

	/*
	 *  H2-n: negative control ——参照の矩形を 1 画素ずらすと**落ちる**こと。
	 *  「判定器が座標に敏感である」ことの実演（同じ絵・違う期待）。
	 */
	r.rx = 101U;
	(void) check("GFXPROBE H2-n rect_shifted_1px", &r, -1, 0);
	r.rx = 100U;
	dly_tsk(500000U);

	/*  H2-d: 4 本の直線（描いた順に後勝ち）  */
	p4gfx_fill_screen(0x0000U);
	p4gfx_draw_fast_hline(0, 0, (int) GFX_W, 0xFFFFU);
	p4gfx_draw_fast_vline(0, 0, (int) GFX_H, 0xFFFFU);
	p4gfx_draw_fast_hline(0, (int) GFX_H - 1, (int) GFX_W, 0xF800U);
	p4gfx_draw_fast_vline((int) GFX_W - 1, 0, (int) GFX_H, 0x07E0U);
	r.kind = REF_FRAME;
	(void) check("GFXPROBE H2-d lines_frame", &r, -1, 1);
	dly_tsk(500000U);

	/*
	 *  ================================================================
	 *  H2-e — 文字（**弱い判定にとどめる**。AC §3-2）
	 *  ================================================================
	 *  `drawString` の出力ビットマップは上流のフォント表に依存するので、
	 *  本段が独立に計算できる参照画像は**無い**。
	 *  ⇒ 「一致した」とは言わず、次の 4 つだけを言う。
	 */
	{
		uint32_t	c1, c2, cx, cr, bad, n_fg = 0U, n_tot = 0U;
		uint16_t	got, want;
		uint32_t	x, y;

		/*  背景（黒）の矩形を用意して、その中へ白い文字を描く  */
		p4gfx_fill_screen(0x0000U);
		p4gfx_set_text_color(0xFFFFU, 0x0000U);
		p4gfx_set_text_size(6);
		p4gfx_draw_string("TL", 100, 300);

		/*  H2-e1: 前景色画素が「在る、かつ塗り潰しではない」  */
		for (y = 280U; y < 400U; y++) {
			for (x = 80U; x < 320U; x++) {
				n_tot++;
				if (px(x, y) == 0xFFFFU) {
					n_fg++;
				}
			}
		}
		p4shim_put_kv("GFXPROBE text_fg_pixels", n_fg);
		p4shim_put_kv("GFXPROBE text_box_pixels", n_tot);
		gp_judge("GFXPROBE H2-e1 text_drawn_not_filled",
				 n_fg > 0U && n_fg < n_tot);

		/*  H2-e2: 同じものを 2 回描いたら同じ（確定的である）  */
		r.kind = REF_SOLID; r.a = 0x0000U;	/* 使わないが引数に要る */
		(void) fb_compare(&r, -1, &c1, &cr, &bad, &got, &want);
		p4gfx_fill_screen(0x0000U);
		p4gfx_set_text_color(0xFFFFU, 0x0000U);
		p4gfx_set_text_size(6);
		p4gfx_draw_string("TL", 100, 300);
		(void) fb_compare(&r, -1, &c2, &cr, &bad, &got, &want);
		p4shim_put_kv("GFXPROBE text_crc_run1", c1);
		p4shim_put_kv("GFXPROBE text_crc_run2", c2);
		gp_judge("GFXPROBE H2-e2 text_deterministic", c1 == c2);

		/*  H2-e3: 違う文字列なら違う（判定器が中身に敏感である）  */
		p4gfx_fill_screen(0x0000U);
		p4gfx_set_text_color(0xFFFFU, 0x0000U);
		p4gfx_set_text_size(6);
		p4gfx_draw_string("BR", 100, 300);
		(void) fb_compare(&r, -1, &cx, &cr, &bad, &got, &want);
		p4shim_put_kv("GFXPROBE text_crc_other", cx);
		gp_judge("GFXPROBE H2-e3 text_crc_differs", cx != c1);

		/*  H2-e4: 実測値を**記録するだけ**（今は期待値を持たない）  */
		p4shim_put_kv("GFXPROBE text_crc_recorded", c1);
	}

	/*
	 *  ================================================================
	 *  H3 — 性能（数字を出すだけ）
	 *  ================================================================
	 */
	{
		int64_t		t0, t1;
		uint32_t	us_min = 0xFFFFFFFFU, us_max = 0U, us_sum = 0U;
		int			k;

		for (k = 0; k < 10; k++) {
			t0 = esp_timer_get_time();
			p4gfx_fill_screen((uint16_t) (k & 1) ? 0x0000U : 0xFFFFU);
			t1 = esp_timer_get_time();
			{
				uint32_t	d = (uint32_t) (t1 - t0);

				us_sum += d;
				if (d < us_min) { us_min = d; }
				if (d > us_max) { us_max = d; }
			}
		}
		p4shim_put_kv("GFXPROBE H3-a fillScreen_us_avg", us_sum / 10U);
		p4shim_put_kv("GFXPROBE H3-a fillScreen_us_min", us_min);
		p4shim_put_kv("GFXPROBE H3-a fillScreen_us_max", us_max);

		t0 = esp_timer_get_time();
		for (k = 0; k < 100; k++) {
			p4gfx_fill_rect(10 + (k & 63), 10 + (k & 63), 100, 100, 0x1234U);
		}
		t1 = esp_timer_get_time();
		p4shim_put_kv("GFXPROBE H3-b fillRect100x100_us_avg",
					  (uint32_t) ((t1 - t0) / 100));

		p4gfx_set_text_color(0xFFFFU, 0x0000U);
		p4gfx_set_text_size(6);
		t0 = esp_timer_get_time();
		for (k = 0; k < 10; k++) {
			p4gfx_draw_string("HELLO FMP3", 40, 100 + k);
		}
		t1 = esp_timer_get_time();
		p4shim_put_kv("GFXPROBE H3-c drawString_us_avg",
					  (uint32_t) ((t1 - t0) / 10));

		/*
		 *  H3-d: 段v-2 の自前ルーチン（同じ全画面塗り）を**同一実行内**で測る。
		 *  別々の実行で測った数字を並べない（条件が揃わない）。
		 */
		us_sum = 0U;
		for (k = 0; k < 10; k++) {
			t0 = esp_timer_get_time();
			p4disp_fill_rgb565((uint16_t) (k & 1) ? 0x0000U : 0xFFFFU);
			t1 = esp_timer_get_time();
			us_sum += (uint32_t) (t1 - t0);
		}
		p4shim_put_kv("GFXPROBE H3-d p4disp_fill_us_avg", us_sum / 10U);

		/*  H3-e: 描画中もフレームが流れ続けていること  */
		{
			uint32_t	f0 = p4disp_n_refresh_done;

			dly_tsk(1000000U);
			p4shim_put_kv("GFXPROBE refresh_after_bench", p4disp_n_refresh_done);
			gp_judge("GFXPROBE H3-e frames_advance", p4disp_n_refresh_done > f0);
		}
	}

	/*  H1: 呼ばれないはずの no-op が呼ばれていないこと  */
	/*
	 *  AC H1-h の期待値は「合計 0」だったが run1 で **2** になり外れた。
	 *  **期待値は書き換えない**（AC の H1-h は不合格のまま記録する）。
	 *  代わりに内訳を出して、何が呼ばれたのかを言えるようにする。
	 */
	p4shim_put_kv("GFXPROBE setinvert_calls", p4gfx_setinvert_calls());
	p4shim_put_kv("GFXPROBE setsleep_calls", p4gfx_setsleep_calls());
	p4shim_put_kv("GFXPROBE setpowersave_calls", p4gfx_setpowersave_calls());
	p4shim_put_kv("GFXPROBE pinmode_calls(期待 0)", p4gfx_pinmode_calls());
	gp_judge("GFXPROBE H1-h no_nop_call",
			 p4gfx_setinvert_calls() == 0U && p4gfx_setsleep_calls() == 0U
			 && p4gfx_setpowersave_calls() == 0U && p4gfx_pinmode_calls() == 0U);
	/*
	 *  H1-h の内訳から言えること（判定ではなく観測）:
	 *  setSleep / setPowerSave は 0、pinMode も 0 でなければならない
	 *  ——これらが呼ばれていたら「持っていない口を叩こうとした」ことになる。
	 */
	gp_judge("GFXPROBE H1-h2 no_sleep_no_powersave_no_pinmode",
			 p4gfx_setsleep_calls() == 0U && p4gfx_setpowersave_calls() == 0U
			 && p4gfx_pinmode_calls() == 0U);

	/*
	 *  ================================================================
	 *  H7-g — 内蔵テストパターンの入切をレジスタで読み返す
	 *  ================================================================
	 *  段v-2 の残件 4 を埋め、ユーザー観測「水色とカラーバーが交互」の
	 *  容疑者を 1 つ確かめる。**期待値はここで固定して先に書く**:
	 *    (a) 初期状態      vpg_en=0 / dpi_en=1
	 *    (b) pattern=1 の間 vpg_en=1 / dpi_en=0（フレームは止まる）
	 *    (c) pattern=0 の後 vpg_en=0 / dpi_en=1（フレームは再開する）
	 *  (c) が満たされないなら「消したつもりで消えていない」＝容疑が濃くなる。
	 */
	{
		uint32_t	f0, f1, f2, f3;

		pattern_regs("GFXPROBE H7-g (a) pattern 未使用");
		f0 = p4disp_n_refresh_done;
		dly_tsk(500000U);
		f1 = p4disp_n_refresh_done;
		gp_judge("GFXPROBE H7-g1 initial_vpg_off_dpi_on",
				 ((rd32(P4GFX_VID_MODE_CFG) >> 16) & 1U) == 0U
				 && (rd32(P4GFX_DPI_MISC_CONFIG) & 1U) == 1U && f1 > f0);

		(void) p4disp_set_pattern(1);		/* MIPI_DSI_PATTERN_BAR_VERTICAL */
		dly_tsk(200000U);
		pattern_regs("GFXPROBE H7-g (b) pattern=1 の間");
		f2 = p4disp_n_refresh_done;
		dly_tsk(1500000U);
		f3 = p4disp_n_refresh_done;
		p4shim_put_kv("GFXPROBE H7-g frames_during_pattern", f3 - f2);
		gp_judge("GFXPROBE H7-g2 pattern_on_vpg_on_dpi_off",
				 ((rd32(P4GFX_VID_MODE_CFG) >> 16) & 1U) == 1U
				 && (rd32(P4GFX_DPI_MISC_CONFIG) & 1U) == 0U);

		(void) p4disp_set_pattern(0);		/* MIPI_DSI_PATTERN_NONE */
		dly_tsk(200000U);
		pattern_regs("GFXPROBE H7-g (c) pattern=0 に戻した後");
		f2 = p4disp_n_refresh_done;
		dly_tsk(1000000U);
		f3 = p4disp_n_refresh_done;
		p4shim_put_kv("GFXPROBE H7-g frames_after_pattern_off", f3 - f2);
		gp_judge("GFXPROBE H7-g3 pattern_off_vpg_off_dpi_on",
				 ((rd32(P4GFX_VID_MODE_CFG) >> 16) & 1U) == 0U
				 && (rd32(P4GFX_DPI_MISC_CONFIG) & 1U) == 1U && f3 > f2);
	}

	/*  ---- ユーザー目視用の画面を出したままにする（AC §7）---- */
	p4gfx_test_screen();
	p4disp_backlight(true);

	p4shim_put_kv("GFXPROBE pass", (uint32_t) gp_pass);
	p4shim_put_kv("GFXPROBE fail", (uint32_t) gp_fail);
	if (gp_fail == 0) {
		gp_puts("GFXPROBE done. [TTSP_RESULT: PASS]");
	}
	else {
		gp_puts("GFXPROBE done. [TTSP_RESULT: FAIL]");
	}

	/*
	 *  ================================================================
	 *  H7 — ループ制御の確認 ＋ underrun の計数（長時間）
	 *  ================================================================
	 *  1 秒ごとに:
	 *    - 経過秒を**画面へ**描く（ユーザーが再起動を判定できる＝H7-f）
	 *    - `refresh_done`（DW-GDMA 由来）と
	 *      **ブリッジ割込み（＝ underrun）**の回数を出す（H7-d/H7-e）
	 */
	for (i = 0; ; i++) {
		uint32_t	brg, gdma;

		dly_tsk(1000000U);
		p4gfx_test_screen_secs((unsigned int) (i + 1));

		brg = isr_count_of(DSI_BRG_SRC);
		gdma = isr_count_of(DSI_GDMA_SRC);
		p4shim_put_kv("GFXPROBE alive_sec", (uint32_t) (i + 1));
		p4shim_put_kv("GFXPROBE alive_refresh", p4disp_n_refresh_done);
		p4shim_put_kv("GFXPROBE alive_isr_brg_underrun", brg);
		p4shim_put_kv("GFXPROBE alive_isr_gdma", gdma);
	}
}
