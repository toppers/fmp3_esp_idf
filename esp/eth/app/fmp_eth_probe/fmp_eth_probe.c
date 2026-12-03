/*
 *  ESP32-P4 Unit PoE-P4 Ethernet 対応 - esp_eth リンク検証アプリ（本体）
 *
 *  【現状（2026-07-14・実機確認済み）】build-green 検証に加え、実機での
 *  RMII データ経路検証まで完了している。実 EMAC 割込み（capture-and-forward
 *  トランポリン方式、CLIC線46、eth_os/mapping.md §6 参照）が配線済みで、
 *  割込みだけで RX が正常動作することを実機確認済み。ポーリング
 *  （fmp3_eth_rxpoll_task、~2ms 周期）はフォールバックとして常設している
 *  （割込みは「追加」であり「置換」ではない）。
 *    - esp_intr_alloc は EMAC 用に実 ISR ハンドラを捕捉し、静的登録した
 *      トランポリン（fmp3_emac_isr_trampoline）から呼び出す方式で実配線済み。
 *    - esp_timer は eth_os_fmp3.c で「実体のある FMP3 周期タスク」に実体化した
 *      （check_link_timer が回り、autoneg 完了後のリンクアップ→mac->set_link を
 *      反映。これが無いと RMII 障害に誤認する最大の落とし穴）。
 *    - RX は割込み（主経路）+ fmp3_eth_rxpoll_task（フォールバック、~2ms 周期）
 *      の両方が emac_esp32_rx_task を起こして DMA 記述子を drain する。
 *  本アプリは esp_eth_driver_install → netif 配線 → ポーラ起動 →
 *  esp_eth_start() → 1秒周期の計装ログ（start/link/speed/duplex/rx/tx/ip/gw）を
 *  行う。
 *
 *  esp_eth 由来のシンボルを参照するため、本 TU は実 IDF ヘッダ探索パスを付けて
 *  コンパイルする（build_eth_probe.sh が ninja から抽出。wifi_scan_probe と同型）。
 *
 *  接続確立（mac/phy alloc→esp_eth_driver_install→netif_esp_eth_start→
 *  esp_event_loop_create_default→esp_eth_start→netif_esp_eth_notify_link→
 *  fmp3_eth_start_pollers）は fmp_eth_sta.c と共通のため、
 *  apps/common/eth_conn_common.c の eth_p4_connect() へ切り出した
 *  （コードレビュー指摘 Major 5 対応。詳細は eth_conn_common.h 冒頭コメント
 *  参照）。
 */
#include <kernel.h>
#include <t_syslog.h>

#include "fmp_eth_probe.h"
#include "fmp3_eth_pools.h"

#include "esp_eth.h"

#include "netif_esp_eth.h"	/* lwIP netif グルー（eth_p4_module/lwip_port） */
#include "eth_conn_common.h"	/* apps/common: 接続確立の共有ヘルパー */

/*  IP101GRI: SMI(PHY) アドレス=1（hw_reference.md §1）。 */
#define ETH_PROBE_PHY_ADDR		1
/*  IP101GRI PHY リセット GPIO=51（hw_reference.md §1。active level は §9 TODO）。 */
#define ETH_PROBE_PHY_RST_GPIO	51

void
eth_probe_task(EXINF exinf)
{
	esp_eth_handle_t eth_handle = NULL;
	esp_err_t err = 0;
	eth_conn_result_t conn_result;
	eth_conn_params_t conn_params;

	(void) exinf;

	/*
	 *  最初に OS シムを有効化する（これ以降、esp_eth が呼ぶ
	 *  xTaskCreatePinnedToCore / xSemaphoreCreateMutex / esp_intr_alloc 等が
	 *  FMP3 実装へ切り替わる。eth_os_fmp3.c の g_fmp3_active）。
	 */
	fmp3_eth_os_mark_active();

	conn_params.phy_addr = ETH_PROBE_PHY_ADDR;
	conn_params.reset_gpio_num = ETH_PROBE_PHY_RST_GPIO;
	conn_params.tag = "eth_probe";
	conn_result = eth_p4_connect(&conn_params, &eth_handle, &err);
	if (conn_result != ETH_CONN_OK) {
		/*
		 *  【fmp_eth_probe.c との差分注記（eth_conn_common.h 参照）】
		 *  旧実装は esp_eth_start() の戻り値を見ずに常に notify_link/
		 *  start_pollers へ進んでいたが、実機で esp_eth_start が非0を返す
		 *  ケースは一度も確認されていない。本リファクタで esp_eth_start
		 *  失敗時も他の2失敗（mac/phy alloc・driver_install）と同様に
		 *  ext_tsk() で終了する形へ統一した。
		 */
		(void) ext_tsk();
		return;
	}

	/*
	 *  =====================================================================
	 *  段階切り分け用の計装（1秒周期。syslog は可変引数5個まで厳守）
	 *  =====================================================================
	 *  実機での観測順序: start=0 →（数秒後）speed/duplex 確定 → rx>0（初フレーム）
	 *  → tx 増加（DHCP DISCOVER）→ ip!=0（DHCP bound）。各段の詰まりを局所化する。
	 */
	for (;;) {
		int32_t speed = -1;
		int32_t duplex = -1;
		uint32_t rx = netif_esp_eth_get_rx_count();
		uint32_t tx = netif_esp_eth_get_tx_count();
		uint32_t ip = netif_esp_eth_get_ipaddr();
		uint32_t gw = netif_esp_eth_get_gw();
		uint32_t isr = fmp3_eth_isr_count();

		(void) esp_eth_ioctl(eth_handle, ETH_CMD_G_SPEED, &speed);
		(void) esp_eth_ioctl(eth_handle, ETH_CMD_G_DUPLEX_MODE, &duplex);

		syslog(LOG_NOTICE, "eth_stat: start=%d rx=%u tx=%u speed=%d duplex=%d",
				(int_t) err, (unsigned int) rx, (unsigned int) tx,
				(int_t) speed, (int_t) duplex);
		syslog(LOG_NOTICE, "eth_stat: ip=%08x gw=%08x isr_count=%u",
				(unsigned int) ip, (unsigned int) gw, (unsigned int) isr);

		(void) dly_tsk(1000U * 1000U);		/* 1s */
	}
}
