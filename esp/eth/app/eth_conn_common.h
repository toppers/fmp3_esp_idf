/*
 *  eth_conn_common: fmp_eth_probe / fmp_eth_sta が共有する Ethernet 接続確立
 *  ヘルパー（ヘッダ）
 *
 *  出典: fmp_eth_probe.c と fmp_eth_sta.c は、mac/phy alloc →
 *  esp_eth_driver_install → netif_esp_eth_start → esp_event_loop_create_default
 *  → esp_eth_start → netif_esp_eth_notify_link(true) → fmp3_eth_start_pollers()
 *  という一連の手順をほぼ逐語的に複製していた（263バグ修正パッチも両ファイルへ
 *  手作業で同内容を当てた跡がある）。本ヘルパーはこの重複を eth_p4_connect() へ
 *  切り出す（コードレビュー指摘 Major 5 対応）。
 *
 *  ★このディレクトリ(eth_p4_module/apps/common/)は wifi_p4_module/net/ と同様、
 *   chip 非依存ではないが「複数アプリが共有するヘルパー」という位置づけの
 *   ディレクトリである（esp_eth API・FMP3 API 双方に依存するため eth_p4_module
 *   内に置く。wifi_p4_module/net/net_probe_tests.c ほど汎用ではない）。
 *
 *  【スコープ（重要・実機挙動を変えないための設計）】
 *  eth_p4_connect() は「接続確立」（=ポーラ起動まで）だけを行い、DHCP による
 *  IP 取得待ちは行わない。理由: fmp_eth_probe.c は IP 取得を待たずに段階
 *  切り分け用の計装ループ（start=0 → rx>0 → tx 増加 → ip!=0 の進行を1秒周期で
 *  ログする）へ進む設計であり、DHCP 待ちを共有関数側に含めるとこの計装の
 *  意味が失われる（fmp_eth_probe.c 冒頭コメント参照）。一方 fmp_eth_sta.c は
 *  IP 取得を明示的に待ってから ping/UDP/TCP/HTTP テストへ進む。この「呼出し後
 *  の分岐が異なる」ため、DHCP 待ちループ（CONNECT_WAIT_ITERS 等）は各アプリ側に
 *  残す。
 *
 *  【エラーハンドリングの方針】
 *  eth_p4_connect() は mac/phy alloc・driver_install・esp_eth_start のいずれか
 *  が失敗した時点で以降のステップ（netif_esp_eth_notify_link/
 *  fmp3_eth_start_pollers を含む）を実行せず、直ちに失敗理由を返す。
 *  ログ出力・タスク終了処理（ext_tsk() するか、TTSP_RESULT: FAIL を出して
 *  return するか）はアプリ固有の流儀であるため、本関数では行わず呼出し元に
 *  委ねる（本関数が出すログは進行状況の記録のみ）。
 *
 *  【fmp_eth_probe.c との差分注記】旧 fmp_eth_probe.c は esp_eth_start() の
 *  戻り値を見ずに常に notify_link/start_pollers へ進んでいた（実機では
 *  esp_eth_start は常に 0 を返すため、この違いはこれまで顕在化していない）。
 *  本リファクタで esp_eth_start 失敗時は他の2失敗（mac/phy alloc・
 *  driver_install）と同様に以降の処理をスキップする形へ統一した
 *  （fmp_eth_probe.c 側の呼出し元では従来同様に ext_tsk() で終了する）。
 */
#ifndef ETH_CONN_COMMON_H
#define ETH_CONN_COMMON_H

#include "esp_eth.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 *  eth_p4_connect() の結果コード。
 *  ETH_CONN_OK 以外はいずれかのステップで失敗し、以降の接続確立処理を
 *  中断したことを表す。
 */
typedef enum {
	ETH_CONN_OK = 0,
	ETH_CONN_ERR_ALLOC,		/* mac/phy alloc 失敗（esp_eth_mac_new_esp32/esp_eth_phy_new_ip101 が NULL） */
	ETH_CONN_ERR_DRIVER_INSTALL,	/* esp_eth_driver_install 失敗 */
	ETH_CONN_ERR_ETH_START,	/* esp_eth_start 失敗 */
} eth_conn_result_t;

/*
 *  eth_p4_connect() の入力パラメータ。呼出し元固有の PHY アドレス/リセット
 *  GPIO・ログ prefix（tag）を渡す（共有関数側にハードコードしない）。
 */
typedef struct {
	uint32_t	phy_addr;	/*  SMI(PHY) アドレス（例: IP101GRI=1）。 */
	int		reset_gpio_num;	/*  PHY リセット GPIO 番号。 */
	const char	*tag;		/*  syslog prefix（例: "eth_probe" / "eth_sta"）。 */
} eth_conn_params_t;

/*
 *  eth_p4_connect: Ethernet 接続確立（mac/phy alloc → esp_eth_driver_install →
 *  netif_esp_eth_start → esp_event_loop_create_default → esp_eth_start →
 *  netif_esp_eth_notify_link(true) → fmp3_eth_start_pollers()）を行う。
 *
 *  呼出し前提: fmp3_eth_os_mark_active() を呼出し元が先に呼んでいること
 *  （esp_eth が呼ぶ xTaskCreatePinnedToCore 等を FMP3 実装へ切り替えるため。
 *  両アプリとも既存どおりタスク先頭で呼ぶ）。
 *
 *  戻り値: ETH_CONN_OK なら接続確立に成功し、*out_handle に有効な
 *  esp_eth_handle_t を設定する。失敗時は *out_handle に NULL を設定し、
 *  該当ステップの結果コードを返す。
 *
 *  out_start_err: esp_eth_start() の生の戻り値（esp_err_t）を無条件に
 *  書き込む（ETH_CONN_OK の場合も含む）。fmp_eth_probe.c の計装ログが
 *  esp_eth_start の戻り値を "start=%d" として毎秒表示するため、成功時にも
 *  値を返す必要がある（NULL 可。不要な呼出し元は渡さなくてよい）。
 *  他の2失敗（ALLOC/DRIVER_INSTALL）では esp_eth_start 自体を呼んでいない
 *  ため *out_start_err は変更しない（呼出し元は eth_conn_result_t 側で
 *  判別すること）。
 */
extern eth_conn_result_t eth_p4_connect(const eth_conn_params_t *params,
		esp_eth_handle_t *out_handle, esp_err_t *out_start_err);

#ifdef __cplusplus
}
#endif

#endif /* ETH_CONN_COMMON_H */
