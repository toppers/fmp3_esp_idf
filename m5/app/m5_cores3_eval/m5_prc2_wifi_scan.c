/*
 *  TOPPERS/FMP3 ESP32-S3/LX6 移植 — 段3-4c（Q1(i-b) 本題）:
 *  Wi-Fi/BT スタックは PRC1 に pin したまま、PRC2 のアプリタスクから
 *  Wi-Fi API（スキャン）を叩く。
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  ------------------------------------------------------------------
 *  esp/app/wifi_scan_run.c を使わない理由（段3-2b の advisor 助言を踏襲）
 *  ------------------------------------------------------------------
 *  同ファイルは自前で esp_wifi_init を呼ぶ（自己完結）。PRC1 の
 *  wifi_sta_run() が esp_wifi_init/_start/_connect を終えた**後**の状態に
 *  対して、本ファイルは esp_wifi_scan_start() **だけ**を呼ぶ。
 *  esp_wifi_scan_start() は「初期化済みならどのタスクから呼んでもよい」
 *  設計であり（esp-idf/components/esp_wifi/include/esp_wifi.h:522 の注記は
 *  「接続試行中に呼ぶと ESP_ERR_WIFI_STATE を返す」であって未定義動作では
 *  ない）、初期化そのものを二重に行う心配が無い。
 *
 *  ------------------------------------------------------------------
 *  なぜ PRC1 からの合図を待つか
 *  ------------------------------------------------------------------
 *  m5_cores3_eval.c の main_task は M5GFX/M5Unified/センサ収集の長い
 *  診断一式（数十秒〜数百秒）を終えてから wifi_sta_run() を呼ぶ
 *  （設計 §4-2「優先度でなく時間で分ける」）。本タスクはその完了を
 *  `m5_prc2_wifi_ready`（PRC1 が wifi_sta_run() から戻った直後に立てる）
 *  で待つ。有界（`WIFI_SCAN_WAIT_MAX_SEC`）で、無応答なら諦めて記録する
 *  ——無言でハングしない。
 *
 *  ------------------------------------------------------------------
 *  発見 AP の扱い（秘密でないが、環境の識別情報ではある）
 *  ------------------------------------------------------------------
 *  スキャン結果の SSID は本プロジェクトの秘密（wifi_credentials.sh の
 *  SSID/PASS/BSSID）とは別物だが、物理環境の近隣 AP を識別し得る情報
 *  なので、**件数のみ**をログに出し、SSID 文字列そのものは出さない。
 */

#include <kernel.h>
#include <t_syslog.h>

#if (TNUM_PRCID >= 2) && defined(M5_PRC2_WIFI_SCAN)

#include "esp_wifi.h"

extern void	m5_log_now(const char *msg);
extern void	m5_log_now_u32(const char *msg, unsigned int val);

/*  PRC1（main_task）が wifi_sta_run() から戻った直後に 1 を立てる。
 *  m5_cores3_eval.c 側で extern 宣言して書く。 */
volatile uint32_t	m5_prc2_wifi_ready;

/*  1s 刻みでポーリングする。診断一式が数百秒かかり得るため長めに取る
 *  （段3-4b の 300 秒連続採取で、wifi_sta_run() 到達は採取窓の終盤
 *  だった。それでも「無応答なら諦める」という有界性は保つ）。 */
#define WIFI_SCAN_WAIT_MAX_SEC	600U

/*  段3-4c の実測（logs/capture-scan.log.UNREDACTED）: wifi_sta_run() が
 *  タスクとして「戻った」時点でも、ドライバ内部の STA ステートマシンは
 *  まだ connecting の後始末（WIFI_EVENT id=5／DISCONNECTED）を続けており、
 *  esp_wifi_scan_start() が ESP_ERR_WIFI_STATE(0x3006) で拒否された。
 *  PRC1 側が「完全に idle になった」ことを能動的に通知する設計へは
 *  まだ変えていない——代わりに、ESP_ERR_WIFI_STATE を見たら有界回数だけ
 *  待ってリトライする（当てずっぽうの固定待ち時間を延ばすより自己修復的、
 *  という advisor 助言に基づく。段3-4d 予定として未実機検証）。 */
#define WIFI_SCAN_RETRY_MAX	10U
#define WIFI_SCAN_RETRY_WAIT_SEC	2U

void
core1_wifi_scan_task(EXINF exinf)
{
	uint32_t	n;
	esp_err_t	err;

	(void) exinf;

	for (n = 0U; n < WIFI_SCAN_WAIT_MAX_SEC && m5_prc2_wifi_ready == 0U; n++) {
		(void) dly_tsk(1000000U);	/* 1s */
	}
	if (m5_prc2_wifi_ready == 0U) {
		m5_log_now_u32("[PRC2-WIFI] タイムアウト: 合図が来なかった(秒)=",
					   WIFI_SCAN_WAIT_MAX_SEC);
		for (;;) {
			(void) dly_tsk(1000000U);
		}
	}

	m5_log_now("[PRC2-WIFI] PRC2 タスクから esp_wifi_scan_start（Q1(i-b)）");
	for (n = 0U; n < WIFI_SCAN_RETRY_MAX; n++) {
		/*  block=true（同期）。NULL＝既定設定（全チャネル走査）。 */
		err = esp_wifi_scan_start(NULL, true);
		m5_log_now_u32("[PRC2-WIFI] esp_wifi_scan_start -> ", (unsigned int)(int) err);
		if (err != ESP_ERR_WIFI_STATE) {
			break;
		}
		/*  ドライバがまだ connecting の後始末中。有界回数だけ待って
		 *  リトライする（当てずっぽうの固定待ち時間ではなく、ドライバ自身の
		 *  応答を条件にする）。 */
		m5_log_now_u32("[PRC2-WIFI] ESP_ERR_WIFI_STATE、リトライ待ち(秒)=",
					   WIFI_SCAN_RETRY_WAIT_SEC);
		(void) dly_tsk((TMO)(WIFI_SCAN_RETRY_WAIT_SEC * 1000000U));
	}

	if (err == ESP_OK) {
		uint16_t	num = 0U;
		esp_err_t	err2 = esp_wifi_scan_get_ap_num(&num);

		m5_log_now_u32("[PRC2-WIFI] esp_wifi_scan_get_ap_num -> ",
					   (unsigned int)(int) err2);
		if (err2 == ESP_OK) {
			/*  件数のみ。SSID 文字列は出さない（本ファイル冒頭コメント）。 */
			m5_log_now_u32("[PRC2-WIFI] 発見 AP 数=", (unsigned int) num);
		}
	}

	m5_log_now("[PRC2-WIFI] 完了");
	for (;;) {
		(void) dly_tsk(1000000U);
	}
}

#endif /* (TNUM_PRCID >= 2) && defined(M5_PRC2_WIFI_SCAN) */
