/*
 *  Arduino T1.5（A-5）probe — Serial RX の判定表を実機で機械可読に出す
 *
 *  正本: 非公開作業記録/20260814-arduino-t15-serial-rx/AC.md §5（実装前に固定済み）。
 *
 *  判定はホストからの**実データ注入**で行う。採取台本
 *  `esp/boot/flash_and_capture_m5_cores3_usj_rxinject.sh` が、本 probe の
 *  待機マーカー行を見つけたら同じ tty へ既知のバイト列を write する。
 *    `[ARD] X 注入1 を待つ` -> "T15-RX-012345678"（16B）
 *    `[ARD] X 注入2 を待つ` -> "T15-RX-AAAAAAAAA" の 200ms 後に "T15-RX-BBBBBBBBB"
 *
 *  判定出力は m5_log_now（同期）。**受信内容の echo back は Serial.print
 *  （被試験対象）で出す**が、判定式は本ファイル内の memcmp で行う
 *  （TX が壊れていても判定が読める。T1 と同じ作法）。
 *
 *  QEMU では判定できない（USJ の読み出しが常時 0。docs/status.md:162）。
 */
#include "../core/Arduino.h"		/* delay / millis */
#include "../core/HardwareSerial.h"

#include <string.h>

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);
extern "C" int ard_serial_port_opened(void);

static const char	t15_pay1[] = "T15-RX-012345678";	/* 16 バイト（LF 無し） */
static const char	t15_pay2a[] = "T15-RX-AAAAAAAAA";
static const char	t15_pay2b[] = "T15-RX-BBBBBBBBB";
#define T15_LEN		16						/* 上の 3 つはいずれも 16 バイト（LF 無し） */

static int	t15_fails;

static void
t15_verdict(const char *name_pass, const char *name_fail, bool pass)
{
	if (pass) {
		m5_log_now(name_pass);
	}
	else {
		m5_log_now(name_fail);
		t15_fails++;
	}
}

/*
 *  available() が want 以上になるまで待つ（最大 budget_ms）。
 *  戻り値=到達したか。*p_ms に経過 ms、*p_avail に最後に見た available。
 */
static bool
t15_wait_avail(int want, unsigned long budget_ms, unsigned long *p_ms, int *p_avail)
{
	unsigned long	t0 = millis();
	unsigned long	dt;
	int				a;

	for (;;) {
		a = Serial.available();
		if (a >= want) {
			*p_avail = a;
			*p_ms = millis() - t0;
			return true;
		}
		dt = millis() - t0;
		if (dt >= budget_ms) {
			*p_avail = a;
			*p_ms = dt;
			return false;
		}
		delay(50);
	}
}

/*  受信内容を 1 行に出す（被試験対象の Serial.print で echo back する）  */
static void
t15_echo_back(const char *tag, const unsigned char *buf, int n)
{
	int	i;

	Serial.print("[ARD] ");
	Serial.print(tag);
	Serial.print("=");
	for (i = 0; i < n; i++) {
		char	c = (char) buf[i];

		/*  制御文字は '.' に置き換える（行を壊さない）  */
		Serial.print((c >= 0x20 && c < 0x7F) ? c : '.');
	}
	Serial.println("");
}

extern "C" void
arduino_t15_probe(void)
{
	unsigned long	ms = 0UL;
	int				avail = 0;
	unsigned char	buf[64];

	t15_fails = 0;
	m5_log_now("==== [ARD] Arduino T1.5 probe 開始（Serial RX）====");

	/*  ---- X-0: 前提（ポートが開くまで待つ）＋起動時の残バイトを drain ----  */
	{
		int		opened = 0;
		int		i;
		int		drained = 0;

		for (i = 0; i < 50; i++) {			/* 最大 5 秒 */
			opened = ard_serial_port_opened();
			if (opened != 0) {
				break;
			}
			delay(100);
		}
		m5_log_now_u32("[ARD] X0 port opened (期待1) =", (unsigned int) opened);
		if (opened != 0) {
			while (Serial.available() > 0 && drained < 512) {
				(void) Serial.read();
				drained++;
			}
		}
		/*  drain 数は**記録のみ**（判定しない）。0 でないこと自体は異常ではない
		 *  ——ROM/bootloader 期の残りが入っていることがある。  */
		m5_log_now_u32("[ARD] X0 起動時の残バイト drain 数（記録のみ）=",
					   (unsigned int) drained);
		t15_verdict("[ARD] VERDICT x0_precond=PASS", "[ARD] VERDICT x0_precond=FAIL",
					opened != 0);
		if (opened == 0) {
			m5_log_now("[ARD] VERDICT x2_nc_empty=FAIL（前提不成立で判定不能）");
			m5_log_now("[ARD] VERDICT x1_inject1=FAIL（前提不成立で判定不能）");
			m5_log_now("[ARD] VERDICT x3_inject2=FAIL（前提不成立で判定不能）");
			t15_fails += 3;
			m5_log_now_u32("[ARD] VERDICT t15=FAIL n=", (unsigned int) t15_fails);
			m5_log_now("==== [ARD] Arduino T1.5 probe 終了 ====");
			return;
		}
	}

	/*  ---- X-2（NC）: 注入前は available()==0 ----  */
	{
		int	a = Serial.available();

		m5_log_now_u32("[ARD] X2 注入前 available (期待0) =", (unsigned int) a);
		t15_verdict("[ARD] VERDICT x2_nc_empty=PASS",
					"[ARD] VERDICT x2_nc_empty=FAIL", a == 0);
	}

	/*  ---- X-1: 注入1（16B）を回収して内容一致 ----  */
	{
		bool	got;
		int		n = 0;
		bool	same = false;

		m5_log_now("[ARD] X 注入1 を待つ");		/* ホスト台本のトリガ行 */
		got = t15_wait_avail(T15_LEN, 30000UL, &ms, &avail);
		m5_log_now_u32("[ARD] X1 到達 (期待1) =", (unsigned int) (got ? 1 : 0));
		m5_log_now_u32("[ARD] X1 待ち時間ms =", (unsigned int) ms);
		m5_log_now_u32("[ARD] X1 available (期待16) =", (unsigned int) avail);
		if (got) {
			memset(buf, 0, sizeof(buf));
			for (n = 0; n < T15_LEN; n++) {
				int	c = Serial.read();

				if (c < 0) {
					break;
				}
				buf[n] = (unsigned char) c;
			}
			m5_log_now_u32("[ARD] X1 read バイト数 (期待16) =", (unsigned int) n);
			same = (n == T15_LEN) && (memcmp(buf, t15_pay1, T15_LEN) == 0);
			m5_log_now_u32("[ARD] X1 内容一致 (期待1) =", (unsigned int) (same ? 1 : 0));
			t15_echo_back("X1 受信", buf, n);
		}
		t15_verdict("[ARD] VERDICT x1_inject1=PASS", "[ARD] VERDICT x1_inject1=FAIL",
					got && avail == T15_LEN && n == T15_LEN && same);
	}

	/*  ---- X-3: 2 連注入で順序保存＋available の整合 ----  */
	{
		bool	got;
		int		n1 = 0;
		int		n2 = 0;
		int		mid = 0;
		bool	same1 = false;
		bool	same2 = false;

		m5_log_now("[ARD] X 注入2 を待つ");		/* ホスト台本のトリガ行 */
		got = t15_wait_avail(T15_LEN * 2, 30000UL, &ms, &avail);
		m5_log_now_u32("[ARD] X3 到達 (期待1) =", (unsigned int) (got ? 1 : 0));
		m5_log_now_u32("[ARD] X3 待ち時間ms =", (unsigned int) ms);
		m5_log_now_u32("[ARD] X3 available (期待32) =", (unsigned int) avail);
		if (got) {
			memset(buf, 0, sizeof(buf));
			for (n1 = 0; n1 < T15_LEN; n1++) {
				int	c = Serial.read();

				if (c < 0) {
					break;
				}
				buf[n1] = (unsigned char) c;
			}
			/*  先頭 16 バイトを読んだ直後は残り 16（available の整合）  */
			mid = Serial.available();
			m5_log_now_u32("[ARD] X3 中間 available (期待16) =", (unsigned int) mid);
			for (n2 = 0; n2 < T15_LEN; n2++) {
				int	c = Serial.read();

				if (c < 0) {
					break;
				}
				buf[T15_LEN + n2] = (unsigned char) c;
			}
			same1 = (n1 == T15_LEN) && (memcmp(buf, t15_pay2a, T15_LEN) == 0);
			same2 = (n2 == T15_LEN) &&
					(memcmp(buf + T15_LEN, t15_pay2b, T15_LEN) == 0);
			m5_log_now_u32("[ARD] X3 前半一致 (期待1) =", (unsigned int) (same1 ? 1 : 0));
			m5_log_now_u32("[ARD] X3 後半一致 (期待1) =", (unsigned int) (same2 ? 1 : 0));
			t15_echo_back("X3 受信前半", buf, n1);
			t15_echo_back("X3 受信後半", buf + T15_LEN, n2);
		}
		t15_verdict("[ARD] VERDICT x3_inject2=PASS", "[ARD] VERDICT x3_inject2=FAIL",
					got && avail == T15_LEN * 2 && mid == T15_LEN && same1 && same2);
	}

	/*  ---- X-4: 総合 ----  */
	if (t15_fails == 0) {
		m5_log_now("[ARD] VERDICT t15=PASS_ALL");
	}
	else {
		m5_log_now_u32("[ARD] VERDICT t15=FAIL n=", (unsigned int) t15_fails);
	}
	m5_log_now("==== [ARD] Arduino T1.5 probe 終了 ====");
}
