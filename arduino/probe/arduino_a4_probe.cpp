/*
 *  Arduino A-4 probe — WiFi 自動再接続ポリシーの判定表を実機で機械可読に出す
 *
 *  正本: 非公開作業記録/20260814-arduino-a4-reconnect/AC.md §4（実装前に固定済み）。
 *  前提（実機・CoreS3 個体A）:
 *    - 実 creds ビルド（-DA1_LIVE_CREDS=ON）。SSID/PASS の**値は出さない**。
 *    - PC のエコーサーバは不要（TCP 判定はしない）。
 *  m5_cores3_eval.c の M5_WITH_WIFI ブロックで、arduino_t5_probe() の**後**に
 *  呼ばれる（T5 が接続を確立し終えた状態を前提にする。前提が崩れていたら
 *  本 probe 自身が 1 度だけ begin して確立を試み、それでも駄目なら FAIL）。
 */
#include "../core/Arduino.h"		/* delay / millis */
#include "../core/WiFi.h"

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);
extern "C" const char *ard_wifi_default_ssid(void);
extern "C" const char *ard_wifi_default_pass(void);

/*  回線喪失の模擬（低レベル esp_wifi_disconnect。**ユーザー切断ではない**）。
 *  ファサード（WiFi.h）には出していない C 側だけの口——AC.md §3。  */
extern "C" void ard_wifi_raw_disconnect(void);
extern "C" int ard_wifi_reconnect_tries(void);

/*
 *  切り分け計装（2026-08-14・run1 の R-1 ハング。opt-in・既定 OFF）。
 *  ポーリングループが回り続けていること自体を 2 秒ごとに出す。
 *  arduino_wifi.c の「DIAG 再接続 発行前 #n」と組み合わせて読む:
 *    発行前 #n の**後**に待機中が出る -> connect は返っている（別所で停止）
 *    発行前 #n の**後**に待機中が出ない -> `esp_wifi_connect()` から返っていない
 */
#ifdef M5_ARDUINO_A4_DIAG
#define A4_DIAG_TICK(tag, dt)						\
	do {											\
		if (((dt) % 2000UL) < 100UL) {				\
			m5_log_now_u32("[ARD] DIAG " tag " 待機中 経過ms=", (unsigned int) (dt)); \
		}											\
	} while (0)
#else
#define A4_DIAG_TICK(tag, dt)	do { } while (0)
#endif

static int	a4_fails;

static void
a4_verdict(const char *name_pass, const char *name_fail, bool pass)
{
	if (pass) {
		m5_log_now(name_pass);
	}
	else {
		m5_log_now(name_fail);
		a4_fails++;
	}
}

/*
 *  status() が WL_CONNECTED でなくなるまで待つ（最大 budget_ms）。
 *  戻り値=切断を観測できたか。観測できた場合 *p_ms に経過 ms を入れる。
 */
static bool
a4_wait_down(unsigned long budget_ms, unsigned long *p_ms)
{
	unsigned long	t0 = millis();
	unsigned long	dt;

	for (;;) {
		if (WiFi.status() != WL_CONNECTED) {
			*p_ms = millis() - t0;
			return true;
		}
		dt = millis() - t0;
		if (dt >= budget_ms) {
			*p_ms = dt;
			return false;
		}
		A4_DIAG_TICK("down", dt);
		delay(100);
	}
}

/*
 *  status() が WL_CONNECTED になるまで待つ（最大 budget_ms）。
 *  **WiFi.status() を回す**こと自体が Arduino のスケッチの慣用であり、
 *  自動再接続のポンプもそこで回る（AC.md §2）。
 */
static bool
a4_wait_up(unsigned long budget_ms, unsigned long *p_ms)
{
	unsigned long	t0 = millis();
	unsigned long	dt;

	for (;;) {
		if (WiFi.status() == WL_CONNECTED && WiFi.localIP().raw() != 0U) {
			*p_ms = millis() - t0;
			return true;
		}
		dt = millis() - t0;
		if (dt >= budget_ms) {
			*p_ms = dt;
			return false;
		}
		A4_DIAG_TICK("up", dt);
		delay(100);
	}
}

extern "C" void
arduino_a4_probe(void)
{
	unsigned long	ms = 0UL;
	bool			ok;

	a4_fails = 0;
	m5_log_now("==== [ARD] Arduino A-4 probe 開始（WiFi 自動再接続）====");

	/*  ---- R-0: 前提（接続済みであること）----  */
	{
		bool	connected = (WiFi.status() == WL_CONNECTED);

		m5_log_now_u32("[ARD] R0 入口 status =", (unsigned int) WiFi.status());
		if (!connected) {
			/*  T5 probe 側が繋げていない場合だけ、ここで 1 度試す  */
			m5_log_now("[ARD] R0 未接続。probe 自身が begin して確立を試みる");
			(void) WiFi.begin(ard_wifi_default_ssid(), ard_wifi_default_pass());
			(void) WiFi.waitForConnectResult(30000UL);
			connected = (WiFi.status() == WL_CONNECTED);
		}
		m5_log_now_u32("[ARD] R0 前提 connected (期待1) =",
					   (unsigned int) (connected ? 1 : 0));
		a4_verdict("[ARD] VERDICT r0_precond=PASS", "[ARD] VERDICT r0_precond=FAIL",
				   connected);
		if (!connected) {
			/*  前提が無いまま R-1〜R-3 を「撃った」ことにしない。
			 *  残りは判定不能として全部 FAIL に数える（always-pass を作らない）。 */
			m5_log_now("[ARD] VERDICT r1_autoreconn=FAIL（前提不成立で判定不能）");
			m5_log_now("[ARD] VERDICT r2_nc_off=FAIL（前提不成立で判定不能）");
			m5_log_now("[ARD] VERDICT r2b_restore=FAIL（前提不成立で判定不能）");
			m5_log_now("[ARD] VERDICT r3_userdisc=FAIL（前提不成立で判定不能）");
			a4_fails += 4;
			m5_log_now_u32("[ARD] VERDICT a4=FAIL n=", (unsigned int) a4_fails);
			m5_log_now("==== [ARD] Arduino A-4 probe 終了 ====");
			return;
		}
	}

	/*  ---- R-1: 既定 ON で、raw 切断から自動再接続する ----  */
	{
		bool	dflt = WiFi.getAutoReconnect();
		bool	down;
		int		tries0 = ard_wifi_reconnect_tries();

		m5_log_now_u32("[ARD] R1 getAutoReconnect 既定 (期待1) =",
					   (unsigned int) (dflt ? 1 : 0));
		m5_log_now("[ARD] R1 raw 切断を撃つ（低レベル esp_wifi_disconnect）");
		ard_wifi_raw_disconnect();
		down = a4_wait_down(5000UL, &ms);
		m5_log_now_u32("[ARD] R1 切断観測 (期待1) =", (unsigned int) (down ? 1 : 0));
		m5_log_now_u32("[ARD] R1 切断までの経過ms =", (unsigned int) ms);
		ok = false;
		if (down) {
			ok = a4_wait_up(30000UL, &ms);
			m5_log_now_u32("[ARD] R1 再接続 (期待1) =", (unsigned int) (ok ? 1 : 0));
			m5_log_now_u32("[ARD] R1 再接続までの経過ms =", (unsigned int) ms);
			m5_log_now_u32("[ARD] R1 再発行回数 =",
						   (unsigned int) (ard_wifi_reconnect_tries() - tries0));
		}
		a4_verdict("[ARD] VERDICT r1_autoreconn=PASS",
				   "[ARD] VERDICT r1_autoreconn=FAIL", dflt && down && ok);
	}

	/*  ---- R-2（NC）: setAutoReconnect(false) なら戻らない ----  */
	{
		bool	off_ok;
		bool	down;
		bool	came_back;
		int		tries0;

		WiFi.setAutoReconnect(false);
		off_ok = (WiFi.getAutoReconnect() == false);
		m5_log_now_u32("[ARD] R2 getAutoReconnect (期待0) =",
					   (unsigned int) (WiFi.getAutoReconnect() ? 1 : 0));
		tries0 = ard_wifi_reconnect_tries();
		m5_log_now("[ARD] R2 raw 切断を撃つ（auto=OFF）");
		ard_wifi_raw_disconnect();
		down = a4_wait_down(5000UL, &ms);
		m5_log_now_u32("[ARD] R2 切断観測 (期待1) =", (unsigned int) (down ? 1 : 0));
		/*  10 秒観測（再試行間隔 1 秒の 10 倍。有効なら必ず何度も撃たれる長さ） */
		came_back = a4_wait_up(10000UL, &ms);
		m5_log_now_u32("[ARD] R2 10s 後に再接続したか (期待0) =",
					   (unsigned int) (came_back ? 1 : 0));
		m5_log_now_u32("[ARD] R2 最終 status (期待6=WL_DISCONNECTED) =",
					   (unsigned int) WiFi.status());
		m5_log_now_u32("[ARD] R2 再発行回数 (期待0) =",
					   (unsigned int) (ard_wifi_reconnect_tries() - tries0));
		a4_verdict("[ARD] VERDICT r2_nc_off=PASS", "[ARD] VERDICT r2_nc_off=FAIL",
				   off_ok && down && !came_back &&
				   WiFi.status() == WL_DISCONNECTED &&
				   ard_wifi_reconnect_tries() == tries0);
	}

	/*  ---- R-2b: 設定を戻せば復帰する（無効化は不可逆ではない）----  */
	{
		WiFi.setAutoReconnect(true);
		m5_log_now_u32("[ARD] R2b getAutoReconnect (期待1) =",
					   (unsigned int) (WiFi.getAutoReconnect() ? 1 : 0));
		ok = a4_wait_up(30000UL, &ms);
		m5_log_now_u32("[ARD] R2b 復帰 (期待1) =", (unsigned int) (ok ? 1 : 0));
		m5_log_now_u32("[ARD] R2b 復帰までの経過ms =", (unsigned int) ms);
		a4_verdict("[ARD] VERDICT r2b_restore=PASS",
				   "[ARD] VERDICT r2b_restore=FAIL",
				   WiFi.getAutoReconnect() && ok);
	}

	/*  ---- R-3: ユーザー切断では再接続しない（auto=ON のまま）----  */
	{
		bool	auto_on;
		bool	down;
		bool	came_back;
		int		tries0 = ard_wifi_reconnect_tries();

		auto_on = WiFi.getAutoReconnect();
		m5_log_now_u32("[ARD] R3 getAutoReconnect (期待1) =",
					   (unsigned int) (auto_on ? 1 : 0));
		m5_log_now("[ARD] R3 WiFi.disconnect()（ユーザー切断）を撃つ");
		WiFi.disconnect();
		down = a4_wait_down(5000UL, &ms);
		m5_log_now_u32("[ARD] R3 切断観測 (期待1) =", (unsigned int) (down ? 1 : 0));
		came_back = a4_wait_up(10000UL, &ms);
		m5_log_now_u32("[ARD] R3 10s 後に再接続したか (期待0) =",
					   (unsigned int) (came_back ? 1 : 0));
		m5_log_now_u32("[ARD] R3 再発行回数 (期待0) =",
					   (unsigned int) (ard_wifi_reconnect_tries() - tries0));
		a4_verdict("[ARD] VERDICT r3_userdisc=PASS",
				   "[ARD] VERDICT r3_userdisc=FAIL",
				   auto_on && down && !came_back &&
				   ard_wifi_reconnect_tries() == tries0);
	}

	/*  ---- R-4: 総合 ----  */
	if (a4_fails == 0) {
		m5_log_now("[ARD] VERDICT a4=PASS_ALL");
	}
	else {
		m5_log_now_u32("[ARD] VERDICT a4=FAIL n=", (unsigned int) a4_fails);
	}
	m5_log_now("==== [ARD] Arduino A-4 probe 終了 ====");
}

/*
 *  ------------------------------------------------------------------
 *  BL-H-8 の周回試験（2026-08-14・opt-in・`A1_ARDUINO_A4_CYCLES=<n>`）
 *
 *  **判定表（AC.md §4）とは別物**であり、R-0〜R-4 の期待値には触れない。
 *  見たいのは 1 点だけ:「切断→自動再接続→DHCP bound」を**何度繰り返しても
 *  資源が積み上がらないか」。
 *
 *  なぜ要るか: BL-H-8 の根本原因は `netif_esp32s3_ping_gateway()` が
 *  DHCP bound のたびに `ping_init()` を呼び、$ESPIDF v5.5.4 の contrib ping が
 *  RAW pcb（プール 3）と sys_timeout の鎖（プール 8）を**捨てずに増やす**
 *  ことだった。従って「1 回繋がった」では何も言えない——**回数を重ねて
 *  初めて出る**欠陥である。修正前は 3 回目の bound 付近で lwIP の assert が
 *  発火し、tcpip_thread が停止して系全体が飢餓した。
 *  記録: 非公開作業記録/20260814-lx6-r2b-hang/
 *  ------------------------------------------------------------------
 */
extern "C" void
arduino_a4_cycle_probe(int n)
{
	unsigned long	ms = 0UL;
	int				ok_cnt = 0;
	int				i;

	m5_log_now_u32("==== [ARD] A-4 周回試験 開始 n=", (unsigned int) n);

	/*  R-3 がユーザー切断で終わっているので、まず 1 度 begin して戻す。
	 *  （`WiFi.begin()` はユーザー切断状態を解除する＝AC.md §1）  */
	if (WiFi.status() != WL_CONNECTED) {
		(void) WiFi.begin(ard_wifi_default_ssid(), ard_wifi_default_pass());
		(void) WiFi.waitForConnectResult(30000UL);
	}
	if (!(WiFi.status() == WL_CONNECTED && WiFi.localIP().raw() != 0U)) {
		m5_log_now("[ARD] VERDICT a4cyc=FAIL（周回の前提が作れない）");
		m5_log_now("==== [ARD] A-4 周回試験 終了 ====");
		return;
	}

	for (i = 0; i < n; i++) {
		bool	down, up;

		m5_log_now_u32("[ARD] 周回 #", (unsigned int)(i + 1));
		ard_wifi_raw_disconnect();
		down = a4_wait_down(5000UL, &ms);
		up = false;
		if (down) {
			up = a4_wait_up(30000UL, &ms);
			m5_log_now_u32("[ARD]   復帰までの経過ms =", (unsigned int) ms);
		}
		if (down && up) {
			ok_cnt++;
		}
		else {
			m5_log_now_u32("[ARD]   周回失敗 down=", (unsigned int)(down ? 1 : 0));
		}
	}

	m5_log_now_u32("[ARD] 周回 成功数 =", (unsigned int) ok_cnt);
	m5_log_now_u32("[ARD] 周回 要求数 =", (unsigned int) n);
	if ((n > 0) && (ok_cnt == n)) {
		m5_log_now("[ARD] VERDICT a4cyc=PASS_ALL");
	}
	else {
		m5_log_now("[ARD] VERDICT a4cyc=FAIL");
	}
	m5_log_now("==== [ARD] A-4 周回試験 終了 ====");
}

#ifdef M5_ARDUINO_A4_ALT
/*
 *  ============================================================
 *  R-1'（補足実験・2026-08-14）——**§4 の判定表の代替ではない**
 *  ============================================================
 *  正本: 非公開作業記録/20260814-arduino-a4-reconnect/AC.md §7（追記）。
 *
 *  §4 の R-1 は `esp_wifi_disconnect()` で回線喪失を模擬するが、実機 run1〜run3 で
 *  **その呼出し自体が全タスクを止める**ことが分かった（[HB]＝周期ハンドラだけが
 *  出続け、main_task も logtask も進まない）。⇒ R-1〜R-3 は「判定方法の側が
 *  先に壊れる」ため達成できていない。**判定表は書き換えない。**
 *
 *  そこで、A-4 を足す動機そのもの（`非公開作業記録/20260814-t5-dhcp-variance/`：
 *  `esp_wifi_connect()` 直後の `NO_AP_FOUND(201)` から復帰できない）に沿った
 *  **別の実験**を足す。`esp_wifi_disconnect()` を一度も呼ばない:
 *    S-1: 存在しない SSID で begin -> association が失敗し続ける。
 *         **自動再接続が撃ち続けていること**（>=2 回）と、系が生きていることを見る。
 *    S-2: 接続先だけを本物へ差し替える（connect は撃たない）。
 *         次の自動再接続で **WL_CONNECTED まで復帰**することを見る。
 *  これは「回線喪失からの自動復帰」を positive に示す実験である。
 */
extern "C" int ard_wifi_set_creds(const char *ssid, const char *pass);

/*  存在しない AP（秘密ではない固定文字列）  */
static const char	a4_bogus_ssid[] = "FMP3-A4-NO-SUCH-AP";

extern "C" void
arduino_a4_alt_probe(void)
{
	unsigned long	ms = 0UL;
	int				tries = 0;
	bool			ok;

	a4_fails = 0;
	m5_log_now("==== [ARD] Arduino A-4 補足実験 R-1' 開始（disconnect を使わない）====");

	/*  ---- S-1: 繋がらない相手で begin -> 撃ち続けること ----  */
	{
		unsigned long	t0;

		m5_log_now_u32("[ARD] S1 getAutoReconnect 既定 (期待1) =",
					   (unsigned int) (WiFi.getAutoReconnect() ? 1 : 0));
		m5_log_now("[ARD] S1 存在しない SSID で begin する");
		(void) WiFi.begin(a4_bogus_ssid, ard_wifi_default_pass());
		t0 = millis();
		for (;;) {
			tries = ard_wifi_reconnect_tries();
			ms = millis() - t0;
			if (tries >= 2 || ms >= 45000UL) {
				break;
			}
			(void) WiFi.status();		/* Arduino の loop() 相当＝ここでポンプされる */
			delay(100);
		}
		m5_log_now_u32("[ARD] S1 再発行回数 (期待>=2) =", (unsigned int) tries);
		m5_log_now_u32("[ARD] S1 そこまでの経過ms =", (unsigned int) ms);
		m5_log_now_u32("[ARD] S1 status (期待!=3) =", (unsigned int) WiFi.status());
		a4_verdict("[ARD] VERDICT s1_retrying=PASS", "[ARD] VERDICT s1_retrying=FAIL",
				   tries >= 2 && WiFi.status() != WL_CONNECTED);
	}

	/*  ---- S-2: 接続先を本物へ差し替えると自動再接続で復帰する ----
	 *
	 *  run4 実測: 接続処理中は blob が
	 *  `sta is connecting, cannot set config` で **set_config を拒否する**。
	 *  ⇒ いったん自動再接続を止めて STA が落ち着いてから差し替え、
	 *     そのうえで自動再接続を戻す（「差し替えが効いたこと」を rc で確認する）。
	 *  これは**実験手順の修正**であって、判定の期待値は変えていない。  */
	{
		int		rc = -1;
		int		i;

		m5_log_now("[ARD] S2 接続先を本物へ差し替える（connect は撃たない）");
		WiFi.setAutoReconnect(false);		/* STA を落ち着かせる */
		for (i = 0; i < 20; i++) {			/* 最大 10 秒 */
			rc = ard_wifi_set_creds(ard_wifi_default_ssid(),
									ard_wifi_default_pass());
			if (rc == 0) {
				break;
			}
			delay(500);
		}
		m5_log_now_u32("[ARD] S2 set_config rc (期待0) =", (unsigned int) rc);
		m5_log_now_u32("[ARD] S2 差し替えまでの試行 =", (unsigned int) (i + 1));
		WiFi.setAutoReconnect(true);		/* 自動再接続を戻す */
		ok = (rc == 0) && a4_wait_up(40000UL, &ms);
		m5_log_now_u32("[ARD] S2 復帰 (期待1) =", (unsigned int) (ok ? 1 : 0));
		m5_log_now_u32("[ARD] S2 復帰までの経過ms =", (unsigned int) ms);
		m5_log_now_u32("[ARD] S2 総再発行回数 =",
					   (unsigned int) ard_wifi_reconnect_tries());
		a4_verdict("[ARD] VERDICT s2_recover=PASS", "[ARD] VERDICT s2_recover=FAIL",
				   ok);
	}

	if (a4_fails == 0) {
		m5_log_now("[ARD] VERDICT a4alt=PASS_ALL");
	}
	else {
		m5_log_now_u32("[ARD] VERDICT a4alt=FAIL n=", (unsigned int) a4_fails);
	}
	m5_log_now("==== [ARD] Arduino A-4 補足実験 R-1' 終了 ====");
}
#endif /* M5_ARDUINO_A4_ALT */
