/*
 *  04_spi_transfer — SPI 全二重転送（T4: SPI）
 *
 *  ビルド:
 *
 *    cmake --preset seam-s3-m5 -B build/ard-ex04 \
 *      -DA1_ARDUINO_T1=ON -DA1_ARDUINO_T4=ON \
 *      -DA1_ARDUINO_SKETCH=ON \
 *      -DA1_ARDUINO_SKETCH_FILE=$PWD/arduino/examples/04_spi_transfer.cpp \
 *      -DA1_ALLOW_NONGOLDEN=ON
 *
 *  ホストはチップ固定（S3=FSPI/SPI2・ESP32=VSPI/SPI3）。表示と同じバスを
 *  共有するため、表示動作中の begin はピン配線を引き直す点に注意（README）。
 *  外部デバイスなしで試すなら MOSI と MISO へ同じピンを渡すとループバックになる。
 */
#include "Arduino.h"
#include "SPI.h"

#include <sdkconfig.h>

#if defined(CONFIG_IDF_TARGET_ESP32)
#define SPI_SCLK	13			/* Core Basic: Port E p2 */
#define SPI_DATA	16			/* Port C p1（MOSI と MISO を同時配線） */
#else
#define SPI_SCLK	9			/* CoreS3: Grove Port B */
#define SPI_DATA	8
#endif

void
setup(void)
{
	Serial.begin(115200);
	Serial.println("[SKETCH] 04_spi_transfer: ループバックで 1 バイト往復させる");
	if (!SPI.begin(SPI_SCLK, SPI_DATA, SPI_DATA, -1)) {
		Serial.println("[SKETCH] SPI.begin FAIL");
	}
}

void
loop(void)
{
	uint8_t	echo;

	SPI.beginTransaction(SPISettings(1000000U, MSBFIRST, SPI_MODE0));
	echo = SPI.transfer(0xA5U);
	SPI.endTransaction();

	Serial.print("[SKETCH] 送信 0xA5 -> 受信 0x");
	Serial.println((int) echo, HEX);		/* ループバックなら A5 */
	delay(1000);
}
