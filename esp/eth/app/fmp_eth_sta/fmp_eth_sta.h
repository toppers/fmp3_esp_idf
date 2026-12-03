/*
 *  fmp_eth_sta: Ethernet(Unit PoE-P4) 上での実データ通信検証アプリ（ヘッダ）
 *
 *  fmp_eth_probe（driver_install→netif→esp_eth_start→リンクアップ→DHCP取得
 *  まで実機確認済み。コミット 665b1da）を接続フローの土台にし、IP 取得後は
 *  wifi_p4_module/apps/fmp_wifi_sta と同じ構造で net_probe_tests（チップ非依存）
 *  による ping/UDP/TCP/HTTP 通信検証を行う。
 *    (c) ping（自己完結・PASS 主ゲート）→ (a) UDP → (b) TCP → (d) HTTP
 *  （UDP/TCP/HTTP は NET_SERVER_IP 未設定なら ping only でスキップ）。
 */
#ifndef FMP_ETH_STA_H
#define FMP_ETH_STA_H

#include <kernel.h>

/*  tcpip_thread(FMP3_LWIP_TCPIP_THREAD_PRI=9) より低優先度にする（socket 呼出しは
 *  本タスク文脈で mbox にメッセージを積み tcpip_thread に処理させるため。
 *  fmp_wifi_sta と同じ 10）。 */
#define ETH_STA_PRIORITY   10
#define ETH_STA_STACK_SIZE 8192

#ifndef TOPPERS_MACRO_ONLY
extern void eth_sta_task(EXINF exinf);
#endif /* TOPPERS_MACRO_ONLY */

#endif /* FMP_ETH_STA_H */
