/*
 *  Cardputer ADV デモ（ESP32-S3）：自動再起動とウォッチドッグ。説明は demo_restart_s3.h。
 *
 *  値は ESP-IDF v5.5.4 から写した（IDF のヘッダ群を FMP3 の翻訳単位へ持ち込まないため）:
 *    components/soc/esp32s3/register/soc/rtc_cntl_reg.h（WDTCONFIG0 +0x98 ほか，STORE6 +0xC8）
 *    components/hal/esp32s3/include/hal/rwdt_ll.h（鍵 0x50D83AA1，stage0 の hold は 1 ビット右へ）
 *    components/soc/esp32s3/include/soc/reset_reasons.h（0x01 / 0x09 / 0x0D / 0x10）
 *    components/soc/esp32s3/include/soc/clk_tree_defs.h（RC_SLOW 約 136 kHz）
 *    components/esp_rom/esp32s3/ld/esp32s3.rom.ld（rtc_get_reset_reason = 0x4000057c）
 *  STORE1 は Wi-Fi シムが使うので触らない（本デモは Wi-Fi を持たないが念のため）。
 */
#include <kernel.h>
#include <sil.h>
#include <stdbool.h>
#include "demo_restart_s3.h"

#define RTC_CNTL_BASE			0x60008000U
#define RTC_CNTL_WDTCONFIG0		(RTC_CNTL_BASE + 0x98U)
#define RTC_CNTL_WDTCONFIG1		(RTC_CNTL_BASE + 0x9CU)
#define RTC_CNTL_WDTFEED		(RTC_CNTL_BASE + 0xACU)
#define RTC_CNTL_WDTWPROTECT	(RTC_CNTL_BASE + 0xB0U)
#define RTC_CNTL_STORE6			(RTC_CNTL_BASE + 0xC8U)
#define RWDT_WKEY				0x50D83AA1U

#define RWDT_EN					(1U << 31)
#define RWDT_STG0_S				28
#define RWDT_STG_RESET_SYSTEM	3U
#define RWDT_SYS_RESET_LEN_S	13
#define RWDT_CPU_RESET_LEN_S	16
#define RWDT_FEED				(1U << 31)
#define RC_SLOW_HZ				136000U

/* GPIO38＝バックライト（M5GFX.cpp の Cardputer/ADV 判定部）。OUT1 の bit6 */
#define GPIO_OUT1_W1TC			(0x60004000U + 0x18U)
#define BL_GPIO_BIT				(1U << (38 - 32))

#define DEMO_RESTART_MAGIC		0x44454D4FU	/* "DEMO" */
#define ROM_RTC_GET_RESET_REASON	((int (*)(int)) 0x4000057cU)

void
demo_wdt_start(uint32_t timeout_ms)
{
	uint32_t	ticks = (uint32_t) (((uint64_t) timeout_ms * RC_SLOW_HZ) / 1000U);

	sil_wrw_mem((void *) RTC_CNTL_WDTWPROTECT, RWDT_WKEY);
	sil_wrw_mem((void *) RTC_CNTL_WDTCONFIG0, 0U);
	sil_wrw_mem((void *) RTC_CNTL_WDTCONFIG1, ticks >> 1);
	sil_wrw_mem((void *) RTC_CNTL_WDTFEED, RWDT_FEED);
	sil_wrw_mem((void *) RTC_CNTL_WDTCONFIG0,
				RWDT_EN
				| (RWDT_STG_RESET_SYSTEM << RWDT_STG0_S)
				| (7U << RWDT_SYS_RESET_LEN_S)
				| (7U << RWDT_CPU_RESET_LEN_S));
	sil_wrw_mem((void *) RTC_CNTL_WDTWPROTECT, 0U);
}

void
demo_wdt_feed(void)
{
	sil_wrw_mem((void *) RTC_CNTL_WDTWPROTECT, RWDT_WKEY);
	sil_wrw_mem((void *) RTC_CNTL_WDTFEED, RWDT_FEED);
	sil_wrw_mem((void *) RTC_CNTL_WDTWPROTECT, 0U);
}

static char	reason_buf[40];

const char *
demo_reset_reason_str(void)
{
	static bool			done;
	static const char	*s;
	int			reason;
	uint32_t	hint;
	const char	*hex = "0123456789abcdef";

	if (done) {
		return s;
	}
	done = true;
	reason = ROM_RTC_GET_RESET_REASON(0);
	hint = sil_rew_mem((void *) RTC_CNTL_STORE6);
	sil_wrw_mem((void *) RTC_CNTL_STORE6, 0U);

	if (reason == 0x01) {
		s = "Start: power-on";
	}
	else if (hint == DEMO_RESTART_MAGIC) {
		s = "Restarted: program ended";
	}
	else if (reason == 0x09 || reason == 0x0D || reason == 0x10) {
		s = "Restarted by the watchdog";
	}
	else {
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
 *  終了フック（target 層の weak を置き換える）
 *
 *  ext_ker() のあと各コアの target_exit() から呼ばれる。コア 0（PRID が 0xABAB でない方。
 *  S3 はコア 1 が 0xABAB）だけが印を書いてバックライトを消す。M5GFX には触らない
 *  （2 コアで他コアの描画中に入っても再入しない）。リセットは RWDT が行う。
 */
void
software_term_hook(void)
{
	uint32_t	prid;

	__asm__ volatile("rsr.prid %0" : "=r"(prid));
	if ((prid & 0xFFFFU) != 0xABABU) {
		sil_wrw_mem((void *) RTC_CNTL_STORE6, DEMO_RESTART_MAGIC);
		sil_wrw_mem((void *) GPIO_OUT1_W1TC, BL_GPIO_BIT);
	}
	for (;;) {
		/* RWDT のリセットを待つ */
	}
}
