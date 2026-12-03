/*
 *  ESP32-C3 FMP3 移植 / seam 段2: 周期タスク
 *
 *  出典: fmp3/target/m5stamp_esp32p4_gcc/tools/fmp_app/fmp_app.c（P4 版）の
 *  複製。P4 版との差分は起動直後の PCR 読み出し syslog 行 1 本のみ
 *  （実装計画 非公開作業記録/20260913-c6-fmp3-wifi-plan/PLAN-stage2-impl.md Task 3
 *  Step 4「起動直後に PCR を読んで CPU クロックの実測を 1 行出す（D1 の証拠）」）。
 *
 *  PCR_SYSCLK_CONF / PCR_CPU_FREQ_CONF はいずれもグローバル定数の CPU
 *  クロック根拠（fmp3/arch/riscv_gcc/esp32c3/esp32c3.h 参照。実機診断済みの
 *  読み出し専用アドレスで、書換えは行わない）。値は
 *    PCR_SYSCLK_CONF   = 0x60096110（本ファイルは 0x60096000+0x110）
 *    PCR_CPU_FREQ_CONF = 0x60096118（本ファイルは 0x60096000+0x118）
 *  と一致する（esp-idf/components/soc/esp32c3/register/soc/pcr_reg.h:1599,1667）。
 *  起動時点でこれらのレジスタが実際にどう設定されているかを実機ログへ
 *  残すのが目的（seam では esp_clk_init() 相当を行う主体が居らず、bootloader
 *  が残した値のままカーネルが動くため、想定と食い違えば cold-boot 由来の
 *  クロック不一致を最初の1行で検出できる）。
 *
 *  段4 Task 1（2026-09-14）追記: 上の "pcr sysclk_conf=..." 行は不変
 *  （AC-1a の 80MHz 対照）。新たに 2 行足した:
 *    - "pcr before=... after=... rc=..."（esp/boot/seam_c3_clk.c が
 *      toppers_start より前に書いた .data 常駐の結果。80MHz ビルドでは
 *      entry.S が呼ばないため rc=0=NOT_RUN のまま、before/after とも 0）。
 *    - 各 tick 行に "hrt=... us delta=... us"（fch_hrt() の板上差分。
 *      host 側のポーリング量子化に頼らない周期測定。
 *      非公開作業記録/20260913-c6-stage3/README.md 8-4 節の教訓）。
 */
#include "fmp_app.h"
#include <sil.h>
#include "esp32c3.h"
/*
 *  seam（段3 で作る）のクロック計器。C6 は esp/boot/seam_c6_clk.c を持つが、
 *  C3 版はまだ無い。ガード名も C3 のものにしてあるので、A1_C3_SEAM が
 *  立つまでこのブロックは丸ごと落ちる。
 */
#ifdef A1_C3_SEAM
#include "seam_c3_clk.h"
#endif /* A1_C3_SEAM */

void
tick_task(EXINF exinf)
{
	int_t    n = 0;
	ID       prcid;
	uint32_t sysclk_conf, cpu_freq_conf;
	HRTCNT   hrt_now, hrt_prev = 0, hrt_delta;

	(void) get_pid(&prcid);

	/*
	 *  クロック設定の読出し（証拠。書換えは行わない）。
	 *
	 *  ★C3 にクロック制御の PCR は無い（PCR は C6 で導入されたブロック）。
	 *  C3 は SYSTEM ベースで、SYSCLK_CONF bit[11:10]=SOC_CLK_SEL（0=XTAL/1=PLL）、
	 *  CPU_PER_CONF bit[1:0]=CPUPERIOD_SEL（PLL 選択時 0=80MHz/1=160MHz）。
	 *  C6 版をそのまま持ってくると ESP32C3_PCR_* という存在しない名前になる。
	 */
	sysclk_conf   = sil_rew_mem((const uint32_t *) ESP32C3_SYSTEM_SYSCLK_CONF);
	cpu_freq_conf = sil_rew_mem((const uint32_t *) ESP32C3_SYSTEM_CPU_PER_CONF);
	syslog(LOG_NOTICE, "clk sysclk_conf=0x%08x cpu_per_conf=0x%08x",
	       (uint_t) sysclk_conf, (uint_t) cpu_freq_conf);

#ifdef A1_C3_SEAM
	/*
	 *  段4 Task 1: seam_c3_clk_set() が entry.S から toppers_start より前に
	 *  書いた before/after（.data 常駐、理由は seam_c3_clk.h 参照）。
	 *  A1_C3_SEAM でガードする理由: g_seam_c3_clk_result / seam_c3_clk.h は
	 *  A1_C3_SEAM=ON のときだけ esp/boot がインクルードパスとソース両方として
	 *  追加される（cmake/a1_c3_stage1.cmake）。非 seam ビルドでは symbol も
	 *  ヘッダも存在しない。
	 */
	syslog(LOG_NOTICE,
	       "pcr before sysclk_conf=0x%08x cpu_freq_conf=0x%08x "
	       "after sysclk_conf=0x%08x cpu_freq_conf=0x%08x rc=%d",
	       (uint_t) g_seam_c3_clk_result.sysclk_conf_before,
	       (uint_t) g_seam_c3_clk_result.cpu_freq_conf_before,
	       (uint_t) g_seam_c3_clk_result.sysclk_conf_after,
	       (uint_t) g_seam_c3_clk_result.cpu_freq_conf_after,
	       (int_t) g_seam_c3_clk_result.rc);
#endif /* A1_C3_SEAM */

	syslog(LOG_NOTICE, "fmp_app: task started on prc%d (exinf=%d)",
	       (int_t) prcid, (int_t) exinf);
	while (true) {
		(void) get_pid(&prcid);
		hrt_now = fch_hrt();
		hrt_delta = (n == 0) ? 0U : (HRTCNT) (hrt_now - hrt_prev);
		syslog(LOG_NOTICE, "tick prc%d #%d hrt=%u us delta=%u us",
		       (int_t) prcid, n, (uint_t) hrt_now, (uint_t) hrt_delta);
		hrt_prev = hrt_now;
		n++;
		dly_tsk(TICK_PERIOD);
	}
}
