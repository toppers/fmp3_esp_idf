/*
 *  eth_conn_common: fmp_eth_probe / fmp_eth_sta が共有する Ethernet 接続確立
 *  ヘルパー（実装）
 *
 *  設計・スコープ・エラーハンドリング方針の詳細は eth_conn_common.h 冒頭の
 *  コメントを参照。本ファイルは元 fmp_eth_probe.c / fmp_eth_sta.c の
 *  eth_probe_task()/eth_sta_task() 先頭部分（mac/phy alloc から
 *  fmp3_eth_start_pollers() まで）を、両ファイルで一言一句同じだった syslog
 *  文言込みでそのまま切り出したもの（tag だけ呼出し元パラメータ化）。
 */
#include <kernel.h>
#include <t_syslog.h>

#include "eth_conn_common.h"
#include "fmp3_eth_pools.h"

#include "esp_eth_mac_esp.h"
#include "esp_eth_phy.h"
#include "esp_event.h"		/* esp_event_loop_create_default（上書き esp_event） */

#include "netif_esp_eth.h"	/* lwIP netif グルー（eth_p4_module/lwip_port） */

eth_conn_result_t
eth_p4_connect(const eth_conn_params_t *params, esp_eth_handle_t *out_handle,
		esp_err_t *out_start_err)
{
	esp_eth_mac_t *mac;
	esp_eth_phy_t *phy;
	esp_eth_handle_t eth_handle = NULL;
	esp_err_t err;
	const char *tag = params->tag;

	if (out_handle != NULL) {
		*out_handle = NULL;
	}

	eth_esp32_emac_config_t esp32_config = ETH_ESP32_EMAC_DEFAULT_CONFIG();
	eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
	eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
	phy_config.phy_addr = params->phy_addr;
	phy_config.reset_gpio_num = params->reset_gpio_num;

	mac = esp_eth_mac_new_esp32(&esp32_config, &mac_config);
	phy = esp_eth_phy_new_ip101(&phy_config);
	if (mac == NULL || phy == NULL) {
		syslog(LOG_ERROR, "%s: mac/phy alloc failed", tag);
		return ETH_CONN_ERR_ALLOC;
	}

	esp_eth_config_t config = ETH_DEFAULT_CONFIG(mac, phy);
	err = esp_eth_driver_install(&config, &eth_handle);
	syslog(LOG_NOTICE, "%s: esp_eth_driver_install -> %d (handle=%p)",
			tag, (int_t) err, eth_handle);
	if (err != 0 || eth_handle == NULL) {
		syslog(LOG_ERROR, "%s: driver_install failed, abort", tag);
		return ETH_CONN_ERR_DRIVER_INSTALL;
	}

	/*
	 *  lwIP netif グルーを配線する（tcpip_init→tcpip_thread 起動→netif_add）。
	 */
	netif_esp_eth_start(eth_handle);
	syslog(LOG_NOTICE, "%s: netif_esp_eth_start done", tag);

	/*
	 *  ★真因修正: esp_eth_start は内部で esp_event_post(ETHERNET_EVENT_START) を
	 *  呼ぶため、デフォルトイベントループが未作成だと esp_event_post が
	 *  ESP_ERR_INVALID_STATE(259) を返し、esp_eth_start が get_link/timer 登録/
	 *  データパス起動を全てスキップして 259 で失敗する（上書き esp_event の
	 *  create_default_loop を先に呼ぶ）。
	 */
	err = esp_event_loop_create_default();
	syslog(LOG_NOTICE, "%s: esp_event_loop_create_default -> %d", tag, (int_t) err);

	/*
	 *  RMII データ経路を起動する。autoneg 再起動→START イベント→初回 get_link
	 *  （この時点は autoneg 未完で DOWN のことが多い）→周期 link 再チェック
	 *  （fmp3_eth_timer_task が駆動）。
	 */
	err = esp_eth_start(eth_handle);
	syslog(LOG_NOTICE, "%s: esp_eth_start -> %d", tag, (int_t) err);
	if (out_start_err != NULL) {
		*out_start_err = err;
	}
	if (err != 0) {
		syslog(LOG_ERROR, "%s: esp_eth_start failed, abort", tag);
		return ETH_CONN_ERR_ETH_START;
	}

	/*
	 *  リンクアップ相当の netif up + DHCP 開始を積む（rxcb 登録もここ）。
	 */
	netif_esp_eth_notify_link(true);
	syslog(LOG_NOTICE, "%s: netif_esp_eth_notify_link(true) issued", tag);

	/*
	 *  esp_timer 周期タスク（check_link_timer 相当）と RX ポーラを起動する。
	 *  ★esp_eth_start が成功しデータパスが起動した後に起こす（未起動 driver を
	 *  rxpoll が起こすと DMA 記述子が null で esp_cache_msync クラッシュするため。
	 *  初回実機テストで実証済み）。timer タスクは esp_eth_start が登録した
	 *  check_link_timer の周期を回し、autoneg 完了後のリンクアップ→mac->set_link
	 *  を反映させる。
	 */
	fmp3_eth_start_pollers();
	syslog(LOG_NOTICE, "%s: pollers (timer/rxpoll) started", tag);

	if (out_handle != NULL) {
		*out_handle = eth_handle;
	}
	return ETH_CONN_OK;
}
