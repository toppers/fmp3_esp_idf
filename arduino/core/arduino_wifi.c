/*
 *  Arduino T5 — WiFi ファサードの C 胴体（接続ライフサイクル＋scan）
 *
 *  正本: 非公開作業記録/20260813-arduino-t5/AC.md。
 *  本 TU は _seam_wifi_srcs 側（esp_wifi/lwip の include が届く側）で
 *  コンパイルされる。C++ の顔（WiFi.cpp）へは extern "C" の ard_wifi_* だけを
 *  見せる（esp のヘッダを M5GFX 側 C++ TU へ流さないための 2 層構成）。
 *
 *  接続シーケンスは esp/app/wifi_sta.c（実機実証済みの正準実装）の写し:
 *    esp_shim_initialize → event_handler_register → coex_adapter_register →
 *    wifi_module_enable → sar_periph_ctrl_init → クロック（チップ別 #if も
 *    wifi_sta.c と同一）→ esp_wifi_init（nvs無効・静的TXバッファ）→
 *    set_mode(STA)/set_storage(RAM)/set_ps(NONE) → set_config →
 *    esp_wifi_start → netif_esp32s3_start（start 後＝MAC 取得のため）→
 *    esp_wifi_connect（start 返却後＝同期ディスパッチのため）。
 *  wifi_sta.c 自身は golden 構成にリンクされるため**無改変**（写すだけ）。
 *  相違点は SSID/PASS が実行時文字列であること（Arduino 意味論）のみ。
 */
#include <kernel.h>
#include <string.h>
#include <stdint.h>

#include "esp_wifi.h"
#include "esp_event.h"
#include "netif_esp32s3.h"

/*  creds の既定値（-include 生成ヘッダで上書きされる。wifi_sta.c と同型）  */
#ifndef WIFI_STA_SSID
#define WIFI_STA_SSID	"CHANGE_ME_SSID"
#endif
#ifndef WIFI_STA_PASS
#define WIFI_STA_PASS	"CHANGE_ME_PASS"
#endif

/*  実機診断は同期出力（m5_diag_core.c）。syslog は logtask 溢れで行が消える
 *  ——MEMORY「syslog()は実機診断で信用しない」。  */
extern void m5_log_now(const char *msg);
extern void m5_log_now_u32(const char *msg, unsigned int v);

extern void esp_shim_initialize(void);
extern void esp_shim_coex_adapter_register(void);
extern void wifi_module_enable(void);
extern void sar_periph_ctrl_init(void);

/*  WL_* は Arduino の値（WiFi.h と一致させる。二重定義を避けるため
 *  ここは生の数値で持つ）  */
#define ARD_WL_IDLE			0
#define ARD_WL_CONNECTED	3
#define ARD_WL_CONNECT_FAIL	4
#define ARD_WL_DISCONNECTED	6

static volatile bool_t	ard_evt_connected;		/* CONNECTED イベント受領 */
static volatile bool_t	ard_evt_disconnected;	/* DISCONNECTED イベント受領 */
static volatile int		ard_disc_reason;
static volatile bool_t	ard_scan_done;

/*
 *  ---- A-4: Arduino 互換の自動再接続ポリシー（2026-08-14 追加）----
 *
 *  正本: 非公開作業記録/20260814-arduino-a4-reconnect/AC.md。
 *  意味論は arduino-esp32 に寄せる: 既定 ON・`setAutoReconnect()` で切替・
 *  **ユーザーが `WiFi.disconnect()` を呼んだ場合は再接続しない**（意図的切断と
 *  回線喪失を区別する）。
 *
 *  【実装文脈——ここが本件の肝】
 *  再発行は **イベントハンドラ文脈からは行わない**。本シムのイベントは
 *  同期ディスパッチであり、`esp/app/wifi_sta.c:1124-1127` が「STA_START
 *  ハンドラ内 connect は NOT_STARTED になる」と記録している。同 wifi_sta.c の
 *  再接続の前例（:1179-1185）も **タスク文脈のポーリングループ**で
 *  `esp_wifi_connect()` を撃ち、イベント側（:245-250）はフラグを立てるだけで
 *  ある。A-4 はその作法を写す＝ハンドラはフラグのみ、再発行は
 *  `ard_wifi_status()` / `ard_wifi_wait_connected()`（どちらもタスク文脈）で
 *  ポンプする。
 *
 *  【2026-08-14 実測で足した 3 つの安全弁——理由は AC.md §6】
 *  run1/run2 で「切断の 6ms 後に `esp_wifi_connect()` を撃つと、以後
 *  main_task（優先度 10）が二度と走らない」ことを実機で再現した。⇒
 *   (a) **落ち着き待ち**: 切断状態を観測してから 1 秒経つまで撃たない。
 *   (b) **1 イベント 1 発行**: 撃つときに `ard_evt_disconnected` を下ろす
 *       （`wifi_sta.c:1182-1184` と同じ作法。飛行中に重ねて撃たない）。
 *   (c) **失速の保険**: 撃ったのに 5 秒どちらのイベントも来なければ再武装する
 *       （(b) だけだと、イベントが二度と来ない場合に再接続が止まる）。
 */
#define ARD_RECONNECT_MIN_US	1000000U	/* 再試行の最小間隔 1 秒（暴走防止） */
#define ARD_RECONNECT_SETTLE_US	1000000U	/* 切断観測から最初の発行まで 1 秒 */
#define ARD_RECONNECT_STALL_US	5000000U	/* 発行後この時間 無音なら再武装 */

static bool_t			ard_auto_reconnect = true;	/* 既定 ON（Arduino 互換） */
static bool_t			ard_user_disconnected;		/* WiFi.disconnect() 済み */
static bool_t			ard_reconn_stamp_valid;
static SYSTIM			ard_reconn_stamp;			/* 直近の再発行時刻 */
static bool_t			ard_disc_stamp_valid;
static SYSTIM			ard_disc_stamp;				/* 切断状態を最初に観測した時刻 */
static bool_t			ard_reconn_inflight;		/* 発行済み・応答待ち */
static int				ard_reconn_tries;			/* 再発行の累計回数 */
static bool_t			ard_wifi_inited;		/* esp_wifi_init 済み */
static bool_t			ard_wifi_started;		/* esp_wifi_start 済み */
static bool_t			ard_begin_called;
static bool_t			ard_init_failed;

#define ARD_SCAN_MAX	20
static char		ard_scan_ssid_tbl[ARD_SCAN_MAX][33];
static int		ard_scan_rssi_tbl[ARD_SCAN_MAX];
static int		ard_scan_count;

static void
ard_wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	(void) arg;
	(void) base;
	if (id == WIFI_EVENT_STA_CONNECTED) {
		ard_evt_connected = true;
		ard_evt_disconnected = false;
		netif_esp32s3_notify_link(true);	/* L2 up -> lwIP link up -> DHCP 開始 */
	}
	else if (id == WIFI_EVENT_STA_DISCONNECTED) {
		wifi_event_sta_disconnected_t *d = (wifi_event_sta_disconnected_t *) data;

		ard_disc_reason = (d != NULL) ? (int) d->reason : -1;
		ard_evt_connected = false;
		ard_evt_disconnected = true;
#ifdef M5_A4_HANGDIAG
		{
			ID	tid = -1;

			(void) get_tid(&tid);		/*  非タスク文脈でも呼べる（CHECK_UNL_MYSTATE）  */
			m5_log_now_u32("[HD] DISCONNECTED ハンドラ 入口 runtsk=",
						   (unsigned int) tid);
		}
#endif
		netif_esp32s3_notify_link(false);
#ifdef M5_A4_HANGDIAG
		m5_log_now("[HD] DISCONNECTED ハンドラ 出口");
#endif
	}
	else if (id == WIFI_EVENT_SCAN_DONE) {
		ard_scan_done = true;
	}
}

/*
 *  初回のみの全初期化。wifi_sta.c:994-1122 の写し（診断マーカ類は除く）。
 *  失敗したら false（以後の begin も失敗のまま——blob の部分初期化状態からの
 *  リトライは未検証のため試みない）。
 */
static bool_t
ard_wifi_init_once(void)
{
	wifi_init_config_t	cfg = WIFI_INIT_CONFIG_DEFAULT();
	esp_err_t			err;

	if (ard_wifi_inited) {
		return !ard_init_failed;
	}
	ard_wifi_inited = true;

	esp_shim_initialize();			/* 冪等（esp_shim.c: static ガード） */
	(void) esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
									  ard_wifi_event_handler, NULL);
	esp_shim_coex_adapter_register();
	wifi_module_enable();
	sar_periph_ctrl_init();

#if defined(TOPPERS_ESP32_LX6)
	/*  無印ESP32: PLL 昇圧は software_init_hook 済み・モデムクロックは
	 *  wifi_module_enable 済み（wifi_sta.c:1016-1022 と同じ判断）  */
#elif defined(TOPPERS_ESP_WIFI_SYSCLK_PLL)
	{
		extern void esp_wifi_clock_init_pll(void);
		esp_wifi_clock_init_pll();
	}
#else
	{
		extern int esp_bbpll_enable_480m(void);
		(void) esp_bbpll_enable_480m();
	}
#endif

	cfg.nvs_enable = 0;
	cfg.tx_buf_type = 0;			/* 静的TXバッファ（wifi_sta.c:1065 の判断） */
	cfg.static_tx_buf_num = 16;
	err = esp_wifi_init(&cfg);
	m5_log_now_u32("[ARD-W] esp_wifi_init -> ", (unsigned int) err);
	if (err != 0) {
		ard_init_failed = true;
		return false;
	}
	(void) esp_wifi_set_mode(WIFI_MODE_STA);
	(void) esp_wifi_set_storage(WIFI_STORAGE_RAM);
	(void) esp_wifi_set_ps(WIFI_PS_NONE);
	return true;
}

int
ard_wifi_begin(const char *ssid, const char *pass)
{
	wifi_config_t	wc;
	esp_err_t		err;

	if (ssid == NULL) {
		return ARD_WL_CONNECT_FAIL;
	}
	if (!ard_wifi_init_once()) {
		return ARD_WL_CONNECT_FAIL;
	}
	ard_begin_called = true;
	ard_evt_connected = false;
	ard_evt_disconnected = false;
	/*  begin() は「繋ぎたい」という明示の意思表示なので、直前の
	 *  WiFi.disconnect()（ユーザー切断）による再接続抑止を解除する
	 *  （arduino-esp32 と同じ。AC.md §1）。  */
	ard_user_disconnected = false;
	ard_reconn_stamp_valid = false;
	ard_disc_stamp_valid = false;
	ard_reconn_inflight = false;
	ard_reconn_tries = 0;

	memset(&wc, 0, sizeof(wc));
	strncpy((char *) wc.sta.ssid, ssid, sizeof(wc.sta.ssid) - 1);
	if (pass != NULL) {
		strncpy((char *) wc.sta.password, pass, sizeof(wc.sta.password) - 1);
	}
	/*  しきい値は最低ライン指定（wifi_sta.c:1084-1097 の実測に基づく値を踏襲。
	 *  WEP 以上＝OPEN だけ拒否。WPA2 等の強い方式は引き続き受け付ける）  */
	wc.sta.threshold.authmode = WIFI_AUTH_WEP;
	(void) esp_wifi_set_config(WIFI_IF_STA, &wc);

	if (!ard_wifi_started) {
		err = esp_wifi_start();
		m5_log_now_u32("[ARD-W] esp_wifi_start -> ", (unsigned int) err);
		if (err != 0) {
			return ARD_WL_CONNECT_FAIL;
		}
		ard_wifi_started = true;
		/*  lwIP 起動（tcpip_thread=NET_TSK）。start 後＝netif_add が MAC を
		 *  取得するため（wifi_sta.c:1120-1122 と同順・同理由）  */
		netif_esp32s3_start();
	}
	err = esp_wifi_connect();
	m5_log_now_u32("[ARD-W] esp_wifi_connect -> ", (unsigned int) err);
	return (err == 0) ? ARD_WL_IDLE : ARD_WL_CONNECT_FAIL;
}

/*
 *  A-4: 自動再接続のポンプ（**タスク文脈からのみ呼ぶこと**）。
 *
 *  条件がそろっているときだけ `esp_wifi_connect()` を再発行する:
 *    begin 済み・start 済み・auto-reconnect 有効・ユーザー切断でない・
 *    DISCONNECTED イベントを受領済み・前回発行から 1 秒以上。
 *  打ち切りは設けない（Arduino の慣例。呼び手の waitForConnectResult の
 *  タイムアウトが担う。AC.md §1）。
 */
static void
ard_wifi_pump_reconnect(void)
{
	SYSTIM		now = 0;
	esp_err_t	err;

	if (!ard_begin_called || !ard_wifi_started) {
		return;
	}
	if (!ard_auto_reconnect || ard_user_disconnected) {
		return;
	}
	if (ard_evt_connected) {		/* 繋がっている＝何もしない（状態も畳む） */
		ard_disc_stamp_valid = false;
		ard_reconn_inflight = false;
		return;
	}
	(void) get_tim(&now);
	if (ard_evt_disconnected) {
		/*  (a) 落ち着き待ち: 切断の直後に撃つと blob が戻ってこない
		 *  （run1/run2 で実機再現。AC.md §6）。  */
		if (!ard_disc_stamp_valid) {
			ard_disc_stamp = now;
			ard_disc_stamp_valid = true;
		}
		if ((now - ard_disc_stamp) < (SYSTIM) ARD_RECONNECT_SETTLE_US) {
			return;
		}
	}
	else if (ard_reconn_inflight && ard_reconn_stamp_valid &&
			 (now - ard_reconn_stamp) >= (SYSTIM) ARD_RECONNECT_STALL_US) {
		/*  (c) 失速の保険: 撃ったのにどちらのイベントも来ない  */
	}
	else {
		return;						/* 撃つ理由が無い */
	}
	if (ard_reconn_stamp_valid &&
			(now - ard_reconn_stamp) < (SYSTIM) ARD_RECONNECT_MIN_US) {
		return;						/* 最小間隔（1 秒）に満たない */
	}
	ard_reconn_stamp = now;
	ard_reconn_stamp_valid = true;
	/*  (b) 1 イベント 1 発行（wifi_sta.c:1182-1184 と同じ）。失敗すれば blob が
	 *  次の DISCONNECTED を出すので、そこで再武装される。  */
	ard_evt_disconnected = false;
	ard_disc_stamp_valid = false;
	ard_reconn_inflight = true;
	ard_reconn_tries++;
#ifdef M5_ARDUINO_A4_DIAG
	/*  切り分け計装（2026-08-14・run1 の R-1 ハング。opt-in・既定 OFF）。
	 *  **呼ぶ前**に出す——`esp_wifi_connect()` が返らないなら、この行だけが
	 *  残って下の「-> err」が出ない。probe 側の「待機中」行と組み合わせると
	 *  「connect の中で止まった」か「別の場所で止まった」かが判別できる。  */
	m5_log_now_u32("[ARD-W] DIAG 再接続 発行前 #", (unsigned int) ard_reconn_tries);
#endif
	err = esp_wifi_connect();
	m5_log_now_u32("[ARD-W] 自動再接続 esp_wifi_connect -> ", (unsigned int) err);
	m5_log_now_u32("[ARD-W] 自動再接続 累計試行 =", (unsigned int) ard_reconn_tries);
}

int
ard_wifi_status(void)
{
	int		st;

	if (!ard_begin_called) {
		return ARD_WL_IDLE;
	}
	if (ard_evt_connected && netif_esp32s3_get_ipaddr() != 0U) {
		st = ARD_WL_CONNECTED;		/* Arduino 慣例: IP 取得までを CONNECTED とする */
	}
	else if (ard_evt_disconnected) {
		st = ARD_WL_DISCONNECTED;
	}
	else {
		st = ARD_WL_IDLE;			/* 接続処理中 */
	}
	/*  A-4: Arduino のスケッチは loop() で status() を回すのが慣用なので、
	 *  ここでもポンプする（「待っている間しか再接続しない」偽物にしない）。
	 *  **戻り値を確定させた後に呼ぶ**——ポンプの副作用で呼び手の観測する
	 *  状態が変わると、判定そのものが汚れる（AC.md §2）。  */
	ard_wifi_pump_reconnect();
	return st;
}

/*
 *  A-4: 自動再接続の設定（Arduino: WiFi.setAutoReconnect/getAutoReconnect）
 */
void
ard_wifi_set_auto_reconnect(int on)
{
	ard_auto_reconnect = (on != 0);
}

int
ard_wifi_get_auto_reconnect(void)
{
	return ard_auto_reconnect ? 1 : 0;
}

int
ard_wifi_reconnect_tries(void)
{
	return ard_reconn_tries;
}

/*
 *  A-4 補足実験（R-1'）専用: **接続先だけを差し替える**（connect は撃たない）。
 *  次の自動再接続が新しい設定で走るので、「撃ち続けていること」と
 *  「復帰できること」を `esp_wifi_disconnect()` を使わずに測れる。
 *  ファサード（WiFi.h）には出さない（probe 専用の口）。
 */
int
ard_wifi_set_creds(const char *ssid, const char *pass)
{
	wifi_config_t	wc;

	if (ssid == NULL) {
		return -1;
	}
	memset(&wc, 0, sizeof(wc));
	strncpy((char *) wc.sta.ssid, ssid, sizeof(wc.sta.ssid) - 1);
	if (pass != NULL) {
		strncpy((char *) wc.sta.password, pass, sizeof(wc.sta.password) - 1);
	}
	wc.sta.threshold.authmode = WIFI_AUTH_WEP;	/* begin() と同値 */
	/*  **戻り値を捨てない**——blob は接続処理中だと
	 *  「sta is connecting, cannot set config」で拒否する（run4 で実測）。  */
	return (int) esp_wifi_set_config(WIFI_IF_STA, &wc);
}

/*
 *  A-4 probe 専用: 回線喪失の模擬（**ユーザー切断としては扱わない**）。
 *  ファサード（WiFi.h）へは出さない——公開 API から「ユーザー切断では
 *  再接続しない」という意味論を汚さないため（AC.md §3）。
 */
void
ard_wifi_raw_disconnect(void)
{
#ifdef M5_A4_HANGDIAG
	esp_err_t	e;

	m5_log_now("[HD] esp_wifi_disconnect 直前");
	e = esp_wifi_disconnect();
	m5_log_now_u32("[HD] esp_wifi_disconnect から返った rc=", (unsigned int) e);
#else
	(void) esp_wifi_disconnect();
#endif
}

/*
 *  接続確定まで待つ（probe が delay 非依存になるよう C 側で待つ）。
 *
 *  DHCP が来ないときの link down/up 再試行は wifi_sta.c:1204-1210 の写し。
 *  **間隔と link down の長さは wifi_sta.c と同値でなければならない**
 *  （10 秒毎・down 500ms）。run1（非公開作業記録/20260813-arduino-t5/logs/
 *  t5-probe-run1.txt）では 8 秒毎・down 200ms という「簡約」にしたために
 *  N-2 が FAIL した——同じ板・同じ AP の対照（同 logs/t5-control-wifista.txt、
 *  純正 wifi_sta_run）では**再試行 0 回**で link up から 10 秒以内に bound して
 *  おり、この環境の DORA 所要が数秒〜10 秒である。8 秒で叩き落とすと
 *  `dhcp_release_and_stop()`（netif_esp32s3.c:213）が進行中の DORA を毎回
 *  破棄して、再試行が**遅延そのものの原因**になる。AC.md §5 に記録。
 *
 *  併せて、経過 ms を同期出力する（syslog は行が消えるので判定に使えない）。
 */
int
ard_wifi_wait_connected(int timeout_ms)
{
	int		waited;
	int		dhcp_retry = 0;
	int		next_retry_ms = 10000;	/* wifi_sta.c と同じ 10 秒 */
	int		reported_reason = 0;
	bool_t	conn_logged = false;

	for (waited = 0; waited < timeout_ms; waited += 100) {
		if (ard_evt_connected && !conn_logged) {
			conn_logged = true;
			m5_log_now_u32("[ARD-W] L2 CONNECTED (begin からの経過ms)=",
						   (unsigned int) waited);
		}
		if (ard_wifi_status() == ARD_WL_CONNECTED) {
			m5_log_now_u32("[ARD-W] IP 取得 (begin からの経過ms)=",
						   (unsigned int) waited);
			return ARD_WL_CONNECTED;
		}
		/*  切断理由は**タスク文脈で**出す（イベント文脈から同期 UART を叩かない）。
		 *  値が変わるたび 1 回。201=AP不在 205=接続失敗 15=4way handshake timeout。 */
		if (ard_evt_disconnected && ard_disc_reason != reported_reason) {
			reported_reason = ard_disc_reason;
			m5_log_now_u32("[ARD-W] STA_DISCONNECTED reason=",
						   (unsigned int) ard_disc_reason);
		}
		/*  L2 は繋がったのに DHCP が 10 秒来ない -> link down/up（wifi_sta.c と同値）  */
		if (ard_evt_connected && netif_esp32s3_get_ipaddr() == 0U &&
			waited >= next_retry_ms && dhcp_retry < 6) {
			dhcp_retry++;
			next_retry_ms = waited + 10000;
			m5_log_now_u32("[ARD-W] DHCP再試行 (link down/up) #",
						   (unsigned int) dhcp_retry);
			netif_esp32s3_notify_link(false);
			dly_tsk(500000);		/* 500ms（wifi_sta.c:1211 と同値） */
			waited += 500;
			netif_esp32s3_notify_link(true);
		}
		dly_tsk(100000);			/* 100ms */
	}
	m5_log_now_u32("[ARD-W] 待ち切れ (経過ms)=", (unsigned int) waited);
	return ard_wifi_status();
}

uint32_t
ard_wifi_local_ip(void)
{
	return netif_esp32s3_get_ipaddr();
}

void
ard_wifi_disconnect(void)
{
	/*  A-4: **ユーザーによる意図的な切断**。以後 begin() を呼ぶまで
	 *  自動再接続しない（arduino-esp32 と同じ区別。AC.md §1）。  */
	ard_user_disconnected = true;
	(void) esp_wifi_disconnect();
}

/*
 *  scan（ブロッキング）。esp/app/wifi_scan_run.c:130-160 の実証パターンの写し
 *  （scan_start(NULL,false) ＋ SCAN_DONE イベント待ち ＋ get_ap_records）。
 *  接続済みでも実行できる（blob 仕様）。戻り値=件数、失敗は -1。
 */
int
ard_wifi_scan(void)
{
	esp_err_t	err;
	int			waited;
	uint16_t	n = 0;

	if (!ard_wifi_init_once()) {
		return -1;
	}
	if (!ard_wifi_started) {
		err = esp_wifi_start();
		if (err != 0) {
			return -1;
		}
		ard_wifi_started = true;
		netif_esp32s3_start();
	}
	ard_scan_done = false;
	ard_scan_count = 0;
	err = esp_wifi_scan_start(NULL, false);
	m5_log_now_u32("[ARD-W] scan_start -> ", (unsigned int) err);
	if (err != 0) {
		return -1;
	}
	for (waited = 0; waited < 200 && !ard_scan_done; waited++) {
		dly_tsk(50000);				/* 50ms・最大10s（wifi_scan_run.c と同値） */
	}
	if (!ard_scan_done) {
		return -1;
	}
	(void) esp_wifi_scan_get_ap_num(&n);
	{
		static wifi_ap_record_t	recs[ARD_SCAN_MAX];
		uint16_t				want = (n > ARD_SCAN_MAX) ? ARD_SCAN_MAX : n;
		int						i;

		if (esp_wifi_scan_get_ap_records(&want, recs) != 0) {
			return -1;
		}
		for (i = 0; i < (int) want; i++) {
			strncpy(ard_scan_ssid_tbl[i], (const char *) recs[i].ssid,
					sizeof(ard_scan_ssid_tbl[0]) - 1);
			ard_scan_ssid_tbl[i][sizeof(ard_scan_ssid_tbl[0]) - 1] = '\0';
			ard_scan_rssi_tbl[i] = (int) recs[i].rssi;
		}
		ard_scan_count = (int) want;
	}
	return ard_scan_count;
}

const char *
ard_wifi_scan_ssid(int i)
{
	if (i < 0 || i >= ard_scan_count) {
		return "";
	}
	return ard_scan_ssid_tbl[i];
}

int
ard_wifi_scan_rssi(int i)
{
	if (i < 0 || i >= ard_scan_count) {
		return 0;
	}
	return ard_scan_rssi_tbl[i];
}

/*
 *  ビルド時 creds（生成ヘッダの -include 経由）を probe へ渡すための口。
 *  値そのものは C++ 側・cfg・ログのどこにも書かない。
 */
const char *
ard_wifi_default_ssid(void)
{
	return WIFI_STA_SSID;
}

const char *
ard_wifi_default_pass(void)
{
	return WIFI_STA_PASS;
}
