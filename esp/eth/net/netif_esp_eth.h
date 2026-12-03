/*
 *  ESP32-P4 Unit PoE-P4 Ethernet 対応 - lwIP netif グルー（ヘッダ）
 *
 *  出典・雛形: wifi_p4_module/lwip_port/netif_esp_hosted.h（esp-hosted/Wi-Fi版。
 *  構造・命名・コメント文体を踏襲し、データ経路のみ esp_eth API へ置換した）。
 *  設計は docs/unit_poe_p4_ethernet_plan.md §6 を参照。
 *
 *  esp_eth_transmit() / esp_eth_update_input_path()（IDF v5.5 esp_eth、無改変
 *  流用の libeth.a）の上に薄い ethernet netif を載せ、lwIP 自身が生成する
 *  tcpip_thread（wifi_p4_module/lwip_port の fmp3_lwip_pools のタスクプールから
 *  払い出される。無改変流用）に lwIP コア呼出しを集約する。
 *
 *  Wi-Fi 版との相違点（本ファイル固有）:
 *    - MAC アドレス取得は esp_wifi_get_mac ではなく esp_eth_ioctl(ETH_CMD_G_MAC_ADDR)。
 *    - リンク up/down の検出元は esp-hosted の WIFI_EVENT ではなく、Ethernet は
 *      esp_netif/esp_event を経由しない方針（plan §6）のため、アプリが
 *      netif_esp_eth_notify_link() を明示的に呼ぶ。esp_eth の
 *      check_link_timer 自体は eth_os/eth_os_fmp3.c の fmp3_eth_timer_task
 *      で実体化・実装済み（autoneg 完了後のリンクアップ→mac->set_link 反映。
 *      eth_os/mapping.md §4 参照）。ただし netif（lwIP）側の up/down 通知
 *      自体は、esp_netif/esp_event 非経由の方針により今もアプリの明示呼出し
 *      （netif_esp_eth_notify_link()）のままである——これは恒久的な設計判断
 *      であり、未実装・暫定措置ではない。
 *
 *  アプリは netif_esp_eth_start() と netif_esp_eth_notify_link() のみを呼ぶ。
 *  netif_add / dhcp_start 等の lwIP raw API は tcpip_thread 文脈でのみ実行される
 *  （本ファイル内で tcpip_callback 経由に委譲）。
 */
#ifndef NETIF_ESP_ETH_H
#define NETIF_ESP_ETH_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_eth_driver.h"		/* esp_eth_handle_t */

#ifdef __cplusplus
extern "C" {
#endif

/*
 *  起動（アプリから一度だけ呼ぶ）。eth_handle は esp_eth_driver_install() の
 *  出力ハンドル（呼出し元が esp_eth_start() するかどうかは問わない。build-green
 *  検証段階では esp_eth_start() を呼ばない運用もあり得る）。
 *  内部で eth_handle を保持したのち tcpip_init() を呼び tcpip_thread を起動し、
 *  その init_done コールバック内で netif_add / netif_set_default /
 *  netif_set_status_callback を行う（MAC アドレスは esp_eth_ioctl 経由で
 *  netif_esp_eth_init から取得する）。
 */
extern void netif_esp_eth_start(esp_eth_handle_t eth_handle);

/*
 *  リンク状態通知（アプリタスク文脈から呼ぶ）。tcpip_callback() で
 *  tcpip_thread 文脈へ委譲する（lwIP API 自体はここでは呼ばない）。
 *    up   : リンクアップ確認後。esp_eth_update_input_path での rxcb 登録 +
 *           netif up + DHCP 開始。
 *    down : リンクダウン検出後。DHCP 停止 + netif down + rxcb 解除。
 */
extern void netif_esp_eth_notify_link(bool up);

/*
 *  DHCP で取得した IPv4 アドレス（ネットワークバイトオーダの u32、未取得時 0）。
 *  ログ/ポーリング用の読み出し専用 API。
 */
extern uint32_t netif_esp_eth_get_ipaddr(void);

/*
 *  DHCP で取得したデフォルトゲートウェイ IPv4 アドレス（ネットワークバイト
 *  オーダの u32、未取得時 0）。ping(gw疎通確認) 用。
 */
extern uint32_t netif_esp_eth_get_gw(void);

/*
 *  診断カウンタ（実機での段階切り分け用。呼び出し元の probe が定期 syslog する）。
 *    rx : eth_rx_cb（esp_eth RX タスク→tcpip_input）が呼ばれた回数。
 *         >0 なら「リンク+RMII 経路で実フレームが届いている」ことの直接証拠。
 *    tx : low_level_output（lwIP→esp_eth_transmit）が呼ばれた回数。
 *         DHCP DISCOVER 等の送信試行回数。
 */
extern uint32_t netif_esp_eth_get_rx_count(void);
extern uint32_t netif_esp_eth_get_tx_count(void);

#ifdef __cplusplus
}
#endif

#endif /* NETIF_ESP_ETH_H */
