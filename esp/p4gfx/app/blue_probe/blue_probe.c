/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5「青い画面と交互」の真因調査（段BLUE）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  何を測るか（判定は `非公開作業記録/20260817-tab5-blue-alternation/AC.md` §2）
 *  ============================================================================
 *  段T5 の gfx_probe から**判定部分を落として**、次の 3 つだけを測る。
 *
 *  U1  ブリッジ割込み（underrun・src=86）の **positive control**。
 *      段T5 は「230 標本すべて 0」だけを持っていて、
 *      **カウンタが動けることを一度も示していない**。
 *      ⇒ 意図的に underrun を起こす手を 3 通り試し、
 *        カウンタ（ISR 経由）と `DSI_BRG_INT_RAW_REG`（ISR に依存しない直読）の
 *        両方で観測する。
 *
 *  U3-W 仮説 W の再現。`loc_cpu()`（割込み禁止）を D ミリ秒保持したときに
 *      **フレーム送出が止まる**ことを実測する。
 *      根拠（一次資料）: `esp-idf/components/esp_lcd/dsi/esp_lcd_panel_dpi.c:70-90`
 *      ——DW-GDMA の link list は `SINGLY` かつ `is_last=true` で、
 *      **1 フレームごとに完了 ISR がソフトウェアで DMA を貼り直している**。
 *      したがって割込みを止めるとフレームは 1 枚で止まる。
 *
 *  U2  ユーザーが見ている条件（ホストが USB CDC を drain していない）での
 *      実効ループ周期・実効 fps。これは**板の外**から測る
 *      （採取を切って一定時間放置し、戻ってからカウンタの差を取る）ので
 *      本アプリは「1 秒ごとにカウンタを出す生存ループ」を持つだけでよい。
 *      段T5 の gfx_probe と**同じ形**にしてある（A/B の対照になる）。
 *
 *  **画面に何が見えたかは主張しない。** 目視はユーザーへ依頼する。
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
#include "blue_probe.h"

extern void		target_fput_log(char c);
extern int64_t	esp_timer_get_time(void);

/*  ------------------------------------------------------------------ */
/*  出力（同期・target_fput_log 直呼び）                                 */
/*  ------------------------------------------------------------------ */
static void
bp_puts(const char *s)
{
	(void) loc_cpu();
	while (*s != '\0') {
		target_fput_log(*s++);
	}
	target_fput_log('\n');
	(void) unl_cpu();
}

/*  ------------------------------------------------------------------ */
/*  DSI ブリッジのレジスタ（`soc/mipi_dsi_bridge_reg.h` hw_ver1）        */
/*  ------------------------------------------------------------------ */
#define BP_HPPERIPH0		0x50000000U
#define BP_BRG_BASE			(BP_HPPERIPH0 + 0xA0800U)
#define BP_HOST_BASE		(BP_HPPERIPH0 + 0xA0000U)

#define BP_DPI_MISC_CONFIG	(BP_BRG_BASE + 0x40U)	/* bit0=dpi_en, [15:4]=underrun_discard_vcnt */
#define BP_DPI_CFG_UPDATE	(BP_BRG_BASE + 0x44U)	/* bit0 = WT: dpi config update */
#define BP_INT_ENA			(BP_BRG_BASE + 0x50U)
#define BP_INT_CLR			(BP_BRG_BASE + 0x54U)
#define BP_INT_RAW			(BP_BRG_BASE + 0x58U)
#define BP_INT_ST			(BP_BRG_BASE + 0x5CU)
#define BP_ALMOST_EMPTY		(BP_BRG_BASE + 0x8CU)	/* [10:0] raw_buf_almost_empty_thrd */
#define BP_FIFO_FLOW		(BP_BRG_BASE + 0x14U)	/* [13:0] raw_buf_depth */
#define BP_VID_MODE_CFG		(BP_HOST_BASE + 0x38U)	/* bit16 = vpg_en */

#define BP_UNDERRUN_BIT		(1U << 0)

static uint32_t
rd32(uint32_t a)
{
	return *((volatile uint32_t *) (uintptr_t) a);
}

static void
wr32(uint32_t a, uint32_t v)
{
	*((volatile uint32_t *) (uintptr_t) a) = v;
}

/*  ------------------------------------------------------------------ */
/*  CLIC スロットから ISR 回数を引く（段T5 と同じ）                       */
/*  ------------------------------------------------------------------ */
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
/*  1 区間の観測                                                        */
/*  ------------------------------------------------------------------ */
/*
 *  `raw_hits` は **ISR に依存しない検出器**である。
 *  区間の頭で `INT_CLR` を撃ってから、区間中ポーリングして
 *  `INT_RAW` の underrun ビットが立った回数を数え、そのつど clear する。
 *  ⇒ ISR が配線されていなくても／割込み禁止中でも underrun を見られる。
 */
typedef struct {
	uint32_t	us;			/* 区間の実測長さ（us） */
	uint32_t	d_frame;	/* この区間に完了したフレーム数 */
	uint32_t	d_brg_isr;	/* ブリッジ割込み（＝underrun）の ISR 回数 */
	uint32_t	d_gdma_isr;	/* DW-GDMA 割込みの ISR 回数 */
	uint32_t	raw_hits;	/* INT_RAW の underrun が立っていた回数 */
	uint32_t	raw_polls;	/* ポーリング回数（raw_hits の分母） */
} span_t;

static void
bp_report(const char *tag, const span_t *s)
{
	(void) loc_cpu();
	while (*tag != '\0') {
		target_fput_log(*tag++);
	}
	target_fput_log('\n');
	(void) unl_cpu();
	p4shim_put_kv("BLUE   us", s->us);
	p4shim_put_kv("BLUE   d_frame", s->d_frame);
	p4shim_put_kv("BLUE   fps_x100", (s->us != 0U)
				  ? (uint32_t) (((uint64_t) s->d_frame * 100000000ULL) / s->us)
				  : 0U);
	p4shim_put_kv("BLUE   d_brg_isr_underrun", s->d_brg_isr);
	p4shim_put_kv("BLUE   d_gdma_isr", s->d_gdma_isr);
	p4shim_put_kv("BLUE   raw_underrun_hits", s->raw_hits);
	p4shim_put_kv("BLUE   raw_polls", s->raw_polls);
}

/*
 *  区間を「割込み許可のまま」回す（ポーリングで RAW も見る）。
 *  mode: 0 = 何もしない（negative control）
 */
static void
span_run_polling(span_t *s, uint32_t dur_us)
{
	int64_t		t0, t1;
	uint32_t	f0, b0, g0;

	f0 = p4disp_n_refresh_done;
	b0 = isr_count_of(DSI_BRG_SRC);
	g0 = isr_count_of(DSI_GDMA_SRC);
	wr32(BP_INT_CLR, BP_UNDERRUN_BIT);
	s->raw_hits = 0U;
	s->raw_polls = 0U;

	t0 = esp_timer_get_time();
	for (;;) {
		t1 = esp_timer_get_time();
		if ((uint32_t) (t1 - t0) >= dur_us) {
			break;
		}
		s->raw_polls++;
		if ((rd32(BP_INT_RAW) & BP_UNDERRUN_BIT) != 0U) {
			s->raw_hits++;
			wr32(BP_INT_CLR, BP_UNDERRUN_BIT);
		}
	}
	s->us = (uint32_t) (t1 - t0);
	s->d_frame = p4disp_n_refresh_done - f0;
	s->d_brg_isr = isr_count_of(DSI_BRG_SRC) - b0;
	s->d_gdma_isr = isr_count_of(DSI_GDMA_SRC) - g0;
}

/*
 *  同じ区間を **割込み禁止のまま** 回す（仮説 W の再現）。
 *  RAW のポーリングは割込みに依存しないのでそのまま働く。
 */
static void
span_run_locked(span_t *s, uint32_t dur_us)
{
	int64_t		t0, t1;
	uint32_t	f0, b0, g0;

	f0 = p4disp_n_refresh_done;
	b0 = isr_count_of(DSI_BRG_SRC);
	g0 = isr_count_of(DSI_GDMA_SRC);
	wr32(BP_INT_CLR, BP_UNDERRUN_BIT);
	s->raw_hits = 0U;
	s->raw_polls = 0U;

	(void) loc_cpu();
	t0 = esp_timer_get_time();
	for (;;) {
		t1 = esp_timer_get_time();
		if ((uint32_t) (t1 - t0) >= dur_us) {
			break;
		}
		s->raw_polls++;
		if ((rd32(BP_INT_RAW) & BP_UNDERRUN_BIT) != 0U) {
			s->raw_hits++;
			wr32(BP_INT_CLR, BP_UNDERRUN_BIT);
		}
	}
	(void) unl_cpu();

	s->us = (uint32_t) (t1 - t0);
	s->d_frame = p4disp_n_refresh_done - f0;
	s->d_brg_isr = isr_count_of(DSI_BRG_SRC) - b0;
	s->d_gdma_isr = isr_count_of(DSI_GDMA_SRC) - g0;
}

/*  ------------------------------------------------------------------ */
/*  本体                                                                */
/*  ------------------------------------------------------------------ */
void
blue_probe_task(EXINF exinf)
{
	int			rc, i;
	uint8_t		id43 = 0U;
	span_t		s;
	uint32_t	save_thrd, save_misc;

	(void) exinf;

	bp_puts("BLUE begin");
	p4shim_psram_report();

	if (p4shim_psram_rc != 0) {
		bp_puts("BLUE PSRAM が立っていない。[TTSP_RESULT: FAIL(psram)]");
		return;
	}

	/*  ---- 段T5 と同じ立ち上げ（無改変で流用）---- */
	p4disp_i2c_init(31, 32);
	(void) p4disp_i2c_read_reg(0x43, 0x01, &id43);
	p4shim_put_kv("BLUE i2c id43(期待 0xa0=160)", (uint32_t) id43);

	rc = p4disp_tab5_display_init();
	p4shim_put_kv("BLUE display_init rc(0=OK)", (uint32_t) rc);
	if (rc != 0) {
		bp_puts("BLUE done. [TTSP_RESULT: FAIL(display_init)]");
		return;
	}

	rc = p4gfx_init();
	p4shim_put_kv("BLUE p4gfx_init rc(0=OK)", (uint32_t) rc);
	if (rc != 0) {
		bp_puts("BLUE done. [TTSP_RESULT: FAIL(p4gfx_init)]");
		return;
	}

	p4gfx_test_screen();
	p4disp_backlight(true);

	/*  ---- 立ち上がり直後の器の状態（生値で出す）---- */
	p4shim_put_kv("BLUE reg dpi_misc_raw", rd32(BP_DPI_MISC_CONFIG));
	p4shim_put_kv("BLUE reg   dpi_en", rd32(BP_DPI_MISC_CONFIG) & 1U);
	p4shim_put_kv("BLUE reg   underrun_discard_vcnt",
				  (rd32(BP_DPI_MISC_CONFIG) >> 4) & 0xFFFU);
	p4shim_put_kv("BLUE reg int_ena", rd32(BP_INT_ENA));
	p4shim_put_kv("BLUE reg int_raw", rd32(BP_INT_RAW));
	p4shim_put_kv("BLUE reg almost_empty_thrd", rd32(BP_ALMOST_EMPTY) & 0x7FFU);
	p4shim_put_kv("BLUE reg vpg_en", (rd32(BP_VID_MODE_CFG) >> 16) & 1U);
	p4shim_put_kv("BLUE isr slot brg(src86)", isr_count_of(DSI_BRG_SRC));
	p4shim_put_kv("BLUE isr slot gdma(src24)", isr_count_of(DSI_GDMA_SRC));

	dly_tsk(500000U);

	/*
	 *  ================================================================
	 *  N1 — negative control（何もしない 2 秒）
	 *  ================================================================
	 *  ここで d_frame が 110 以上・raw_hits が 0 でなければ、
	 *  以後の positive control の解釈は成り立たない（土台が壊れている）。
	 */
	span_run_polling(&s, 2000000U);
	bp_report("BLUE == N1 negative control（何もしない 2 秒）==", &s);

	/*
	 *  ================================================================
	 *  U1-a(1) — underrun の positive control その1
	 *            FIFO の almost-empty しきい値を最大にする
	 *  ================================================================
	 *  `DSI_BRG_RAW_BUF_ALMOST_EMPTY_THRD`（既定 768・IDF が設定）は
	 *  「dmac が flow controller のとき有効」と一次資料にある
	 *  （`mipi_dsi_bridge_reg.h:592-603`）。本構成はまさに DMA が
	 *  flow controller（`esp_lcd_panel_dpi.c:341`）なので効くはずである。
	 *  最大値 0x7FF に上げると FIFO は常に almost-empty 扱いになる。
	 *  **可逆**（元の値を書き戻す）。
	 */
	save_thrd = rd32(BP_ALMOST_EMPTY);
	wr32(BP_ALMOST_EMPTY, (save_thrd & ~0x7FFU) | 0x7FFU);
	span_run_polling(&s, 2000000U);
	wr32(BP_ALMOST_EMPTY, save_thrd);
	bp_report("BLUE == P1 almost_empty_thrd=0x7FF（2 秒）==", &s);
	dly_tsk(500000U);

	/*
	 *  ================================================================
	 *  U1-a(2) — positive control その2
	 *            underrun 割込みの「マスク」を外す
	 *  ================================================================
	 *  `DSI_BRG_FIFO_UNDERRUN_DISCARD_VCNT`（既定 413）は一次資料に
	 *  「**underrun interrupt mask**。underrun が起きたときの line cnt が
	 *  この値より小さければ（割込みを）捨てる」とある
	 *  （`mipi_dsi_bridge_reg.h:322-325`）。
	 *  ⇒ **カウンタに載らない underrun 経路（仮説 (i)）が実在しうる。**
	 *  0 にして同じ 2 秒を測り、通常運転でも underrun が出るかを見る。
	 */
	save_misc = rd32(BP_DPI_MISC_CONFIG);
	wr32(BP_DPI_MISC_CONFIG, save_misc & ~(0xFFFU << 4));
	wr32(BP_DPI_CFG_UPDATE, 1U);
	span_run_polling(&s, 2000000U);
	bp_report("BLUE == P2 underrun_discard_vcnt=0（2 秒・通常運転）==", &s);

	/*  P2 のまま P1 を重ねる（マスクを外したうえで飢えさせる）  */
	wr32(BP_ALMOST_EMPTY, (save_thrd & ~0x7FFU) | 0x7FFU);
	span_run_polling(&s, 2000000U);
	wr32(BP_ALMOST_EMPTY, save_thrd);
	bp_report("BLUE == P3 vcnt=0 かつ almost_empty=0x7FF（2 秒）==", &s);

	wr32(BP_DPI_MISC_CONFIG, save_misc);
	wr32(BP_DPI_CFG_UPDATE, 1U);
	dly_tsk(500000U);

	/*
	 *  ================================================================
	 *  U3-W — 仮説 W の再現: 割込み禁止を D ms 保持する
	 *  ================================================================
	 *  期待（**先に書く**）:
	 *    D=50ms   … d_frame は 0 か 1（フレーム間隔 17.4ms なので
	 *               貼り直しが 1 回も起きなければ最大 1 枚で止まる）
	 *    D=500ms  … 同上
	 *    D=2000ms … 同上
	 *  もし d_frame が D/17.4 に比例して増えるなら、
	 *  **仮説 W は棄却**（DMA はハードウェアで自走している）。
	 */
	{
		static const uint32_t	durs[3] = { 50000U, 500000U, 2000000U };
		static const char *const tags[3] = {
			"BLUE == W1 loc_cpu 50ms ==",
			"BLUE == W2 loc_cpu 500ms ==",
			"BLUE == W3 loc_cpu 2000ms ==" };

		for (i = 0; i < 3; i++) {
			span_run_locked(&s, durs[i]);
			bp_report(tags[i], &s);
			p4shim_put_kv("BLUE   期待フレーム数(割込みが生きていれば)",
						  (uint32_t) ((uint64_t) durs[i] * 5724ULL / 100000000ULL));
			dly_tsk(500000U);
		}
	}

	/*
	 *  ================================================================
	 *  U3-W2 — 「1 行の put_kv がどれだけ割込みを止めるか」
	 *  ================================================================
	 *  ホストが drain していれば速い（この採取中の値＝**対照**）。
	 *  drain していないときは 1 文字あたり 100000 回 x sil_dly_nse(100) まで
	 *  粘る（`fmp3/target/m5stamp_esp32p4_gcc/target_kernel_impl.c:232-247`）。
	 *  その条件はホスト側でしか作れないので、ここでは対照だけを採る。
	 */
	{
		int64_t		t0, t1;
		uint32_t	f0;

		f0 = p4disp_n_refresh_done;
		t0 = esp_timer_get_time();
		for (i = 0; i < 20; i++) {
			p4shim_put_kv("BLUE burst_line_for_timing", (uint32_t) i);
		}
		t1 = esp_timer_get_time();
		p4shim_put_kv("BLUE W4 20行の所要 us(ホストが drain 中)",
					  (uint32_t) (t1 - t0));
		p4shim_put_kv("BLUE W4 その間のフレーム数",
					  p4disp_n_refresh_done - f0);
	}

	bp_puts("BLUE done. [TTSP_RESULT: PASS]");

	/*
	 *  ================================================================
	 *  生存ループ（段T5 の gfx_probe と**同じ形**。U2 の A/B の対象）
	 *  ================================================================
	 */
	for (i = 0; ; i++) {
		dly_tsk(1000000U);
		p4gfx_test_screen_secs((unsigned int) (i + 1));
		p4shim_put_kv("BLUE alive_sec", (uint32_t) (i + 1));
		p4shim_put_kv("BLUE alive_refresh", p4disp_n_refresh_done);
		p4shim_put_kv("BLUE alive_isr_brg_underrun", isr_count_of(DSI_BRG_SRC));
		p4shim_put_kv("BLUE alive_isr_gdma", isr_count_of(DSI_GDMA_SRC));
	}
}
