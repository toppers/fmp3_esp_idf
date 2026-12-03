/*
 *  CPU クロック実測 probe（本体）
 *
 *  W-1（AC: 非公開作業記録/20260805-w1n3-preflight/AC.md の 2 節）。
 *
 *  出力規約（ホスト側の集計器がこの行だけ拾う）:
 *      CLK reg  <名前>=0x%08x            … M-a の生値
 *      CLK dec  <名前>=%d                … M-a の解読結果
 *      CLK tcyc TCYC_PER_HRT=%d          … コンパイル時の仮定
 *      CLK cc   n=%d ccount=0x%08x       … M-b の標本（ホストが壁時計を付ける）
 *      CLK end
 *
 *  M-b は「CCOUNT 差 ÷ ホストの実時間差」で測る。この probe は実時間を
 *  知らないので**周波数を自分では計算しない**——計算するとその瞬間に
 *  TCYC_PER_HRT（＝疑っている当のもの）へ依存する。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>
#include "target_timer.h"		/*  TCYC_PER_HRT（＝疑っている当のもの）  */
#include "clkprobe.h"

/*
 *  M-a のレジスタ（チップで違う）。
 *  S3  : SYSTEM_CPU_PER_CONF 0x600C0010 / SYSTEM_SYSCLK_CONF 0x600C0060
 *        （esp/wifi/hal_src/periph_ctrl.c が書く 2 本と同一）
 *  LX6 : DPORT_CPU_PER_CONF 0x3FF0003C / RTC_CNTL_CLK_CONF 0x3FF48070
 *        （esp-idf の dport_reg.h:154 / rtc_cntl_reg.h:863 で裏取り）
 *  LX6 は解読規則が S3 と違うため、本 probe は**生値を出すだけ**にして
 *  解読は行わない（誤った解読を判定に混ぜない）。LX6 の判定は M-b で行う。
 */
#ifdef TOPPERS_ESP32S3
#define REG_CPU_PER		((void *)(uintptr_t) 0x600C0010U)
#define REG_SYSCLK		((void *)(uintptr_t) 0x600C0060U)
#else
#define REG_CPU_PER		((void *)(uintptr_t) 0x3FF0003CU)
#define REG_SYSCLK		((void *)(uintptr_t) 0x3FF48070U)
#endif

static uint32_t
read_ccount(void)
{
	uint32_t	c;

	Asm("rsr.ccount %0" : "=a"(c));
	return(c);
}

void
task1(EXINF exinf)
{
	uint32_t	cpu_per, sysclk;
	uint_t		i;

	(void) exinf;

	syslog_0(LOG_NOTICE, "CLK probe start");

	/*  ---- M-a: レジスタ直読（設定値） ----  */
	cpu_per = sil_rew_mem(REG_CPU_PER);
	sysclk  = sil_rew_mem(REG_SYSCLK);
	syslog_1(LOG_NOTICE, "CLK reg  cpu_per=0x%08x", cpu_per);
	syslog_1(LOG_NOTICE, "CLK reg  sysclk =0x%08x", sysclk);

#ifdef TOPPERS_ESP32S3
	/*
	 *  S3 の解読（periph_ctrl.c:588-600 が書く向きと同じ規則）:
	 *    CPU_PER_CONF: bit2 = PLL_FREQ_SEL（1=480MHz PLL）、[1:0] = CPUPERIOD_SEL
	 *                  → PLL 選択時 0/1/2 = 80/160/240MHz
	 *    SYSCLK_CONF : [11:10] = SOC_CLK_SEL（1=PLL）、[9:0] = PRE_DIV_CNT
	 *  SOC_CLK_SEL != 1 なら CPU は PLL ではない（XTAL 系）＝別の式になる。
	 */
	syslog_1(LOG_NOTICE, "CLK dec  pll_freq_sel=%d", (int_t)((cpu_per >> 2) & 1U));
	syslog_1(LOG_NOTICE, "CLK dec  cpuperiod_sel=%d", (int_t)(cpu_per & 3U));
	syslog_1(LOG_NOTICE, "CLK dec  soc_clk_sel=%d", (int_t)((sysclk >> 10) & 3U));
	syslog_1(LOG_NOTICE, "CLK dec  pre_div_cnt=%d", (int_t)(sysclk & 0x3FFU));
	/*  PLL 選択時のみ意味を持つ換算（そうでなければ -1 を出す）  */
	if (((sysclk >> 10) & 3U) == 1U) {
		syslog_1(LOG_NOTICE, "CLK dec  mhz_from_reg=%d",
				 (int_t)(80U * ((cpu_per & 3U) + 1U)));
	}
	else {
		syslog_1(LOG_NOTICE, "CLK dec  mhz_from_reg=%d", (int_t) -1);
	}
#else
	syslog_0(LOG_NOTICE, "CLK dec  (LX6: 生値のみ。解読は行わない)");
#endif

	/*  コンパイル時の仮定（＝疑っている当のもの）  */
	syslog_1(LOG_NOTICE, "CLK tcyc TCYC_PER_HRT=%d", (int_t) TCYC_PER_HRT);

	/*  ---- M-b: 生 CCOUNT を周期的に出す（周波数は計算しない） ----  */
	for (i = 0U; i < (uint_t) CLKPROBE_SAMPLES; i++) {
		syslog_2(LOG_NOTICE, "CLK cc   n=%d ccount=0x%08x",
				 (int_t) i, read_ccount());
		(void) dly_tsk((RELTIM) CLKPROBE_MS * 1000U);
	}

	syslog_0(LOG_NOTICE, "CLK end");
	(void) slp_tsk();
}
