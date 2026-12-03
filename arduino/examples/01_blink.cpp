/*
 *  01_blink — GPIO の基本（T2: pinMode / digitalWrite / delay）
 *
 *  スケッチランナー（A-8）でそのまま実走する形。ビルド:
 *
 *    cmake --preset seam-s3-m5 -B build/ard-ex01 \
 *      -DA1_ARDUINO_T1=ON -DA1_ARDUINO_T2=ON \
 *      -DA1_ARDUINO_SKETCH=ON \
 *      -DA1_ARDUINO_SKETCH_FILE=$PWD/arduino/examples/01_blink.cpp \
 *      -DA1_ALLOW_NONGOLDEN=ON
 *
 *  外部に LED が無くても判定できるよう、駆動した値を毎周回**読み返して**出す。
 *  ピンはボードに合わせること（CoreS3 の Grove Port B = G8）。
 */
#include "Arduino.h"

#include <sdkconfig.h>

#if defined(CONFIG_IDF_TARGET_ESP32)
#define LED_PIN		16			/* Core Basic: Grove Port C p1 */
#else
#define LED_PIN		8			/* CoreS3: Grove Port B */
#endif

static int	led_on;

void
setup(void)
{
	Serial.begin(115200);
	Serial.println("[SKETCH] 01_blink: 500ms 周期で GPIO を反転する");
	pinMode(LED_PIN, OUTPUT);
	led_on = 0;
}

void
loop(void)
{
	led_on = (led_on == 0) ? 1 : 0;
	digitalWrite(LED_PIN, (uint8_t) (led_on != 0 ? HIGH : LOW));
	Serial.print("[SKETCH] blink 駆動値=");
	Serial.print(led_on);
	Serial.print(" 読み返し=");
	Serial.println(digitalRead(LED_PIN));
	delay(500);
}
