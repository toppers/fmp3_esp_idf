/*
 *  ESP32-P4 Unit PoE-P4 Ethernet 対応 - lwIP netif グルー（本体）
 *
 *  出典・雛形: wifi_p4_module/lwip_port/netif_esp_hosted.c（esp-hosted/Wi-Fi版。
 *  構造・命名・コメント文体を踏襲し、データ経路のみ esp_eth API へ置換した）。
 *  設計は docs/unit_poe_p4_ethernet_plan.md §6 を参照。
 *
 *  データ経路（アプリが esp_eth_driver_install() 後に netif_esp_eth_start() を
 *  呼ぶことで配線される。フェーズ2 は build-green 検証が目的のため、
 *  esp_eth_start() 自体は呼ばない運用もあり得る。plan §10 フェーズ2）:
 *    - TX: low_level_output → esp_eth_transmit(eth_handle, buf, len)
 *          （Wi-Fi版の esp_wifi_internal_tx と同型の直接呼出し）。
 *    - RX: esp_eth_update_input_path(eth_handle, eth_rx_cb, NULL) で登録した
 *          eth_rx_cb が、esp_eth の RX タスク文脈（emac_esp32_rx_task 相当、
 *          FMP3 タスク文脈。ISR ではない）から呼ばれる → tcpip_input()。
 *
 *  RX コンテキストが通常タスク文脈であることは esp_eth_mac_esp.c の
 *  emac_esp32_rx_task（ulTaskNotifyTake で起床する FMP3 RX タスク、
 *  eth_os/fmp3_eth_pools.c 経由）で確認済み（tcpip_input() は任意タスク文脈から
 *  安全に呼べる lwIP 公式の注入点）。
 *
 *  RX バッファの所有権（Wi-Fi版と異なる点）: esp_eth.c の eth_stack_input() は
 *  stack_input 登録時、成功/失敗いずれの経路でも buffer を解放しない
 *  （esp_eth.c 冒頭コメント・stack_input 未登録時のみ内部 free(buffer) する
 *  設計。IDF-11444 参照）。よって本コールバックが所有権を持ち、処理後に必ず
 *  free(buffer) で解放する（esp-hosted 版の
 *  esp_wifi_internal_free_rx_buffer(eb) に相当。esp_eth 側は生の malloc/free、
 *  esp_eth_mac_esp.c の emac_esp_dma_alloc_recv_buf が heap から確保したもの）。
 *
 *  【esp_netif/esp_event を経由しない方針（plan §3/§6）】本リポジトリの
 *  esp_netif/esp_event 上書きコンポーネントには実体が無いため、IDF標準の
 *  esp_eth_new_netif_glue()+esp_netif_new()/attach() は使わない。esp_eth.c
 *  本体は内部で ETH_EVENT を esp_event_post() する（無改変ソースのため）が、
 *  本ファイルはそれを購読しない。リンクアップ通知はアプリからの明示呼出し
 *  （netif_esp_eth_notify_link()）に一本化する。
 */
#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include <stdlib.h>		/* free() : esp_eth RX バッファの解放 */

#include "lwip/opt.h"
#include "lwip/tcpip.h"
#include "lwip/netif.h"
#include "lwip/etharp.h"
#include "lwip/dhcp.h"
#include "lwip/ip4_addr.h"
#include "netif/ethernet.h"

#include "esp_eth_driver.h"

#include "netif_esp_eth.h"

static struct netif		s_netif;
static esp_eth_handle_t	s_eth_handle;
static bool					s_dhcp_started;
static bool					s_ip_reported;

/*  診断カウンタ（netif_esp_eth.h 参照。実機の段階切り分け用）。 */
static volatile uint32_t	s_rx_cb_count;
static volatile uint32_t	s_tx_out_count;

/*
 *  ---- 送信（tcpip_thread 文脈。linkoutput は pbuf を解放しない＝呼出し元の
 *  責務）----
 *  esp_eth_transmit は渡したバッファを DMA 記述子/送信バッファへコピーしてから
 *  返る（esp_eth_mac_esp.c の emac_esp32_transmit、Wi-Fi版の
 *  esp_wifi_internal_tx と同じ「コピーを取ってから送信」契約）ため、チェーン
 *  pbuf を 1 個の静的バッファへ線形化してから渡す。
 */
static err_t
low_level_output(struct netif *netif, struct pbuf *p)
{
	static uint8_t	txbuf[1600];
	struct pbuf		*q;
	uint16_t		total = 0;

	(void) netif;
	for (q = p; q != NULL; q = q->next) {
		if ((size_t)(total + q->len) > sizeof(txbuf)) {
			return ERR_BUF;
		}
		memcpy(&txbuf[total], q->payload, q->len);
		total += q->len;
	}
	s_tx_out_count++;		/* 送信試行回数（診断カウンタ） */
	return (esp_eth_transmit(s_eth_handle, txbuf, total) == ESP_OK)
		   ? ERR_OK : ERR_IF;
}

/*
 *  ---- 受信コールバック（esp_eth の RX タスク文脈。esp_eth_update_input_path
 *  の stack_input 契約: esp_eth_handle_t/buffer/length/priv）----
 */
static esp_err_t
eth_rx_cb(esp_eth_handle_t hdl, uint8_t *buffer, uint32_t len, void *priv)
{
	struct pbuf	*p;

	(void) hdl;
	(void) priv;

	s_rx_cb_count++;		/* 受信フレーム到達回数（診断カウンタ。リンク+RMII の直接証拠） */

	p = pbuf_alloc(PBUF_RAW, (u16_t) len, PBUF_POOL);
	if (p != NULL) {
		(void) pbuf_take(p, buffer, len);
		if (tcpip_input(p, &s_netif) != ERR_OK) {
			pbuf_free(p);
		}
	}
	/* buffer は esp_eth の RX タスクが malloc したもの。本 cb が所有＝必ず
	 * free する（esp_eth.c の stack_input 契約、上記ファイル冒頭コメント）。 */
	free(buffer);
	return ESP_OK;
}

/*
 *  ---- netif 初期化コールバック（netif_add から一度だけ呼ばれる）----
 */
static err_t
netif_esp_eth_init(struct netif *netif)
{
	uint8_t	mac[6];

	memset(mac, 0, sizeof(mac));
	(void) esp_eth_ioctl(s_eth_handle, ETH_CMD_G_MAC_ADDR, mac);
	memcpy(netif->hwaddr, mac, sizeof(mac));
	netif->hwaddr_len = sizeof(mac);
	netif->mtu = 1500;
	netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_LINK_UP;
	netif->name[0] = 'e';
	netif->name[1] = 't';
	netif->output = etharp_output;
	netif->linkoutput = low_level_output;
	return ERR_OK;
}

/*
 *  ---- DHCP 完了検出（ポーリング不要。netif のアドレス変化毎に tcpip_thread
 *  文脈で呼ばれる）----
 */
static void
netif_status_cb(struct netif *netif)
{
	uint32_t	ip, gw;

	if (s_ip_reported || ip4_addr_isany_val(*netif_ip4_addr(netif))) {
		return;
	}
	/*
	 *  【Minor(12) 修正】FMP3 syslog の %s 遅延レンダリングの罠（既知。
	 *  スタックローカルバッファを %s で渡すと呼出し元スコープを抜けた後に
	 *  展開され不定内容になり得る）を踏まないよう、fmp_eth_sta.c と同じ
	 *  「IP アドレスをオクテット単位で %u 直接展開」方式に統一する。
	 *  ip4addr_ntoa_r 文字列化は不要（char バッファも撤去）。IP/GW は別々の
	 *  syslog 呼出しに分ける（fmp_eth_sta.c と同じ理由：1呼出しあたりの
	 *  引数個数上限で後半が未整形のまま出る制約を回避）。
	 */
	ip = ip4_addr_get_u32(netif_ip4_addr(netif));
	gw = ip4_addr_get_u32(netif_ip4_gw(netif));
	syslog(LOG_NOTICE, "netif_eth: DHCP bound ip=%u.%u.%u.%u",
			(unsigned int) (ip & 0xffU), (unsigned int) ((ip >> 8) & 0xffU),
			(unsigned int) ((ip >> 16) & 0xffU), (unsigned int) ((ip >> 24) & 0xffU));
	syslog(LOG_NOTICE, "netif_eth: gw=%u.%u.%u.%u",
			(unsigned int) (gw & 0xffU), (unsigned int) ((gw >> 8) & 0xffU),
			(unsigned int) ((gw >> 16) & 0xffU), (unsigned int) ((gw >> 24) & 0xffU));
	s_ip_reported = true;
}

/*
 *  ---- リンク up/down 処理（tcpip_callback 経由で tcpip_thread 文脈から
 *  呼ばれる。raw API はこの文脈でのみ）----
 */
static void
handle_link_up(void *ctx)
{
	(void) ctx;
	(void) esp_eth_update_input_path(s_eth_handle, eth_rx_cb, NULL);
	netif_set_link_up(&s_netif);
	netif_set_up(&s_netif);
	syslog(LOG_NOTICE, "netif_eth: link up, starting DHCP");
	(void) dhcp_start(&s_netif);
	s_dhcp_started = true;
	s_ip_reported = false;
}

static void
handle_link_down(void *ctx)
{
	(void) ctx;
	syslog(LOG_NOTICE, "netif_eth: link down");
	if (s_dhcp_started) {
		dhcp_release_and_stop(&s_netif);
		s_dhcp_started = false;
	}
	netif_set_down(&s_netif);
	netif_set_link_down(&s_netif);
	(void) esp_eth_update_input_path(s_eth_handle, NULL, NULL);
	s_ip_reported = false;
}

/*
 *  ---- 公開 API（アプリタスク文脈から呼ぶ。lwIP には触れず tcpip_callback で
 *  tcpip_thread 文脈へ委譲）----
 */
void
netif_esp_eth_notify_link(bool up)
{
	err_t	err;

	/*
	 *  【2026-07-16 修正（レビュー指摘。wifi 版 netif_esp_hosted.c と同修正）】
	 *  旧実装は戻り値を捨てていた。tcpip_callback() は tcpip mbox へノン
	 *  ブロッキングで投函し、満杯なら ERR_MEM 等を返す契約。link up 通知が
	 *  黙って失われると dhcp_start() が実行されず「DHCP がタイムアウトして
	 *  IP が取れない」という間欠フレークになる。せめて検知できるよう syslog
	 *  へ出す（ここでリトライすると呼出し元のタスク文脈をブロックしうるため、
	 *  通知に留める）。
	 */
	err = tcpip_callback(up ? handle_link_up : handle_link_down, NULL);
	if (err != ERR_OK) {
		syslog(LOG_ERROR,
				"netif_eth: ★link %s 通知の tcpip_callback 失敗 (err=%d)。"
				"tcpip mbox 輻輳の可能性。DHCP が開始されない恐れ",
				up ? "up" : "down", (int_t) err);
	}
}

uint32_t
netif_esp_eth_get_ipaddr(void)
{
	return ip4_addr_get_u32(netif_ip4_addr(&s_netif));
}

uint32_t
netif_esp_eth_get_gw(void)
{
	return ip4_addr_get_u32(netif_ip4_gw(&s_netif));
}

uint32_t
netif_esp_eth_get_rx_count(void)
{
	return s_rx_cb_count;
}

uint32_t
netif_esp_eth_get_tx_count(void)
{
	return s_tx_out_count;
}

/*
 *  ---- 初期化（tcpip_init() の init_done コールバック。tcpip_thread 起動直後に
 *  その文脈で一度だけ呼ばれる。netif_add 等の raw API はここで行う）----
 */
static void
tcpip_init_done(void *arg)
{
	ip4_addr_t	anyaddr;

	(void) arg;
	IP4_ADDR(&anyaddr, 0, 0, 0, 0);

	(void) netif_add(&s_netif, &anyaddr, &anyaddr, &anyaddr, NULL,
					 netif_esp_eth_init, tcpip_input);
	netif_set_default(&s_netif);
	netif_set_status_callback(&s_netif, netif_status_cb);
	syslog(LOG_NOTICE, "netif_eth: tcpip init done (netif added)");
}

/*
 *  ---- 起動（アプリから一度だけ呼ぶ。tcpip_init() が tcpip_thread を起動し、
 *  その文脈で tcpip_init_done() が実行される）----
 */
void
netif_esp_eth_start(esp_eth_handle_t eth_handle)
{
	s_eth_handle = eth_handle;
	tcpip_init(tcpip_init_done, NULL);
}
