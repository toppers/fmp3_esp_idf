/*
 *  ESP32-P4 Unit PoE-P4 Ethernet 対応 - esp_eth リンク検証アプリ（ヘッダ）
 *
 *  probe_task から fmp3_eth_os_mark_active() を呼んで OS シムを有効化した
 *  のち、esp_eth のエントリ（esp_eth_mac_new_esp32 / esp_eth_phy_new_ip101 /
 *  esp_eth_driver_install）を参照して、esp_eth（libeth.a）+ OS シム
 *  （eth_os/）+ FMP3 が最終イメージまでリンクできることを確認する
 *  build-green 検証と、lwIP netif グルー（eth_p4_module/lwip_port/
 *  netif_esp_eth.c）を配線した実機動作検証（EMAC 初期化・実 EMAC 割込み
 *  配線・リンクアップ・DHCP）の両方を兼ねる（2026-07-14 実機確認済み。
 *  eth_os/mapping.md §6 参照）。
 */
#ifndef FMP_ETH_PROBE_H
#define FMP_ETH_PROBE_H

#include <kernel.h>

/*  tcpip_thread(PRI=9) より低優先にする必要は本タスク自体には無い（RX タスクの
 *  制約）。probe_task は起動時に一度走るだけの検証用。 */
#define ETH_PROBE_PRIORITY		10
#define ETH_PROBE_STACK_SIZE	8192

#ifndef TOPPERS_MACRO_ONLY
extern void eth_probe_task(EXINF exinf);
#endif /* TOPPERS_MACRO_ONLY */

#endif /* FMP_ETH_PROBE_H */
