/*
 *  wifi_coex_bringup — BLE 稼働中に Wi-Fi STA を立ち上げるための最小系列
 *
 *  なぜ要るか（2026-08-07）:
 *    `esp/config/esp32s3/sdkconfig.h:905` の coex ゲートは
 *      #if defined(CONFIG_ESPRESSIF_BLE) && defined(CONFIG_ESPRESSIF_WIFI)
 *    であり、この 2 つは repo のどこでも定義されていなかった。
 *    ⇒ coex の調停コードは**全構成でコンパイル時に落ちていた**
 *      （記録: 非公開作業記録 20260807-p12-coex-gate）。
 *    ゲートを開けても BT 単独では調停する相手が居ないので、
 *    **Wi-Fi と BT を同時に動かす構成**が要る。本ファイルはその Wi-Fi 側である。
 *
 *  何をするか:
 *    `ble_hs_smoke` の main_task が既に済ませている前提
 *    （esp_shim_initialize / esp_shim_coex_adapter_register /
 *      sar_periph_ctrl_init / esp_wifi_clock_init_pll）の**後**に呼ばれ、
 *    Wi-Fi を init → set_mode(STA) → start → connect まで持っていく。
 *
 *  何をしないか:
 *    - lwIP / DHCP は起こさない（`wifi_sta.c` の netif グルーは呼ばない）。
 *      **測りたいのは coex の調停であって IP 疎通ではない。**
 *      ⇒ 依存を減らし、.bss を増やさない。
 *    - 再試行しない。接続できなくても**電波を使い始めていれば coex は働く**。
 *    - BSSID ロックもしない（`wifi_sta.c` の該当機構は持ち込まない）。
 *
 *  このファイルは合成構成（A1_BLE_WIFI）でしか使わない。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_shim.h"

#ifndef WIFI_STA_SSID
#define WIFI_STA_SSID	"CHANGE_ME_SSID"
#endif
#ifndef WIFI_STA_PASS
#define WIFI_STA_PASS	"CHANGE_ME_PASS"
#endif

/*
 *  Wi-Fi イベントを数えるだけの handler。
 *  SSID/PASS は出さない（採取ログに焼かない。redact_secrets.sh の対象を増やさない）。
 */
static volatile uint32_t	g_wifi_evt_n;
static volatile int32_t		g_wifi_last_disc_reason = -1;
/*
 *  A/B（2026-08-07）: 「BT の電波活動が Wi-Fi の接続維持を壊すか」を測るため、
 *  **接続回数・切断回数・接続中かどうか**を数える。
 *  件数だけを出す（SSID/BSSID は出さない）。
 */
static volatile uint32_t	g_conn_n;
static volatile uint32_t	g_disc_n;
static volatile uint32_t	g_connected;	/* 0/1 */
static volatile uint32_t	g_conn_secs;	/* 接続していた秒数の累計 */

static void
coex_wifi_event_handler(void *arg, const char *base, int32_t id, void *data)
{
	(void) arg;
	(void) base;
	g_wifi_evt_n++;
	if (id == WIFI_EVENT_STA_CONNECTED) {
		g_conn_n++;
		g_connected = 1U;
	}
	if (id == WIFI_EVENT_STA_DISCONNECTED) {
		wifi_event_sta_disconnected_t	*p = (wifi_event_sta_disconnected_t *) data;

		g_disc_n++;
		g_connected = 0U;
		if (p != NULL) {
			g_wifi_last_disc_reason = (int32_t) p->reason;
		}
		/*  再接続を試み続ける。電波を使い続けることが目的。 */
		(void) esp_wifi_connect();
	}
}

/*  1 秒ごとに呼ぶ。接続していた秒数を数える（A/B の主指標）。 */
void
wifi_coex_tick(void)
{
	if (g_connected != 0U) {
		g_conn_secs++;
	}
}

/*
 *  戻り値: 0=start まで到達 / 非 0=途中で失敗（値は失敗した段の err）
 *  接続の成否は返さない（本関数の目的は「電波を使い始めること」）。
 */
int
wifi_coex_bringup(void)
{
	wifi_init_config_t	cfg = WIFI_INIT_CONFIG_DEFAULT();
	wifi_config_t		wc;
	esp_err_t			err;

	syslog(LOG_NOTICE, "coex_wifi: bringup begin");

	(void) esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
									  coex_wifi_event_handler, NULL);

	{
		extern void	wifi_module_enable(void);

		wifi_module_enable();
	}

	err = esp_wifi_init(&cfg);
	syslog(LOG_NOTICE, "coex_wifi: esp_wifi_init -> %d", (int_t) err);
	if (err != 0) {
		return((int) err);
	}

	(void) esp_wifi_set_mode(WIFI_MODE_STA);
	(void) esp_wifi_set_storage(WIFI_STORAGE_RAM);
	(void) esp_wifi_set_ps(WIFI_PS_NONE);

	memset(&wc, 0, sizeof(wc));
	(void) strncpy((char *) wc.sta.ssid, WIFI_STA_SSID, sizeof(wc.sta.ssid) - 1U);
	(void) strncpy((char *) wc.sta.password, WIFI_STA_PASS, sizeof(wc.sta.password) - 1U);
	(void) esp_wifi_set_config(WIFI_IF_STA, &wc);

	err = esp_wifi_start();
	syslog(LOG_NOTICE, "coex_wifi: esp_wifi_start -> %d", (int_t) err);
	if (err != 0) {
		return((int) err);
	}

	err = esp_wifi_connect();
	syslog(LOG_NOTICE, "coex_wifi: esp_wifi_connect -> %d", (int_t) err);

	return(0);
}

/*  観測ループから 1 秒ごとに呼ぶ想定の状態出力（値は件数のみ）。 */
void
wifi_coex_report(uint32_t t_sec)
{
	/*
	 *  引数は 5 個までにする（2026-08-07 実測）。
	 *    `TNUM_LOGPAR` は 6 だが、**6 個渡すと 6 個目が出力されなかった**
	 *    （A/B の 1 回目で `last_reason=%d` がそのまま出た）。
	 *    理由は追っていない。**測りたいのは reason コードなので 5 個に減らす。**
	 *    `up`（接続中か）は `conn_secs` の増加で分かるので落とした。
	 */
	syslog(LOG_NOTICE,
		   "coex_wifi: t=%us conn_n=%u disc_n=%u conn_secs=%u last_reason=%d",
		   (int_t) t_sec, (int_t) g_conn_n, (int_t) g_disc_n,
		   (int_t) g_conn_secs, (int_t) g_wifi_last_disc_reason);
}
