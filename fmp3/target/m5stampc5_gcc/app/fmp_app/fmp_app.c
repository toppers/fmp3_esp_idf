/*
 *  ESP32-C5 FMP3 移植 / 段1-2: 周期タスク（seam の hello 用アプリ）
 *
 *  出典: fmp3/target/m5nanoc6_gcc/app/fmp_app/fmp_app.c（C6 段2-4。元は
 *  fmp3/target/m5stamp_esp32p4_gcc/tools/fmp_app/fmp_app.c）の複製。
 *  差分: C6 の seam_c6_clk（段4 の CPU 昇圧結果の syslog 行と A1_C6_SEAM ガード）は
 *  段1 では持ち込まない（段2/段4 で seam_c5_* を作るときに足す）。
 *  起動直後に PCR_SYSCLK_CONF / PCR_CPU_FREQ_CONF を読んで 1 行出す（段2 で
 *  「bootloader が 80 MHz = PLL_F240M/3 で渡す」（未確認）を確定する証拠。
 *  読み出し専用で書換えは行わない。番地は esp32c5.h、C5 の pcr_reg.h で
 *  0x60096110 / 0x60096118 を確認済み。soc_clk_sel は [17:16]、cpu_div_num は
 *  [7:0]）。各 tick 行の "hrt=... us delta=... us" は fch_hrt() の板上差分
 *  （C6 段3 の教訓: host 側のポーリング量子化に頼らない周期測定）。
 */
#include "fmp_app.h"
#include <sil.h>
#include "esp32c5.h"

void
tick_task(EXINF exinf)
{
	int_t    n = 0;
	ID       prcid;
	uint32_t sysclk_conf, cpu_freq_conf;
	HRTCNT   hrt_now, hrt_prev = 0, hrt_delta;

	(void) get_pid(&prcid);

	/*
	 *  PCR 読出し（D1 の証拠。書換えは行わない）。
	 */
	sysclk_conf   = sil_rew_mem((const uint32_t *) ESP32C5_PCR_SYSCLK_CONF);
	cpu_freq_conf = sil_rew_mem((const uint32_t *) ESP32C5_PCR_CPU_FREQ_CONF);
	syslog(LOG_NOTICE, "pcr sysclk_conf=0x%08x cpu_freq_conf=0x%08x",
	       (uint_t) sysclk_conf, (uint_t) cpu_freq_conf);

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
