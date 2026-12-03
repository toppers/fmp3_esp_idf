/*
 *  Tab5 sample1 デモ：自動再起動とウォッチドッグ。説明は demo_restart.h。
 *
 *  レジスタは ESP-IDF v5.5.4 の
 *    components/soc/esp32p4/register/hw_ver1/soc/lp_wdt_reg.h（hw_ver3 も同値）
 *    components/soc/esp32p4/register/hw_ver1/soc/lp_system_reg.h（LP_STORE6）
 *    components/soc/esp32p4/register/hw_ver1/soc/reg_base.h（DR_REG_LPAON_BASE）
 *    components/hal/esp32p4/include/hal/lpwdt_ll.h（鍵と stage0 の hold の扱い）
 *  から値を写した（IDF のヘッダ群を FMP3 の翻訳単位へ持ち込まないため）。
 *  IDF の LP_STORE6 は「リセット理由のヒント」に使われる（esp_system の
 *  reset_reason.c）。本デモは IDF の esp_system を使わないので衝突しない。
 */
#include <kernel.h>
#include <sil.h>
#include "demo_restart.h"

#define DR_REG_LPAON_BASE		0x50110000U
#define LP_STORE6_REG			(DR_REG_LPAON_BASE + 0x44U)
#define LP_WDT_BASE				(DR_REG_LPAON_BASE + 0x6000U)
#define LP_WDT_CONFIG0_REG		(LP_WDT_BASE + 0x0U)
#define LP_WDT_CONFIG1_REG		(LP_WDT_BASE + 0x4U)	/* stage0 の hold */
#define LP_WDT_FEED_REG			(LP_WDT_BASE + 0x14U)
#define LP_WDT_WPROTECT_REG		(LP_WDT_BASE + 0x18U)
#define LP_WDT_WKEY				0x50D83AA1U

#define LP_WDT_EN				(1U << 31)
#define LP_WDT_STG0_S			28
#define LP_WDT_STG_RESET_SYSTEM	3U
#define LP_WDT_SYS_RESET_LEN_S	13
#define LP_WDT_CPU_RESET_LEN_S	16
#define LP_WDT_FEED				(1U << 31)

#define RC_SLOW_HZ				136000U		/* SOC_CLK_RC_SLOW_FREQ_APPROX */

#define DEMO_RESTART_MAGIC		0x44454D4FU	/* "DEMO" */

/* ROM（esp32p4.rom.ld: rtc_get_reset_reason = 0x4fc00018） */
#define ROM_RTC_GET_RESET_REASON	((int (*)(int)) 0x4fc00018U)

void
demo_wdt_start(uint32_t timeout_ms)
{
	uint32_t	ticks = (uint32_t) (((uint64_t) timeout_ms * RC_SLOW_HZ) / 1000U);

	sil_wrw_mem((void *) LP_WDT_WPROTECT_REG, LP_WDT_WKEY);
	sil_wrw_mem((void *) LP_WDT_CONFIG0_REG, 0U);			/* いったん止める */
	/*
	 *  stage0 の hold は lpwdt_ll_config_stage() と同じく 1 ビット右へずらして
	 *  書く（eFuse の WDT_DELAY_SEL=0 を仮定。実際の timeout は実機で測る）。
	 */
	sil_wrw_mem((void *) LP_WDT_CONFIG1_REG, ticks >> 1);
	sil_wrw_mem((void *) LP_WDT_FEED_REG, LP_WDT_FEED);
	sil_wrw_mem((void *) LP_WDT_CONFIG0_REG,
				LP_WDT_EN
				| (LP_WDT_STG_RESET_SYSTEM << LP_WDT_STG0_S)
				| (7U << LP_WDT_SYS_RESET_LEN_S)
				| (7U << LP_WDT_CPU_RESET_LEN_S));
	sil_wrw_mem((void *) LP_WDT_WPROTECT_REG, 0U);
}

void
demo_wdt_feed(void)
{
	sil_wrw_mem((void *) LP_WDT_WPROTECT_REG, LP_WDT_WKEY);
	sil_wrw_mem((void *) LP_WDT_FEED_REG, LP_WDT_FEED);
	sil_wrw_mem((void *) LP_WDT_WPROTECT_REG, 0U);
}

static char	reason_buf[40];

const char *
demo_reset_reason_str(void)
{
	static bool	done;
	static const char	*s;
	int			reason;
	uint32_t	hint;
	const char	*hex = "0123456789abcdef";

	if (done) {
		return s;
	}
	done = true;
	reason = ROM_RTC_GET_RESET_REASON(0);
	hint = sil_rew_mem((void *) LP_STORE6_REG);
	sil_wrw_mem((void *) LP_STORE6_REG, 0U);

	if (reason == 0x01) {
		s = "Start: power-on";
	}
	else if (hint == DEMO_RESTART_MAGIC) {
		s = "Restarted after the sample program ended";
	}
	else if (reason == 0x09 || reason == 0x0D || reason == 0x10) {
		s = "Restarted by the watchdog";
	}
	else {
		/* "Start: reset reason 0xNN" */
		const char	*p = "Start: reset reason 0x";
		int			i = 0;
		while (*p != '\0') {
			reason_buf[i++] = *p++;
		}
		reason_buf[i++] = hex[(reason >> 4) & 0xF];
		reason_buf[i++] = hex[reason & 0xF];
		reason_buf[i] = '\0';
		s = reason_buf;
	}
	return s;
}

/*
 *  終了フック（target 層の weak 定義を置き換える）
 *
 *  ext_ker() のあと各コアの target_exit() から呼ばれる。画面に触るのは
 *  hart 0（PRC1＝表示タスクのコア）だけ。他のコアは何もせず待つ。
 *  リセットは RWDT が行う（表示タスクが止まったので餌が途絶える）。
 */
void
software_term_hook(void)
{
	uint32_t	hartid;

	__asm__ volatile("csrr %0, mhartid" : "=r"(hartid));
	if (hartid == 0U) {
		kbd_enabled = false;
		sil_wrw_mem((void *) LP_STORE6_REG, DEMO_RESTART_MAGIC);
		demo_show_restart_message();
	}
	for (;;) {
		/* RWDT のリセットを待つ */
	}
}
