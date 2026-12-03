/*
 *  03_wire_scan — I2C バス掃引（T4: Wire）
 *
 *  ビルド:
 *
 *    cmake --preset seam-s3-m5 -B build/ard-ex03 \
 *      -DA1_ARDUINO_T1=ON -DA1_ARDUINO_T4=ON \
 *      -DA1_ARDUINO_SKETCH=ON \
 *      -DA1_ARDUINO_SKETCH_FILE=$PWD/arduino/examples/03_wire_scan.cpp \
 *      -DA1_ALLOW_NONGOLDEN=ON
 *
 *  Wire  = port0（CoreS3: Grove Port A、SDA=G2/SCL=G1）
 *  Wire1 = port1（CoreS3: 内蔵バス、SDA=G12/SCL=G11）
 *  Core Basic は両ポートが同一ピン（G21/G22）なので begin で明示する。
 *  endTransmission()==0 が ACK（デバイス存在）。
 */
#include "Arduino.h"
#include "Wire.h"

#include <sdkconfig.h>

#if defined(CONFIG_IDF_TARGET_ESP32)
#define SCAN_SDA	21			/* Core Basic: 内蔵バス＝Port A */
#define SCAN_SCL	22
#else
#define SCAN_SDA	(-1)		/* CoreS3: -1 でポート既定（G12/G11） */
#define SCAN_SCL	(-1)
#endif

void
setup(void)
{
	uint8_t	a;
	int		found = 0;

	Serial.begin(115200);
	Serial.println("[SKETCH] 03_wire_scan: 内蔵 I2C バスを 0x08..0x77 で掃引する");

	if (!Wire1.begin(SCAN_SDA, SCAN_SCL)) {
		Serial.println("[SKETCH] Wire1.begin FAIL");
	}
	Wire1.setClock(100000U);
	for (a = 0x08U; a < 0x78U; a++) {
		Wire1.beginTransmission(a);
		if (Wire1.endTransmission() == 0U) {
			found++;
			Serial.print("[SKETCH] found 0x");
			Serial.println((int) a, HEX);
		}
	}
	Serial.print("[SKETCH] 検出数 =");
	Serial.println(found);
}

void
loop(void)
{
	Serial.print("[SKETCH] 掃引済み・待機中 uptime ms =");
	Serial.println(millis());
	delay(1000);
}
