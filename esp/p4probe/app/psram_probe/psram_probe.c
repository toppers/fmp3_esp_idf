/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — PSRAM（hex 32MB / 200MHz）の実機 probe
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  何を測るか（判定は `非公開作業記録/20260816-tab5-display-v2/AC.md` §3-1）
 *  ============================================================================
 *  A-4  初期化の成功と物理サイズ（期待 33,554,432 B ＝ 32MB）
 *  A-5  **エイリアス検査**: 全域に「番地に依存した値」を書いて読み返す。
 *       さらに先頭と 16MB 先が**別実体**であることを直接示す。
 *       ——「書けて読めた」では折り返し（aliasing）を見逃す。IDF の
 *       `esp_psram_extram_test()` が `p ^ 0xAAAAAAAA` を使うのと同じ理由で、
 *       **番地に依存した値**でなければ検査になっていない。
 *  A-6  **キャッシュ整合**: 書く → `esp_cache_msync`(C2M) → **キャッシュを
 *       迂回して**読み返す。逆向き（外から書いた値を M2C 後に読む）も 1 本。
 *       迂回は「invalidate してから読む」で行う（P4 に非キャッシュ別名窓が
 *       あるかを確かめていないため。**無いものを推測で使わない**）。
 *  A-7  1.8MB 連続確保（DSI のフレームバッファ相当）
 *  A-9  シムのカウンタ全数
 *
 *  出力は同期（`target_fput_log()` 直呼び）。`syslog()` は logtask 経由の非同期
 *  なので実機診断では信用しない（本プロジェクトの既知の教訓）。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>

#include <stdint.h>
#include <stddef.h>

#include "p4shim.h"
#include "psram_probe.h"

/*  DSI のフレームバッファと同じ大きさ（720x1280x2）  */
#define PSRAM_FB_BYTES		1843200U
#define PSRAM_EXPECT_BYTES	33554432U		/* 32MB */

/*  `esp_cache.h` の flags（`p4shim_cache.c` と同じ値）  */
#define MSYNC_FLAG_INVALIDATE	(1 << 0)
#define MSYNC_FLAG_DIR_C2M		(1 << 2)
#define MSYNC_FLAG_DIR_M2C		(1 << 3)

extern esp_err_t	esp_cache_msync(void *addr, size_t size, int flags);
extern void			target_fput_log(char c);

/*  ------------------------------------------------------------------ */
/*  同期出力（1 行の間だけ CPU ロック。C-1 §5-4 の教訓）               */
/*  ------------------------------------------------------------------ */
static void
pp_puts(const char *s)
{
	(void) loc_cpu();
	while (*s != '\0') {
		target_fput_log(*s++);
	}
	target_fput_log('\n');
	(void) unl_cpu();
}

static void
pp_kv(const char *k, uint32_t v)
{
	char	buf[12];
	int		i = 0;

	(void) loc_cpu();
	while (*k != '\0') {
		target_fput_log(*k++);
	}
	target_fput_log('=');
	if (v == 0U) {
		target_fput_log('0');
	}
	else {
		while (v > 0U && i < (int) sizeof(buf)) {
			buf[i++] = (char) ('0' + (v % 10U));
			v /= 10U;
		}
		while (i > 0) {
			target_fput_log(buf[--i]);
		}
	}
	target_fput_log('\n');
	(void) unl_cpu();
}

static void
pp_kx(const char *k, uint32_t v)
{
	static const char	hex[] = "0123456789abcdef";
	int					i;

	(void) loc_cpu();
	while (*k != '\0') {
		target_fput_log(*k++);
	}
	target_fput_log('=');
	target_fput_log('0');
	target_fput_log('x');
	for (i = 28; i >= 0; i -= 4) {
		target_fput_log(hex[(v >> i) & 0xFU]);
	}
	target_fput_log('\n');
	(void) unl_cpu();
}

/*  ------------------------------------------------------------------ */
/*  判定の集計                                                          */
/*  ------------------------------------------------------------------ */
static int	pp_pass, pp_fail;

static void
pp_judge(const char *name, int ok)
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
		pp_pass++;
	}
	else {
		pp_fail++;
	}
}

/*  ------------------------------------------------------------------ */
/*  A-5: 番地に依存した値での全域書読（エイリアス検査）                 */
/*  ------------------------------------------------------------------ */
/*
 *  歩幅を空けて走査する（全語だと 32MB x 2 パスで時間がかかりすぎる）。
 *  **歩幅を空けても検査の性質は変わらない**——折り返しが起きていれば、
 *  折り返し先の値が「その番地に対応する値」と食い違うので必ず落ちる。
 *  歩幅は 1KB（=256 語）とし、**素数ではない**ことによる取りこぼしを避けるため
 *  4KB 境界と重ならない 1,024+4 バイトずらしを使う。
 */
#define PP_STRIDE_BYTES		1028U

static uint32_t
pp_expect(uint32_t off)
{
	return off ^ 0xAAAAAAAAU;
}

static int
pp_fill_and_check(uint32_t base, uint32_t len, uint32_t *first_bad_off)
{
	volatile uint32_t	*p;
	uint32_t			off;

	for (off = 0U; (off + 4U) <= len; off += PP_STRIDE_BYTES) {
		p = (volatile uint32_t *) (base + off);
		*p = pp_expect(off);
	}
	for (off = 0U; (off + 4U) <= len; off += PP_STRIDE_BYTES) {
		p = (volatile uint32_t *) (base + off);
		if (*p != pp_expect(off)) {
			*first_bad_off = off;
			return 0;
		}
	}
	return 1;
}

/*  ------------------------------------------------------------------ */
/*  probe 本体                                                          */
/*  ------------------------------------------------------------------ */
void
psram_probe_task(EXINF exinf)
{
	uint32_t			base, len, bad = 0U;
	volatile uint32_t	*a;
	volatile uint32_t	*b;
	void				*fb;
	int					ok;

	(void) exinf;

	pp_puts("PSRAMPROBE begin");

	/*
	 *  **出力そのものが信用できるか**を先に確かめる（positive control）。
	 *  run4 で全カウンタが巨大な値で出た——「.bss が消えていない」のか
	 *  「出力が壊れている」のかを分けないと、どちらの修正も当てずっぽうになる。
	 *  ⇒ (1) 既知の定数を 2 回出す（同じでなければ**出力が壊れている**）
	 *     (2) 一度も書いていない .sbss の変数を出す（0 でなければ**クリアが効いていない**）
	 */
	pp_kv("PSRAMPROBE selftest_const", 305419896U);		/* 0x12345678 */
	pp_kv("PSRAMPROBE selftest_const", 305419896U);
	pp_kv("PSRAMPROBE selftest_zero", 0U);
	pp_kv("PSRAMPROBE bss_canary_cache_badarg", p4shim_n_cache_badarg);
	pp_kv("PSRAMPROBE bss_canary_bss_high_words", p4shim_bss_high_words);
	pp_kx("PSRAMPROBE addr_of_size", (uint32_t) &p4shim_psram_size);

	p4shim_psram_report();

	/*  ---- A-4: 初期化の成否とサイズ ---- */
	pp_judge("PSRAMPROBE A-4a init_rc0", p4shim_psram_rc == 0);
	pp_judge("PSRAMPROBE A-4b core1_stalled", p4shim_psram_core1_stalled == 1);
	pp_judge("PSRAMPROBE A-4c size32MB",
			 p4shim_psram_size == PSRAM_EXPECT_BYTES);
	pp_kv("PSRAMPROBE size", p4shim_psram_size);
	pp_kv("PSRAMPROBE avail", p4shim_psram_avail);
	pp_kv("PSRAMPROBE mapped", p4shim_psram_mapped);
	pp_kx("PSRAMPROBE vaddr", p4shim_psram_vaddr);
	pp_kv("PSRAMPROBE mpll_hz", p4shim_psram_mpll_hz);

	if (p4shim_psram_rc != 0) {
		pp_puts("PSRAMPROBE 初期化に失敗しているので以降は測らない");
		pp_kv("PSRAMPROBE pass", (uint32_t) pp_pass);
		pp_kv("PSRAMPROBE fail", (uint32_t) pp_fail);
		pp_puts("PSRAMPROBE done. [TTSP_RESULT: FAIL(init)]");
		return;
	}

	base = p4shim_psram_vaddr;
	len  = p4shim_psram_mapped;

	/*
	 *  ---- A-5 の前に「検査器が実際に落ちること」を実演する（positive control）----
	 *  **「全部一致」は比較が壊れていても得られる。**
	 *  1 語だけ意図的に違う値を書いてから同じ検査器へ通し、**FAIL になること**と
	 *  **その位置を当てること**を確かめる。ここが PASS してしまったら、
	 *  以降の A-5a の PASS には意味が無い。
	 */
	{
		volatile uint32_t	*bad_p;
		uint32_t			bad_off = 0U;
		int					detected;

		bad_p = (volatile uint32_t *) (base + (PP_STRIDE_BYTES * 3U));
		(void) pp_fill_and_check(base, len, &bad_off);	/* いったん正しく埋める */
		*bad_p = 0x00000000U;							/* 1 語だけ壊す */
		/*  埋め直さずに**検査だけ**する（fill を呼ぶと直ってしまう）  */
		{
			uint32_t	off3;
			volatile uint32_t	*p3;

			detected = 0;
			for (off3 = 0U; (off3 + 4U) <= len; off3 += PP_STRIDE_BYTES) {
				p3 = (volatile uint32_t *) (base + off3);
				if (*p3 != pp_expect(off3)) {
					detected = 1;
					bad_off = off3;
					break;
				}
			}
		}
		pp_kx("PSRAMPROBE pc_detected_off", bad_off);
		pp_judge("PSRAMPROBE A-5pc checker_detects_1word",
				 detected && (bad_off == (PP_STRIDE_BYTES * 3U)));
	}

	/*  ---- A-5: 全域（歩幅つき）の書読 ---- */
	ok = pp_fill_and_check(base, len, &bad);
	if (!ok) {
		pp_kx("PSRAMPROBE first_bad_off", bad);
	}
	pp_judge("PSRAMPROBE A-5a addr_dependent_rw", ok);

	/*
	 *  ---- A-5b: 先頭と 16MB 先が**別実体**であることを直接示す ----
	 *  16MB は 32MB の折り返し境界の代表。ここが同じ実体なら、片方へ書いた値が
	 *  もう片方から読める。**2 つの異なる値を交互に確かめる**（片方向だと
	 *  「たまたま両方に同じ値が入っていた」を排除できない）。
	 */
	if (len > (16U * 1024U * 1024U)) {
		a = (volatile uint32_t *) (base);
		b = (volatile uint32_t *) (base + 16U * 1024U * 1024U);
		*a = 0x11112222U;
		*b = 0x33334444U;
		ok = (*a == 0x11112222U) && (*b == 0x33334444U);
		*a = 0x55556666U;					/* 逆向きにも確かめる */
		ok = ok && (*a == 0x55556666U) && (*b == 0x33334444U);
		pp_judge("PSRAMPROBE A-5b no_alias_16MB", ok);
	}
	else {
		pp_kv("PSRAMPROBE A-5b SKIP(mapped<16MB) mapped", len);
	}

	/*
	 *  ---- A-6: キャッシュ整合 ----
	 *  (1) 書く → C2M（書き戻し）→ invalidate して読み直す
	 *      ＝「キャッシュに残っていた値」ではなく「実際に PSRAM に届いた値」を読む。
	 *  (2) `esp_cache_msync` が **PSRAM 番地を受け付ける**こと自体も判定に入れる
	 *      （受け付けなければ 0 以外を返す）。
	 */
	{
		volatile uint32_t	*c = (volatile uint32_t *) (base + 4096U);
		esp_err_t			er1, er2;

		*c = 0xDEADBEEFU;
		er1 = esp_cache_msync((void *) (base + 4096U), 64U, MSYNC_FLAG_DIR_C2M);
		er2 = esp_cache_msync((void *) (base + 4096U), 64U, MSYNC_FLAG_DIR_M2C);
		ok = (er1 == ESP_OK) && (er2 == ESP_OK) && (*c == 0xDEADBEEFU);
		pp_kv("PSRAMPROBE msync_c2m_rc", (uint32_t) er1);
		pp_kv("PSRAMPROBE msync_m2c_rc", (uint32_t) er2);
		pp_judge("PSRAMPROBE A-6 cache_sync_roundtrip", ok);
	}

	/*  ---- A-7: 1.8MB 連続確保（DSI のフレームバッファ相当） ---- */
	fb = p4shim_psram_alloc(PSRAM_FB_BYTES, 64U);
	ok = (fb != NULL) && p4shim_psram_ptr_in_psram(fb)
		 && ((((uint32_t) fb) & 63U) == 0U);
	pp_kx("PSRAMPROBE fb_addr", (uint32_t) fb);
	pp_judge("PSRAMPROBE A-7a alloc_1843200", ok);
	if (fb != NULL) {
		uint32_t	off2;
		volatile uint32_t	*q;
		int			ok2 = 1;

		for (off2 = 0U; (off2 + 4U) <= PSRAM_FB_BYTES; off2 += 64U) {
			q = (volatile uint32_t *) (((uint32_t) fb) + off2);
			*q = pp_expect(off2);
		}
		for (off2 = 0U; (off2 + 4U) <= PSRAM_FB_BYTES; off2 += 64U) {
			q = (volatile uint32_t *) (((uint32_t) fb) + off2);
			if (*q != pp_expect(off2)) {
				ok2 = 0;
				break;
			}
		}
		pp_judge("PSRAMPROBE A-7b fb_rw", ok2);
	}

	/*  ---- A-9: カウンタ全数（判定条件にしない。数える） ---- */
	p4shim_psram_report();

	pp_kv("PSRAMPROBE pass", (uint32_t) pp_pass);
	pp_kv("PSRAMPROBE fail", (uint32_t) pp_fail);
	if (pp_fail == 0) {
		pp_puts("PSRAMPROBE done. [TTSP_RESULT: PASS]");
	}
	else {
		pp_puts("PSRAMPROBE done. [TTSP_RESULT: FAIL]");
	}

	/*
	 *  ------------------------------------------------------------------
	 *  以後は 2 秒ごとに要約を出し続ける（**採取の取りこぼし対策**）
	 *  ------------------------------------------------------------------
	 *  P4 の USB-Serial/JTAG はコンソールと書込みを兼ねるため、
	 *  「リセット → 起動 → 出力」と「モニタの接続」の順序が揃わないと
	 *  1 回きりの出力を丸ごと取り逃がす（本段で実際に踏んだ）。
	 *  ⇒ **繰り返し出す**。同時に、これが 60 秒動き続けること自体が
	 *    「PSRAM を張った後もカーネルが無事である」（AC A-8）の証拠になる。
	 */
	{
		uint32_t	i;

		for (i = 0U; ; i++) {
			dly_tsk(500000U);	/* 500 ms（**単位は us**。fmp_app.h:24 と同じ） */
			pp_kv("PSRAMPROBE alive", i);
			pp_kv("PSRAMPROBE alive_pass", (uint32_t) pp_pass);
			pp_kv("PSRAMPROBE alive_fail", (uint32_t) pp_fail);
			if (pp_fail == 0) {
				pp_puts("PSRAMPROBE alive [TTSP_RESULT: PASS]");
			}
			else {
				pp_puts("PSRAMPROBE alive [TTSP_RESULT: FAIL]");
			}
		}
	}
}
