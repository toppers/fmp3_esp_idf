/*
 *  net_probe_tests: lwIP socket/raw API による通信疎通テスト集（ヘッダ）
 *
 *  ★このディレクトリ(wifi_p4_module/net/)はチップ非依存である。将来のリポジトリ
 *   統合時に、ESP32-P4/S3 等が共有する共通ディレクトリへそのまま移す想定で書く。
 *   依存は lwIP の BSD socket / raw API と FMP3 の dly_tsk/syslog のみに限定し、
 *   esp-hosted / esp_wifi / チップ固有ヘッダには依存させないこと。
 *
 *  出典: esp32_s3 プロジェクト（~/TOPPERS/esp32_s3/wifi/app/wifi_sta.c）の
 *  tcp_client_test / udp_client_test / http_client_test を土台に、引数で接続先を
 *  受ける汎用関数へ整理した（2026-07-10 流用）。ping は新規（raw ICMP）。
 */
#ifndef NET_PROBE_TESTS_H
#define NET_PROBE_TESTS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 *  (c) ping: raw ICMP echo を gw_be へ count 回送る。返信数を返す。
 *  gw_be はネットワークバイトオーダの IPv4 アドレス。PC 側準備不要。
 *  now_us: マイクロ秒単調時刻を返すコールバック（RTT 計測用）。NULL 可
 *  （NULL の場合 RTT を出さない）。チップ非依存を保つため時刻源はアプリが供給する
 *  （P4 では esp_timer_get_time をラップして渡す）。
 */
extern int net_probe_ping(uint32_t gw_be, int count, uint32_t rcv_tmo_ms,
		uint64_t (*now_us)(void));

/*
 *  (a) UDP エコー: server_be:port へ sendto → recv。往復成功で 1、失敗で 0。
 */
extern int net_probe_udp_echo(uint32_t server_be, uint16_t port, uint32_t rcv_tmo_ms);

/*
 *  (b) TCP エコー: server_be:port へ connect → send → recv。往復成功で 1、失敗で 0。
 */
extern int net_probe_tcp_echo(uint32_t server_be, uint16_t port, uint32_t rcv_tmo_ms);

/*
 *  (d) HTTP GET: server_be:port へ HTTP/1.0 GET を送り、応答を受信。
 *  ステータス行と受信バイト数をログ出力。応答受信成功で 1、失敗で 0。
 */
extern int net_probe_http_get(uint32_t server_be, uint16_t port, const char *path,
		uint32_t rcv_tmo_ms);

#ifdef __cplusplus
}
#endif

#endif /* NET_PROBE_TESTS_H */
