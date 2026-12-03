/*
 *  fmp_eth_sta: Ethernet(Unit PoE-P4) 上での実データ通信検証アプリ（本体）
 *
 *  接続確立（driver_install→netif→esp_eth_start→リンクアップ→ポーラ起動→
 *  DHCP 取得）は fmp_eth_probe.c と同一（実機確認済み・コミット 665b1da）。
 *  fmp_eth_probe は接続確立後、計装ログを無限ループで出すだけの build-green
 *  検証アプリだったが、本アプリは IP 取得後に wifi_p4_module/apps/fmp_wifi_sta
 *  と同じ構造で通信テスト本体（wifi_p4_module/net/net_probe_tests.c、
 *  チップ非依存・無改変流用）を呼び、結果を TTSP_RESULT で報告する:
 *    (c) ping（gw 宛、自己完結・PASS 主ゲート）
 *    → (a) UDP echo → (b) TCP echo → (d) HTTP GET
 *      （NET_SERVER_IP 未設定なら "0.0.0.0" 番兵判定で UDP/TCP/HTTP をスキップ）
 *
 *  RTT 計測用の時刻源は FMP3 ネイティブ API get_tim()（SYSTIM、マイクロ秒
 *  単調時刻）を net_probe_ping の now_us コールバックへラップして渡す
 *  （Wi-Fi 版は esp_timer_get_time を使っていたが、Ethernet 版はチップ API に
 *  依存せず FMP3 ネイティブで統一する）。
 *
 *  接続確立（mac/phy alloc→esp_eth_driver_install→netif_esp_eth_start→
 *  esp_event_loop_create_default→esp_eth_start→netif_esp_eth_notify_link→
 *  fmp3_eth_start_pollers）は fmp_eth_probe.c と共通のため、
 *  apps/common/eth_conn_common.c の eth_p4_connect() へ切り出した
 *  （コードレビュー指摘 Major 5 対応。詳細は eth_conn_common.h 冒頭コメント
 *  参照）。
 */
#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include "kernel_cfg.h"
#include "fmp_eth_sta.h"
#include "fmp3_eth_pools.h"

#include "esp_eth.h"

#include "netif_esp_eth.h"	/* lwIP netif グルー（eth_p4_module/lwip_port） */
#include "net_probe_tests.h"	/* チップ非依存の通信テスト集（wifi_p4_module/net） */
#include "eth_conn_common.h"	/* apps/common: 接続確立の共有ヘルパー */

#include "lwip/inet.h"		/* ipaddr_addr */

/*  UDP/TCP/HTTP サーバ（PC 側 nc / 簡易 HTTP）。"0.0.0.0" は「未設定＝スキップ」の番兵。 */
#ifndef NET_SERVER_IP
#define NET_SERVER_IP	"0.0.0.0"
#endif
#ifndef NET_SERVER_UDP_PORT
#define NET_SERVER_UDP_PORT	5001
#endif
#ifndef NET_SERVER_TCP_PORT
#define NET_SERVER_TCP_PORT	5002
#endif
#ifndef NET_HTTP_PORT
#define NET_HTTP_PORT	8080
#endif
#ifndef NET_HTTP_PATH
#define NET_HTTP_PATH	"/"
#endif

/*  IP101GRI: SMI(PHY) アドレス=1（hw_reference.md §1）。 */
#define ETH_STA_PHY_ADDR		1
/*  IP101GRI PHY リセット GPIO=51（hw_reference.md §1）。 */
#define ETH_STA_PHY_RST_GPIO	51

/*  DHCP(IP取得)完了を待つ最大時間: 50ms x 400 = 20秒（fmp_wifi_sta と同じ）。 */
#define CONNECT_WAIT_ITERS   400
#define CONNECT_WAIT_STEP_US 50000

/*  各テストの受信タイムアウト・ping 回数（fmp_wifi_sta と同じ）。 */
#define PING_COUNT       4
#define PING_RCV_TMO_MS  1500
#define ECHO_RCV_TMO_MS  3000
#define HTTP_RCV_TMO_MS  5000

static const char *TAG = "eth_sta";

/*  net_probe_ping の RTT 計測用の時刻源（チップ非依存の net_ 層へ渡す）。
 *  Ethernet 版は FMP3 ネイティブ API get_tim()（SYSTIM、マイクロ秒単調時刻）を
 *  ラップする。 */
static uint64_t
now_us_cb(void)
{
	SYSTIM t = 0;
	(void) get_tim(&t);
	return (uint64_t) t;
}

void
eth_sta_task(EXINF exinf)
{
	esp_eth_handle_t eth_handle = NULL;
	eth_conn_result_t conn_result;
	eth_conn_params_t conn_params;
	int waited;
	uint32_t ip = 0;
	uint32_t gw = 0;
	uint32_t server_be;
	bool_t   have_server;
	int ping_ok = 0;
	int udp_ok = -1;	/* -1=未実施(スキップ) */
	int tcp_ok = -1;
	int http_ok = -1;

	(void) exinf;
	syslog(LOG_NOTICE, "%s: start", TAG);

	/*
	 *  最初に OS シムを有効化する（これ以降、esp_eth が呼ぶ
	 *  xTaskCreatePinnedToCore / xSemaphoreCreateMutex / esp_intr_alloc 等が
	 *  FMP3 実装へ切り替わる。eth_os_fmp3.c の g_fmp3_active）。
	 */
	fmp3_eth_os_mark_active();

	conn_params.phy_addr = ETH_STA_PHY_ADDR;
	conn_params.reset_gpio_num = ETH_STA_PHY_RST_GPIO;
	conn_params.tag = TAG;
	conn_result = eth_p4_connect(&conn_params, &eth_handle, NULL);
	if (conn_result != ETH_CONN_OK) {
		const char *reason;
		switch (conn_result) {
		case ETH_CONN_ERR_ALLOC:
			reason = "mac/phy alloc";
			break;
		case ETH_CONN_ERR_DRIVER_INSTALL:
			reason = "driver_install";
			break;
		case ETH_CONN_ERR_ETH_START:
		default:
			reason = "esp_eth_start";
			break;
		}
		syslog(LOG_NOTICE, "%s: done. [TTSP_RESULT: FAIL(%s)]", TAG, reason);
		return;
	}

	/*
	 *  ---- DHCP(IP取得)完了をポーリング待ち ----
	 *  リンクアップ→autoneg 完了→DHCP DISCOVER/OFFER/REQUEST/ACK の一連を
	 *  netif_esp_eth_get_ipaddr() の非ゼロ化で判定する（fmp_wifi_sta の
	 *  IP 取得待ちループと同じパターン）。
	 */
	for (waited = 0; waited < CONNECT_WAIT_ITERS; waited++) {
		ip = netif_esp_eth_get_ipaddr();
		if (ip != 0U) {
			break;
		}
		dly_tsk(CONNECT_WAIT_STEP_US);
	}
	if (ip == 0U) {
		syslog(LOG_ERROR, "%s: DHCP FAILED (no ip)", TAG);
		syslog(LOG_NOTICE, "%s: done. [TTSP_RESULT: FAIL(no ip)]", TAG);
		return;
	}
	gw = netif_esp_eth_get_gw();
	/*  FMP3 syslog は 1 呼び出しの引数個数に上限があり、%s+8×%u だと後半(gw)が
	 *  未整形のまま出る（fmp_wifi_sta で実機確認済みの制約）。IP と gw を
	 *  別 syslog に分ける。 */
	syslog(LOG_NOTICE, "%s: GOT IP %u.%u.%u.%u", TAG,
			(unsigned int) (ip & 0xffU), (unsigned int) ((ip >> 8) & 0xffU),
			(unsigned int) ((ip >> 16) & 0xffU), (unsigned int) ((ip >> 24) & 0xffU));
	syslog(LOG_NOTICE, "%s: gw %u.%u.%u.%u", TAG,
			(unsigned int) (gw & 0xffU), (unsigned int) ((gw >> 8) & 0xffU),
			(unsigned int) ((gw >> 16) & 0xffU), (unsigned int) ((gw >> 24) & 0xffU));

	/*  ネットワーク安定まで少し待つ（fmp_wifi_sta と同様）。 */
	dly_tsk(1000000);

	/*  ---- (c) ping（自己完結・PASS 主ゲート）---- */
	if (gw != 0U) {
		int r = net_probe_ping(gw, PING_COUNT, PING_RCV_TMO_MS, now_us_cb);
		ping_ok = (r > 0);
		syslog(LOG_NOTICE, "%s: ping gw: %d/%d 応答 -> %s",
			   TAG, r, (int) PING_COUNT, ping_ok ? "OK" : "NG");
	}
	else {
		syslog(LOG_NOTICE, "%s: ping: gw 未取得のためスキップ", TAG);
	}

	/*
	 *  ---- (c2) gw 以外へもう 1 本 ping（本 repo の段E で追加・2026-08-15）----
	 *
	 *  【この 8 行だけが移植元 eth_p4_module/apps/fmp_eth_sta/fmp_eth_sta.c との差である】
	 *  段E の判定 E-3 は「ゲートウェイ **と PC** の両方へ届くこと」を要求する。
	 *  移植元は gw だけを撃つので、PC(192.168.1.48) 宛が測れない。
	 *  NET_PING_EXTRA_IP が定義されたときだけ増える。**pass の式は変えていない**
	 *  ——移植元との surface 比較（判定 E-5）を壊さないため、結果は報告のみ。
	 */
#ifdef NET_PING_EXTRA_IP
	{
		uint32_t xbe = ipaddr_addr(NET_PING_EXTRA_IP);
		int rx = net_probe_ping(xbe, PING_COUNT, PING_RCV_TMO_MS, now_us_cb);
		syslog(LOG_NOTICE, "%s: ping extra(%s): %d/%d 応答 -> %s",
			   TAG, NET_PING_EXTRA_IP, rx, (int) PING_COUNT, (rx > 0) ? "OK" : "NG");
	}
#endif /* NET_PING_EXTRA_IP */

	/*  ---- (a)(b)(d) UDP/TCP/HTTP（NET_SERVER_IP 未設定ならスキップ）---- */
	server_be = ipaddr_addr(NET_SERVER_IP);
	have_server = (strcmp(NET_SERVER_IP, "0.0.0.0") != 0
				   && server_be != 0U && server_be != 0xffffffffU);
	if (have_server) {
		syslog(LOG_NOTICE, "%s: NET_SERVER=%s udp=%d tcp=%d http=%d", TAG,
			   NET_SERVER_IP, (int) NET_SERVER_UDP_PORT, (int) NET_SERVER_TCP_PORT,
			   (int) NET_HTTP_PORT);
		udp_ok  = net_probe_udp_echo(server_be, NET_SERVER_UDP_PORT, ECHO_RCV_TMO_MS);
		tcp_ok  = net_probe_tcp_echo(server_be, NET_SERVER_TCP_PORT, ECHO_RCV_TMO_MS);
		http_ok = net_probe_http_get(server_be, NET_HTTP_PORT, NET_HTTP_PATH, HTTP_RCV_TMO_MS);
	}
	else {
		syslog(LOG_NOTICE, "%s: NET_SERVER_IP 未設定のため UDP/TCP/HTTP をスキップ", TAG);
	}

	/*  ---- 結果集計 ----
	 *  ping(自己完結)を PASS の主ゲートにする。UDP/TCP/HTTP は実施したもののみ判定に
	 *  含める（スキップ=-1 は許容）。 */
	syslog(LOG_NOTICE, "%s: summary: ping=%s udp=%s tcp=%s http=%s", TAG,
		   ping_ok ? "OK" : "NG",
		   (udp_ok  < 0) ? "skip" : (udp_ok  ? "OK" : "NG"),
		   (tcp_ok  < 0) ? "skip" : (tcp_ok  ? "OK" : "NG"),
		   (http_ok < 0) ? "skip" : (http_ok ? "OK" : "NG"));

	{
		bool_t pass = ping_ok
				&& (udp_ok  != 0)	/* 実施した場合は OK 必須、スキップ(-1)は許容 */
				&& (tcp_ok  != 0)
				&& (http_ok != 0);
		syslog(LOG_NOTICE, "%s: done. [TTSP_RESULT: %s]", TAG, pass ? "PASS" : "FAIL");
	}
}
