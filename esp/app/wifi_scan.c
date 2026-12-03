/*
 *  ⚠ [孤児 / CMake 未対応] classic 全廃(2026-07-20)で本アプリの seam ビルド手段は削除済み。
 *     CMake の wifi バリアントは app=wifi_sta 固定で、本 wifi_scan を選ぶ口が無い（classic は
 *     -A で差替え可だった）。preset 化は統合レビュー B-2/P-2（方針決定待ち）。
 *     復元は branch archive/trb-classic-cfg 参照。
 */
/*
 *  Wi-Fi スキャンデモ（ESP32-S3 / FMP3）
 *
 *  esp_wifi_init → set_mode(STA) → start → scan を実行し、見つかった
 *  APのSSID一覧を表示する（B-2a）。C3先行実装 asp3_esp_idf/apps/wifi_scan を
 *  ベースに、診断コードを除いた最小版。
 */
#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include "wifi_scan.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_shim.h"

static volatile bool_t	scan_done;

static void
wifi_event_handler(void *arg, esp_event_base_t base,
				   int32_t id, void *data)
{
	if (id == WIFI_EVENT_SCAN_DONE) {
		scan_done = true;
	}
}

void
main_task(EXINF exinf)
{
	wifi_init_config_t	cfg = WIFI_INIT_CONFIG_DEFAULT();
	esp_err_t			err;
	uint16_t			n;
	int					i;

	syslog(LOG_NOTICE, "wifi_scan: begin (ESP32-S3 / FMP3)");

	/*  osiシム（ヒープ・時刻源・同期オブジェクトプール）を初期化する。
	 *  esp_wifi_init前に必須（未呼出しだとheap free=0でNO_MEM）。 */
	esp_shim_initialize();
	syslog(LOG_NOTICE, "wifi_scan: shim heap free = %d",
		   (int_t) esp_shim_heap_free_size());

	(void) esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
									  wifi_event_handler, NULL);

	/*  coexアダプタ登録（esp_wifi_init前に必須。libcoexistのcoexist_funcsを
	 *  初期化しないとWiFi PMがNULLメソッド呼出しでクラッシュ/INVALID_ARG）。 */
	esp_shim_coex_adapter_register();

	/*  WiFiモジュールのクロックを有効化する（blobは自身で呼ばないため、
	 *  esp_wifi_init前にここで有効化する）。 */
	extern void wifi_module_enable(void);
	wifi_module_enable();

	/*  SAR系(ADC/PWDET/温度センサ)ペリフェラルの電源初期化。実ESP-IDFでは
	 *  esp_system起動時に無条件に呼ばれるが、本ポートには起動シーケンスが
	 *  無いためここで呼ぶ。未呼出しだとPHY較正が読むアナログ測定レジスタが
	 *  恒久的に0になりbb_init内の較正ループが完了しない
	 *  （esp/debug/JTAG_DEBUG.md 追記6）。 */
	extern void sar_periph_ctrl_init(void);
	sar_periph_ctrl_init();

	/*  BBPLL(480MHz)を電源投入し、さらにシステムクロックをPLL(80MHz)へ切替える。
	 *  ESP32-S3のWiFiベースバンド(BB)較正はPLL由来のファンクショナルクロックを
	 *  要するため必須（JTAG_DEBUG.md 追記13）。esp_wifi_clock_init_pll内で
	 *  BBPLL有効化→SOC_CLK_SEL=PLL→ets_update_cpu_frequency(80)を行う。
	 *  ※software_init_hook(早期)からの呼出しはクラッシュしたため、カーネル起動後の
	 *    ここで実行する（追記14）。 */
#ifdef TOPPERS_ESP_WIFI_SYSCLK_PLL
	{
		extern void esp_wifi_clock_init_pll(void);
		esp_wifi_clock_init_pll();
		syslog(LOG_NOTICE, "wifi_scan: sysclk->PLL(80MHz) done");
	}
#else
	{
		extern int esp_bbpll_enable_480m(void);
		int bbpll_ret = esp_bbpll_enable_480m();
		syslog(LOG_NOTICE, "wifi_scan: bbpll_enable_480m -> %d", (int_t) bbpll_ret);
	}
#endif

	cfg.nvs_enable = 0;			/* NVSを切り離す（scanには不要） */

	/* リセット生存のステージマーカー（RTC_SLOW_MEM先頭）。クラッシュ後にJTAGで読む。 */
	#define WIFI_DBG_MARK(n)  (*(volatile uint32_t *)0x50000000 = (0xC0DE0000u | (n)))
	WIFI_DBG_MARK(0x10);
	err = esp_wifi_init(&cfg);
	WIFI_DBG_MARK(0x11);
	syslog(LOG_NOTICE, "wifi_scan: esp_wifi_init -> %d", (int_t) err);
	if (err != 0) {
		return;
	}
	(void) esp_wifi_set_mode(WIFI_MODE_STA);
	(void) esp_wifi_set_storage(WIFI_STORAGE_RAM);
	(void) esp_wifi_set_ps(WIFI_PS_NONE);

	WIFI_DBG_MARK(0x12);
	err = esp_wifi_start();
	WIFI_DBG_MARK(0x13);
	syslog(LOG_NOTICE, "wifi_scan: esp_wifi_start -> %d", (int_t) err);
	if (err != 0) {
		return;
	}

	scan_done = false;
	WIFI_DBG_MARK(0x14);
	err = esp_wifi_scan_start(NULL, false);
	WIFI_DBG_MARK(0x15);
	syslog(LOG_NOTICE, "wifi_scan: esp_wifi_scan_start -> %d", (int_t) err);

	while (!scan_done) {
		dly_tsk(50000);
	}

	n = 0;
	(void) esp_wifi_scan_get_ap_num(&n);
	/* AP数を別アドレスに記録（上書きされないよう0x50000004へ） */
	*(volatile uint32_t *)0x50000004 = 0xC0DE0000u | ((uint32_t) n & 0xFFFF);
	syslog(LOG_NOTICE, "wifi_scan: found %d APs", (int_t) n);
	{
		static wifi_ap_record_t	recs[20];
		uint16_t				want = (n > 20) ? 20 : n;
		if (esp_wifi_scan_get_ap_records(&want, recs) == 0) {
			for (i = 0; i < (int) want; i++) {
				syslog(LOG_NOTICE, "  AP[%d] rssi=%d ch=%d SSID=%s",
					   i, (int_t) recs[i].rssi, (int_t) recs[i].primary,
					   (char *) recs[i].ssid);
			}
		}
	}
	WIFI_DBG_MARK(0x99);	/* スキャン完走マーカー */
	syslog(LOG_NOTICE, "wifi_scan: done");
}
