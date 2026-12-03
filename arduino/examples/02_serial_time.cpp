/*
 *  02_serial_time — Serial 出力と時間系（T1・T1.5）
 *
 *  ビルド（CoreS3・Serial RX まで使う場合は T15 も ON にする）:
 *
 *    cmake --preset seam-s3-m5 -B build/ard-ex02 \
 *      -DA1_ARDUINO_T1=ON -DA1_ARDUINO_T15=ON \
 *      -DA1_ARDUINO_SKETCH=ON \
 *      -DA1_ARDUINO_SKETCH_FILE=$PWD/arduino/examples/02_serial_time.cpp \
 *      -DA1_ALLOW_NONGOLDEN=ON
 *
 *  millis/micros の胴体は FMP3 のシステム時刻（get_tim）、delay は dly_tsk。
 *  Serial の RX は A1_ARDUINO_T15=ON のときだけ実体へ繋がる（OFF なら常に空）。
 */
#include "Arduino.h"

void
setup(void)
{
	unsigned long	t0;

	Serial.begin(115200);		/* ボーレートは飾り（コンソール直結） */
	Serial.println("[SKETCH] 02_serial_time: hello from FMP3 Arduino facade");

	t0 = millis();
	delay(100);
	Serial.print("[SKETCH] delay(100) の実測 ms =");
	Serial.println(millis() - t0);	/* およそ 100 */

	t0 = micros();
	delayMicroseconds(1000U);
	Serial.print("[SKETCH] delayMicroseconds(1000) の実測 us =");
	Serial.println(micros() - t0);
}

void
loop(void)
{
	Serial.print("[SKETCH] uptime ms =");
	Serial.println(millis());

	/*  A1_ARDUINO_T15=ON のときだけ実体（OFF なら available() は常に 0）  */
	while (Serial.available() > 0) {
		int c = Serial.read();

		Serial.print("[SKETCH] 受信 1 バイト =");
		Serial.println(c, HEX);
	}
	delay(1000);
}
