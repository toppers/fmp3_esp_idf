/*
 *  Wi-Fiスキャン（一度きり・SSID/RSSI一覧）実装
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  m5_factory_demo の段3（Wi-Fiスキャン）専用。STA接続・DHCP・ソケット
 *  通信は行わない（esp/app/wifi_sta.cとは別物・認証情報不要）。
 *  bring-upシーケンスはesp/app/wifi_scan.c（孤児・CMake未統合のまま）と
 *  esp/app/wifi_sta.cのLX6/S3チップ分岐を踏襲する。
 */
#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include "wifi_scan_run.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_shim.h"

static volatile bool_t	scan_done;

static struct {
	char	ssid[WIFI_SCAN_SSID_BUFLEN];
	int		rssi;
}	g_scan_results[WIFI_SCAN_MAX_RESULTS];
static int	g_scan_count;

static void
wifi_scan_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	if (id == WIFI_EVENT_SCAN_DONE) {
		scan_done = true;
	}
}

void
wifi_scan_run(void)
{
	wifi_init_config_t	cfg = WIFI_INIT_CONFIG_DEFAULT();
	esp_err_t			err;
	uint16_t			n;
	int					i;
	int					waited;

	g_scan_count = 0;

	syslog(LOG_NOTICE, "wifi_scan_run: begin");

#if defined(TOPPERS_ESP32_LX6)
	/*  無印ESP32：ROM newlib syscall stub table初期化。M5_USE_ESP_SHIM合成
	 *  構成では m5_rom_libc_esp32.c 側の呼出し（m5_factory_demo.c）は
	 *  コンパイルごと除外される（同ファイル冒頭の
	 *  `#if defined(TOPPERS_LX6_PROCEED_TO_KERNEL) && !defined(M5_USE_ESP_SHIM)`
	 *  ガード参照）ため、ここが唯一の呼出し箇所である（「既に1回呼ばれている」
	 *  は誤り・m5_cores3_eval.cも同じ理由でこの関数を一切呼ばない）。 */
	{
		extern void	esp32_rom_libc_init(void);
		esp32_rom_libc_init();
	}
#endif

	/*  osiシム（ヒープ・時刻源・同期オブジェクトプール）を初期化する。
	 *  m5のヒープ前倒し初期化（esp_shim_heap_init_once、m5_factory_demo.cの
	 *  main_task内で既に呼ばれている）とは別物——こちらはタイマタスク起動・
	 *  PSA crypto初期化を含むフル初期化で、esp_wifi_init前に必須。冪等。 */
	esp_shim_initialize();

	(void) esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
									  wifi_scan_event_handler, NULL);

	/*  coexアダプタ登録（esp_wifi_init前に必須）。 */
	esp_shim_coex_adapter_register();

	/*  WiFiモジュールのクロックを有効化する。 */
	{
		extern void	wifi_module_enable(void);
		wifi_module_enable();
	}

	/*  SAR系(ADC/PWDET/温度センサ)ペリフェラルの電源初期化。 */
	{
		extern void	sar_periph_ctrl_init(void);
		sar_periph_ctrl_init();
	}

#if defined(TOPPERS_ESP32_LX6)
	/*  無印ESP32：CPUクロックPLL昇圧はsoftware_init_hookで既に実施済み。
	 *  S3固有のクロック初期化は無印では呼ばない（呼ぶとPLL/regi2c破壊で
	 *  ハングする。wifi_sta.cと同じ理由）。 */
#elif defined(TOPPERS_ESP_WIFI_SYSCLK_PLL)
	{
		extern void	esp_wifi_clock_init_pll(void);
		esp_wifi_clock_init_pll();
	}
#else
	{
		extern int	esp_bbpll_enable_480m(void);
		(void) esp_bbpll_enable_480m();
	}
#endif

	cfg.nvs_enable = 0;		/* NVSを切り離す（スキャンには不要） */
	/*  TXバッファを動的mallocから静的プールへ（wifi_sta.cと同じ理由・値。
	 *  持続高レート送信でのTXバッファ枯渇→自己ロックという既知問題
	 *  （JTAG_DEBUG.md追記30）はスキャンのプローブ要求数程度では起きない
	 *  想定だが、既存の防御的な既定を意図的に外す理由が無いため揃える）。 */
	cfg.tx_buf_type = 0;			/* 0=静的TXバッファ */
	cfg.static_tx_buf_num = 16;		/* 16*~1.6KB。初期化時に一括確保 */

	err = esp_wifi_init(&cfg);
	syslog(LOG_NOTICE, "wifi_scan_run: esp_wifi_init -> %d", (int_t) err);
	if (err != 0) {
		return;
	}
	(void) esp_wifi_set_mode(WIFI_MODE_STA);
	(void) esp_wifi_set_storage(WIFI_STORAGE_RAM);
	(void) esp_wifi_set_ps(WIFI_PS_NONE);

	err = esp_wifi_start();
	syslog(LOG_NOTICE, "wifi_scan_run: esp_wifi_start -> %d", (int_t) err);
	if (err != 0) {
		return;
	}

	scan_done = false;
	err = esp_wifi_scan_start(NULL, false);
	syslog(LOG_NOTICE, "wifi_scan_run: esp_wifi_scan_start -> %d", (int_t) err);
	if (err != 0) {
		return;
	}

	/*  最大10秒待つ（wifi_scan.cの無条件whileループと違い、スキャン完了
	 *  イベントが来ない異常時でも無限待ちにしない）。 */
	for (waited = 0; waited < 200 && !scan_done; waited++) {
		dly_tsk(50000);		/* 50ms */
	}
	if (!scan_done) {
		syslog(LOG_NOTICE, "wifi_scan_run: タイムアウト（スキャン未完了）");
		return;
	}

	n = 0;
	(void) esp_wifi_scan_get_ap_num(&n);
	syslog(LOG_NOTICE, "wifi_scan_run: found %d APs", (int_t) n);
	{
		static wifi_ap_record_t	recs[WIFI_SCAN_MAX_RESULTS];
		uint16_t				want = (n > WIFI_SCAN_MAX_RESULTS) ? WIFI_SCAN_MAX_RESULTS : n;

		if (esp_wifi_scan_get_ap_records(&want, recs) == 0) {
			for (i = 0; i < (int) want; i++) {
				strncpy(g_scan_results[i].ssid, (const char *) recs[i].ssid,
						WIFI_SCAN_SSID_BUFLEN - 1);
				g_scan_results[i].ssid[WIFI_SCAN_SSID_BUFLEN - 1] = '\0';
				g_scan_results[i].rssi = (int) recs[i].rssi;
				syslog(LOG_NOTICE, "wifi_scan_run:  AP[%d] rssi=%d SSID=%s",
					   i, (int_t) recs[i].rssi, (char *) recs[i].ssid);
			}
			g_scan_count = (int) want;
		}
	}
	syslog(LOG_NOTICE, "wifi_scan_run: done, count=%d", (int_t) g_scan_count);

	/*
	 *  段4（2026-08-02）: スキャン結果を取り出したらWi-Fiを止める。
	 *
	 *  【経緯】段4でSDテストを本関数の後ろへ足したところ、SDの最初の
	 *  SPI転送（CID/CSD読み出し）で恒久ハングした（`[SDXFER] ==>
	 *  spi_device_transmit` の出口が出ない＝コードが自ら "H4" と
	 *  名付けている状態。実機ログ
	 *  `非公開作業記録/20260802-m5-factory-demo/evidence/task-3-boot.log`）。
	 *  段0では**Wi-Fi無しの構成**で同じSDドライバが完動している
	 *  （2個体で生セクタ読み出しまで成功）ため、「Wi-Fi同居がH4の原因」
	 *  という仮説を立て、本呼出しでそれを検証した。
	 *
	 *  【結果：仮説は反証された（2026-08-03実機確認）】
	 *  `esp_wifi_stop()`は成功（戻り値0）し、Wi-Fiは実際に停止したが、
	 *  **H4は解消しなかった**（同じ`spi_device_transmit`地点で同様に
	 *  ハング、`task-3d-wifistop.log`）。⇒ **H4の真因はWi-Fi同居ではない
	 *  ——本呼出しは効果が実証されていない**（原因調査は継続中、
	 *  `非公開作業記録/20260802-m5-factory-demo/tasklist.md`段4参照）。
	 *
	 *  【それでも残す理由】設計 `非公開作業記録/20260728-cores3-wireless/
	 *  design.md`§4-2は「Wi-Fi起動後は締切の無い観測ループだけを回す」と
	 *  定めており、スキャン専用の本構成ではスキャン完了後にWi-Fiを
	 *  止めておくこと自体は規則に沿った健全化である（H4の修正としては
	 *  無効だったが、副作用も無い——スキャン結果は既に`g_scan_results[]`
	 *  へコピー済みなのでblob側の状態は要らない。`esp_wifi_deinit()`まで
	 *  は行わない——本ポートのシムで未検証の経路が増えるため、
	 *  止めるだけに留める）。
	 */
	{
		extern void	m5_log_now_u32(const char *msg, unsigned int v);
		esp_err_t	serr = esp_wifi_stop();

		syslog(LOG_NOTICE, "wifi_scan_run: esp_wifi_stop -> %d", (int_t) serr);
		/*  LOGTASKは本合成構成で起動バナー以降ずっと無音という既知問題
		 *  （W-10）があるため、判定に使う行はUART直書き側にも出す。 */
		m5_log_now_u32("[WIFISCAN] esp_wifi_stop()=", (unsigned int) serr);
	}

#ifdef ESP_SHIM_HEAP_STATS
	/*  最終レビューM-3対応：静的TXバッファ(a68d711)採用によるヒープ
	 *  実消費量を実測する（seam-lx6-m5-wifiと同じ仕組み、
	 *  m5_cores3_eval.cの対応ブロックと同型）。 */
	{
		extern size_t	esp_shim_heap_total(void);
		extern size_t	esp_shim_heap_peak_used(void);
		extern void	m5_log_now_u32(const char *msg, unsigned int v);
		extern void	m5_log_now(const char *msg);
		size_t	total = esp_shim_heap_total();
		size_t	peak  = esp_shim_heap_peak_used();

		m5_log_now_u32("[SHIM-HEAP] 総量(バイト)=", (unsigned int) total);
		if (peak == (size_t) -1) {
			m5_log_now("[SHIM-HEAP] VERDICT shimheap=INCONCLUSIVE_NEVER_ALLOCATED");
		} else {
			m5_log_now_u32("[SHIM-HEAP] ピーク使用(バイト)=", (unsigned int) peak);
			m5_log_now_u32("[SHIM-HEAP] 最小空き(バイト)=",
						   (unsigned int)(total - peak));
		}
	}
#endif /* ESP_SHIM_HEAP_STATS */
}

int
wifi_scan_get_count(void)
{
	return(g_scan_count);
}

int
wifi_scan_get_result(int idx, char *ssid_buf, int ssid_buf_len, int *rssi_out)
{
	if (idx < 0 || idx >= g_scan_count || ssid_buf == NULL || ssid_buf_len <= 0) {
		return(-1);
	}
	strncpy(ssid_buf, g_scan_results[idx].ssid, (size_t)(ssid_buf_len - 1));
	ssid_buf[ssid_buf_len - 1] = '\0';
	if (rssi_out != NULL) {
		*rssi_out = g_scan_results[idx].rssi;
	}
	return(0);
}
