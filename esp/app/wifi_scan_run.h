/*
 *  Wi-Fiスキャン（一度きり・SSID/RSSI一覧）— chip非依存インターフェース
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */
#ifndef WIFI_SCAN_RUN_H
#define WIFI_SCAN_RUN_H

#define WIFI_SCAN_MAX_RESULTS	10
#define WIFI_SCAN_SSID_BUFLEN	33	/* SSIDは最大32バイト+終端NUL */

#ifdef __cplusplus
extern "C" {
#endif

/*
 *  Wi-Fiを起動しスキャンを1回実行する（STA接続はしない・認証情報不要）。
 *  m5のAC（起動ロゴ〜IMU確認）が全て完了した後に呼ぶこと
 *  （設計 非公開作業記録/20260728-cores3-wireless/design.md §4-2と同じ理由。
 *   Wi-Fi起動中はESP_TIMER_TSKが長時間飢餓するため、m5のACと時間的に
 *   重ねてはならない）。ブロッキング呼出し（スキャン完了まで内部で
 *   ポーリング待ちする）。
 */
void	wifi_scan_run(void);

/*  直近の wifi_scan_run() で見つかったAP数（0〜WIFI_SCAN_MAX_RESULTS）。 */
int		wifi_scan_get_count(void);

/*
 *  idx番目（0始まり）のAP情報を取得する。ssid_bufへNUL終端文字列を書く
 *  （ssid_buf_lenで切り詰める）。成功時0、範囲外なら-1を返す。
 */
int		wifi_scan_get_result(int idx, char *ssid_buf, int ssid_buf_len, int *rssi_out);

#ifdef __cplusplus
}
#endif

#endif /* WIFI_SCAN_RUN_H */
