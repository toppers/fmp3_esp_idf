/*
 *  esp/app/wifi_sta.c の ESP32-C5 分岐（計画 3 段4 dispatch B、Task 4/5、2026-09-16）
 *  ==========================================================================
 *  wifi_sta.c が既存の空行 1 本（WIFI_STA_HEAP_REPORT の定義の直後、C6 の計器ブロック
 *  `#if defined(TOPPERS_ESP32C6)` の前）を `#include "wifi_sta_c5.inc"` に置き換えて読む。
 *  全体が #if defined(TOPPERS_ESP32C5)。置き方の理由（seam-c6-wifi golden の DWARF
 *  感受性、3 形）は esp/shim/esp_wifi_adapter_c5.inc 冒頭と
 *  非公開作業記録/20260915-c5-plan/stage4/asp3-c5-inventory.md 4 節。
 *
 *  wifi_sta.c の本流は C6 段4 が置いた hook マクロ WIFI_STA_C6_*（TRACE / USJ_SNAP /
 *  SET_ERR / SHIM_REPORT / SCAN / STAMP / W2_REPORT）と変数名 wifi_sta_c6_*（err_init /
 *  err_start / t_connected_ms / t_gotip_ms / scan_done / scan_evt_status /
 *  scan_evt_number）で計器を呼ぶ。名前は C6 のものだが hook の位置は共通なので、
 *  C5 は**同じ名前**に C5 の実装を束縛する（本ファイル）。共通側は C6 ブロックの
 *  `#else`（非 C6 の no-op 定義）を `#elif !defined(TOPPERS_ESP32C5)` に、SCAN_DONE
 *  イベントの `#if` を `|| (C5 && A1_C5_WIFI_SCAN)` に、connect-timeout の
 *  WIFI_STA_HEAP_REPORT の `#if C6` を `|| C5` に（同じ行数）。
 *
 *  出す行（既定）: [C5-SHIM] 4 行（init/start 戻り値、acre 失敗、ring/live、割込み数）、
 *  `wifi_sta(c5): scan done in N ms, found N APs`（AC-5a。SSID は伏字 <SSID-N>、RSSI と ch、
 *  2.4 GHz / 5 GHz の本数）、APM 読み戻し（scan 後と終端）、[C5-W2]。A1_C5_WIFI_DIAG で
 *  esp_wifi_scan_start の戻り値、int_delta、[C5-SCAN]、[C5-INTR] の帳簿が加わる。
 *  C6 の USJ/boot トレース（A1_C6_BOOT_TRACE 等）は持ち込まない（C5 の USJ は段2/3 で
 *  3 修正込み、真cold 3/3 が hello で通っている）。
 */
#if defined(TOPPERS_ESP32C5)

#include "esp_shim_ring.h"
extern volatile uint32_t	esp_shim_tsk_acre_fail;
extern volatile uint32_t	esp_shim_tsk_mact_fail;
extern volatile uint32_t	esp_shim_tsk_live;
extern volatile uint32_t	esp_shim_int_count[];
extern void	esp_wifi_adapter_c5_apm_readback(const char *tag);	/* esp/shim/esp_wifi_adapter_c5.inc */
extern void	esp_wifi_adapter_c5_diag_dump(void);

#if defined(A1_C5_WIFI_DIAG)
#define WIFI_STA_C5_DIAG_SYSLOG(...)	syslog(__VA_ARGS__)
#define WIFI_STA_C5_DIAG_DUMP()			esp_wifi_adapter_c5_diag_dump()
#else /* A1_C5_WIFI_DIAG */
#define WIFI_STA_C5_DIAG_SYSLOG(...)	((void) 0)
#define WIFI_STA_C5_DIAG_DUMP()			((void) 0)
#endif /* A1_C5_WIFI_DIAG */

/*  C6 名の hook 変数を C5 名へ（本流の参照はこの名前で書かれている）  */
#define wifi_sta_c6_err_init		wifi_sta_c5_err_init
#define wifi_sta_c6_err_start		wifi_sta_c5_err_start
#define wifi_sta_c6_t_connected_ms	wifi_sta_c5_t_connected_ms
#define wifi_sta_c6_t_gotip_ms		wifi_sta_c5_t_gotip_ms
#define wifi_sta_c6_scan_done		wifi_sta_c5_scan_done
#define wifi_sta_c6_scan_evt_status	wifi_sta_c5_scan_evt_status
#define wifi_sta_c6_scan_evt_number	wifi_sta_c5_scan_evt_number

static int		wifi_sta_c5_err_init  = -1;
static int		wifi_sta_c5_err_start = -1;
static uint32_t	wifi_sta_c5_t_connected_ms;		/* CONNECTED の時点（ms、0 = 未到達） */
static uint32_t	wifi_sta_c5_t_gotip_ms;			/* GOT IP の時点 */

/*  blob 用線（intr_num 1..15、shim_isr_tbl の添字）の割込み回数の合計  */
static uint32_t
wifi_sta_c5_int_total(void)
{
	uint32_t	n, s = 0U;

	for (n = 1U; n <= 15U; n++) {
		s += esp_shim_int_count[n];
	}
	return(s);
}

/*
 *  W1 = scan（A1_C5_WIFI_SCAN、既定 ON）: esp_wifi_start の直後、esp_wifi_connect の前に
 *  esp_wifi_scan_start(NULL, false)（active、全 ch = dual-band blob なら 2.4/5 GHz）を 1 回。
 *  SSID は出さない（<SSID-N>）。ch > 14 を 5 GHz と数える（D8: 5 GHz は記録のみ）。
 */
#if defined(A1_C5_WIFI_SCAN)
#define WIFI_STA_C5_SCAN_MAX	24
static volatile bool_t	wifi_sta_c5_scan_done;
static volatile int		wifi_sta_c5_scan_evt_status = -1;
static volatile int		wifi_sta_c5_scan_evt_number = -1;
static int				wifi_sta_c5_scan_err   = -1;	/* esp_wifi_scan_start の戻り値 */
static int				wifi_sta_c5_scan_aps   = -1;	/* AP 数、-1 = 未到達 */
static int				wifi_sta_c5_scan_aps5g = -1;	/* うち ch > 14 */
static uint32_t			wifi_sta_c5_scan_ms;
static uint32_t			wifi_sta_c5_scan_int;			/* scan 中の blob 線割込みの増分 */

static void
wifi_sta_c5_scan_run(void)
{
	static wifi_ap_record_t	recs[WIFI_STA_C5_SCAN_MAX];
	esp_err_t				err;
	SYSTIM					t0, t1;
	uint32_t				ic0;
	uint16_t				n = 0;
	uint16_t				want;
	int						waited;
	int						i, n5g = 0;

	wifi_sta_c5_scan_done = false;
	ic0 = wifi_sta_c5_int_total();
	(void) get_tim(&t0);
	err = esp_wifi_scan_start(NULL, false);
	wifi_sta_c5_scan_err = (int) err;
	if (err != 0) {
		syslog(LOG_NOTICE, "wifi_sta(c5): esp_wifi_scan_start -> %d", (int_t) err);
		return;
	}
	WIFI_STA_C5_DIAG_SYSLOG(LOG_NOTICE, "wifi_sta(c5): esp_wifi_scan_start -> %d", (int_t) err);
	/*  最大 20 秒（dual-band は ch が多い。10 ms 刻み）  */
	for (waited = 0; waited < 2000 && !wifi_sta_c5_scan_done; waited++) {
		dly_tsk(10000);
	}
	(void) get_tim(&t1);
	wifi_sta_c5_scan_ms  = (uint32_t) ((t1 - t0) / 1000U);
	wifi_sta_c5_scan_int = wifi_sta_c5_int_total() - ic0;
	if (!wifi_sta_c5_scan_done) {
		syslog(LOG_NOTICE, "wifi_sta(c5): scan TIMEOUT after %u ms int_delta=%u",
			   (uint_t) wifi_sta_c5_scan_ms, (uint_t) wifi_sta_c5_scan_int);
		esp_wifi_adapter_c5_apm_readback("after-scan-timeout");
		return;
	}
	err = esp_wifi_scan_get_ap_num(&n);
	wifi_sta_c5_scan_aps = (err == 0) ? (int) n : -1;
	syslog(LOG_NOTICE,
		   "wifi_sta(c5): scan done in %u ms, found %d APs (err=%d) evt_status=%d evt_number=%d",
		   (uint_t) wifi_sta_c5_scan_ms, (int_t) n, (int_t) err,
		   (int_t) wifi_sta_c5_scan_evt_status, (int_t) wifi_sta_c5_scan_evt_number);
	WIFI_STA_C5_DIAG_SYSLOG(LOG_NOTICE, "wifi_sta(c5): scan int_delta=%u", (uint_t) wifi_sta_c5_scan_int);
	want = (n > WIFI_STA_C5_SCAN_MAX) ? WIFI_STA_C5_SCAN_MAX : n;
	err = esp_wifi_scan_get_ap_records(&want, recs);
	if (err != 0) {
		syslog(LOG_NOTICE, "wifi_sta(c5): esp_wifi_scan_get_ap_records -> %d", (int_t) err);
		return;
	}
	for (i = 0; i < (int) want; i++) {
		/*  SSID は出さない（伏字）。RSSI と ch のみ。  */
		syslog(LOG_NOTICE, "wifi_sta(c5):  AP[%d] <SSID-%d> rssi=%d ch=%d",
			   i, i, (int_t) recs[i].rssi, (int_t) recs[i].primary);
		if (recs[i].primary > 14) {
			n5g++;
		}
	}
	wifi_sta_c5_scan_aps5g = n5g;
	syslog(LOG_NOTICE, "wifi_sta(c5): scan bands: 2.4GHz=%d 5GHz=%d (of %d listed)",
		   (int_t) ((int) want - n5g), (int_t) n5g, (int_t) want);
	/*  APM: scan 後に例外ラッチ（modem の DMA 拒否）を読む（C6 段4 Task 5 の検出器）。  */
	esp_wifi_adapter_c5_apm_readback("after-scan");
}
#define WIFI_STA_C6_SCAN()	wifi_sta_c5_scan_run()
#define WIFI_STA_C5_SCAN_REPORT(tag) \
	syslog(LOG_NOTICE, "[C5-SCAN] %s scan_start=%d aps=%d aps5g=%d ms=%u", \
		   tag, (int_t) wifi_sta_c5_scan_err, (int_t) wifi_sta_c5_scan_aps, \
		   (int_t) wifi_sta_c5_scan_aps5g, (uint_t) wifi_sta_c5_scan_ms)
#else /* A1_C5_WIFI_SCAN */
#define WIFI_STA_C6_SCAN()				((void) 0)
#define WIFI_STA_C5_SCAN_REPORT(tag)	((void) 0)
#endif /* A1_C5_WIFI_SCAN */

/*  真cold は起動直後の行を取りこぼす（E2）ので、戻り値とカウンタを終端で再表示する。  */
static void
wifi_sta_c5_shim_report(const char *tag)
{
	syslog(LOG_NOTICE, "[C5-SHIM] %s esp_wifi_init=%d esp_wifi_start=%d",
		   tag, (int_t) wifi_sta_c5_err_init, (int_t) wifi_sta_c5_err_start);
	syslog(LOG_NOTICE,
		   "[C5-SHIM] %s tsk_acre_fail=%u tsk_mact_fail=%u sem_acre_fail=%u mtx_acre_fail=%u",
		   tag, (uint_t) esp_shim_tsk_acre_fail, (uint_t) esp_shim_tsk_mact_fail,
		   (uint_t) esp_shim_sem_acre_fail, (uint_t) esp_shim_mtx_acre_fail);
	syslog(LOG_NOTICE,
		   "[C5-SHIM] %s ring_create=%u ring_create_fail=%u tsk_live=%u sem_live=%u",
		   tag, (uint_t) esp_shim_ring_n_create, (uint_t) esp_shim_ring_n_create_fail,
		   (uint_t) esp_shim_tsk_live, (uint_t) esp_shim_sem_live);
	syslog(LOG_NOTICE,
		   "[C5-SHIM] %s int_total=%u int_count[1]=%u mtx_lock_fail=%u",
		   tag, (uint_t) wifi_sta_c5_int_total(), (uint_t) esp_shim_int_count[1],
		   (uint_t) esp_shim_mtx_lock_fail);
	WIFI_STA_C5_SCAN_REPORT(tag);
	WIFI_STA_C5_DIAG_DUMP();
	esp_wifi_adapter_c5_apm_readback(tag);
}

#define WIFI_STA_C6_TRACE(code)			((void) 0)
#define WIFI_STA_C6_USJ_SNAP(i)			((void) 0)
#define WIFI_STA_C6_SET_ERR(var, e)		(var = (int) (e))
#define WIFI_STA_C6_SHIM_REPORT(tag)	wifi_sta_c5_shim_report(tag)
#define WIFI_STA_C6_STAMP(var) \
	do { SYSTIM _t; (void) get_tim(&_t); (var) = (uint32_t) (_t / 1000U); } while (0)
/*
 *  [C5-W2]: W2 の時刻に加えて、接続中なら関連付け先の一次チャネルと RSSI を出す
 *  （段4 Task 6。band は ch 番号から読む: 1..14 = 2.4 GHz、36 以上 = 5 GHz）。
 *  SSID/BSSID は出さない（ログに identity を残さないため。ch と rssi のみ）。
 */
static void
wifi_sta_c5_w2_report(const char *tag)
{
	wifi_ap_record_t	ap;
	int		ch = 0, rssi = 0;

	if (wifi_sta_c5_t_connected_ms != 0U && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
		ch = (int) ap.primary;
		rssi = (int) ap.rssi;
	}
	syslog(LOG_NOTICE, "[C5-W2] %s t_connected_ms=%u t_gotip_ms=%u assoc_ch=%d assoc_rssi=%d",
		   tag, (uint_t) wifi_sta_c5_t_connected_ms, (uint_t) wifi_sta_c5_t_gotip_ms,
		   ch, rssi);
}
#define WIFI_STA_C6_W2_REPORT(tag)		wifi_sta_c5_w2_report(tag)

#endif /* TOPPERS_ESP32C5 */
