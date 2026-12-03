/*
 *  Arduino T1 — HardwareSerial の実装と大域 Serial
 *
 *  write の胴体は target_fput_log()。syslog（logtask 経由の非同期キュー）では
 *  ないので、欠落・順序入替が無い（本ポートの実機診断の作法と同じ）。
 */
#include "HardwareSerial.h"

extern "C" void target_fput_log(char c);

#ifdef ARDUINO_T15_SERIAL_RX
/*  T1.5（A-5）: 受信の胴体は C の TU（arduino_serial.c）。kernel.h と
 *  syssvc/serial.h を C++ 側へ持ち込まないための 2 層構成——T5 の
 *  arduino_wifi.c と同じ作法。  */
extern "C" int ard_serial_available(void);
extern "C" int ard_serial_read(void);
extern "C" int ard_serial_read_bytes(unsigned char *buf, int len);

int
HardwareSerial::available(void)
{
	return ard_serial_available();
}

int
HardwareSerial::read(void)
{
	return ard_serial_read();
}

size_t
HardwareSerial::readBytes(uint8_t *buf, size_t len)
{
	int	n;

	if (len > (size_t) 0x7FFFFFFF) {
		len = (size_t) 0x7FFFFFFF;
	}
	n = ard_serial_read_bytes((unsigned char *) buf, (int) len);
	return (n > 0) ? (size_t) n : (size_t) 0;
}
#endif /* ARDUINO_T15_SERIAL_RX */

size_t
HardwareSerial::write(uint8_t c)
{
	target_fput_log((char) c);
	return 1;
}

/*  大域 Serial。vtable の設定はグローバルコンストラクタ（esp_run_init_array()）
 *  で行われるため、**init_array より前に Serial を使ってはならない**
 *  （m5 アプリの main_task は ctor probe 検査の後で使う）。  */
HardwareSerial Serial;
