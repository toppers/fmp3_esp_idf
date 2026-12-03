/*
 *  Arduino T1 probe — 実機で AC の判定表を機械可読に出す
 *
 *  合格条件の正本: 非公開作業記録/20260813-arduino-t1/AC.md（実装前に固定済み）。
 *
 *  設計:
 *    - 被試験対象（Serial）の出力と、判定（VERDICT）の出力を**分ける**。
 *      判定は m5_log_now（同期・target_fput_log 直）で出す——Serial 自身が
 *      壊れていても判定が読めるように。
 *    - 呼出し元は m5_cores3_eval.c の main_task。**esp_run_init_array() の後**
 *      であること（大域 Serial の vtable は ctor が設定する）。
 */
#include "../core/Arduino.h"

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);

extern "C" void
arduino_t1_probe(void)
{
	int	fails = 0;

	m5_log_now("==== [ARD] Arduino T1 probe 開始 ====");

	/*  A-1: Serial TX。既知パターンを 3 経路（print/println/write）で出す。
	 *  採取ログとの照合は PC 側（バイト一致）。  */
	Serial.print("[ARD] A1 print: ");
	Serial.print("hello-arduino-t1");
	Serial.print("\r\n");
	Serial.println("[ARD] A1 println: dec=12345 neg=-678");
	Serial.print("[ARD] A1 numbers: ");
	Serial.print(12345);
	Serial.print(' ');
	Serial.print(-678);
	Serial.print(' ');
	Serial.print(0xBEEFu, HEX);
	Serial.print(' ');
	Serial.print(3.5, 2);
	Serial.println();
	{
		static const uint8_t raw[] = { '[', 'A', 'R', 'D', ']', ' ',
									   'A', '1', ' ', 'w', 'r', 'i', 't', 'e',
									   '\r', '\n' };
		Serial.write(raw, sizeof(raw));
	}

	/*  A-2: 単調性（64 サンプル・非減少）  */
	{
		unsigned long	prev_us = micros();
		unsigned long	prev_ms = millis();
		int				bad_us = 0, bad_ms = 0;

		for (int i = 0; i < 64; i++) {
			unsigned long u = micros();
			unsigned long m = millis();

			if (u < prev_us) {
				bad_us++;
			}
			if (m < prev_ms) {
				bad_ms++;
			}
			prev_us = u;
			prev_ms = m;
		}
		if (bad_us == 0 && bad_ms == 0) {
			m5_log_now("[ARD] VERDICT a2_monotonic=PASS");
		}
		else {
			m5_log_now_u32("[ARD] VERDICT a2_monotonic=FAIL bad_us=", (unsigned int) bad_us);
			m5_log_now_u32("[ARD]                         bad_ms=", (unsigned int) bad_ms);
			fails++;
		}
	}

	/*  A-3/A-4: delay(100) を micros と millis の両方で実測  */
	{
		unsigned long	t0u = micros();
		unsigned long	t0m = millis();

		delay(100);
		{
			unsigned long	dtu = micros() - t0u;
			unsigned long	dtm = millis() - t0m;

			m5_log_now_u32("[ARD] delay(100) 実測 us=", (unsigned int) dtu);
			m5_log_now_u32("[ARD] delay(100) 実測 ms=", (unsigned int) dtm);
			if (dtu >= 100000UL && dtu < 145000UL) {
				m5_log_now("[ARD] VERDICT a3_delay_us=PASS");
			}
			else {
				m5_log_now("[ARD] VERDICT a3_delay_us=FAIL");
				fails++;
			}
			if (dtm >= 100UL && dtm < 145UL) {
				m5_log_now("[ARD] VERDICT a4_delay_ms=PASS");
			}
			else {
				m5_log_now("[ARD] VERDICT a4_delay_ms=FAIL");
				fails++;
			}
		}
	}

	/*  A-5: delayMicroseconds(1000)（ビジー待ち）  */
	{
		unsigned long	t0 = micros();

		delayMicroseconds(1000);
		{
			unsigned long	dt = micros() - t0;

			m5_log_now_u32("[ARD] delayMicroseconds(1000) 実測 us=", (unsigned int) dt);
			if (dt >= 1000UL && dt < 1600UL) {
				m5_log_now("[ARD] VERDICT a5_delay_us_busy=PASS");
			}
			else {
				m5_log_now("[ARD] VERDICT a5_delay_us_busy=FAIL");
				fails++;
			}
		}
	}

	/*  A-6: 総合  */
	if (fails == 0) {
		m5_log_now("[ARD] VERDICT t1=PASS_ALL");
	}
	else {
		m5_log_now_u32("[ARD] VERDICT t1=FAIL n=", (unsigned int) fails);
	}
	m5_log_now("==== [ARD] Arduino T1 probe 終了 ====");
}
