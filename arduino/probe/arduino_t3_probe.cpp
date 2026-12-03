/*
 *  Arduino T3 probe — attachInterrupt の判定表を実機で機械可読に出す
 *
 *  正本: 非公開作業記録/20260813-arduino-t3/AC.md（実装前に固定済み）。
 *        LX6 版は 非公開作業記録/20260814-arduino-t3-lx6/AC.md。
 *  自己駆動方式: 対象ピンを OUTPUT（入力バッファ有効＝T2 の意味論）にして自分で
 *  パルスを作る。外部配線が不要で、割込みの配送そのものを測れる。
 *  ONLOW/ONHIGH はここでは測らない（自己駆動でレベル型を attach すると
 *  解除手段のないまま再入し続けるため。実装済み・未実測として記録）。
 *
 *  ピンはチップで違う（どちらも T2 が実機で両方向の駆動を実証済みのピン）:
 *    S3  … G8（Grove Port B p1）
 *    LX6 … G16（Grove Port C p1。G8-11 は内蔵フラッシュなので使えない）
 */
#include "../core/Arduino.h"

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);
extern "C" int gpio_reset_pin(int gpio_num);

#if defined(CONFIG_IDF_TARGET_ESP32)
#define T3_PIN		16
#define T3_BANNER	"==== [ARD] Arduino T3 probe 開始（G16 自己駆動・INT17/L1）===="
#else
#define T3_PIN		8
#define T3_BANNER	"==== [ARD] Arduino T3 probe 開始（G8 自己駆動・INT18/L1）===="
#endif

static volatile unsigned int t3_count;

static void
t3_isr(void)
{
	t3_count++;
}

/*  1 パルス（L->H->L）。エッジ毎に配送猶予を置く。  */
static void
t3_pulse(void)
{
	digitalWrite(T3_PIN, LOW);
	delayMicroseconds(200);
	digitalWrite(T3_PIN, HIGH);
	delayMicroseconds(200);
	digitalWrite(T3_PIN, LOW);
	delayMicroseconds(200);
}

static int
t3_run(const char *name, int mode, unsigned int expect)
{
	t3_count = 0;
	attachInterrupt(digitalPinToInterrupt(T3_PIN), t3_isr, mode);
	for (int i = 0; i < 5; i++) {
		t3_pulse();
	}
	delay(2);					/* 配送の残りを待つ */
	detachInterrupt(T3_PIN);
	m5_log_now_u32(name, (unsigned int) t3_count);
	return (t3_count == expect) ? 0 : 1;
}

extern "C" void
arduino_t3_probe(void)
{
	int	fails = 0;

	m5_log_now(T3_BANNER);

	pinMode(T3_PIN, OUTPUT);
	digitalWrite(T3_PIN, LOW);
	delay(1);

	/*  C-1: RISING（1 パルスに立上りは 1 回 -> 5）  */
	if (t3_run("[ARD] C1 RISING  count(期待5) =", RISING, 5U) != 0) {
		m5_log_now("[ARD] VERDICT c1_rising=FAIL");
		fails++;
	}
	else {
		m5_log_now("[ARD] VERDICT c1_rising=PASS");
	}

	/*  C-2: FALLING（1 パルスに立下りは 1 回 -> 5。開始 LOW なので先頭の
	 *  digitalWrite(LOW) はエッジを作らない）  */
	if (t3_run("[ARD] C2 FALLING count(期待5) =", FALLING, 5U) != 0) {
		m5_log_now("[ARD] VERDICT c2_falling=FAIL");
		fails++;
	}
	else {
		m5_log_now("[ARD] VERDICT c2_falling=PASS");
	}

	/*  C-3: CHANGE（両エッジ -> 10）  */
	if (t3_run("[ARD] C3 CHANGE  count(期待10)=", CHANGE, 10U) != 0) {
		m5_log_now("[ARD] VERDICT c3_change=FAIL");
		fails++;
	}
	else {
		m5_log_now("[ARD] VERDICT c3_change=PASS");
	}

	/*  C-4: detach 後は届かない（negative control——配送が生きたままなら必ず落ちる）  */
	t3_count = 0;
	for (int i = 0; i < 5; i++) {
		t3_pulse();
	}
	delay(2);
	m5_log_now_u32("[ARD] C4 detach後 count(期待0) =", (unsigned int) t3_count);
	if (t3_count == 0U) {
		m5_log_now("[ARD] VERDICT c4_detach=PASS");
	}
	else {
		m5_log_now("[ARD] VERDICT c4_detach=FAIL");
		fails++;
	}

	/*  診断カウンタ（検死用に常に出す）  */
	{
		extern volatile uint32_t	ard_intr_n_dispatch, ard_intr_n_call, ard_intr_n_orphan;

		m5_log_now_u32("[ARD] T3 dispatch起動=", (unsigned int) ard_intr_n_dispatch);
		m5_log_now_u32("[ARD] T3 handler呼出 =", (unsigned int) ard_intr_n_call);
		m5_log_now_u32("[ARD] T3 orphan発火  =", (unsigned int) ard_intr_n_orphan);
	}

	(void) gpio_reset_pin(T3_PIN);

	if (fails == 0) {
		m5_log_now("[ARD] VERDICT t3=PASS_ALL");
	}
	else {
		m5_log_now_u32("[ARD] VERDICT t3=FAIL n=", (unsigned int) fails);
	}
	m5_log_now("==== [ARD] Arduino T3 probe 終了 ====");
}
