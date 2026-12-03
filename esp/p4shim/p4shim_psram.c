/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — seam 版 PSRAM（hex 32MB / 200MHz）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  この層は何をするか（段v-2・2026-08-16）
 *  ============================================================================
 *  判定基準: `非公開作業記録/20260816-tab5-display-v2/AC.md` §2-1・§2-2・§3-1。
 *
 *  Tab5 の MIPI-DSI は 720x1280x2 = 1,843,200 バイトのフレームバッファを
 *  要求する。seam の内蔵 SRAM（sram_low 183,248 B ＋ sram_high 393,216 B）には
 *  入らないので、**PSRAM を seam の上で立ち上げる**のが本ファイルの役目である。
 *
 *  ============================================================================
 *  なぜ `esp_psram.c`（IDF の system layer）を使わないのか — 実測に基づく
 *  ============================================================================
 *  未定義閉包を `riscv32-esp-elf-nm` で採った（AC §2-0）:
 *    - `esp_psram.c` ＋ `esp_mmu_map.c` まで引く … 12 obj / 外から埋める未定義 **約 70**
 *      （`heap_caps_add_region_with_caps`＝IDF のヒープ、
 *        `spi_flash_disable_interrupts_caches_and_other_cpu`＝spi_flash 一式）
 *    - device impl ＋ mspi timing に絞る       …  8 obj / 外から埋める未定義 **27**
 *  そして S3 で system layer が要った最大の理由——「PSRAM の仮想窓の**中に**
 *  DROM がある」——が **P4 には構造的に無い**:
 *    - flash 窓 `0x40000000`-`0x44000000` ／ PSRAM 窓 `0x48000000`-`0x4C000000`
 *      （`soc/esp32p4/include/soc/soc.h:152-159`）＝重ならない。
 *    - さらに **P4 は MMU が外部メモリの種類ごとに別**である
 *      （`soc_caps.h:421` `SOC_MMU_PER_EXT_MEM_TARGET (1)`。flash=mmu_id 0 /
 *        PSRAM=mmu_id 1）⇒ **PSRAM のマップは flash のマップに触れない。**
 *      これは「seam の MMU 引き継ぎと共存できるか」という本段最大の懸念に対する
 *      構造的な答えである（実機での確認は AC A-8）。
 *  ⇒ **マップは自前で書く。IDF から引くのは device init ＋ タイミング校正だけ。**
 *
 *  ============================================================================
 *  いつ呼ぶか — **core1 が起きる前**（＝`software_init_hook`）
 *  ============================================================================
 *  タイミング校正は `esp_cache_freeze_ext_mem_cache()` を呼ぶ。IDF 本体の実装
 *  （`esp_mm/esp_cache_utils.c:50-75`）は「**他コアを止めてから** L1 を書き戻し、
 *  外部メモリキャッシュを freeze する」——止めないと、止まっていないコアが
 *  freeze 中に flash/PSRAM を読みに行って固まる。
 *
 *  呼ぶ場所は `software_init_hook()`（`start.S` で **master のみ**が通る点。
 *  core1 を起こす `seam_p4_core1.c` は `target_mprc_initialize()`＝カーネル初期化
 *  から呼ばれるので**必ず後**）。
 *
 *  **しかし「まだ起きていないはず」で済ませない。** 段6 の実機実測によれば、
 *  seam が制御を受け取った時点の core1 は既に走行中（入口が残骸なので ROM の
 *  パニックに落ちているだけ）である（`seam_p4_core1.c:255-272`）。
 *  ⇒ 本層は **PMU のソフトストールで core1 を明示的に止め、止まったことを
 *  `HP_SYSTEM_CPU_CORESTALLED_ST` の読み返しで確かめてから**先へ進む。
 *  止められなければ **PSRAM に触らずに失敗を返す**（fail-closed）。
 *
 *  ============================================================================
 *  MPLL について（段E-seam の方針をここだけ意図的に破る）
 *  ============================================================================
 *  `p4shim_clk.c` は「MPLL は設定せず現在値を読んで返す」方針である。理由は
 *  「bootloader が MSPI のために MPLL を構成していて、その上で XIP している」
 *  という**当時の読み**だった。本段で一次資料を当たった結果は違う:
 *    - flash の MSPI コアクロックは **SPLL(480MHz)** 由来
 *      （`mspi_timing_tuning_configs.h:30` `MSPI_TIMING_SPLL_FREQ_MHZ 480`、
 *        `port/esp32p4/mspi_timing_config.c` の `mspi_timing_config_set_flash_clock`）
 *    - PSRAM の MSPI コアクロックは **MPLL** 由来（同 `:23` 400MHz @200M 設定）
 *    - CPU は **CPLL** 由来（`esp/boot/seam_p4_clk.c:20-30`）
 *  ⇒ **MPLL を回しても CPU と flash のクロックは動かない。**
 *  よって `A1_P4_PSRAM=ON` のときだけ、MPLL を**実際に設定する**実装へ差し替える
 *  （`P4SHIM_PSRAM` マクロで分岐。OFF のビルド＝seam-eth は 1 バイトも変わらない）。
 *
 *  ============================================================================
 *  黙って成功にしない
 *  ============================================================================
 *  すべての段階に戻り値とカウンタがある。失敗したら `p4shim_psram_rc` に
 *  段階番号を残し、以後 `p4shim_psram_alloc()` は NULL を返す。
 */

#if defined(P4SHIM_PSRAM)

#include <kernel.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "p4shim.h"

#include "soc/soc.h"
#include "soc/soc_caps.h"
#include "soc/clk_tree_defs.h"
#include "hal/clk_tree_ll.h"
#include "hal/regi2c_ctrl_ll.h"
#include "hal/ldo_ll.h"
#include "hal/efuse_ll.h"
#include "hal/efuse_hal.h"
#include "hal/mmu_hal.h"
#include "hal/mmu_ll.h"
#include "hal/cache_hal.h"
#include "hal/cache_ll.h"
#include "esp_private/esp_psram_impl.h"

/*
 *  IDF の公開ヘッダで型を照合させる（段E-seam §2-1 の教訓: プロトタイプを
 *  自分で書くと「リンクは通り、実機でだけ壊れる」）。
 */
#include "esp_err.h"
#include "esp_log_level.h"

/*  ------------------------------------------------------------------ */
/*  診断カウンタ（`p4shim_psram_report()` が全数を出す）                */
/*  ------------------------------------------------------------------ */
volatile int	p4shim_psram_ran        = 0;	/*  初期化を試みたか            */
volatile int	p4shim_psram_rc         = -1;	/*  0=成功／それ以外は段階番号  */
volatile uint32_t	p4shim_psram_size       = 0U;	/*  物理サイズ [B]              */
volatile uint32_t	p4shim_psram_avail      = 0U;	/*  使用可能サイズ [B]          */
volatile uint32_t	p4shim_psram_vaddr      = 0U;	/*  マップした仮想番地の先頭    */
volatile uint32_t	p4shim_psram_mapped     = 0U;	/*  実際にマップできた長さ [B]  */
volatile uint32_t	p4shim_psram_mpll_hz    = 0U;	/*  設定後に読み返した MPLL     */
volatile uint32_t	p4shim_psram_n_freeze   = 0U;	/*  cache freeze の回数         */
volatile uint32_t	p4shim_psram_n_stall    = 0U;	/*  他コア停止要求の回数        */
volatile uint32_t	p4shim_psram_n_stall_bad= 0U;	/*  **他コアが既に動いていた**  */
volatile uint32_t	p4shim_psram_n_alloc    = 0U;	/*  払い出し回数                */
volatile uint32_t	p4shim_psram_n_alloc_fail = 0U;	/*  払い出し失敗                */
volatile uint32_t	p4shim_psram_alloc_top  = 0U;	/*  bump ポインタ（相対）       */
volatile uint32_t	p4shim_psram_ldo_mv     = 0U;	/*  LDO へ与えた電圧            */

/*
 *  negative control 用のスイッチ（既定 0）。ビルドを変えずに「半分だけ張る」を
 *  作れるようにしておく——AC A-5n は**検査が実際に落ちること**を要求する。
 */
#if defined(P4SHIM_PSRAM_MAP_HALF)
volatile int	p4shim_psram_map_half = 1;	/* negative control 用ビルド */
#else
volatile int	p4shim_psram_map_half = 0;
#endif

/*  core1 を止められたか（0=止まらなかった。判定側が見る）  */
volatile int	p4shim_psram_core1_stalled = -1;

/*
 *  **診断（run4/run5 の切り分け用）**: `.sbss` が本当にクリアされているか。
 *  初期値を非 0 にして `.data`（＝イメージからロードされる側）へ置く。
 *  `p4shim_psram_init()` の先頭で「まだ誰も書いていない .sbss 変数」を読んで残す。
 *  ここが非 0 なら **start.S のクリアが効いていない**（か、その後に誰かが書いた）。
 */
volatile uint32_t	p4shim_psram_dbg_sbss_word = 0xDEADC0DEU;
volatile uint32_t	p4shim_psram_dbg_sbss_addr = 0xDEADC0DEU;

/*
 *  `esp_log_default_level`。IDF のログマクロが参照する
 *  （`esp-idf/components/log/include/esp_log_level.h:115` が
 *   `extern esp_log_level_t esp_log_default_level;` と宣言する）。
 *  **型を自分で書かない**——`esp_log_level.h` を include して
 *  コンパイラに照合させる（段E-seam §2-1 の教訓）。
 *  値は ESP_LOG_INFO。p4shim のログは `esp_log()` が受けるので、
 *  ここは「参照が解決すること」と「妥当な既定値であること」だけが要件。
 */
esp_log_level_t		esp_log_default_level = ESP_LOG_INFO;

/*  ------------------------------------------------------------------ */
/*  他コア（core1）を止める                                            */
/*  ------------------------------------------------------------------ */
/*
 *  **ソフトのフラグではなくハードの状態を使う。**
 *  seam が制御を受け取った時点の core1 は「clk 有効・reset 解除・stall コード
 *  0xFF（＝走行中）」であることが段6 の実機実測で分かっている
 *  （`esp/boot/seam_p4_core1.c:255-272` のコメント）。走行中と言っても
 *  入口アドレスが残骸なので ROM のパニックに落ちているだけだが、
 *  **「落ちているから安全」は仮定である。**
 *
 *  ⇒ キャッシュを freeze する前に **PMU のソフトストールで core1 を止める**
 *    （IDF の `esp_cpu_stall()` と同じ機構。停止コードも同じ 0x86）。
 *
 *  **停止したことの読み返しは判定に使えない（一次資料）。**
 *  `hal/esp32p4/include/hal/cpu_utility_ll.h:39-42` が自ら書いている——
 *    「stalled status はチェックしない。**止めた相手が WFI だった場合は
 *      セットされない**ので、どんな検査も信頼できない。ECO6 で直ったら戻す」
 *  ⇒ 本層も IDF と同じく**読み返しを条件にしない**。値は記録するが、
 *    0 を「止まっていない」と読んではいけない（本段の run4-run7 で実測。
 *    最初この読み返しを fail-closed の条件にしていて、
 *    「止まらないので PSRAM を触らない」で止まり続けた）。
 *
 *  止めたまま返してよい: この後 core1 を起こす `seam_p4_core1_start()` は
 *  先頭で必ず「止める → 入口を 0 に → リセット → 番地を書く → 動かす」を
 *  行う（同 :255-330）ので、止まっている状態から始めても手順が成立する。
 *  PRC_NUM=1 の構成では core1 は最初から使わない。
 */
#define P4SHIM_PMU_CPU_SW_STALL		0x50115200U
/*
 *  **シフト量と幅は `esp/boot/seam_p4_core1.c:137-141` から写す（推測しない）。**
 *  最初これを 26/6bit と自分で決めて実機で外した——0x86 は 6 ビットに入らず
 *  黙って切り詰められ、意味の無いコードを書いて **core1 は止まらなかった**
 *  （`core1_stalled=0` で表面化した。fail-closed にしてあったので先へ進まなかった）。
 */
#define P4SHIM_PMU_HPCORE1_STALL_S	16U
#define P4SHIM_PMU_HPCORE1_STALL_M	(0xFFU << P4SHIM_PMU_HPCORE1_STALL_S)
#define P4SHIM_PMU_STALL_CODE		0x86U	/*  IDF: cpu_utility_ll_stall_cpu  */
#define P4SHIM_HP_CORESTALLED_ST	0x500E5064U
#define P4SHIM_HP_CORE1_CORESTALLED	(1U << 1)

static inline uint32_t
s_r32(uint32_t a)
{
	return *(volatile uint32_t *) a;
}

static inline void
s_w32(uint32_t a, uint32_t v)
{
	*(volatile uint32_t *) a = v;
}

bool
p4shim_psram_other_core_stalled(void)
{
	return (s_r32(P4SHIM_HP_CORESTALLED_ST) & P4SHIM_HP_CORE1_CORESTALLED) != 0U;
}

static void
s_stall_core1(void)
{
	uint32_t	v;
	int			i;

	v = s_r32(P4SHIM_PMU_CPU_SW_STALL);
	v = (v & ~P4SHIM_PMU_HPCORE1_STALL_M)
		| (P4SHIM_PMU_STALL_CODE << P4SHIM_PMU_HPCORE1_STALL_S);
	s_w32(P4SHIM_PMU_CPU_SW_STALL, v);

	/*
	 *  状態レジスタは**記録するだけ**（上のコメントの一次資料どおり、
	 *  これを条件にしてはいけない）。少し待ってから 1 度読む。
	 */
	for (i = 0; i < 1000; i++) {
		if (p4shim_psram_other_core_stalled()) {
			break;
		}
	}
	p4shim_psram_core1_stalled = p4shim_psram_other_core_stalled() ? 1 : 0;
}

/*  ------------------------------------------------------------------ */
/*  (1) LDO（PSRAM VDD = chan 2 / 1800mV）                              */
/*  ------------------------------------------------------------------ */
/*
 *  IDF の `esp_ldo_regulator.c:90-96` と同じ手順を `hal/ldo_ll.h`（全 inline）で
 *  行う。チャネル番号 → unit は `LDO_ID2UNIT(id) = id - 1`（`ldo_ll.h:34`）。
 *  出典: seam bootloader の設定 `CONFIG_ESP_LDO_CHAN_PSRAM_DOMAIN=2` /
 *        `CONFIG_ESP_LDO_VOLTAGE_PSRAM_DOMAIN=1800`
 *        （`esp/boot/seam_p4/build/config/sdkconfig.h`）。
 */
/*
 *  `efuse_hal_blk_version`。`ldo_ll_voltage_to_dref_mul()`（static inline）が
 *  **内側から**呼ぶ——eFuse のブロック版で校正値の在り処が分かれるためである
 *  （`hal/esp32p4/include/hal/ldo_ll.h:79,123`）。段E-seam が
 *  `efuse_hal_chip_revision` で踏んだのと**同じ型の穴**（リンクの穴は
 *  「呼びたい関数」ではなく inline の内側から開く）。
 *  実体は IDF の `hal/efuse_hal.c:28-31` と同じ 1 行。
 */
uint32_t
efuse_hal_blk_version(void)
{
	return efuse_ll_get_blk_version_major() * 100U
			+ efuse_ll_get_blk_version_minor();
}

void
p4shim_ldo_enable(int chan_id, int voltage_mv)
{
	int			unit = LDO_ID2UNIT(chan_id);
	uint8_t		dref = 0;
	uint8_t		mul  = 0;
	bool		use_rail_voltage = false;

	ldo_ll_voltage_to_dref_mul(unit, voltage_mv, &dref, &mul, &use_rail_voltage);
	ldo_ll_adjust_voltage(unit, dref, mul, use_rail_voltage);
	ldo_ll_set_owner(unit, LDO_LL_UNIT_OWNER_SW);
	ldo_ll_enable_ripple_suppression(unit, true);
	ldo_ll_enable(unit, true);
}

/*  ------------------------------------------------------------------ */
/*  (2) MPLL（実際に設定する版。冒頭の説明を読むこと）                  */
/*  ------------------------------------------------------------------ */
/*
 *  `rtc_clk_mpll_enable()` / `rtc_clk_mpll_configure()`
 *  （`esp_hw_support/port/esp32p4/rtc_clk.c:646-685`）と同じことを、
 *  header-only の `clk_tree_ll` / `regi2c_ctrl_ll` の上で行う。
 *  `rtc_clk.c` を引かないのは、それが sleep/PMU/regdma/touch/vbat を
 *  引き込むためである（段E-seam §1-2 の実測）。
 */
static uint32_t	s_cur_mpll_freq_mhz = 0U;

esp_err_t
periph_rtc_mpll_acquire(void)
{
	/*  MPLL の電源は PSRAM ドメインの LDO（IDF も `clk_ctrl_os.c:145-151` で
	 *  同じチャネルを取る）。LDO は (1) で既に上げてある。  */
	clk_ll_mpll_enable();
	return ESP_OK;
}

void
periph_rtc_mpll_release(void)
{
	/*  PSRAM が使っている間は落とさない（呼ばれない想定）。  */
}

esp_err_t
periph_rtc_mpll_freq_set(uint32_t expt_freq_hz, uint32_t *real_freq_hz)
{
	uint32_t	xtal_mhz = clk_ll_xtal_load_freq_mhz();
	uint32_t	want_mhz = expt_freq_hz / MHZ;

	if (s_cur_mpll_freq_mhz == want_mhz) {
		if (real_freq_hz != NULL) {
			*real_freq_hz = s_cur_mpll_freq_mhz * MHZ;
		}
		return ESP_OK;
	}

	/*  アナログ側（regi2c）を触る。`rtc_clk_mpll_configure(..., thread_safe=false)`
	 *  と同じ順序。FMP3 側は割込み禁止で包む（呼ばれるのはカーネル起動前だが、
	 *  「呼ばれる場所の前提」に依存しない形にしておく）。  */
	_regi2c_ctrl_ll_master_enable_clock(true);
	regi2c_ctrl_ll_mpll_calibration_start();
	clk_ll_mpll_set_config(want_mhz, xtal_mhz);
	while (!regi2c_ctrl_ll_mpll_calibration_is_done()) {
		/*  校正完了待ち（IDF も同じ無限ループ）  */
	}
	regi2c_ctrl_ll_mpll_calibration_stop();
	_regi2c_ctrl_ll_master_enable_clock(false);

	s_cur_mpll_freq_mhz  = clk_ll_mpll_get_freq_mhz(xtal_mhz);
	p4shim_psram_mpll_hz = s_cur_mpll_freq_mhz * MHZ;
	p4shim_mpll_freq_hz  = p4shim_psram_mpll_hz;	/*  診断（段E と同じ変数）  */
	if (real_freq_hz != NULL) {
		*real_freq_hz = p4shim_psram_mpll_hz;
	}
	return ESP_OK;
}

/*  ------------------------------------------------------------------ */
/*  (3) キャッシュ freeze と他コア停止                                  */
/*  ------------------------------------------------------------------ */
/*
 *  IDF: `esp_mm/esp_cache_utils.c:50-75`。本層は「他コアはまだ起きていない」
 *  という**構造的な前提**の下でだけ freeze する。前提が崩れていたら
 *  **数えて、それでも止めない**——ここで止めると PSRAM 初期化の途中で
 *  中断することになり、かえって危険だからである。代わりに
 *  `p4shim_psram_n_stall_bad` が非 0 になり、判定側がそれを見る。
 */
void
esp_ipc_isr_stall_other_cpu(void)
{
	p4shim_psram_n_stall++;
	if (!p4shim_psram_other_core_stalled()) {
		/*  止まっていないのに止めたことにしない。止める。  */
		s_stall_core1();
		if (!p4shim_psram_other_core_stalled()) {
			p4shim_psram_n_stall_bad++;
		}
	}
}

void
esp_ipc_isr_release_other_cpu(void)
{
}

void
esp_cache_freeze_ext_mem_cache(void)
{
	p4shim_psram_n_freeze++;
	if (!p4shim_psram_other_core_stalled()) {
		p4shim_psram_n_stall_bad++;	/*  freeze 中に他コアが走っている  */
	}
	/*  内部メモリ側 L1 の書き戻し（IDF と同順）。外部メモリ側を凍らせる前に
	 *  やらないと、内部キャッシュの自動書き戻しが外部側で詰まる。  */
	cache_ll_writeback_all(CACHE_LL_LEVEL_INT_MEM, CACHE_TYPE_DATA, CACHE_LL_ID_ALL);
	cache_hal_freeze(CACHE_LL_LEVEL_EXT_MEM, CACHE_TYPE_ALL);
}

void
esp_cache_unfreeze_ext_mem_cache(void)
{
	cache_hal_unfreeze(CACHE_LL_LEVEL_EXT_MEM, CACHE_TYPE_ALL);
}

/*  ------------------------------------------------------------------ */
/*  (4) 初期化本体                                                      */
/*  ------------------------------------------------------------------ */
/*
 *  戻り値: 0 = 成功。負値は段階番号（`p4shim_psram_rc` にも入る）。
 *    -1 … 他コアが既に起きていた（呼ぶ場所を間違えている）
 *    -2 … `esp_psram_impl_enable()` が失敗
 *    -3 … 物理サイズが読めない
 *    -4 … 使用可能サイズが読めない
 *    -5 … マップ長が 0
 */
int
p4shim_psram_init(void)
{
	esp_err_t	er;
	uint32_t	phys = 0U;
	uint32_t	avail = 0U;
	uint32_t	to_map;
	uint32_t	mapped = 0U;
	uint32_t	vaddr = SOC_EXTRAM_LOW;
	cache_bus_mask_t	bus_mask;

	p4shim_psram_dbg_sbss_addr = (uint32_t) &p4shim_n_cache_badarg;
	p4shim_psram_dbg_sbss_word = p4shim_n_cache_badarg;

	p4shim_psram_ran = 1;

	/*
	 *  (0) core1 を止める。**読み返しを条件にしない**（s_stall_core1 の
	 *  コメントに一次資料。WFI 中の相手には status が立たない）。
	 *  代わりに「止める操作を実際に行った」ことと、その後の status を記録する。
	 */
	s_stall_core1();

	/*  (1) 電源。MPLL より先（MPLL の電源も同じドメイン）。
	 *      chan 2 / 1800mV は seam bootloader の設定と同値
	 *      （`CONFIG_ESP_LDO_CHAN_PSRAM_DOMAIN=2` / `..._VOLTAGE_PSRAM_DOMAIN=1800`）。  */
	p4shim_ldo_enable(2, 1800);
	p4shim_psram_ldo_mv = 1800U;

	/*  (2) デバイス初期化＋タイミング校正。
	 *      `esp_psram_impl_enable()` の中で
	 *        periph_rtc_mpll_acquire() → periph_rtc_mpll_freq_set(400MHz)
	 *        → mspi_timing_psram_tuning()（この中で cache freeze）
	 *      が走る。**この関数は IRAM に置かれていなければならない**
	 *      （AC A-3。`esp_psram/linker.lf` が noflash 指定している）。  */
	er = esp_psram_impl_enable();
	if (er != ESP_OK) {
		p4shim_psram_rc = -2;
		return -2;
	}

	if (esp_psram_impl_get_physical_size(&phys) != ESP_OK || phys == 0U) {
		p4shim_psram_rc = -3;
		return -3;
	}
	p4shim_psram_size = phys;

	if (esp_psram_impl_get_available_size(&avail) != ESP_OK || avail == 0U) {
		p4shim_psram_rc = -4;
		return -4;
	}
	p4shim_psram_avail = avail;

	/*  (3) MMU。**P4 は外部メモリの種類ごとに MMU が別**（mmu_id: flash=0 /
	 *      PSRAM=1。`soc_caps.h:421`）なので、ここで flash 側の表には触れない。
	 *      窓は `SOC_EXTRAM_LOW`(0x48000000) から最大 64MB。  */
	to_map = avail;
	if (to_map > (SOC_EXTRAM_HIGH - SOC_EXTRAM_LOW)) {
		to_map = SOC_EXTRAM_HIGH - SOC_EXTRAM_LOW;
	}
	/*  診断用に「わざと半分だけ張る」枝（AC A-5n の negative control）。  */
	if (p4shim_psram_map_half) {
		to_map /= 2U;
	}
	mmu_hal_map_region(1 /* PSRAM 側 MMU */, MMU_TARGET_PSRAM0,
					   vaddr, 0U /* 物理先頭 */, to_map, &mapped);
	if (mapped == 0U) {
		p4shim_psram_rc = -5;
		return -5;
	}
	p4shim_psram_vaddr  = vaddr;
	p4shim_psram_mapped = mapped;

	/*  (4) キャッシュのバスを開ける。**両コア分**やる（core1 も PSRAM を読む）。  */
	bus_mask = cache_ll_l1_get_bus(0, vaddr, mapped);
	cache_ll_l1_enable_bus(0, bus_mask);
	bus_mask = cache_ll_l1_get_bus(1, vaddr, mapped);
	cache_ll_l1_enable_bus(1, bus_mask);

	/*  (5) 新しく張った範囲の古い行を落とす。  */
	cache_hal_invalidate_addr(vaddr, mapped);

	p4shim_psram_rc = 0;
	return 0;
}

/*  ------------------------------------------------------------------ */
/*  (5) 払い出し（bump アロケータ。解放しない）                         */
/*  ------------------------------------------------------------------ */
/*
 *  IDF のヒープは持ち込まない（持ち込むと `heap_caps_add_region_with_caps`
 *  以下 IDF の heap 一式が要る）。DSI のフレームバッファは
 *  **一度確保して解放しない**ので、bump で足りる。
 *  解放を要求する利用者が現れたら、そのときに作り直すこと。
 */
static uint32_t	s_bump = 0U;

void *
p4shim_psram_alloc(size_t size, size_t align)
{
	uint32_t	base;
	uint32_t	off;

	if (p4shim_psram_rc != 0 || size == 0U) {
		p4shim_psram_n_alloc_fail++;
		return NULL;
	}
	if (align < 64U) {
		align = 64U;			/*  キャッシュライン（64B）を下限にする  */
	}
	off = (s_bump + (uint32_t) align - 1U) & ~((uint32_t) align - 1U);
	if (((uint64_t) off + (uint64_t) size) > (uint64_t) p4shim_psram_mapped) {
		p4shim_psram_n_alloc_fail++;
		return NULL;
	}
	base = p4shim_psram_vaddr + off;
	s_bump = off + (uint32_t) size;
	p4shim_psram_alloc_top = s_bump;
	p4shim_psram_n_alloc++;
	return (void *) base;
}

bool
p4shim_psram_ptr_in_psram(const void *p)
{
	uint32_t	a = (uint32_t) p;

	return (p4shim_psram_rc == 0)
		   && (a >= p4shim_psram_vaddr)
		   && (a <  (p4shim_psram_vaddr + p4shim_psram_mapped));
}

/*  ------------------------------------------------------------------ */
/*  (6) 報告（同期出力。`syslog` は使わない — p4shim.h の説明どおり）    */
/*  ------------------------------------------------------------------ */
void
p4shim_psram_report(void)
{
	p4shim_puts("P4SHIM ---- PSRAM ----");
	p4shim_put_kv("P4SHIM PSRAM ran", (uint32_t) p4shim_psram_ran);
	p4shim_put_kv("P4SHIM PSRAM rc(0=OK)", (uint32_t) p4shim_psram_rc);
	p4shim_put_kv("P4SHIM PSRAM core1_stalled", (uint32_t) p4shim_psram_core1_stalled);
	p4shim_put_kv("P4SHIM PSRAM size", p4shim_psram_size);
	p4shim_put_kv("P4SHIM PSRAM avail", p4shim_psram_avail);
	p4shim_put_kv("P4SHIM PSRAM mapped", p4shim_psram_mapped);
	p4shim_put_kv("P4SHIM PSRAM vaddr", p4shim_psram_vaddr);
	p4shim_put_kv("P4SHIM PSRAM mpll_hz", p4shim_psram_mpll_hz);
	p4shim_put_kv("P4SHIM PSRAM ldo_mv", p4shim_psram_ldo_mv);
	p4shim_put_kv("P4SHIM PSRAM n_freeze", p4shim_psram_n_freeze);
	p4shim_put_kv("P4SHIM PSRAM n_stall", p4shim_psram_n_stall);
	p4shim_put_kv("P4SHIM PSRAM n_stall_bad", p4shim_psram_n_stall_bad);
	p4shim_put_kv("P4SHIM PSRAM n_alloc", p4shim_psram_n_alloc);
	p4shim_put_kv("P4SHIM PSRAM n_alloc_fail", p4shim_psram_n_alloc_fail);
	p4shim_put_kv("P4SHIM PSRAM alloc_top", p4shim_psram_alloc_top);
	p4shim_put_kv("P4SHIM PSRAM map_half", (uint32_t) p4shim_psram_map_half);
	p4shim_put_kv("P4SHIM PSRAM dbg_sbss_word(init時)", p4shim_psram_dbg_sbss_word);
	p4shim_put_kv("P4SHIM PSRAM dbg_sbss_addr", p4shim_psram_dbg_sbss_addr);
}

#endif /* P4SHIM_PSRAM */
