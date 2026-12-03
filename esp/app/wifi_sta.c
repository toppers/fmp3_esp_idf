/*
 *  Wi-Fi STA接続デモ（ESP32-S3 / FMP3）
 *
 *  esp_wifi_init → set_mode(STA) → start → set_config(SSID/PASS) → connect を実行し、
 *  WPA2 4-way handshake を経てAPへ接続する。接続成否は WIFI_EVENT_STA_CONNECTED /
 *  STA_DISCONNECTED(reason) で判定・表示する（本物の wpa_supplicant + mbedtls PSA
 *  crypto を使用。build_wpa_libs.sh でアーカイブ化）。
 *
 *  接続先はコンパイル時に -DWIFI_STA_SSID=... -DWIFI_STA_PASS=... で指定する
 *  （build_wifi_xip.sh へ -o 追加、または build_incflags.txt で定義）。
 */
#include <kernel.h>
#include <t_syslog.h>
#if defined(TOPPERS_ESP32C6)
#include <sil.h>		/* 段4 Task 4 診断（USJ の再武装プローブ）  */
#endif
#include <string.h>
#include <stdio.h>		/* snprintf */
#include "wifi_sta.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_shim.h"
#include "netif_esp32s3.h"		/* lwIP netif グルー（DHCP/IP取得） */
#include "lwip/sockets.h"		/* BSDソケット（クライアント） */
#include "lwip/inet.h"
#include "lwip/errno.h"

/*
 *  BL-E-1（2026-08-07）: シムヒープ `heap_area` の高水位を読む。
 *
 *  なぜ要るか: `ESP_SHIM_HEAP_SIZE = 124KB` を削れるかは使用量で決まるが、
 *  最も逼迫している 3 構成（seam-s3-wifi / seam-s3-ble / seam-lx6-wifi）は
 *  一度も測られていない（esp/shim/esp_shim.c:628 の記録）。読み出し口は
 *  esp_shim_heap_total() / esp_shim_heap_peak_used() として既に在るが、
 *  これらの構成では呼ぶ場所が無かった。
 *
 *  wifi_scan_run.c の同型ブロックは m5_log_now_u32 を使うが、
 *  それは m5 構成でしかリンクされない。ここでは syslog を使う。
 *  引数は 5 個まで（6 個目が出ないことを 2026-08-07 に実測している）。
 *
 *  既定 OFF（-DA1_SHIM_HEAP_STATS=ON のときだけ）。golden は 1 バイトも変わらない。
 */
#if defined(ESP_SHIM_HEAP_STATS) && defined(TOPPERS_APP_HEAP_REPORT)
#define WIFI_STA_HEAP_REPORT(tag)	wifi_sta_heap_report(tag)
static void
wifi_sta_heap_report(const char *tag)
{
	extern size_t	esp_shim_heap_total(void);
	extern size_t	esp_shim_heap_peak_used(void);
	size_t			total = esp_shim_heap_total();
	size_t			peak  = esp_shim_heap_peak_used();

	if (peak == (size_t) -1) {
		/*  一度も malloc されていない。0 と書くと「使っていない」と読まれる。 */
		syslog(LOG_NOTICE, "[SHIM-HEAP] %s total=%u peak=NEVER_ALLOCATED",
			   tag, (uint_t) total);
	}
	else {
		syslog(LOG_NOTICE, "[SHIM-HEAP] %s total=%u peak=%u minfree=%u",
			   tag, (uint_t) total, (uint_t) peak, (uint_t)(total - peak));
	}
}
#else /* ESP_SHIM_HEAP_STATS && TOPPERS_APP_HEAP_REPORT */
#define WIFI_STA_HEAP_REPORT(tag)	((void) 0)
#endif /* ESP_SHIM_HEAP_STATS && TOPPERS_APP_HEAP_REPORT */
#include "wifi_sta_c5.inc"	/* ESP32-C5 の計器/scan（段4 dispatch B。空行の置換 = C6 golden を動かさない形。同 .inc 冒頭参照） */
/*
 *  ESP32-C6（段4 Task 4・2026-09-14）: shim の動的生成（acre_tsk/acre_sem/
 *  acre_mtx/ring）の失敗回数と、blob 線 1 の割込み回数を出す（AC-4e）。
 *  カウンタは esp/shim/esp_shim_{tsk,sem,mtx,ring}.c と esp_shim.c が既に
 *  持っている。C6 以外では ((void) 0)（golden は 1 バイトも変わらない）。
 *  syslog の引数は 5 個まで（TNUM_LOGPAR=6）なので 2 行に分ける。
 */
#if defined(TOPPERS_ESP32C6)
#include "esp_shim_ring.h"
extern volatile uint32_t	esp_shim_tsk_acre_fail;
extern volatile uint32_t	esp_shim_tsk_mact_fail;
extern volatile uint32_t	esp_shim_tsk_live;
extern volatile uint32_t	esp_shim_int_count[];
extern void	esp_wifi_adapter_c6_dump_snapshots(void);
extern void	esp_wifi_adapter_c6_trace(uint32_t code);
extern void	esp_wifi_adapter_c6_trace_dump_prev(void);
extern void	esp_wifi_adapter_c6_trace_regs(void);
extern void	esp_wifi_adapter_c6_usj_snap(uint32_t idx);
extern void	esp_wifi_adapter_c6_apm_readback(const char *tag);	/* Task 5: APM/TEE 読み戻し */
#define WIFI_STA_C6_USJ_SNAP(i)	esp_wifi_adapter_c6_usj_snap(i)
#define WIFI_STA_C6_TRACE(code)	esp_wifi_adapter_c6_trace(code)
/*
 *  ESP32-C6（段4 最終レビュー是正・2026-09-15）: 繰り返し出る診断行は
 *  cmake の A1_C6_WIFI_DIAG（既定 OFF）の下に置く。既定で残すのは判定に使う
 *  1 回きりの行だけ: scan の要約 `found N APs` と `<SSID-N>` の一覧（AC-5a）、
 *  [C6-SHIM] のカウンタ 4 行（AC-4e、終端で 1 回）、APM 読み戻し（DMA 拒否の
 *  検出器）、[C6-W2]（AC-6 の時刻）。DIAG=ON で戻るもの: esp_wifi_scan_start の
 *  戻り値行（成功時）と int1_delta 行、[C6-SCAN] 行、modem クロック読み戻しの
 *  snapshot 再表示（snap[i]）、intmtx の帳簿（esp_shim_intmtx_diag_dump）。
 */
#if defined(A1_C6_WIFI_DIAG)
extern void	esp_shim_intmtx_diag_dump(void);	/* esp/shim/esp_shim_intr_intmtx.c */
#define WIFI_STA_C6_DIAG_SYSLOG(...)	syslog(__VA_ARGS__)
#define WIFI_STA_C6_DIAG_DUMP() \
	do { esp_wifi_adapter_c6_dump_snapshots(); esp_shim_intmtx_diag_dump(); } while (0)
#else /* A1_C6_WIFI_DIAG */
#define WIFI_STA_C6_DIAG_SYSLOG(...)	((void) 0)
#define WIFI_STA_C6_DIAG_DUMP()			((void) 0)
#endif /* A1_C6_WIFI_DIAG */
/*
 *  ESP32-C6（段4 Task 5・2026-09-14）: W1 = scan。esp_wifi_start の直後、
 *  esp_wifi_connect の前に esp_wifi_scan_start(NULL, false)（S3 の
 *  esp/app/wifi_scan_run.c と同じ既定パラメタ = active、全 ch）を 1 回打ち、
 *  AP 数と所要時間を出す（AC-5a/5c）。SSID は**出さない**（<SSID-N> の
 *  伏字だけ。RSSI と ch のみ記録。golden creds のダミー値以外の SSID を
 *  ログに写さないため。採取台本の redact は最後の砦であって最初ではない）。
 *  cmake/a1_c6_stage1.cmake の A1_C6_WIFI_SCAN（既定 ON）で -DA1_C6_WIFI_SCAN=1。
 *  非 C6 では ((void) 0)（golden は 1 バイトも変わらない）。
 */
#if defined(A1_C6_WIFI_SCAN)
#define WIFI_STA_C6_SCAN_MAX	24
static volatile bool_t	wifi_sta_c6_scan_done;
static volatile int		wifi_sta_c6_scan_evt_status = -1;
static volatile int		wifi_sta_c6_scan_evt_number = -1;
/*  末尾の [C6-SCAN] 再表示用（真cold は先頭行を取りこぼすことがある）。  */
static int			wifi_sta_c6_scan_err   = -1;	/* esp_wifi_scan_start の戻り値 */
static int			wifi_sta_c6_scan_aps   = -1;	/* esp_wifi_scan_get_ap_num の値、-1 = 未到達 */
static uint32_t		wifi_sta_c6_scan_ms;			/* scan_start -> SCAN_DONE (ms) */
static uint32_t		wifi_sta_c6_scan_int1;			/* scan 中の esp_shim_int_count[1] の増分 */

static void
wifi_sta_c6_scan_run(void)
{
	static wifi_ap_record_t	recs[WIFI_STA_C6_SCAN_MAX];
	esp_err_t				err;
	SYSTIM					t0, t1;
	uint32_t				ic0;
	uint16_t				n = 0;
	uint16_t				want;
	int						waited;
	int						i;

	wifi_sta_c6_scan_done = false;
	ic0 = esp_shim_int_count[1];
	(void) get_tim(&t0);
	err = esp_wifi_scan_start(NULL, false);
	wifi_sta_c6_scan_err = (int) err;
	if (err != 0) {
		syslog(LOG_NOTICE, "wifi_sta(c6): esp_wifi_scan_start -> %d", (int_t) err);
		return;
	}
	WIFI_STA_C6_DIAG_SYSLOG(LOG_NOTICE, "wifi_sta(c6): esp_wifi_scan_start -> %d", (int_t) err);
	/*  最大 15 秒（S3 の wifi_scan_run.c は 10 秒。C6 は 10 ms 刻みで待つ）。  */
	for (waited = 0; waited < 1500 && !wifi_sta_c6_scan_done; waited++) {
		dly_tsk(10000);
	}
	(void) get_tim(&t1);
	wifi_sta_c6_scan_ms   = (uint32_t) ((t1 - t0) / 1000U);
	wifi_sta_c6_scan_int1 = esp_shim_int_count[1] - ic0;
	if (!wifi_sta_c6_scan_done) {
		syslog(LOG_NOTICE, "wifi_sta(c6): scan TIMEOUT after %u ms int1_delta=%u",
			   (uint_t) wifi_sta_c6_scan_ms, (uint_t) wifi_sta_c6_scan_int1);
		return;
	}
	err = esp_wifi_scan_get_ap_num(&n);
	wifi_sta_c6_scan_aps = (err == 0) ? (int) n : -1;
	syslog(LOG_NOTICE,
		   "wifi_sta(c6): scan done in %u ms, found %d APs (err=%d)"
		   " evt_status=%d evt_number=%d",
		   (uint_t) wifi_sta_c6_scan_ms, (int_t) n, (int_t) err,
		   (int_t) wifi_sta_c6_scan_evt_status, (int_t) wifi_sta_c6_scan_evt_number);
	WIFI_STA_C6_DIAG_SYSLOG(LOG_NOTICE, "wifi_sta(c6): scan int1_delta=%u", (uint_t) wifi_sta_c6_scan_int1);
	want = (n > WIFI_STA_C6_SCAN_MAX) ? WIFI_STA_C6_SCAN_MAX : n;
	err = esp_wifi_scan_get_ap_records(&want, recs);
	if (err != 0) {
		syslog(LOG_NOTICE, "wifi_sta(c6): esp_wifi_scan_get_ap_records -> %d", (int_t) err);
		return;
	}
	for (i = 0; i < (int) want; i++) {
		/*  SSID は出さない（伏字）。RSSI と ch のみ。  */
		syslog(LOG_NOTICE, "wifi_sta(c6):  AP[%d] <SSID-%d> rssi=%d ch=%d",
			   i, i, (int_t) recs[i].rssi, (int_t) recs[i].primary);
	}
	/*  Task 5 切り分け (4) APM: scan 後に例外ラッチ（modem の DMA 拒否）を読む。  */
	esp_wifi_adapter_c6_apm_readback("after-scan");
}
#define WIFI_STA_C6_SCAN()	wifi_sta_c6_scan_run()
#define WIFI_STA_C6_SCAN_REPORT(tag) \
	WIFI_STA_C6_DIAG_SYSLOG(LOG_NOTICE, "[C6-SCAN] %s scan_start=%d aps=%d ms=%u int1_delta=%u", \
		   tag, (int_t) wifi_sta_c6_scan_err, (int_t) wifi_sta_c6_scan_aps, \
		   (uint_t) wifi_sta_c6_scan_ms, (uint_t) wifi_sta_c6_scan_int1)
#else /* A1_C6_WIFI_SCAN */
#define WIFI_STA_C6_SCAN()				((void) 0)
#define WIFI_STA_C6_SCAN_REPORT(tag)	((void) 0)
#endif /* A1_C6_WIFI_SCAN */

/*  真cold の採取（COLD=1）は起動直後の行を取りこぼす（段3 E2）ので、
 *  esp_wifi_init/esp_wifi_start の戻り値を保持して末尾で再表示する。  */
static int	wifi_sta_c6_err_init  = -1;
static int	wifi_sta_c6_err_start = -1;
#define WIFI_STA_C6_SHIM_REPORT(tag)	wifi_sta_c6_shim_report(tag)
static void
wifi_sta_c6_shim_report(const char *tag)
{
	syslog(LOG_NOTICE, "[C6-SHIM] %s esp_wifi_init=%d esp_wifi_start=%d",
		   tag, (int_t) wifi_sta_c6_err_init, (int_t) wifi_sta_c6_err_start);
	WIFI_STA_C6_DIAG_DUMP();
	syslog(LOG_NOTICE,
		   "[C6-SHIM] %s tsk_acre_fail=%u tsk_mact_fail=%u sem_acre_fail=%u"
		   " mtx_acre_fail=%u",
		   tag, (uint_t) esp_shim_tsk_acre_fail, (uint_t) esp_shim_tsk_mact_fail,
		   (uint_t) esp_shim_sem_acre_fail, (uint_t) esp_shim_mtx_acre_fail);
	syslog(LOG_NOTICE,
		   "[C6-SHIM] %s ring_create=%u ring_create_fail=%u tsk_live=%u"
		   " sem_live=%u",
		   tag, (uint_t) esp_shim_ring_n_create, (uint_t) esp_shim_ring_n_create_fail,
		   (uint_t) esp_shim_tsk_live, (uint_t) esp_shim_sem_live);
	syslog(LOG_NOTICE,
		   "[C6-SHIM] %s int_count[1]=%u mtx_lock_fail=%u",
		   tag, (uint_t) esp_shim_int_count[1], (uint_t) esp_shim_mtx_lock_fail);
	WIFI_STA_C6_SCAN_REPORT(tag);
	esp_wifi_adapter_c6_apm_readback(tag);
}
#define WIFI_STA_C6_SET_ERR(var, e)	(var = (int) (e))

/*
 *  ESP32-C6（段4 Task 6・2026-09-14）: W2 = STA 接続 -> DHCP -> ping の時刻。
 *  採取ログ（esp_idf_monitor）に host 側のタイムスタンプが無く、blob の
 *  `I (ms)` 行も接続の前後で疎らなので、CONNECTED と GOT IP の時点の
 *  get_tim（起動からの ms）を保持して末尾の [C6-W2] 行で出す（Task 5 の
 *  scan 所要時間と同じ物差し）。0 は「到達していない」。非 C6 では
 *  ((void) 0)（golden は 1 バイトも変わらない）。IP/SSID は出さない。
 */
static uint32_t	wifi_sta_c6_t_connected_ms;		/* wifi_sta: CONNECTED の時点 */
static uint32_t	wifi_sta_c6_t_gotip_ms;			/* wifi_sta: GOT IP の時点 */
#define WIFI_STA_C6_STAMP(var) \
	do { SYSTIM _t; (void) get_tim(&_t); (var) = (uint32_t) (_t / 1000U); } while (0)
#define WIFI_STA_C6_W2_REPORT(tag) \
	syslog(LOG_NOTICE, "[C6-W2] %s t_connected_ms=%u t_gotip_ms=%u", \
		   tag, (uint_t) wifi_sta_c6_t_connected_ms, (uint_t) wifi_sta_c6_t_gotip_ms)

#elif !defined(TOPPERS_ESP32C5) /* S3/LX6/P4 は no-op。C5 は wifi_sta_c5.inc が同名の hook を定義 */
#define WIFI_STA_C6_STAMP(var)			((void) 0)
#define WIFI_STA_C6_W2_REPORT(tag)		((void) 0)
#define WIFI_STA_C6_SHIM_REPORT(tag)	((void) 0)
#define WIFI_STA_C6_SET_ERR(var, e)	((void) 0)
#define WIFI_STA_C6_TRACE(code)		((void) 0)
#define WIFI_STA_C6_USJ_SNAP(i)		((void) 0)
#define WIFI_STA_C6_SCAN()			((void) 0)
#define WIFI_STA_C6_SCAN_REPORT(tag)	((void) 0)
#endif /* TOPPERS_ESP32C6 */

/*
 *  LM-W-1（2026-08-07・opt-in・既定 OFF）: CPU クロックを CCOUNT から実測する。
 *
 *  esp_clk_cpu_freq() は設定値を返すので、稼働中に実クロックが落ちたことを
 *  検出できない（LM-W-1 の症状そのものが「設定はそのままで実クロックが落ちる」）。
 *  ここでは get_tim() の実時間で CCOUNT の増分を割る——1 命令も走らせずに
 *  falsify できる方法ではないが、2 つの独立した時間源を比べている。
 *
 *  読みは MHz。TOPPERS_S3_CPU_FREQ_MHZ と食い違えば落ちている。
 */
#if defined(TOPPERS_LMW1_PROBE)
/*  期待値の正本は target_timer.h（TOPPERS_S3_CPU_FREQ_MHZ）。
 *  wifi_sta.c は同ヘッダを include していないので、ここで取り込む。 */
#include "target_timer.h"

static void
wifi_sta_cpufreq_probe(const char *tag)
{
	uint32_t	c0, c1;
	SYSTIM		t0, t1;
	uint32_t	us, mhz;

	(void) get_tim(&t0);
	Asm("rsr.ccount %0" : "=a"(c0));
	dly_tsk(200000);					/* 200 ms */
	Asm("rsr.ccount %0" : "=a"(c1));
	(void) get_tim(&t1);

	us = (uint32_t)(t1 - t0);
	if (us == 0U) {
		syslog(LOG_NOTICE, "LMW1: cpufreq %s UNMEASURABLE (elapsed=0)", tag);
		return;
	}
	mhz = (uint32_t)((c1 - c0) / us);
	syslog(LOG_NOTICE, "LMW1: cpufreq %s meas=%uMHz elapsed=%uus expect=%dMHz",
		   tag, (uint_t) mhz, (uint_t) us, (int_t) TOPPERS_S3_CPU_FREQ_MHZ);
}
#define WIFI_STA_CPUFREQ_PROBE(tag)		wifi_sta_cpufreq_probe(tag)
#else /* TOPPERS_LMW1_PROBE */
#define WIFI_STA_CPUFREQ_PROBE(tag)		((void) 0)
#endif /* TOPPERS_LMW1_PROBE */

#ifndef WIFI_STA_SSID
#define WIFI_STA_SSID	"CHANGE_ME_SSID"
#endif
#ifndef WIFI_STA_PASS
#define WIFI_STA_PASS	"CHANGE_ME_PASS"
#endif

/*  クライアントの接続先サーバ（ホストPC等）。-DNET_SERVER_IP=\"a.b.c.d\" で指定。
 *  DNS=0のためIPアドレス直指定。既定はゲートウェイ。TCP echo/UDP echoサーバへ
 *  接続してメッセージを送り、エコー応答を受信する。 */
#ifndef NET_SERVER_IP
#define NET_SERVER_IP	"192.168.1.1"		/* 接続先サーバ(既定=GW). -DNET_SERVER_IP=... で指定 */
#endif
#ifndef NET_SERVER_TCP_PORT
#define NET_SERVER_TCP_PORT	5001
#endif
#ifndef NET_SERVER_UDP_PORT
#define NET_SERVER_UDP_PORT	5002
#endif
#ifndef NET_HTTP_PORT
#define NET_HTTP_PORT		8080		/* HTTPテストサーバ */
#endif
#ifndef NET_HTTP_PATH
#define NET_HTTP_PATH		"/"
#endif
#ifndef NET_HTTPS_PORT
#define NET_HTTPS_PORT		8443		/* HTTPS(TLS)テストサーバ */
#endif

/*  HTTPSクライアント本体（esp/wifi/net/https_client.c、mbedtls TLS1.2）。 */
extern int https_client_run(int sockfd, const char *host, const char *path);

/*  スループット計測: ホスト側のTCP sink(受信破棄)/source(送信)のポート。 */
#ifndef NET_TP_TX_PORT
#define NET_TP_TX_PORT	5201		/* ESP32→ホスト送信(ホストはsink) */
#endif
#ifndef NET_TP_RX_PORT
#define NET_TP_RX_PORT	5202		/* ホスト→ESP32送信(ホストはsource) */
#endif
#ifndef NET_TP_SECS
#define NET_TP_SECS		8			/* 計測時間(秒) */
#endif


#if defined(TOPPERS_ESP32C6) || defined(TOPPERS_ESP32C5)	/* C5 の 0x50000000 も LP SRAM（段4 Task 3） */
/*  ESP32-C6（段4 最終レビュー是正・2026-09-15）: 0x50000000 は C6 では LP SRAM
 *  （LP コア/ULP の領域）で、S3/LX6 の RTC slow mem 診断マーカ（JTAG で読む）に
 *  相当する読み手が C6 には居ない。C6 では何も書かない。下の 0x50000004/8 への
 *  生の書込み 4 箇所も同じ理由で C6 では落とす（#if !defined(TOPPERS_ESP32C6)）。
 *  非 C6 の前処理結果は不変（golden で確認）。  */
#define WIFI_DBG_MARK(n)  ((void) 0)
#else /* TOPPERS_ESP32C6 */
#define WIFI_DBG_MARK(n)  (*(volatile uint32_t *)0x50000000 = (0xC0DE0000u | (n)))
#endif /* TOPPERS_ESP32C6 */

#if defined(TOPPERS_ESP32_LX6)
/*  生UART0(0x3FF40000)直書き診断出力。syslog/logtask経由のバッファリングを
 *  バイパスし、freeze地点を確実に切り分ける（logtask未動作でも出る）。 */
static void esp32_rawputc(char c)
{
	volatile uint32_t *fifo   = (volatile uint32_t *) 0x3FF40000U;
	volatile uint32_t *status = (volatile uint32_t *) 0x3FF4001CU;
	while (((*status >> 16) & 0xFFU) >= 120U) { }
	*fifo = (uint32_t) (uint8_t) c;
}
static void esp32_rawputs(const char *s)
{
	while (*s != '\0') { esp32_rawputc(*s++); }
	esp32_rawputc('\r'); esp32_rawputc('\n');
}
#define RAWMARK(s)  esp32_rawputs(s)
#else
#define RAWMARK(s)  ((void)0)
#endif

#if defined(TOPPERS_ESP32_LX6) && defined(TOPPERS_ESP32_TCB_CORRUPT_DIAG)
/*  診断：TCB破壊watchpoint仕込み用のポーズ解放フラグ。.bss（ブート時に
 *  start.Sのゼロクリアで確実に0）に置く。RTC_SLOW_MEMは電源投入後ランダム値
 *  でポーズが掛からなかった（main指摘）。debuggerが `set var g_tcbdiag_release=1`
 *  で解放する。 */
volatile uint32_t g_tcbdiag_release;
#endif

static volatile bool_t	sta_connected;
static volatile bool_t	sta_disconnected;
static volatile int		disc_reason;

#ifdef WIFI_STA_BSSID_SET
/*
 *  接続先APのBSSID固定（2026-07-29・実験用・既定OFF＝マクロが無ければ丸ごと消える）
 *
 *  なぜ要るか: テストSSIDは少なくとも3つのBSSIDで運用されており、合格側の
 *  「揺れ」(ping OK 48〜169本)はBSSIDとほぼ完全に相関していた（統合レビューPart D F4、
 *  非公開作業記録/20260729-main-review-97commits/README.md）。BSSIDを固定しない run は
 *  「どのAPに繋がったか」が交絡していて、合否も本数も読めない。
 *
 *  値はビルド時にCMakeが wifi_credentials.sh から注入する（-DWIFI_STA_BSSID_B0..B5）。
 *  実値はソースにもコミット済みログにも置かない（出すのは末尾2オクテットのみ）。
 */
static const uint8_t	sta_bssid_want[6] = {
	WIFI_STA_BSSID_B0, WIFI_STA_BSSID_B1, WIFI_STA_BSSID_B2,
	WIFI_STA_BSSID_B3, WIFI_STA_BSSID_B4, WIFI_STA_BSSID_B5
};
static volatile uint8_t	sta_bssid_got[6];
static volatile bool_t	sta_bssid_got_valid;
static volatile int		sta_conn_channel;

/*
 *  固定が実際に成立したかの機械検査。「bssid_setを書いた」は静的な事実であって、
 *  そのBSSIDに繋がった証拠ではない（これが無いと固定の成否を後から確かめられない）。
 */
static const char *
sta_bssid_lock_verdict(void)
{
	int		i;

	if (!sta_bssid_got_valid) {
		return("NODATA");
	}
	for (i = 0; i < 6; i++) {
		if (sta_bssid_got[i] != sta_bssid_want[i]) {
			return("MISMATCH");
		}
	}
	return("MATCH");
}
#endif /* WIFI_STA_BSSID_SET */

static void
wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	syslog(LOG_NOTICE, "wifi_sta: evt id=%d", (int_t) id);
	if (id == WIFI_EVENT_STA_CONNECTED) {
#ifdef WIFI_STA_BSSID_SET
		wifi_event_sta_connected_t *c = (wifi_event_sta_connected_t *) data;

		if (c != NULL) {
			int		i;

			for (i = 0; i < 6; i++) {
				sta_bssid_got[i] = c->bssid[i];
			}
			sta_conn_channel = (int) c->channel;
			sta_bssid_got_valid = true;
		}
#endif /* WIFI_STA_BSSID_SET */
		sta_connected = true;
		netif_esp32s3_notify_link(true);	/* L2接続完了→lwIP link up→DHCP開始 */
	}
	else if (id == WIFI_EVENT_STA_DISCONNECTED) {
		wifi_event_sta_disconnected_t *d = (wifi_event_sta_disconnected_t *) data;
		disc_reason = (d != NULL) ? d->reason : -1;
		sta_disconnected = true;
		netif_esp32s3_notify_link(false);
	}
#if (defined(TOPPERS_ESP32C6) && defined(A1_C6_WIFI_SCAN)) || (defined(TOPPERS_ESP32C5) && defined(A1_C5_WIFI_SCAN))
	else if (id == WIFI_EVENT_SCAN_DONE) {
		wifi_event_sta_scan_done_t *sd = (wifi_event_sta_scan_done_t *) data;

		if (sd != NULL) {
			wifi_sta_c6_scan_evt_status = (int) sd->status;
			wifi_sta_c6_scan_evt_number = (int) sd->number;
		}
		wifi_sta_c6_scan_done = true;
	}
#endif /* TOPPERS_ESP32C6 && A1_C6_WIFI_SCAN */
}

/*
 *  ---- TCPクライアント: サーバへ接続してメッセージ送信・応答受信 ----
 */
static void
tcp_client_test(void)
{
	int					s;
	struct sockaddr_in	sa;
	const char			*msg = "HELLO-FROM-ESP32-TCP\n";
	char				buf[128];
	int					n;

	s = lwip_socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) {
		syslog(LOG_NOTICE, "tcp_client: socket失敗");
		return;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = lwip_htons(NET_SERVER_TCP_PORT);
	sa.sin_addr.s_addr = ipaddr_addr(NET_SERVER_IP);
	if (lwip_connect(s, (struct sockaddr *) &sa, sizeof(sa)) != 0) {
		syslog(LOG_NOTICE, "tcp_client: connect %s:%d 失敗 errno=%d",
			   NET_SERVER_IP, (int_t) NET_SERVER_TCP_PORT, (int_t) errno);
		lwip_close(s);
		return;
	}
	syslog(LOG_NOTICE, "tcp_client: connected %s:%d, 送信",
		   NET_SERVER_IP, (int_t) NET_SERVER_TCP_PORT);
	(void) lwip_send(s, msg, strlen(msg), 0);
	n = lwip_recv(s, buf, sizeof(buf) - 1, 0);
	if (n > 0) {
		buf[n] = '\0';
		syslog(LOG_NOTICE, "tcp_client: 応答受信(%d): %s", (int_t) n, buf);
	}
	else {
		syslog(LOG_NOTICE, "tcp_client: 応答なし(n=%d)", (int_t) n);
	}
	lwip_close(s);
}

/*
 *  ---- UDPクライアント: サーバへ送信して応答受信 ----
 */
static void
udp_client_test(void)
{
	int					s;
	struct sockaddr_in	sa;
	int					tmo = 3000;		/* 受信タイムアウト3秒（NONSTANDARD=int ms） */
	const char			*msg = "HELLO-FROM-ESP32-UDP\n";
	char				buf[128];
	int					n;

	s = lwip_socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) {
		syslog(LOG_NOTICE, "udp_client: socket失敗 errno=%d", (int_t) errno);
		return;
	}
	/*  lwipopts LWIP_SO_SNDRCVTIMEO_NONSTANDARD=1 のためSO_RCVTIMEOはint（ミリ秒）。 */
	(void) lwip_setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof(tmo));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = lwip_htons(NET_SERVER_UDP_PORT);
	sa.sin_addr.s_addr = ipaddr_addr(NET_SERVER_IP);
	(void) lwip_sendto(s, msg, strlen(msg), 0, (struct sockaddr *) &sa, sizeof(sa));
	syslog(LOG_NOTICE, "udp_client: %s:%d へ送信",
		   NET_SERVER_IP, (int_t) NET_SERVER_UDP_PORT);
	n = lwip_recv(s, buf, sizeof(buf) - 1, 0);
	if (n > 0) {
		buf[n] = '\0';
		syslog(LOG_NOTICE, "udp_client: 応答受信(%d): %s", (int_t) n, buf);
	}
	else {
		syslog(LOG_NOTICE, "udp_client: 応答なし(n=%d)", (int_t) n);
	}
	lwip_close(s);
}

/*
 *  ---- HTTPクライアント: GETリクエストを送り、応答を受信・表示 ----
 *
 *  HTTP/1.0 + Connection: close で、サーバが応答後に接続を閉じる（recvが0を
 *  返す）まで受信ループする。ステータス行・受信バイト数・本文先頭を表示。
 */
static void
http_client_test(void)
{
	int					s;
	struct sockaddr_in	sa;
	char				req[160];
	char				buf[512];
	int					n, total = 0, hdr_end = -1, i;
	int					tmo = 5000;

	s = lwip_socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) {
		syslog(LOG_NOTICE, "http_client: socket失敗 errno=%d", (int_t) errno);
		return;
	}
	(void) lwip_setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof(tmo));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = lwip_htons(NET_HTTP_PORT);
	sa.sin_addr.s_addr = ipaddr_addr(NET_SERVER_IP);
	if (lwip_connect(s, (struct sockaddr *) &sa, sizeof(sa)) != 0) {
		syslog(LOG_NOTICE, "http_client: connect %s:%d 失敗 errno=%d",
			   NET_SERVER_IP, (int_t) NET_HTTP_PORT, (int_t) errno);
		lwip_close(s);
		return;
	}
	/*  HTTP GET リクエスト（HTTP/1.0, Connection: close）。NET_SERVER_IP/
	 *  NET_HTTP_PATHはビルド時マクロで長さの上限が無いため、無検査
	 *  strcpy/strcatはreq[160]を超過しうる（CWE-120/CWE-787）。snprintfで
	 *  安全に構築し、切り詰め（戻り値がバッファ長以上）を検出したら
	 *  送信せず中断する。 */
	n = snprintf(req, sizeof(req),
				 "GET " NET_HTTP_PATH " HTTP/1.0\r\nHost: %s\r\n"
				 "Connection: close\r\nUser-Agent: ESP32-S3-FMP3\r\n\r\n",
				 NET_SERVER_IP);
	if (n < 0 || (size_t) n >= sizeof(req)) {
		syslog(LOG_NOTICE, "http_client: リクエスト生成失敗/切り詰め(len=%d, buf=%d)",
			   n, (int_t) sizeof(req));
		lwip_close(s);
		return;
	}
	syslog(LOG_NOTICE, "http_client: GET http://%s:%d%s",
		   NET_SERVER_IP, (int_t) NET_HTTP_PORT, NET_HTTP_PATH);
	(void) lwip_send(s, req, strlen(req), 0);

	/*  応答を受信ループ（接続クローズまで）。bufに先頭512バイトのみ保持。 */
	for (;;) {
		char	tmp[256];
		n = lwip_recv(s, tmp, sizeof(tmp), 0);
		if (n <= 0) {
			break;
		}
		if (total < (int) sizeof(buf) - 1) {
			int	cp = n;
			if (total + cp > (int) sizeof(buf) - 1) {
				cp = (int) sizeof(buf) - 1 - total;
			}
			memcpy(buf + total, tmp, cp);
		}
		total += n;
	}
	if (total <= 0) {
		syslog(LOG_NOTICE, "http_client: 応答なし");
		lwip_close(s);
		return;
	}
	{
		int	blen = total < (int) sizeof(buf) - 1 ? total : (int) sizeof(buf) - 1;
		buf[blen] = '\0';
		/*  ステータス行（最初のCRLFまで）。 */
		for (i = 0; i < blen && buf[i] != '\r' && buf[i] != '\n'; i++) {
			;
		}
		buf[i] = '\0';
		syslog(LOG_NOTICE, "http_client: 応答 %d bytes, status: %s",
			   (int_t) total, buf);
		/*  ヘッダ終端（\r\n\r\n）を探して本文先頭を表示。 */
		for (i = 0; i + 3 < blen; i++) {
			if (buf[i] == '\r' && buf[i + 1] == '\n' &&
				buf[i + 2] == '\r' && buf[i + 3] == '\n') {
				hdr_end = i + 4;
				break;
			}
		}
		if (hdr_end >= 0 && hdr_end < blen) {
			syslog(LOG_NOTICE, "http_client: 本文先頭: %s", buf + hdr_end);
		}
	}
	lwip_close(s);
}

/*
 *  ---- HTTPS(TLS)クライアント: ソケット接続してhttps_client_run()へ委譲 ----
 */
static void
https_client_test(void)
{
	int					s;
	struct sockaddr_in	sa;

	s = lwip_socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) {
		syslog(LOG_NOTICE, "https: socket失敗 errno=%d", (int_t) errno);
		return;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = lwip_htons(NET_HTTPS_PORT);
	sa.sin_addr.s_addr = ipaddr_addr(NET_SERVER_IP);
	if (lwip_connect(s, (struct sockaddr *) &sa, sizeof(sa)) != 0) {
		syslog(LOG_NOTICE, "https: connect %s:%d 失敗 errno=%d",
			   NET_SERVER_IP, (int_t) NET_HTTPS_PORT, (int_t) errno);
		lwip_close(s);
		return;
	}
	/*  接続済みfdをTLSクライアントへ委譲（内部でcloseされる）。 */
	(void) https_client_run(s, NET_SERVER_IP, NET_HTTP_PATH);
}

/*
 *  ---- コア1(PRC2)専用デモタスク ----
 *
 *  PRC_NUM=2のデュアルコア構成でコア1に固定(CLASS(CLS_PRC2))されるタスク。
 *  get_pid()で自身の実行プロセッサIDを取得・表示し、WiFi(コア0)と並行して
 *  コア1が実行していることを実証する。
 */
/*
 *  ------------------------------------------------------------------
 *  F-1直接検証：_lock_t遅延生成のコア間レース試験（-DF1_LOCK_RACE でopt-in）
 *  ------------------------------------------------------------------
 *
 *  migration-defect-review F-1（esp_shim_libc.c esp_shim_lock_lazy_init の
 *  コア間レース）を実機で直接踏ませるための試験。既定無効＝W1非回帰
 *  （hwcrypto_sha_bench.c／-DWIFI_THROUGHPUT と同じopt-inパターン）。
 *
 *  原理：未初期化（NULL）の共有_lock_tへ、PRC1/PRC2の2タスクが
 *  「同時に」初回_lock_acquire()到達することを繰り返す。
 *   - 修正前（loc_cpu保護＝自コアのみ）：両コアが生成側分岐に入り
 *     mutexが二重生成される。ラウンド毎に1個ずつプールへ返らず漏れ、
 *     かつ両者が別mutexを掴むので排他が破れる。
 *   - 修正後（S32C1I CASインストール）：敗者は自分の生成分を返却する
 *     ので漏れず、両者が必ず同一mutexを掴む。
 *
 *  2つの独立した観測量で判定する：
 *   (a) 排他の健全性：ロック下で共有カウンタを非アトミックに加算し、
 *       期待値と一致するか（排他が破れると更新が失われる）。
 *   (b) プール枯渇：mutexプールは8個。ラウンド毎に_lock_close()で
 *       スロットを返すので、漏れが無ければ何ラウンドでも回る。二重生成が
 *       起きると数ラウンドで枯渇し "mutex pool exhausted" /
 *       "_lock_acquire FAILED"（F-3のLOG_ERROR）が出る。
 *
 *  バリアは2者専用のフラグ方式（アトミック命令不要：各コアが自分のスロット
 *  にのみ書き、相手のスロットを読む）。volatileで最適化除去を防ぐ。
 */
#if defined(F1_LOCK_RACE)

#include <sys/lock.h>

#ifndef F1_RACE_ROUNDS
#define F1_RACE_ROUNDS		2000	/* プール8個＝漏れれば8ラウンド以内に枯渇 */
#endif
#define F1_RACE_INCS		200		/* 1コア1ラウンドあたりの加算回数 */

/*
 *  到達位相のスイープ（これが無いとレースは踏めない・実測）
 *
 *  2者フラグバリアは「後から来た方は待たずに抜ける」ため、PRC1が常に
 *  数十サイクル先行して抜ける＝PRC1が必ず先にmutexを生成し終えてしまう。
 *  実際、スイープ無し(rounds=200)では修正前コードでも排他破れ0＝レース
 *  未発生だった（＝試験に検出力が無い）。
 *  そこでバリア直後にPRC1側だけラウンド毎に変化する空回しを入れ、
 *  PRC2の到達位相を生成クリティカルセクション上でスイープさせる。
 */
#define F1_RACE_SWEEP		256		/* スイープ幅（nop単位。窓より広く取る） */

static void
f1_spin_nops(uint32_t n)
{
	uint32_t	i;

	for (i = 0U; i < n; i++) {
		Asm ("nop");		/* Asm＝__asm__ volatile（tool_stddef.h） */
	}
}

static _lock_t			f1_lock;			/* 被試験の共有_lock_t（.bss=NULL） */
static volatile uint32_t	f1_ready[2];	/* [0]=PRC1到達印, [1]=PRC2到達印 */
static volatile uint32_t	f1_done[2];
static volatile uint32_t	f1_counter;		/* ロック下で加算する共有カウンタ */
static volatile uint32_t	f1_lost;		/* 排他破れ検出ラウンド数 */
static uint_t			f1_peak_used;		/* プール使用中スロットの観測最大（>0でリーク） */
static volatile uint32_t	f1_go;				/* PRC1がWi-Fi前に立てる開始印 */

/*  自コアのインデックス（0=PRC1 / 1=PRC2） */
static uint_t
f1_self_idx(void)
{
	ID	pid = 0;

	(void) get_pid(&pid);
	return((uint_t)(pid - 1));
}

/*  2者バリア：自分の印を round にし、相手が round に達するまでスピン */
static void
f1_barrier(volatile uint32_t *flags, uint_t me, uint32_t round)
{
	flags[me] = round;
	while (flags[1U - me] < round) {
		/*  スピン（相手コアが進むのを待つ。両コアとも同優先度・別コア） */
	}
}

/*
 *  レース本体。PRC1/PRC2の双方から同じ関数を呼ぶ。
 *  ラウンド毎に PRC1 が _lock_close() で _lock_t を NULL へ戻し（＝次ラウンドは
 *  再び「未初期化への初回同時到達」になる）、バリア直後に両コアが _lock_acquire。
 */
static void
f1_lock_race(void)
{
	uint_t		me = f1_self_idx();
	uint32_t	r;

	for (r = 1U; r <= (uint32_t) F1_RACE_ROUNDS; r++) {
		if (me == 0U) {
			/*  被試験_lock_tを未初期化へ戻す（スロットはプールへ返る）。
			 *  相手は前ラウンドのdoneバリアを抜けており触っていない。 */
			_lock_close(&f1_lock);
			f1_counter = 0U;
		}
		/*  ここを抜けた瞬間、両コアが NULL の f1_lock へ同時到達する */
		f1_barrier(f1_ready, me, r);

		/*  PRC1のみ位相スイープ（上記コメント参照）。PRC2は即座に突入する。 */
		if (me == 0U) {
			f1_spin_nops(r % (uint32_t) F1_RACE_SWEEP);
		}

		{
			int	i;

			_lock_acquire(&f1_lock);
			for (i = 0; i < F1_RACE_INCS; i++) {
				f1_counter++;		/* 非アトミック：排他が破れると失われる */
			}
			_lock_release(&f1_lock);
		}

		f1_barrier(f1_done, me, r);
		if (me == 0U) {
			uint_t	used;

			if (f1_counter != (uint32_t)(2 * F1_RACE_INCS)) {
				f1_lost++;
				/*  ログは先頭数件のみ（syslogリングを溢れさせると最後の
				 *  集計行が失われる＝実測。件数は集計行で報告する）。 */
				if (f1_lost <= 3U) {
					syslog(LOG_ERROR,
						   "f1_race: 排他破れ round=%d counter=%d (期待=%d)",
						   (int_t) r, (int_t) f1_counter,
						   (int_t)(2 * F1_RACE_INCS));
				}
			}
			/*  F-1の一次観測量：mutexプールのリーク。
			 *  本ラウンド冒頭の_lock_close()で f1_lock のスロットは返却済み
			 *  なので、健全なら使用中スロットは「f1_lockの1個」だけ。
			 *  二重生成が起きると敗者分が返らずここが増える。 */
			used = esp_shim_mutex_pool_used();
			if (used > 1U && used > f1_peak_used) {
				f1_peak_used = used;
			}
		}
	}
	if (me == 0U) {
		uint_t	used = esp_shim_mutex_pool_used();

		/*  集計行を出す前にlogtaskへ道を譲る。レース中はmain_taskが
		 *  一切ブロックしないためlogtask（同コア・低優先度）が走れず、
		 *  syslogリングが溢れて集計行が失われる（実測）。 */
		(void) dly_tsk(500000);
		syslog(LOG_NOTICE,
			   "f1_race: ==== 完了 rounds=%d 排他破れ=%d プール使用中=%d(期待=1) 最大=%d ====",
			   (int_t) F1_RACE_ROUNDS, (int_t) f1_lost, (int_t) used,
			   (int_t)(f1_peak_used == 0U ? 1U : f1_peak_used));
		/*  判定は「リーク無し」かつ「排他破れ無し」の両方が要る。
		 *  リークだけでも F-1 発症＝FAIL（旧実装はここで落ちる）。 */
		syslog(LOG_NOTICE, "f1_race: 判定 %s",
			   (f1_lost == 0U && f1_peak_used == 0U && used == 1U)
					? "PASS(プールリーク0・排他破れ0)"
					: "FAIL(F-1発症＝mutex二重生成/排他破れ)");
	}
}
#endif /* F1_LOCK_RACE */

/*
 *  2026-08-06（1-1 前提修復）: **M5_WITH_WIFI（合成構成）では本関数を落とす。**
 *
 *  【なぜ】合成構成（m5+wifi）は `wifi_sta.cfg` を INCLUDE しない
 *  （実際に使うのは `m5_cores3_eval.cfg`。CMakeLists.txt:1561 コメント参照）ので、
 *  下の `core1_task` は合成構成では**どの CRE_TSK からも参照されない死んだシンボル**
 *  である。一方 `m5/app/m5_cores3_eval/m5_cores3_eval.c` は PRC2 用に**同名**
 *  `core1_task(EXINF)` を持つ（`#if TNUM_PRCID >= 2` 節、段13）。
 *  合成構成を `-DA1_SMP_EXPERIMENT=ON` で 2 コアビルドすると両者が強シンボルで
 *  衝突し、a1_dupsym_audit が `core1_task m5_cores3_eval.o wifi_sta.o` で
 *  fail-closed 停止する（実測。フェーズ1 1-1 の NC 前提として発見）。
 *  単体 wifi 構成（M5_WITH_WIFI 未定義）では従来どおり `wifi_sta.cfg` の
 *  `CRE_TSK(CORE1_TASK, ...)` から参照されるので、ここは落とさない
 *  （golden 保護構成には本ガードは 1 バイトも届かない）。
 */
#ifndef M5_WITH_WIFI
void
core1_task(EXINF exinf)
{
	ID	pid = 0;
	int	cnt = 0;

	(void) get_pid(&pid);
	syslog(LOG_NOTICE, "core1_task: 起動 実行プロセッサ=PRC%d（コア%d）",
		   (int_t) pid, (int_t)(pid - 1));
#if defined(F1_LOCK_RACE)
	while (f1_go == 0U) {
		dly_tsk(1000);		/* PRC1のWi-Fi初期化前の合図を待つ */
	}
	f1_lock_race();
#endif
	for (;;) {
		(void) get_pid(&pid);
		syslog(LOG_NOTICE, "core1_task: 動作中 PRC%d cnt=%d", (int_t) pid, (int_t) cnt);
		cnt++;
		dly_tsk(3000000);		/* 3秒周期 */
	}
}
#endif /* !M5_WITH_WIFI */

/*
 *  ---- スループット計測: 指定秒数ひたすら送受信し bytes/時間 を Mbps で表示 ----
 */
#ifdef WIFI_THROUGHPUT
static char	tp_buf[1460];	/* スループット計測の共有送受信バッファ(TX/RXは非同時) */

static void
tp_report(const char *dir, uint64_t total, uint32_t dt_us)
{
	uint32_t	kb = (uint32_t)(total / 1024U);
	uint32_t	mbps100 = (dt_us > 0U) ? (uint32_t)(total * 800U / dt_us) : 0U;	/* bytes*8*100/us */
	syslog(LOG_NOTICE, "throughput %s: %u KB in %u ms = %u.%02u Mbps",
		   dir, (int_t) kb, (int_t)(dt_us / 1000U),
		   (int_t)(mbps100 / 100U), (int_t)(mbps100 % 100U));
}

static void
tcp_tx_throughput(void)
{
	int					s, n;
	struct sockaddr_in	sa;
	uint64_t			total = 0;
	uint32_t			t0, dt;

	memset(tp_buf, 'X', sizeof(tp_buf));
	s = lwip_socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) {
		return;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = lwip_htons(NET_TP_TX_PORT);
	sa.sin_addr.s_addr = ipaddr_addr(NET_SERVER_IP);
	if (lwip_connect(s, (struct sockaddr *) &sa, sizeof(sa)) != 0) {
		syslog(LOG_NOTICE, "throughput TX: connect %s:%d 失敗 errno=%d",
			   NET_SERVER_IP, (int_t) NET_TP_TX_PORT, (int_t) errno);
		lwip_close(s);
		return;
	}
	/*  ノンブロッキング化：送信窓が満杯のとき lwip_send が無限ブロックするのを避け、
	 *  EWOULDBLOCK なら少し待って再試行する（tcpip_thread がACK処理して窓が開く）。 */
	(void) lwip_fcntl(s, F_SETFL, O_NONBLOCK);
	syslog(LOG_NOTICE, "throughput TX: %s:%d へ%d秒送信...",
		   NET_SERVER_IP, (int_t) NET_TP_TX_PORT, (int_t) NET_TP_SECS);
	t0 = (uint32_t) esp_shim_time_us();
	for (;;) {
		dt = (uint32_t) esp_shim_time_us() - t0;
		if (dt >= (uint32_t) NET_TP_SECS * 1000000U) {
			break;
		}
		n = lwip_send(s, tp_buf, sizeof(tp_buf), 0);
		if (n > 0) {
			total += (uint64_t) n;
		}
		else if (n < 0 && (errno == EWOULDBLOCK || errno == EAGAIN)) {
			dly_tsk(1000);		/* 窓待ち：1ms譲ってtcpip_threadにACK処理させる */
		}
		else {
			break;				/* 本当のエラー/切断 */
		}
	}
	tp_report("TX(ESP32→host)", total, dt);
	lwip_close(s);
}

static void
tcp_rx_throughput(void)
{
	int					s, n;
	struct sockaddr_in	sa;
	uint64_t			total = 0;
	uint32_t			t0, dt;

	s = lwip_socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) {
		return;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = lwip_htons(NET_TP_RX_PORT);
	sa.sin_addr.s_addr = ipaddr_addr(NET_SERVER_IP);
	if (lwip_connect(s, (struct sockaddr *) &sa, sizeof(sa)) != 0) {
		syslog(LOG_NOTICE, "throughput RX: connect %s:%d 失敗 errno=%d",
			   NET_SERVER_IP, (int_t) NET_TP_RX_PORT, (int_t) errno);
		lwip_close(s);
		return;
	}
	{
		int	rtmo = 1000;
		(void) lwip_setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &rtmo, sizeof(rtmo));
	}
	{ ID pp = 0; get_pid(&pp); syslog(LOG_NOTICE, "throughput RX: 実行コア=PRC%d", (int_t) pp); }
	syslog(LOG_NOTICE, "throughput RX: %s:%d から%d秒受信...",
		   NET_SERVER_IP, (int_t) NET_TP_RX_PORT, (int_t) NET_TP_SECS);
	t0 = (uint32_t) esp_shim_time_us();
	for (;;) {
		dt = (uint32_t) esp_shim_time_us() - t0;
		if (dt >= (uint32_t) NET_TP_SECS * 1000000U) {
			break;
		}
		n = lwip_recv(s, tp_buf, sizeof(tp_buf), 0);
		if (n > 0) {
			total += (uint64_t) n;
		}
		else if (n == 0) {
			break;		/* 対向クローズ */
		}
		/* n<0(タイムアウト)は継続してdtチェック */
	}
	tp_report("RX(host→ESP32)", total, dt);
	lwip_close(s);
}

/*
 *  ---- UDPスループット計測（ESP32→ホスト送信ブラスト） ----
 *  UDPはフロー制御/ACT/ウィンドウが無くlwip_sendtoがブロックしないため、
 *  TCP持続送信のハング問題を避けて素のWiFi送信スループットを測れる。
 *  真の値はホスト側(sink)の受信レート。ESP32側は送信レート(上限)を表示。
 *
 *  target_kbps==0 は無制限（従来通り最大速度でブラスト）。
 *  target_kbps>0 の場合、10msごとに「経過時間からあるべき送信量」(budget)まで
 *  一気に追い付き送信してから10ms待つ、というバースト＋粗粒度スリープ方式で
 *  目標レートに近づける（実験I/K：段階的負荷試験用。JTAG_DEBUG.md 追記40/41参照）。
 *  単位はkbps（実験K-1のような100kbps程度のトリクル通信も指定できるよう、
 *  当初のMbps単位から変更した）。
 *  ※dly_tsk(1000)程度の細粒度スリープを毎パケット挟む方式は、実測でtick粒度の
 *  丸め誤差により目標レートを大きく下回った（2000kbps指定で実測760kbps）ため、
 *  10ms単位の粗粒度スリープ＋バースト送信に変更した。 */
static void
udp_tx_throughput_ex(uint32_t target_kbps, uint32_t secs)
{
	int					s, n;
	struct sockaddr_in	sa;
	uint64_t			total = 0;
	uint64_t			bytes_per_sec = (uint64_t) target_kbps * 1000U / 8U;
	uint32_t			t0, dt;

	memset(tp_buf, 'U', sizeof(tp_buf));
	s = lwip_socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) {
		syslog(LOG_NOTICE, "throughput UDP-TX: socket失敗 errno=%d", (int_t) errno);
		return;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = lwip_htons(NET_TP_TX_PORT + 2);	/* ホストUDP sink=5203 */
	sa.sin_addr.s_addr = ipaddr_addr(NET_SERVER_IP);
	{ ID pp = 0; get_pid(&pp); syslog(LOG_NOTICE, "throughput UDP-TX: 実行コア=PRC%d", (int_t) pp); }
	syslog(LOG_NOTICE, "throughput UDP-TX: %s:%d へ%d秒ブラスト(目標%ukbps%s)...",
		   NET_SERVER_IP, (int_t)(NET_TP_TX_PORT + 2), (int_t) secs, (int_t) target_kbps,
		   (target_kbps == 0U) ? "=無制限" : "");
	t0 = (uint32_t) esp_shim_time_us();
	for (;;) {
		dt = (uint32_t) esp_shim_time_us() - t0;
		if (dt >= secs * 1000000U) {
			break;
		}
		if (target_kbps > 0U) {
			uint64_t	budget = (uint64_t) dt * bytes_per_sec / 1000000U;
			while (total < budget) {
				n = lwip_sendto(s, tp_buf, 1472, 0, (struct sockaddr *) &sa, sizeof(sa));
				if (n > 0) {
					total += (uint64_t) n;
				}
				else {
					break;		/* 送信不可：バーストを打ち切りスリープへ */
				}
			}
			dly_tsk(10000);		/* 10ms単位で粗くペーシング */
			continue;
		}
		n = lwip_sendto(s, tp_buf, 1472, 0, (struct sockaddr *) &sa, sizeof(sa));
		if (n > 0) {
			total += (uint64_t) n;
		}
		else {
			dly_tsk(500);		/* 送信キュー/pbuf満杯：0.5ms譲る */
		}
	}
	tp_report("UDP-TX(ESP32→host)", total, dt);
	lwip_close(s);
}

static void
udp_tx_throughput(void)
{
	udp_tx_throughput_ex(0U, (uint32_t) NET_TP_SECS);	/* 従来通り無制限ブラスト */
}

/*
 *  実験I/K：段階的負荷試験用のレート制限付きUDP-TX（ビルド時に
 *  -DWIFI_TP_RATE_KBPS=<kbps> -DWIFI_TP_RATE_SECS=<秒> で指定。既定は無効）。
 *  後方互換のため-DWIFI_TP_RATE_MBPS=<Mbps>（実験Iで使用した単位）も引き続き
 *  受け付ける。
 */
#if defined(WIFI_TP_RATE_KBPS) || defined(WIFI_TP_RATE_MBPS)
#ifndef WIFI_TP_RATE_SECS
#define WIFI_TP_RATE_SECS	60
#endif
static void
udp_tx_throughput_staged(void)
{
#ifdef WIFI_TP_RATE_KBPS
	udp_tx_throughput_ex((uint32_t) WIFI_TP_RATE_KBPS, (uint32_t) WIFI_TP_RATE_SECS);
#else
	udp_tx_throughput_ex((uint32_t) WIFI_TP_RATE_MBPS * 1000U, (uint32_t) WIFI_TP_RATE_SECS);
#endif
}
#endif /* WIFI_TP_RATE_KBPS || WIFI_TP_RATE_MBPS */

/*
 *  実験K-2：接続後アプリ通信を一切行わずアイドル状態を維持する
 *  （-DWIFI_TP_IDLE_SECS=<秒>でオプトイン）。TX送信テストは一切呼ばない。
 */
#ifdef WIFI_TP_IDLE_SECS
/*
 *  LCOUNT暴走ガード（実験W、core_support.S .Lret_do_restore、追記53/54）の
 *  診断カウンタ。ここではリンクだけ通ればよいので、core_kernel_impl.hを
 *  includeせずextern宣言のみ行う（esp/app層をarch内部ヘッダへ依存させない）。
 *  PRC_NUM=1確定済み（追記44）のためインデックス[0]固定でよい。
 */
extern volatile uint32_t _kernel_lcount_guard_cnt[];
extern volatile uint32_t _kernel_lcount_guard_val[];
extern volatile uint32_t _kernel_lcount_guard_pc[];

static void
udp_tx_idle_wait(void)
{
	int32_t		remain = (int32_t) WIFI_TP_IDLE_SECS;
	const int32_t	step = 5;	/* 5秒刻みでガードカウンタをポーリング */
	uint32_t	prev_cnt = 0U;
	uint32_t	cnt;

	syslog(LOG_NOTICE, "throughput IDLE: 送信テスト無し、%d秒接続維持のみ...",
		   (int_t) WIFI_TP_IDLE_SECS);
	while (remain > 0) {
		int32_t wait = (remain < step) ? remain : step;
		dly_tsk((uint32_t) wait * 1000000U);
		remain -= wait;
		cnt = _kernel_lcount_guard_cnt[0];
		if (cnt != prev_cnt) {
			/* 注意: FMP3のsyslog(log_output.c)は%#x未対応（'#'が読み飛ばされ
			 * 値が印字されない。実験W実測）。0x%08x形式を使うこと。 */
			syslog(LOG_WARNING,
				   "throughput IDLE: LCOUNTガード発動 cnt=%u val=0x%08x pc=0x%08x（実験W追記54、生存継続中）",
				   (uint_t) cnt,
				   (uint_t) _kernel_lcount_guard_val[0],
				   (uint_t) _kernel_lcount_guard_pc[0]);
			prev_cnt = cnt;
		}
	}
	syslog(LOG_NOTICE, "throughput IDLE: %d秒経過、クラッシュ無し(LCOUNTガード発動回数=%u)",
		   (int_t) WIFI_TP_IDLE_SECS, (uint_t) prev_cnt);
}
#endif /* WIFI_TP_IDLE_SECS */
#endif /* WIFI_THROUGHPUT */

/*
 *  M5_WITH_WIFI（2026-07-28・段階1(a)）: **合成構成では `main_task` ではない**。
 *
 *  m5＋Wi-Fi の合成構成では `main_task` を m5 側（`m5_cores3_eval.c`）が持ち、
 *  **m5 の AC を全部終えてから**この関数を呼ぶ（設計 §4-2「優先度でなく時間で分ける」）。
 *  【なぜ複製せず改名か】本関数は `esp_wifi_init` の引数・`esp_wifi_connect` を
 *  `esp_wifi_start` の**後**に呼ぶ順序・20 秒の再試行・DHCP 再試行など、
 *  **実機で積み上げた順序知識の塊**である。複製すると 2 か所に分かれる。
 *  マクロ未定義（＝golden の s3-wifi / lx6-wifi）のときは 1 バイトも変わらない。
 */
#ifdef M5_WITH_WIFI
void	wifi_sta_run(EXINF exinf);
void
wifi_sta_run(EXINF exinf)
#else
void
main_task(EXINF exinf)
#endif
{
	wifi_init_config_t	cfg = WIFI_INIT_CONFIG_DEFAULT();
	wifi_config_t		wc;
	esp_err_t			err;
	int					waited;

#if defined(TOPPERS_ESP32_LX6) && defined(TOPPERS_ESP32_TCB_CORRUPT_DIAG)
	/*  診断：TCB破壊watchpoint仕込み用。main_task入口（TCBはまだ0x08=クリーン、
	 *  破壊はesp_wifi_init中）で確実にポーズ。g_tcbdiag_releaseは.bss=ブート時0。
	 *  debuggerが monitor halt で掴み → watchpoint武装 → set var g_tcbdiag_release=1
	 *  → continue で破壊書込みを現行犯逮捕。 */
	while (g_tcbdiag_release == 0U) { }
#endif
	RAWMARK("RAW: main_task entry");
#if defined(TOPPERS_ESP32C6)
	/*  段4 Task 4 診断: 前 run（warm reset を跨いで残る HP SRAM の足跡）を先に出す。  */
	esp_wifi_adapter_c6_trace_dump_prev();
	WIFI_STA_C6_TRACE(0x01U);
	WIFI_STA_C6_USJ_SNAP(0U);		/* main_task 入口（USB 列挙前のはず） */
#endif
#if defined(F1_LOCK_RACE)
	/*  F-1直接検証：Wi-Fi初期化より前に実施する（mutexプールをWi-Fi/PHYと
	 *  奪い合わない＝枯渇の観測がレース起因かどうかを一意にするため）。 */
	syslog(LOG_NOTICE, "f1_race: ==== 開始 rounds=%d ====",
		   (int_t) F1_RACE_ROUNDS);
	f1_go = 1U;
	f1_lock_race();
#endif
#if defined(TOPPERS_ESP32_LX6)
	/*  無印ESP32：ROM newlib の syscall stub table / _global_impure_ptr を張る。
	 *  未設定だと ROM 内部の __getreent が NULL 参照で LoadProhibited になる
	 *  （coex/wifi blob が errno/malloc 経由で触る）。blob 呼出し前に必須。
	 *
	 *  S3にこの分岐が無いのは「S3では不要だから」ではない（2026-07-17訂正）。
	 *  S3も全く同じ初期化が要るが、ここ（wifi_sta.c＝WiFiアプリ層）に置くと
	 *  カーネルテスト等のWiFi非使用ビルドで呼ばれず、test_mtrans2のように
	 *  ROM rand()を踏んだ瞬間に落ちる（実際に落ちていた。evidence-12）。
	 *  そのためS3版は arch/xtensa_gcc/esp32s3/chip_rom_libc.c に置き、
	 *  target/esp32s3_devkitc_gcc/target_kernel_impl.c の software_init_hook()
	 *  から全構成で初期化している（＝この時点では既に初期化済み）。
	 *  無印ESP32側をchip層へ寄せる統合は将来課題（LX6はstub tableのレイアウトが
	 *  36メンバ・非retargetableでS3と別物なので、機械的な共通化はできない）。 */
	{
		extern void esp32_rom_libc_init(void);
		esp32_rom_libc_init();
	}
	RAWMARK("RAW: after rom_libc_init");
#endif
	syslog(LOG_NOTICE, "wifi_sta: begin, target SSID=\"%s\"", WIFI_STA_SSID);
	RAWMARK("RAW: after begin syslog");
#if defined(TOPPERS_ESP32C6) && defined(A1_C6_WIFI_BOOT_DELAY_MS)
	/*  段4 Task 4: 真cold の切り分け用（cmake/a1_c6_stage1.cmake の
	 *  A1_C6_WIFI_BOOT_DELAY_MS。既定では定義されず、この行ごと消える）。  */
	syslog(LOG_NOTICE, "wifi_sta(c6): boot delay %d ms (diagnostic build)",
		   (int_t) A1_C6_WIFI_BOOT_DELAY_MS);
	dly_tsk((RELTIM) A1_C6_WIFI_BOOT_DELAY_MS * 1000U);
	syslog(LOG_NOTICE, "wifi_sta(c6): boot delay done");
#endif
	WIFI_STA_C6_TRACE(0x02U);

	/*  osiシム初期化（esp_wifi_init前に必須）。本物の wpa_supplicant が使う
	 *  PSA crypto の初期化(psa_crypto_init)も esp_shim_initialize() 末尾で行われる
	 *  （TOPPERS_ESP_WIFI_WPA2）。未初期化だと4-way handshakeのPTK/MIC導出が失敗し
	 *  reason=15 でタイムアウトする（esp_shim.c 参照）。 */
	RAWMARK("RAW: before esp_shim_initialize");
	esp_shim_initialize();
	RAWMARK("RAW: after esp_shim_initialize");
	WIFI_STA_C6_TRACE(0x03U);

	(void) esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
									  wifi_event_handler, NULL);
	RAWMARK("RAW: after event_handler_register");
	esp_shim_coex_adapter_register();
	RAWMARK("RAW: after coex_adapter_register");
	WIFI_STA_C6_TRACE(0x04U);

	extern void wifi_module_enable(void);
	wifi_module_enable();
	RAWMARK("RAW: after wifi_module_enable");
	WIFI_STA_C6_TRACE(0x05U);
	WIFI_STA_C6_USJ_SNAP(1U);		/* wifi_module_enable 後、esp_wifi_init 前 */
	WIFI_STA_CPUFREQ_PROBE("pre-init");
#if defined(TOPPERS_ESP32C6) || defined(TOPPERS_ESP32C5)	/* C5 も esp-idf 原本の periph_ctrl.c（sar_periph_ctrl_init 無し） */
	/*  ESP32-C6（段4 Task 3・2026-09-14）: sar_periph_ctrl_init() は S3/LX6 改造版
	 *  esp/wifi/hal_src/periph_ctrl.c の S3 専用関数で、C6 では esp-idf 原本の
	 *  esp_hw_support/periph_ctrl.c を使うため存在しない。asp3 C6 も呼んでいない
	 *  （Wi-Fi scan/接続に不要。asp3-c6-inventory.md 4-1 節）。  */
#else
	extern void sar_periph_ctrl_init(void);
	sar_periph_ctrl_init();
	RAWMARK("RAW: after sar_periph_ctrl_init");
#endif

#if defined(TOPPERS_ESP32_LX6)
	/*  無印ESP32：CPUクロックPLL昇圧はsoftware_init_hook(target_kernel_impl.c)で
	 *  既に実施済み。WiFiモデムクロックは上の wifi_module_enable()(DPORTクロック
	 *  ゲート)で有効化済み。S3版 esp_wifi_clock_init_pll()/esp_bbpll_enable_480m()は
	 *  S3固有アドレス(0x600C0010等・S3 BBPLL regi2c)を叩くため無印では呼ばない
	 *  （呼ぶとPLL/regi2c破壊でハング）。 */
	WIFI_DBG_MARK(0x05);
#elif defined(TOPPERS_ESP_WIFI_SYSCLK_PLL)
#if defined(TOPPERS_LMW1_NO_PLL_REASSERT)
	/*
	 *  LM-W-1 の A/B（2026-08-07・opt-in・既定 OFF）。
	 *  回避策（esp_wifi_clock_init_pll() の再アサート）を**外した側**である。
	 *  外して実際にクロックが落ちるなら、回避策は効いている。
	 *  落ちないなら、この回避策はもう要らないか、真因が別に在る。
	 *  どちらであるかは測るまで分からない。
	 */
	syslog(LOG_NOTICE, "LMW1: pll reassert SKIPPED (A/B arm B)");
#elif defined(TOPPERS_LMW1_CLKEN_ONLY)
	/*
	 *  LM-W-1 アーム C（2026-08-11）：CPUクロック源の切替だけを外し、
	 *  WiFiクロック有効化(WIFI_CLK_EN)は残す。アームBの停止が
	 *  「クロック低下」ではなく「MACクロック欠落」で説明できるかを分離する
	 *  （詳細は periph_ctrl.c の esp_wifi_clock_clken_only() のコメント）。
	 */
	{
		extern void esp_wifi_clock_clken_only(void);
		esp_wifi_clock_clken_only();
	}
#else /* TOPPERS_LMW1_NO_PLL_REASSERT */
	{
		extern void esp_wifi_clock_init_pll(void);
		esp_wifi_clock_init_pll();
	}
#endif /* TOPPERS_LMW1_NO_PLL_REASSERT */
#elif defined(TOPPERS_ESP32C6) || defined(TOPPERS_ESP32C5)	/* C5: 240MHz は esp/boot/seam_c5_clk.c（分周のみ）。PLL/番地の話は C6 と同じ */
	/*  ESP32-C6（段4 Task 3）: CPU クロックは seam bootloader が PLL（SPLL 480MHz）へ
	 *  設定済みで、160MHz 昇圧は esp/boot/seam_c6_clk.c（PCR のみ、段4 Task 1）が
	 *  entry で行う。S3 の esp_bbpll_enable_480m()/esp_wifi_clock_init_pll() は
	 *  S3 固有番地を叩く関数で C6 には無い。Wi-Fi のモデムクロックは osi の
	 *  _wifi_clock_enable（esp_wifi_adapter.c の C6 分岐）で有効化する。
	 *  WIFI_DBG_MARK（0x50000000 への書込み）は S3/LX6 の RTC slow mem 診断マーカで、
	 *  C6 の 0x50000000 は LP SRAM（LP コア/ULP の領域）。Task 3 minor round では
	 *  この分岐に「何も書かない」と書いたが、マクロ自体は C6 でも展開されていた
	 *  （最終レビュー指摘）。2026-09-15 にマクロ定義側（本ファイル上部）で C6 を
	 *  ((void) 0) にし、0x50000004/8 の生の書込みも C6 では落とした。  */
	/* no-op on C6 */
#else
	{
		extern int esp_bbpll_enable_480m(void);
		(void) esp_bbpll_enable_480m();
	}
#endif

	WIFI_STA_CPUFREQ_PROBE("post-pll");

	cfg.nvs_enable = 0;
	/*  TXバッファを動的malloc(既定 tx_buf_type=1, static=0)から静的プールへ。
	 *  既定は毎パケット~1.7KBを124KBシムヒープからmalloc/freeし、持続高レートで
	 *  断片化＋ISR内malloc失敗→tx-done取りこぼし→TXバッファ永久未回収→自己ロック
	 *  (両コアフリーズ)を招く。静的TXバッファは初期化時に一括確保・再利用され
	 *  churnゼロ(JTAG_DEBUG追記30)。 */
	cfg.tx_buf_type = 0;			/* 0=静的TXバッファ */
	cfg.static_tx_buf_num = 16;		/* 16*~1.6KB。初期化時に一括確保 */

	RAWMARK("RAW: before esp_wifi_init");
	WIFI_STA_C6_TRACE(0x10U);
	WIFI_DBG_MARK(0x10);
	WIFI_STA_C6_TRACE(0x11U);
	err = esp_wifi_init(&cfg);
	WIFI_STA_C6_TRACE(0x12U);
	WIFI_STA_C6_USJ_SNAP(2U);		/* esp_wifi_init 後 */
	WIFI_DBG_MARK(0x11);
	RAWMARK("RAW: after esp_wifi_init");
#if !defined(TOPPERS_ESP32C6) && !defined(TOPPERS_ESP32C5)
	*(volatile uint32_t *)0x50000008 = (uint32_t) err;	/* esp_wifi_init戻り値（JTAG可読） */
#endif /* !TOPPERS_ESP32C6 */
	syslog(LOG_NOTICE, "wifi_sta: esp_wifi_init -> %d", (int_t) err);
	WIFI_STA_C6_SET_ERR(wifi_sta_c6_err_init, err);
	if (err != 0) {
		WIFI_STA_C6_SHIM_REPORT("init-failed");
		return;
	}
	RAWMARK("RAW: init ok, set_mode");
	(void) esp_wifi_set_mode(WIFI_MODE_STA);
	(void) esp_wifi_set_storage(WIFI_STORAGE_RAM);
	(void) esp_wifi_set_ps(WIFI_PS_NONE);
	RAWMARK("RAW: after set_ps");

	/*  接続先の設定（SSID / パスフレーズ / 認証方式のしきい値）。
	 *  2026-08-08: 実測（reason=211=WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD、
	 *  `非公開作業記録/20260808-wifi-sta-recheck/RESULT.md`）で、実際に使う AP が
	 *  WEP128 であり、旧しきい値 WIFI_AUTH_WPA2_PSK では拒否されることを確認した。
	 *  `wifi_auth_mode_t` は OPEN(0) < WEP(1) < WPA_PSK(2) < WPA2_PSK(3) < …
	 *  の順で並んでおり、thresholdは「これ以上の強度なら受け付ける」という
	 *  最低ラインの指定である（esp_wifi_types_generic.h:367のコメントが
	 *  「WEP/WPAへ繋ぐにはWIFI_AUTH_WEP/WIFI_AUTH_WPA_PSKへ下げること」と明記）。
	 *  WIFI_AUTH_WEPへ下げても、より強い方式（WPA2等）のAPは引き続き受け付ける
	 *  ——OPEN（無認証）だけを引き続き拒否する。 */
	memset(&wc, 0, sizeof(wc));
	strncpy((char *) wc.sta.ssid, WIFI_STA_SSID, sizeof(wc.sta.ssid) - 1);
	strncpy((char *) wc.sta.password, WIFI_STA_PASS, sizeof(wc.sta.password) - 1);
	wc.sta.threshold.authmode = WIFI_AUTH_WEP;
#ifdef WIFI_STA_BSSID_SET
	/*  BSSID固定（実験）。memsetの後なので btm_enabled/mbo_enabled は0であり、
	 *  「BTM/MBO有効時はIDFがbssidを消す」経路（esp_wifi_types_generic.h:563-564）には
	 *  掛からない。この前提に依存しているので明記しておく。 */
	wc.sta.bssid_set = true;
	memcpy(wc.sta.bssid, sta_bssid_want, sizeof(wc.sta.bssid));
	syslog(LOG_NOTICE, "wifi_sta: BSSIDLOCK want=..:..:..:..:%02x:%02x",
						(int_t) sta_bssid_want[4], (int_t) sta_bssid_want[5]);
#endif /* WIFI_STA_BSSID_SET */
	(void) esp_wifi_set_config(WIFI_IF_STA, &wc);

	RAWMARK("RAW: before esp_wifi_start");
	WIFI_STA_C6_TRACE(0x13U);
	WIFI_DBG_MARK(0x12);
	err = esp_wifi_start();
	WIFI_STA_C6_TRACE(0x14U);
	WIFI_STA_C6_USJ_SNAP(3U);		/* esp_wifi_start 後 */
	WIFI_DBG_MARK(0x13);
	RAWMARK("RAW: after esp_wifi_start");
	syslog(LOG_NOTICE, "wifi_sta: esp_wifi_start -> %d", (int_t) err);
	WIFI_STA_C6_SET_ERR(wifi_sta_c6_err_start, err);
	if (err != 0) {
		RAWMARK("RAW: esp_wifi_start FAILED");
		WIFI_STA_C6_SHIM_REPORT("start-failed");
		return;
	}
	/*  ESP32-C6 段4 Task 5（W1）: connect の前に scan を 1 回。非 C6 では ((void) 0)。  */
	WIFI_STA_C6_SCAN();

	/*  lwIP TCP/IPを起動する（tcpip_thread=NET_TSKを起動し、その文脈でnetif_add・
	 *  tcpecho_raw初期化を行う）。esp_wifi_start後に呼ぶ（netif_addでMACを取得するため）。 */
	netif_esp32s3_start();

	/*  接続開始。本シムはイベントを同期ディスパッチするため、STA_STARTハンドラ内で
	 *  connectするとesp_wifi_start完了前でNOT_STARTED(0x3002)になる。start返却後の
	 *  ここで呼ぶ。 */
	err = esp_wifi_connect();
	syslog(LOG_NOTICE, "wifi_sta: esp_wifi_connect -> %d", (int_t) err);
	WIFI_STA_C6_TRACE(0x15U);
#ifdef M5_WITH_WIFI
	/*  2026-08-02: LOGTASK未動作の疑い（本合成構成でsyslogが1行も出ない）を
	 *  切り分けるための暫定計装。RAWMARKはlogtask経由せずUART0へ直書きする
	 *  ため、syslogが機能していなくても出る。M5_WITH_WIFI限定でgolden
	 *  （seam-lx6-wifi等）は1バイトも変わらない。 */
	RAWMARK("RAW: after esp_wifi_connect");
#endif /* M5_WITH_WIFI */

	/*  接続完了 or 切断(失敗) を待つ（最大 ~20秒）。 */
	for (waited = 0; waited < 400; waited++) {
		if (sta_connected) {
#if !defined(TOPPERS_ESP32C6) && !defined(TOPPERS_ESP32C5)
			*(volatile uint32_t *)0x50000004 = 0xC0DE0001u;	/* 接続成功マーカー */
#endif /* !TOPPERS_ESP32C6 */
			WIFI_DBG_MARK(0x88);
#ifdef M5_WITH_WIFI
			RAWMARK("RAW: STA CONNECTED");
#endif /* M5_WITH_WIFI */
			WIFI_STA_C6_STAMP(wifi_sta_c6_t_connected_ms);
			syslog(LOG_NOTICE, "wifi_sta: CONNECTED to \"%s\"", WIFI_STA_SSID);
			WIFI_STA_HEAP_REPORT("connected");
			WIFI_STA_CPUFREQ_PROBE("connected");
#ifdef WIFI_STA_BSSID_SET
			/*  固定が成立したことの機械検査行（AC は MATCH 以外を run 不成立とする）。 */
			syslog(LOG_NOTICE, "wifi_sta: BSSIDLOCK=%s got=..:..:..:..:%02x:%02x ch=%d",
								sta_bssid_lock_verdict(),
								(int_t) sta_bssid_got[4], (int_t) sta_bssid_got[5],
								(int_t) sta_conn_channel);
			/*  環境の定量化（2026-07-30・レビュー Part C 補強 3(a)）。
			 *  不安定な環境と安定な環境を比べるとき、`ping OK` の本数は天井（166〜169）に
			 *  張り付いて分解能が無い（非公開作業記録/20260729-lx6-dhcp/RESULT.md §17）。
			 *  RSSI は「電波環境」そのものの直接指標であり、run ごとに記録しておく。
			 *  **本行は WIFI_STA_BSSID_SET（＝`lock` ビルド・非 golden）の中にしか無い**ので、
			 *  golden 構成のバイナリは 1 バイトも変わらない（実測で確認する）。
			 *  取得できなかった場合も「取れなかった」ことを残す（無言で飛ばさない）。 */
			{
				wifi_ap_record_t	ap;
				esp_err_t			aerr;

				memset(&ap, 0, sizeof(ap));
				aerr = esp_wifi_sta_get_ap_info(&ap);
				if (aerr == 0) {
					syslog(LOG_NOTICE, "wifi_sta: APINFO rssi=%d ch=%d authmode=%d",
										(int_t) ap.rssi, (int_t) ap.primary,
										(int_t) ap.authmode);
				}
				else {
					syslog(LOG_NOTICE, "wifi_sta: APINFO 取得できず err=%d", (int_t) aerr);
				}
			}
#endif /* WIFI_STA_BSSID_SET */
			break;
		}
		if (sta_disconnected) {
#if !defined(TOPPERS_ESP32C6) && !defined(TOPPERS_ESP32C5)
			*(volatile uint32_t *)0x50000004 = 0xC0DE0000u | ((uint32_t) disc_reason & 0xFF);
#endif /* !TOPPERS_ESP32C6 */
			syslog(LOG_NOTICE, "wifi_sta: DISCONNECTED reason=%d (再試行)", (int_t) disc_reason);
			sta_disconnected = false;
			(void) esp_wifi_connect();	/*  再接続を試みる */
		}
		dly_tsk(50000);
		if ((waited % 80) == 40) {
			WIFI_STA_C6_USJ_SNAP(4U + (uint32_t) (waited / 80));	/* 2s, 6s, 10s, 14s, 18s */
		}
#if defined(TOPPERS_ESP32C6) && defined(A1_C6_USJ_REARM_PROBE)
		/*  Task 4 診断（真cold の無音）: +6s（host は既に接続済み）で EP1 に
		 *  未送信パケットが残っていたら WR_DONE を再発行して、これで解放される
		 *  かを見る（cmake -DA1_C6_USJ_REARM_PROBE=ON の診断ビルドのみ）。  */
		if (waited == 120) {
			if ((sil_rew_mem((void *) 0x6000F004U) & 0x2U) == 0U) {
				WIFI_STA_C6_TRACE(0xF1U);
				sil_wrw_mem((void *) 0x6000F004U, 0x1U);	/* WR_DONE */
				dly_tsk(100000);
				WIFI_STA_C6_USJ_SNAP(9U);					/* 再発行 100ms 後 */
				syslog(LOG_NOTICE, "wifi_sta(c6): USJ WR_DONE re-issued at +6s (probe)");
			}
			else {
				WIFI_STA_C6_TRACE(0xF0U);
			}
		}
#endif
	}
	if (!sta_connected) {
		syslog(LOG_NOTICE, "wifi_sta: 接続失敗（タイムアウト）last reason=%d", (int_t) disc_reason);
		WIFI_DBG_MARK(0x99);
#ifdef M5_WITH_WIFI
		RAWMARK("RAW: connect timeout");
#endif /* M5_WITH_WIFI */
		WIFI_STA_C6_TRACE(0x99U);
#if !defined(A1_C6_USJ_REARM_PROBE)
		WIFI_STA_C6_USJ_SNAP(9U);
#endif
#if defined(TOPPERS_ESP32C6)
		esp_wifi_adapter_c6_trace_regs();
#endif
#if defined(TOPPERS_ESP32C6) || defined(TOPPERS_ESP32C5)	/* C5 も connect-timeout の [SHIM-HEAP]（段4 dispatch B） */
		/*  fix round 1: 非 C6 の前処理結果を変えない（A1_SHIM_HEAP_STATS +
		 *  A1_APP_HEAP_REPORT が ON の非 golden 構成でもここは不変）。 */
		WIFI_STA_HEAP_REPORT("connect-timeout");
#endif
		WIFI_STA_C6_SHIM_REPORT("connect-timeout");
		WIFI_STA_C6_W2_REPORT("connect-timeout");
		syslog(LOG_NOTICE, "wifi_sta: done");
		return;
	}
#ifdef M5_WITH_WIFI
	RAWMARK("RAW: connect wait loop done, sta_connected");
#endif /* M5_WITH_WIFI */

	/*  DHCPでIPアドレスを取得するのを待つ（netif_status_cbが取得時に自動でsyslog）。
	 *  各試行~10s待ち、取れなければDHCPを再起動(link down/up)して再試行する。
	 *  起動時のトラフィックバーストでDHCP OFFER/ACKが落ちる間欠タイムアウト対策。 */
	{
		int	dhcp_try;
		for (dhcp_try = 0; dhcp_try < 6 && netif_esp32s3_get_ipaddr() == 0; dhcp_try++) {
			if (dhcp_try > 0) {
				syslog(LOG_NOTICE, "wifi_sta: DHCP再試行 #%d（link down/up）", (int_t) dhcp_try);
				netif_esp32s3_notify_link(false);	/* dhcp停止・rxcb解除 */
				dly_tsk(500000);					/* 0.5s */
				netif_esp32s3_notify_link(true);	/* rxcb再登録・dhcp再開 */
			}
			for (waited = 0; waited < 200 && netif_esp32s3_get_ipaddr() == 0; waited++) {
				dly_tsk(50000);						/* 最大~10s待ち */
			}
		}
	}
	{
		uint32_t	ip = netif_esp32s3_get_ipaddr();
		if (ip == 0) {
			syslog(LOG_NOTICE, "wifi_sta: DHCP IP取得タイムアウト（再試行後）");
			WIFI_DBG_MARK(0x99);
#ifdef M5_WITH_WIFI
			RAWMARK("RAW: dhcp timeout");
#endif /* M5_WITH_WIFI */
			WIFI_STA_C6_W2_REPORT("dhcp-timeout");
			syslog(LOG_NOTICE, "wifi_sta: done");
			return;
		}
		WIFI_STA_C6_STAMP(wifi_sta_c6_t_gotip_ms);
#if !defined(TOPPERS_ESP32C6) && !defined(TOPPERS_ESP32C5)
		*(volatile uint32_t *)0x50000008 = ip;	/* 取得IPを記録 */
#endif /* !TOPPERS_ESP32C6 */
		syslog(LOG_NOTICE, "wifi_sta: GOT IP %d.%d.%d.%d",
			   (int_t)(ip & 0xFF), (int_t)((ip >> 8) & 0xFF),
			   (int_t)((ip >> 16) & 0xFF), (int_t)((ip >> 24) & 0xFF));
#ifdef M5_WITH_WIFI
		{
			char	ipbuf[48];
			(void) snprintf(ipbuf, sizeof(ipbuf), "RAW: got ip %d.%d.%d.%d",
							 (int_t)(ip & 0xFF), (int_t)((ip >> 8) & 0xFF),
							 (int_t)((ip >> 16) & 0xFF), (int_t)((ip >> 24) & 0xFF));
			RAWMARK(ipbuf);
		}
#endif /* M5_WITH_WIFI */
	}

	/*  ---- クライアント側アプリ: サーバへTCP/UDP接続してデータ送受信 ---- */
	dly_tsk(1000000);		/* ネットワーク安定まで1秒待つ */
#ifdef M5_WITH_WIFI
	RAWMARK("RAW: client tests begin");
#endif /* M5_WITH_WIFI */
#if defined(WIFI_THROUGHPUT) && defined(WIFI_TP_IDLE_SECS)
	/*  実験K-2：接続後アプリ通信を一切行わずアイドル状態を維持する
	 *  (-DWIFI_TP_IDLE_SECS=<秒>でオプトイン)。TX送信テスト(client test含む)は
	 *  一切呼ばない。JTAG_DEBUG.md 追記41参照。 */
	udp_tx_idle_wait();
#elif defined(WIFI_THROUGHPUT) && (defined(WIFI_TP_RATE_KBPS) || defined(WIFI_TP_RATE_MBPS))
	/*  実験I/K：段階的負荷試験(-DWIFI_TP_RATE_KBPS=<kbps>または
	 *  -DWIFI_TP_RATE_MBPS=<Mbps>でオプトイン)。
	 *  持続高レート送信で稀にクラッシュする既知問題あり(JTAG_DEBUG追記30〜39、
	 *  blob(libpp.a)のレート制御/TX完了処理内の境界外書込みが原因、ソース非公開の
	 *  ため直接修正不可)。実用上「安全な持続スループット」の目安を探るための
	 *  レート制限付き送信テスト。 */
	udp_tx_throughput_staged();
#elif defined(WIFI_THROUGHPUT)
	/*  スループット計測(-DWIFI_THROUGHPUTでオプトイン)。※持続高レート送受信で
	 *  WiFi TX経路がハングする既知問題あり(JTAG_DEBUG追記29)。 */
	udp_tx_throughput();	/* 純粋な送信ブラスト(TX自己ロック修正の直接検証) */
	dly_tsk(500000);
	tcp_tx_throughput();	/* TCP送信 */
	dly_tsk(500000);
	tcp_rx_throughput();	/* 受信(RX処理+ACK送信) */
#else
	tcp_client_test();
	udp_client_test();
	http_client_test();
	https_client_test();
#endif
#ifdef M5_WITH_WIFI
	RAWMARK("RAW: client tests done");
#endif /* M5_WITH_WIFI */

#if defined(HWCRYPTO_SHA_BENCH)
	/*  段階1(SHA hwcrypto) 性能測定(-DHWCRYPTO_SHA_BENCHでオプトイン)。
	 *  esp/app/hwcrypto_sha_bench.c。既定は非コンパイル(呼び出し元も
	 *  #if defined(HWCRYPTO_SHA_BENCH)のため未定義時はextern参照すら発生しない)。 */
	{
		extern void hwcrypto_sha_bench_run(void);
		hwcrypto_sha_bench_run();
	}
#endif

#ifdef TOPPERS_STACK_PROBE
	/*  スタック実使用量の実測（-DTOPPERS_STACK_PROBE でオプトイン）。
	 *  TCP/UDP/HTTP/HTTPS の各テストを通した直後＝shimタスク（Wi-Fi blobの
	 *  RX/TX処理）が最も深く潜った後の high-water mark を採取する。
	 *  その後もping疎通は net_task 側で継続するため、10秒間隔で複数回
	 *  採取して値が飽和していることを確認する（アイドル時の1回だけの
	 *  測定では意味がないため）。 */
	{
		extern void	stack_probe_report(const char *tag);
		extern void	esp_shim_probe_dump(void);
		uint_t		k;

		esp_shim_probe_dump();
		stack_probe_report("after-clients");
		for (k = 0; k < 3U; k++) {
			dly_tsk(10000000);			/* 10秒 */
			stack_probe_report("ping-phase");
		}
	}
#endif /* TOPPERS_STACK_PROBE */

	WIFI_STA_HEAP_REPORT("final");
	WIFI_STA_C6_SHIM_REPORT("final");
	WIFI_STA_C6_W2_REPORT("final");
	WIFI_STA_CPUFREQ_PROBE("final");

#ifdef TOPPERS_BLH6_INTRATE
	/*
	 *  BL-H-6（2026-08-11・opt-in・既定 OFF・非 golden）:
	 *  **Wi-Fi 側の割込み発火レート**を測る。
	 *
	 *  なぜ要るか: 動的 ISR（acre_isr）への移行は 1 ディスパッチあたり
	 *  ジャイアントロック 2 往復 ＋ ISR キューの線形走査を足す。
	 *  BT 側は実測 31 回/秒で 3 桁の余裕があると分かった
	 *  （非公開作業記録/20260811-blh6-dynisr/）が、**Wi-Fi 側は未測定**である。
	 *  毎秒 1 万回級で割込むなら追加コストは無視できない
	 *  （20,000 回/秒 x +1000cyc で CPU の 12.5%）。
	 *
	 *  esp_shim_int_count[] は既に全線を数えているので、
	 *  ここでは**2 点間の差分を秒で割る**だけでよい。
	 *  ホットパスには一切触れない（読むだけ）。
	 */
	{
		/*  ESP_SHIM_MAX_WIFI_INTNO は esp_shim_cfg.h の値（27）。本 TU は
		 *  同ヘッダを include していないので、ここで持たずに上限を直書きする。
		 *  ずれても**過小に数えない**よう、CPU 線の総数 32 を上限にする
		 *  （配列は esp_shim.c 側で [27+1] なので、28 以上は読まない）。  */
#define BLH6_MAX_LINE	27
		extern volatile uint32_t	esp_shim_int_count[];
		uint32_t					c0[BLH6_MAX_LINE + 1];
		uint_t						n;
		const uint_t				secs = 10U;

		for (n = 0U; n <= (uint_t) BLH6_MAX_LINE; n++) {
			c0[n] = esp_shim_int_count[n];
		}
		syslog(LOG_NOTICE, "BLH6: intrate sampling %d s ...", (int_t) secs);
		dly_tsk((TMO)(secs * 1000000U));
		for (n = 0U; n <= (uint_t) BLH6_MAX_LINE; n++) {
			uint32_t	d = esp_shim_int_count[n] - c0[n];

			/*  0 の線は出さない（27 行の大半が 0 になり、本題が埋もれる）。
			 *  ただし「全部 0 だった」ことは下で必ず 1 行出す
			 *  ——沈黙と「発火なし」を区別できるようにする。  */
			if (d != 0U) {
				syslog(LOG_NOTICE,
					   "BLH6: intrate line=%d delta=%u rate=%u/s",
					   (int_t) n, (unsigned) d, (unsigned) (d / secs));
			}
		}
		/*
		 *  上の delta は**この 10 秒間**のレートであり、直前まで走っていた
		 *  クライアント試験（TCP/UDP/HTTPS）中のレートではない。
		 *  ⇒ 起動からの**累積**も出す。累積 / 稼働秒 で
		 *  「トラフィックを含む区間の平均」が出せる（アイドル値だけで
		 *  段3 を判断すると、最も混む局面を見落とす）。
		 */
		for (n = 0U; n <= (uint_t) BLH6_MAX_LINE; n++) {
			if (esp_shim_int_count[n] != 0U) {
				syslog(LOG_NOTICE,
					   "BLH6: intcum line=%d total=%u",
					   (int_t) n, (unsigned) esp_shim_int_count[n]);
			}
		}
		{
			SYSTIM	now;

			(void) get_tim(&now);
			syslog(LOG_NOTICE, "BLH6: uptime_us=%u", (unsigned)(uint32_t) now);
		}
		syslog(LOG_NOTICE, "BLH6: intrate done (secs=%d)", (int_t) secs);
	}
#endif /* TOPPERS_BLH6_INTRATE */

	WIFI_DBG_MARK(0x99);
	syslog(LOG_NOTICE, "wifi_sta: done");
}
