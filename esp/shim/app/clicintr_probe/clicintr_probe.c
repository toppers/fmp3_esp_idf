/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — CLIC 割込み確保シムの実機 probe（C-1）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  ============================================================================
 *  何を測るか（判定基準は `非公開作業記録/20260815-p4-clic-intr-shim/AC.md` I-1〜I-5）
 *  ============================================================================
 *  I-1  alloc 成功と**線割付の実値**（MAP レジスタを読み返して確かめる）
 *  I-2  発火と handler 到達（**撃った回数とちょうど同じ**であること）
 *  I-2b 利用者 B（GPIO）。上がらなければ**未確認**として記録する
 *  I-3  free 後に発火しない（negative control）
 *  I-3b free 後の再確保（可逆性）
 *  I-4  二重 alloc・枯渇の fail-closed
 *  I-5  60 秒安定
 *
 *  ============================================================================
 *  合成利用者の選定 — **ピンを 1 本も触らない**
 *  ============================================================================
 *  M5Stamp ESP32P4 の空きピン一覧は本 repo に一次情報が無い（`m5stamp_esp32p4_kit.h`
 *  はピン表を持たない）。**無いものを推測で埋めない**ので、pad（IO_MUX・出力
 *  ドライバ・プルアップ）には一切触れない刺激だけを使う。
 *
 *  【利用者 A（主）: FROM_CPU_1 — ソース 80】
 *  `HP_SYSTEM_CPU_INT_FROM_CPU_1_REG`(0x500E5014) の BIT(0) に 1 を書くと
 *  ソース 80 が assert し、0 を書くと解除される（**レベル割込み**。出典
 *  `fmp3/arch/riscv_gcc/esp32p4/idf_riscv_intr_impl.md` §6.2、および
 *  `esp-idf/components/soc/esp32p4/register/hw_ver1/soc/hp_system_reg.h` の
 *  「set 1 will trigger a interrupt」）。
 *  **レベル割込みを選んだのは意図的**である: ハンドラが要因をクリアしない、
 *  あるいは `free()` がマトリクスを外せていない、という欠陥は
 *  **ストーム**という観測可能な形で必ず露出する（黙って通り抜けられない）。
 *  FMP3 の IPI は CLINT msip（内部線3）なので FROM_CPU 系は seam で誰も使わない
 *  （本 repo の P4 側で `FROM_CPU` を参照するコードは 0 件＝実測）。
 *
 *  【利用者 B（副）: GPIO_INTR0 — ソース 74】
 *  `GPIO_PIN<n>_REG` の `INT_ENA` bit13（CPU 割込み許可）だけを立て、
 *  `INT_TYPE` は **0（エッジ検出を止める）**にする。刺激は
 *  `GPIO_STATUS_W1TS_REG` への書込み、クリアは `GPIO_STATUS_W1TC_REG`。
 *  IO_MUX も出力ドライバも触らないので、pad は電気的に**元のまま**である。
 *  ピン番号は実質どれでもよい（エッジ検出を切ってあるので、外部の信号では
 *  STATUS が立たない）。
 *  **これが上がるかどうかは推測である**（`GPIO_STATUS` が R/W/WTC で W1TS が
 *  在ることからの読み。TRM の当該記述は確認していない）。上がらなければ
 *  **未確認**として記録する。A の判定には影響させない。
 *
 *  ============================================================================
 *  出力は同期（`target_fput_log()` 直呼び）
 *  ============================================================================
 *  `syslog()` は logtask 経由の非同期出力なので、ストームや停止の直前の行を
 *  取りこぼす。**実機診断では信用しない**（本プロジェクトの既知の教訓）。
 *  本 probe の判定行はすべて同期で出す。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>

#include <stdint.h>

#include "esp_shim_intr_clic.h"
#include "esp_shim_intr_clic_lines.h"
#include "clicintr_probe.h"

/*
 *  ----------------------------------------------------------------------------
 *  レジスタ（出典つき。手で覚えた値を使わない）
 *  ----------------------------------------------------------------------------
 *  HP_SYSTEM: `DR_REG_HP_SYS_BASE = DR_REG_HPPERIPH1_BASE(0x500C0000) + 0x25000`
 *             （`esp-idf/components/soc/esp32p4/register/hw_ver1/soc/reg_base.h`）
 *             `HP_SYSTEM_CPU_INT_FROM_CPU_1_REG = base + 0x14`
 *             （同 `hp_system_reg.h`）。＝0x500E5014。
 *             `idf_riscv_intr_impl.md` §6.2 の表とも一致する。
 *  GPIO:      `DR_REG_GPIO_BASE = 0x500C0000 + 0x20000` ＝0x500E0000（同 reg_base.h）
 *             `GPIO_STATUS_REG      = +0x44`
 *             `GPIO_STATUS_W1TS_REG = +0x48`
 *             `GPIO_STATUS_W1TC_REG = +0x4c`
 *             `GPIO_PIN0_REG        = +0x74`（以後 4 バイト刻み）
 *             `INT_TYPE` は bit[9:7]、`INT_ENA` は bit[17:13]
 *             （bit13 が CPU 割込み許可＝`GPIO_LL_INTR0_ENA`）
 *             いずれも `esp-idf/.../hw_ver1/soc/gpio_reg.h`。hw_ver3 とも同一値。
 */
#define P4_HP_SYS_BASE				0x500E5000UL
#define P4_FROM_CPU_1_REG			((uint32_t *)(P4_HP_SYS_BASE + 0x14UL))

#define P4_GPIO_BASE				0x500E0000UL
#define P4_GPIO_STATUS_REG			((uint32_t *)(P4_GPIO_BASE + 0x44UL))
#define P4_GPIO_STATUS_W1TS_REG		((uint32_t *)(P4_GPIO_BASE + 0x48UL))
#define P4_GPIO_STATUS_W1TC_REG		((uint32_t *)(P4_GPIO_BASE + 0x4CUL))
#define P4_GPIO_PIN_REG(n)			((uint32_t *)(P4_GPIO_BASE + 0x74UL + 4UL * (n)))
#define P4_GPIO_PIN_INT_TYPE_S		7
#define P4_GPIO_PIN_INT_ENA_S		13

/*  エッジ検出を切ってあるので実質どれでもよい。0..31（`GPIO_STATUS_REG` の範囲）。  */
#define P4_PROBE_GPIO_PIN			20

/*
 *  割込みソース番号（`esp-idf/components/soc/esp32p4/include/soc/interrupts.h` の
 *  enum を機械的に評価して得た値。`cmake/a1_p4_intr_source_audit.sh` が
 *  configure 時に同じ導出をやり直して照合する＝IDF の版を上げて enum が
 *  ずれたら**ビルドが止まる**）。
 *  裏取り: 同じ導出器が `ETS_USB_SERIAL_JTAG_INTR_SOURCE=22`（`esp32p4.h` の値）と
 *  `ETS_ETH_MAC_INTR_SOURCE=92`（`esp/eth/os/fmp3_eth_pools.h` の値・実機実績）を
 *  再現する。
 */
#define SRC_GPIO_INTR0				74
#define SRC_GPIO_INTR1				75
#define SRC_GPIO_INTR2				76
#define SRC_GPIO_INTR3				77
#define SRC_FROM_CPU_INTR0				79
#define SRC_FROM_CPU_INTR1				80
#define SRC_FROM_CPU_INTR2				81
#define SRC_FROM_CPU_INTR3				82

/*  マトリクスを外したときに MAP が指すべき線（シムと同じ値を独立に書く。
 *  ここが食い違えば I-3 の読み返しで落ちる＝相互検算になっている）。  */
#define EXPECT_MAP_DISABLED			22U

#define FIRE_N						128		/* I-2 / I-3 で撃つ回数 */
#define FIRE_SPIN					200000	/* 1 発あたりの待ちの上限（空回し） */

/*
 *  ----------------------------------------------------------------------------
 *  同期出力
 *  ----------------------------------------------------------------------------
 */
extern void target_fput_log(char c);

/*
 *  【1 行を不可分にする（2026-08-15・初回実機採取で実際に壊れた）】
 *  シム側は `syslog()`（logtask 経由・非同期）でも診断を出す。logtask は
 *  優先度 3 で本タスク（10）より高いので、**本タスクが 1 行を出している
 *  途中で logtask が割り込み、行が混ざる**。初回の採取では実際に
 *      CLICINTR I-4b nslot=6 overflow_er=257 n_allosp_shim_intr_clic: source=80 ...
 *  という形で I-4b の行と PASS 判定が食われた（判定そのものは SUMMARY から
 *  読めたが、**行が壊れる可能性を残したままにしない**）。
 *  ⇒ 1 行の間だけ CPU ロックする。`target_fput_log()` はポーリング出力なので
 *    ロック中に呼んでよい。`dly_tsk()` はロック外（`pnl()` で解除済み）。
 */
static void
pbeg(void)
{
	(void) loc_cpu();
}

static void
ps(const char *s)
{
	while (*s != '\0') {
		target_fput_log(*s++);
	}
}

static void
pu(uint32_t v)
{
	char	buf[12];
	int		i = 0;

	if (v == 0U) {
		target_fput_log('0');
		return;
	}
	while ((v != 0U) && (i < 11)) {
		buf[i++] = (char)('0' + (v % 10U));
		v /= 10U;
	}
	while (i > 0) {
		target_fput_log(buf[--i]);
	}
}

/*  行末。**ここで CPU ロックを解く**（`pbeg()` と必ず対で使う）。  */
static void
pnl(void)
{
	/*  `target_fput_log()` は '\n' に対して '\r' を自分で前置する
	 *  （`target_kernel_impl.c`）ので、ここでは '\n' だけ出す。  */
	target_fput_log('\n');
	(void) unl_cpu();
}

/*  "NAME=value" を並べて 1 行にする小道具  */
static void
pkv(const char *k, uint32_t v)
{
	ps(k);
	target_fput_log('=');
	pu(v);
	target_fput_log(' ');
}

/*
 *  ----------------------------------------------------------------------------
 *  ハンドラ（**要因を先にクリアしてから**数える）
 *  ----------------------------------------------------------------------------
 *  レベル割込みなので、クリアを忘れると即ストームになる。
 *  逆に言えば「クリアが効いている」ことは**ストームが起きないこと**で示される。
 */
static volatile uint32_t	probe_a_count;
static volatile uint32_t	probe_b_count;

static void
probe_handler_a(void *arg)
{
	(void) arg;
	sil_wrw_mem(P4_FROM_CPU_1_REG, 0U);		/* 要因クリア */
	probe_a_count++;
}

static void
probe_handler_b(void *arg)
{
	(void) arg;
	sil_wrw_mem(P4_GPIO_STATUS_W1TC_REG, 1UL << P4_PROBE_GPIO_PIN);
	probe_b_count++;
}

/*
 *  1 発撃って、ハンドラが数えるまで待つ。数えたら 1、時間切れなら 0。
 *  時間切れのときは**要因を自分で落とす**（次の相へ持ち越さない）。
 */
static int
fire_a_once(void)
{
	uint32_t	before = probe_a_count;
	uint32_t	i;

	sil_wrw_mem(P4_FROM_CPU_1_REG, 1U);
	for (i = 0U; i < FIRE_SPIN; i++) {
		if (probe_a_count != before) {
			return(1);
		}
	}
	sil_wrw_mem(P4_FROM_CPU_1_REG, 0U);
	return(0);
}

static int
fire_b_once(void)
{
	uint32_t	before = probe_b_count;
	uint32_t	i;

	sil_wrw_mem(P4_GPIO_STATUS_W1TS_REG, 1UL << P4_PROBE_GPIO_PIN);
	for (i = 0U; i < FIRE_SPIN; i++) {
		if (probe_b_count != before) {
			return(1);
		}
	}
	sil_wrw_mem(P4_GPIO_STATUS_W1TC_REG, 1UL << P4_PROBE_GPIO_PIN);
	return(0);
}

/*  n 発撃って、実際に数えられた回数を返す。  */
static uint32_t
fire_a_n(uint32_t n)
{
	uint32_t	i, ok = 0U;

	for (i = 0U; i < n; i++) {
		ok += (uint32_t) fire_a_once();
	}
	return(ok);
}

/*
 *  ----------------------------------------------------------------------------
 *  判定の記録（最後にまとめて出す。緩めない）
 *  ----------------------------------------------------------------------------
 */
static int	n_fail;
static int	n_pass;
static int	n_inconclusive;

static void
verdict(const char *name, int ok)
{
	pbeg();
	ps("CLICINTR ");
	ps(name);
	ps(ok ? " PASS" : " FAIL");
	pnl();
	if (ok) { n_pass++; } else { n_fail++; }
}

static void
verdict_unknown(const char *name)
{
	pbeg();
	ps("CLICINTR ");
	ps(name);
	ps(" INCONCLUSIVE");
	pnl();
	n_inconclusive++;
}

/*
 *  ----------------------------------------------------------------------------
 *  probe 本体
 *  ----------------------------------------------------------------------------
 */
void
clicintr_probe_task(EXINF exinf)
{
	struct intr_handle_data_t	*ha = NULL;
	struct intr_handle_data_t	*hb = NULL;
	struct intr_handle_data_t	*hx[ESP_SHIM_CLIC_INTR_NSLOT + 1];
	static const int			xsrc[] = {
		SRC_FROM_CPU_INTR0, SRC_FROM_CPU_INTR2, SRC_FROM_CPU_INTR3,
		SRC_GPIO_INTR1, SRC_GPIO_INTR2, SRC_GPIO_INTR3,
		SRC_GPIO_INTR0		/* NSLOT+1 本目（ここで枯渇するはず） */
	};
	esp_err_t	er;
	uint32_t	got, base_a, base_b, v;
	int			i, line_a, line_b;
	int			ok;

	(void) exinf;

	pbeg();
	ps("CLICINTR probe start nslot=");
	pu((uint32_t) esp_shim_clic_intr_nslot());
	pnl();

	/*
	 *  ------------------------------------------------------------------------
	 *  I-1: alloc 成功と線割付の実値
	 *  ------------------------------------------------------------------------
	 */
	/*
	 *  確保**前**の要因レジスタを読む（2026-08-15・run2/run3 の残差 1 発の追跡）。
	 *  run2 で slot0 の `n_isr` が期待 256 に対し 257 だった。最初の推測
	 *  （「無効化中に溜まった CLIC ペンディングが `ena_int` で 1 回出る」）は、
	 *  `clr_int()` を `ena_int()` の前に入れた run3 でも 257 のままだったので
	 *  **反証された**（`n_clr_fail=0`＝クリア自体は成功している）。
	 *  ⇒ 推測を重ねずに測る。残る筋は「確保した瞬間に**要因が既に立っていた**」で、
	 *    それならレベル割込みなのでクリアしても即再 assert し、`clr_int` では消えない。
	 *  `pre` が 1 なら、この読みが当たり。0 なら別の筋を探す。
	 *
	 *  **run4 の実測**: `pre_from_cpu1=1 n_a_after_alloc=1`。
	 *  ＝実 ESP-IDF bootloader から制御を受け取った時点で FROM_CPU_1 の BIT(0) が
	 *  既に立っており、確保した瞬間に 1 回配送された。257 = 1 + 128 + 128 で確定。
	 */
	v = sil_rew_mem(P4_FROM_CPU_1_REG);
	er = esp_intr_alloc(SRC_FROM_CPU_INTR1, 0, probe_handler_a, NULL, &ha);
	line_a = esp_shim_clic_intr_line_of(esp_shim_clic_intr_slot_of_source(SRC_FROM_CPU_INTR1));
	pbeg();
	ps("CLICINTR I-1a ");
	pkv("er", (uint32_t) er);
	pkv("src", SRC_FROM_CPU_INTR1);
	pkv("line", (uint32_t) line_a);
	pkv("map", esp_shim_clic_intr_read_map(SRC_FROM_CPU_INTR1));
	pkv("pre_from_cpu1", v);				/* 確保前の要因レジスタ */
	pkv("n_a_after_alloc", probe_a_count);	/* 確保直後に既に来ていた回数 */
	pnl();
	v = esp_shim_clic_intr_read_map(SRC_FROM_CPU_INTR1);
	/*  「書けた」を書いた側の主張ではなく **MAP レジスタの読み返し**で確かめる。  */
	verdict("I-1a", (er == ESP_OK) && (line_a > 0) && (v == (uint32_t) line_a));

	/*  利用者 B の GPIO 側の下ごしらえ（pad には触らない）。  */
	v = sil_rew_mem(P4_GPIO_PIN_REG(P4_PROBE_GPIO_PIN));
	v &= ~(0x7UL << P4_GPIO_PIN_INT_TYPE_S);		/* INT_TYPE=0: エッジ検出を止める */
	v |= (1UL << P4_GPIO_PIN_INT_ENA_S);			/* CPU 割込み許可 */
	sil_wrw_mem(P4_GPIO_PIN_REG(P4_PROBE_GPIO_PIN), v);
	sil_wrw_mem(P4_GPIO_STATUS_W1TC_REG, 1UL << P4_PROBE_GPIO_PIN);

	er = esp_intr_alloc(SRC_GPIO_INTR0, 0, probe_handler_b, NULL, &hb);
	line_b = esp_shim_clic_intr_line_of(esp_shim_clic_intr_slot_of_source(SRC_GPIO_INTR0));
	v = esp_shim_clic_intr_read_map(SRC_GPIO_INTR0);
	pbeg();
	ps("CLICINTR I-1b ");
	pkv("er", (uint32_t) er);
	pkv("src", SRC_GPIO_INTR0);
	pkv("line", (uint32_t) line_b);
	pkv("map", v);
	pkv("pin", P4_PROBE_GPIO_PIN);
	pnl();
	verdict("I-1b", (er == ESP_OK) && (line_b > 0) && (v == (uint32_t) line_b)
			&& (line_b != line_a));		/* 2 本目が別の線に載ったこと */

	/*
	 *  ------------------------------------------------------------------------
	 *  I-2: 発火と handler 到達（ちょうど FIRE_N 回）
	 *  ------------------------------------------------------------------------
	 */
	base_a = probe_a_count;
	got = fire_a_n(FIRE_N);
	pbeg();
	ps("CLICINTR I-2 ");
	pkv("fired", FIRE_N);
	pkv("acked", got);
	pkv("count", probe_a_count - base_a);
	pnl();
	/*  多ければ「クリアできていない」、少なければ「取りこぼし」。どちらも不合格。  */
	verdict("I-2", (got == FIRE_N) && ((probe_a_count - base_a) == FIRE_N));

	/*
	 *  I-2b: 利用者 B。上がらなければ**未確認**（推測が外れた、と記録する）。
	 */
	base_b = probe_b_count;
	got = 0U;
	for (i = 0; i < (int) FIRE_N; i++) {
		got += (uint32_t) fire_b_once();
	}
	pbeg();
	ps("CLICINTR I-2b ");
	pkv("fired", FIRE_N);
	pkv("acked", got);
	pkv("count", probe_b_count - base_b);
	pkv("gpio_status", sil_rew_mem(P4_GPIO_STATUS_REG));
	pnl();
	if (got == 0U) {
		pbeg();
		ps("CLICINTR I-2b note: GPIO_STATUS_W1TS では CPU 割込みが上がらなかった"
		   "（推測が外れた。pad を触らない範囲では確かめられない）");
		pnl();
		verdict_unknown("I-2b");
	}
	else {
		verdict("I-2b", (got == FIRE_N) && ((probe_b_count - base_b) == FIRE_N));
	}

	/*
	 *  ------------------------------------------------------------------------
	 *  I-3: free 後に発火しない（negative control）
	 *  ------------------------------------------------------------------------
	 */
	er = esp_intr_free(ha);
	v = esp_shim_clic_intr_read_map(SRC_FROM_CPU_INTR1);
	base_a = probe_a_count;
	got = fire_a_n(FIRE_N);
	pbeg();
	ps("CLICINTR I-3 ");
	pkv("free_er", (uint32_t) er);
	pkv("map", v);
	pkv("fired", FIRE_N);
	pkv("acked", got);
	pkv("count", probe_a_count - base_a);
	pnl();
	verdict("I-3", (er == ESP_OK) && (v == EXPECT_MAP_DISABLED)
			&& (got == 0U) && ((probe_a_count - base_a) == 0U));

	/*
	 *  I-3b: 再確保（可逆性）。Xtensa 版が 2026-07-24 に踏んだ
	 *  「free 後に線が止まったままで、再確保しても届かない」の再発防止。
	 */
	ha = NULL;
	er = esp_intr_alloc(SRC_FROM_CPU_INTR1, 0, probe_handler_a, NULL, &ha);
	base_a = probe_a_count;
	got = fire_a_n(FIRE_N);
	pbeg();
	ps("CLICINTR I-3b ");
	pkv("er", (uint32_t) er);
	pkv("line", (uint32_t) esp_shim_clic_intr_line_of(
			esp_shim_clic_intr_slot_of_source(SRC_FROM_CPU_INTR1)));
	pkv("acked", got);
	pnl();
	verdict("I-3b", (er == ESP_OK) && (got == FIRE_N)
			&& ((probe_a_count - base_a) == FIRE_N));

	/*
	 *  ------------------------------------------------------------------------
	 *  I-4: 二重 alloc・枯渇の fail-closed
	 *  ------------------------------------------------------------------------
	 *  (a) 同じソースの二重確保。**設計上の定義は「拒否する」**
	 *      （MAP は 1 ソース 1 行き先なので、上書きすると 1 本目が黙って死ぬ）。
	 */
	er = esp_intr_alloc(SRC_FROM_CPU_INTR1, 0, probe_handler_a, NULL, NULL);
	pbeg();
	ps("CLICINTR I-4a ");
	pkv("er", (uint32_t) er);
	pnl();
	verdict("I-4a", er == ESP_ERR_INVALID_STATE);

	/*
	 *  (b) 枯渇。既に 2 本（A/B）使っているので、残り NSLOT-2 本を埋めてから
	 *      もう 1 本要求する。最後の 1 本が `ESP_ERR_NO_MEM` であること。
	 */
	ok = 1;
	for (i = 0; i < ESP_SHIM_CLIC_INTR_NSLOT - 2; i++) {
		hx[i] = NULL;
		er = esp_intr_alloc(xsrc[i], 0, probe_handler_a, NULL, &hx[i]);
		if (er != ESP_OK) {
			pbeg();
			ps("CLICINTR I-4b fill FAIL i=");
			pu((uint32_t) i);
			ps(" er=");
			pu((uint32_t) er);
			pnl();
			ok = 0;
		}
	}
	er = esp_intr_alloc(xsrc[ESP_SHIM_CLIC_INTR_NSLOT - 2], 0,
						probe_handler_a, NULL, NULL);
	pbeg();
	ps("CLICINTR I-4b ");
	pkv("nslot", (uint32_t) ESP_SHIM_CLIC_INTR_NSLOT);
	pkv("overflow_er", (uint32_t) er);
	pkv("n_alloc_fail", esp_shim_clic_intr_n_alloc_fail);
	pnl();
	verdict("I-4b", ok && (er == ESP_ERR_NO_MEM)
			&& (esp_shim_clic_intr_n_alloc_fail == 1U));

	/*  埋めた分を戻す（I-5 を素の状態で走らせるため）。  */
	for (i = 0; i < ESP_SHIM_CLIC_INTR_NSLOT - 2; i++) {
		if (hx[i] != NULL) {
			(void) esp_intr_free(hx[i]);
		}
	}

	/*  スロットの総覧（番号を決め打ちせずに状態を読む）。  */
	for (i = 0; i < esp_shim_clic_intr_nslot(); i++) {
		int			s, l;
		uint32_t	ni, nc;

		if (esp_shim_clic_intr_slot_info(i, &s, &l, &ni, &nc) != 0) {
			pbeg();
			ps("CLICINTR slot ");
			pu((uint32_t) i);
			target_fput_log(' ');
			pkv("src", (uint32_t) s);
			pkv("line", (uint32_t) l);
			pkv("n_isr", ni);
			pkv("n_call", nc);
			pnl();
		}
	}

	/*
	 *  ------------------------------------------------------------------------
	 *  I-5: 60 秒安定（500ms ごとに 1 発。撃った数とちょうど一致し続けること）
	 *  ------------------------------------------------------------------------
	 *  ストームに入っていれば、ここで `count` が `fired` を追い越すか、
	 *  そもそもこのタスクが走れなくなる（どちらも観測できる）。
	 */
	base_a = probe_a_count;
	ok = 1;
	for (i = 0; i < 120; i++) {
		dly_tsk(500000);				/* 500ms */
		if (fire_a_once() == 0) {
			ok = 0;
		}
		if ((i % 20) == 19) {
			pbeg();
			ps("CLICINTR I-5 tick ");
			pkv("i", (uint32_t)(i + 1));
			pkv("fired", (uint32_t)(i + 1));
			pkv("count", probe_a_count - base_a);
			pnl();
		}
		if ((probe_a_count - base_a) != (uint32_t)(i + 1)) {
			ok = 0;
		}
	}
	pbeg();
	ps("CLICINTR I-5 ");
	pkv("fired", 120);
	pkv("count", probe_a_count - base_a);
	pnl();
	verdict("I-5", ok && ((probe_a_count - base_a) == 120U));

	/*
	 *  ------------------------------------------------------------------------
	 *  総括。**INCONCLUSIVE は PASS に数えない。**
	 *  ------------------------------------------------------------------------
	 */
	pbeg();
	ps("CLICINTR SUMMARY ");
	pkv("pass", (uint32_t) n_pass);
	pkv("fail", (uint32_t) n_fail);
	pkv("inconclusive", (uint32_t) n_inconclusive);
	pkv("n_alloc", esp_shim_clic_intr_n_alloc);
	pkv("n_free", esp_shim_clic_intr_n_free);
	pkv("n_ena_fail", esp_shim_clic_intr_n_ena_fail);
	pkv("n_dis_fail", esp_shim_clic_intr_n_dis_fail);
	pkv("n_clr_fail", esp_shim_clic_intr_n_clr_fail);
	pnl();

	/*  採取台本の MARKERS がこの行で採取を止めるので、**最後**に出す。  */
	if (n_fail == 0) {
		pbeg();
		ps("TTSP_RESULT: PASS");
	}
	else {
		pbeg();
		ps("TTSP_RESULT: FAIL");
	}
	pnl();

	while (true) {
		dly_tsk(1000000);
	}
}
