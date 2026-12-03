/*
 *  Arduino T5 probe — WiFi / WiFiClient の判定表を実機で機械可読に出す
 *
 *  正本: 非公開作業記録/20260813-arduino-t5/AC.md §3（実装前に固定済み）。
 *  前提（実機・CoreS3 A）:
 *    - 実 creds ビルド（-DA1_LIVE_CREDS=ON）。SSID/PASS は C 胴体の
 *      ard_wifi_default_ssid()/_pass() から受け取り、**値はログに出さない**
 *      （出すのは長さと found/count/RSSI だけ）。
 *    - PC（192.168.1.48）が 5001/tcp でエコー、59999/tcp は閉。
 *  m5_cores3_eval.c の M5_WITH_WIFI ブロックで **wifi_sta_run() の代わりに**
 *  呼ばれる（両方走らせると esp_wifi_init が二重になる）。
 */
#include "../core/WiFi.h"
#include "../core/WiFiClient.h"

#include <string.h>

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);
extern "C" const char *ard_wifi_default_ssid(void);
extern "C" const char *ard_wifi_default_pass(void);

/*  相手先（AC.md §3 の前提。別環境では -D で上書きする）  */
#ifndef T5_HOST_IP
#define T5_HOST_IP		"192.168.1.48"
#endif
#ifndef T5_ECHO_PORT
#define T5_ECHO_PORT	5001
#endif
#ifndef T5_NC_PORT
#define T5_NC_PORT		59999		/* 何も listen していない＝RST 即失敗 */
#endif

/*  N-5 のペイロード（16 バイト固定。秘密を含まない）  */
static const char	t5_echo_msg[] = "T5-ECHO-0123456\n";
#define T5_ECHO_LEN		16

static int	t5_fails;

static void
t5_verdict(const char *name_pass, const char *name_fail, bool pass)
{
	if (pass) {
		m5_log_now(name_pass);
	}
	else {
		m5_log_now(name_fail);
		t5_fails++;
	}
}

static void
t5_log_ip(const char *tag, IPAddress ip)
{
	uint32_t	r = ip.raw();

	/*  a.b.c.d を 1 行の 10 進 4 連で（IP は秘密ではない）  */
	m5_log_now(tag);
	m5_log_now_u32("[ARD]   oct0 =", (unsigned int) (r & 0xFFU));
	m5_log_now_u32("[ARD]   oct1 =", (unsigned int) ((r >> 8) & 0xFFU));
	m5_log_now_u32("[ARD]   oct2 =", (unsigned int) ((r >> 16) & 0xFFU));
	m5_log_now_u32("[ARD]   oct3 =", (unsigned int) ((r >> 24) & 0xFFU));
}

extern "C" void
arduino_t5_probe(void)
{
	const char	*ssid = ard_wifi_default_ssid();
	const char	*pass = ard_wifi_default_pass();

	t5_fails = 0;
	m5_log_now("==== [ARD] Arduino T5 probe 開始（WiFi/WiFiClient）====");
	/*  値は出さない（長さのみ）。0 なら creds がバイナリへ入っていない  */
	m5_log_now_u32("[ARD] creds ssid長 =", (unsigned int) strlen(ssid));
	m5_log_now_u32("[ARD] creds pass長 =", (unsigned int) strlen(pass));

	/*  ---- N-1: begin 前のベースライン ----  */
	{
		wl_status_t	st = WiFi.status();
		IPAddress	ip = WiFi.localIP();

		m5_log_now_u32("[ARD] N1 status (期待!=3) =", (unsigned int) st);
		m5_log_now_u32("[ARD] N1 localIP raw (期待0) =", (unsigned int) ip.raw());
		t5_verdict("[ARD] VERDICT n1_baseline=PASS", "[ARD] VERDICT n1_baseline=FAIL",
				   st != WL_CONNECTED && ip.raw() == 0U);
	}

	/*  ---- N-2: begin -> waitForConnectResult -> IP 取得 ----  */
	{
		wl_status_t	st0 = WiFi.begin(ssid, pass);
		wl_status_t	st;
		IPAddress	ip;

		m5_log_now_u32("[ARD] N2 begin 直後 status =", (unsigned int) st0);
		st = WiFi.waitForConnectResult(25000UL);
		ip = WiFi.localIP();
		m5_log_now_u32("[ARD] N2 status (期待3=WL_CONNECTED) =", (unsigned int) st);
		t5_log_ip("[ARD] N2 localIP:", ip);
		t5_verdict("[ARD] VERDICT n2_connect=PASS", "[ARD] VERDICT n2_connect=FAIL",
				   st == WL_CONNECTED && ip.raw() != 0U);
	}

	/*  ---- N-3: scan に自分の AP が居る（件数だけの偽 PASS を殺す） ----  */
	{
		int16_t	n = WiFi.scanNetworks();
		int		found = 0;
		int32_t	rssi = 0;
		int		i;

		m5_log_now_u32("[ARD] N3 scan 件数 (期待>=1) =", (unsigned int) (int) n);
		for (i = 0; i < (int) n; i++) {
			if (strcmp(WiFi.SSID(i), ssid) == 0) {
				found = 1;
				rssi = WiFi.RSSI(i);
				m5_log_now_u32("[ARD] N3 既定 SSID の index =", (unsigned int) i);
				/*  RSSI は負値。u32 表示なので絶対値も出す  */
				m5_log_now_u32("[ARD] N3 その RSSI の絶対値 (期待>0) =",
							   (unsigned int) (rssi < 0 ? -rssi : rssi));
				break;
			}
		}
		m5_log_now_u32("[ARD] N3 found (期待1) =", (unsigned int) found);
		t5_verdict("[ARD] VERDICT n3_scan=PASS", "[ARD] VERDICT n3_scan=FAIL",
				   n >= 1 && found == 1 && rssi < 0);
	}

	/*  ---- N-4: negative control（閉ポートへの connect は失敗する） ----  */
	{
		WiFiClient	nc;
		int			rc = nc.connect(T5_HOST_IP, (uint16_t) T5_NC_PORT);

		m5_log_now_u32("[ARD] N4 connect(閉ポート) (期待0) =", (unsigned int) rc);
		m5_log_now_u32("[ARD] N4 connected() (期待0)       =", (unsigned int) nc.connected());
		t5_verdict("[ARD] VERDICT n4_nc=PASS", "[ARD] VERDICT n4_nc=FAIL",
				   rc == 0 && nc.connected() == 0U);
		nc.stop();
	}

	/*  ---- N-5: エコーサーバと 16 バイト往復（内容一致まで） ----  */
	{
		WiFiClient	cl;
		int			rc = cl.connect(T5_HOST_IP, (uint16_t) T5_ECHO_PORT);
		size_t		wn = 0U;
		int			avail = 0;
		int			rn = 0;
		uint8_t		buf[T5_ECHO_LEN];
		bool		same = false;

		m5_log_now_u32("[ARD] N5 connect(5001) (期待1) =", (unsigned int) rc);
		if (rc == 1) {
			wn = cl.print(t5_echo_msg);
			m5_log_now_u32("[ARD] N5 write バイト数 (期待16) =", (unsigned int) wn);
			avail = cl.waitAvailable(T5_ECHO_LEN, 5000);
			m5_log_now_u32("[ARD] N5 available (期待16)      =", (unsigned int) avail);
			memset(buf, 0, sizeof(buf));
			rn = cl.read(buf, sizeof(buf));
			m5_log_now_u32("[ARD] N5 read バイト数 (期待16)  =", (unsigned int) rn);
			same = (rn == T5_ECHO_LEN) &&
				   (memcmp(buf, t5_echo_msg, T5_ECHO_LEN) == 0);
			m5_log_now_u32("[ARD] N5 内容一致 (期待1)        =", (unsigned int) (same ? 1 : 0));
			m5_log_now_u32("[ARD] N5 connected() (期待1)     =", (unsigned int) cl.connected());
		}
		t5_verdict("[ARD] VERDICT n5_echo=PASS", "[ARD] VERDICT n5_echo=FAIL",
				   rc == 1 && wn == (size_t) T5_ECHO_LEN && same);
		cl.stop();
		m5_log_now_u32("[ARD] N5 stop 後 connected() (期待0) =", (unsigned int) cl.connected());
	}

	/*  ---- N-6: 総合 ----  */
	if (t5_fails == 0) {
		m5_log_now("[ARD] VERDICT t5=PASS_ALL");
	}
	else {
		m5_log_now_u32("[ARD] VERDICT t5=FAIL n=", (unsigned int) t5_fails);
	}
	m5_log_now("==== [ARD] Arduino T5 probe 終了 ====");
}
