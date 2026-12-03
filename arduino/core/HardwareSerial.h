/*
 *  Arduino T1 — HardwareSerial（Serial の顔。胴体はコンソール直結）
 *
 *  TX: target_fput_log()（同期・ポーリング UART/USJ。カーネルのコンソールと同じ口）。
 *  RX: **T1.5（A-5・2026-08-14）で追加**。`ARDUINO_T15_SERIAL_RX` が定義された
 *      ビルドでのみ実体（FMP3 シリアルドライバの受信バッファ＝
 *      `arduino/core/arduino_serial.c`）へ繋がる。未定義なら**従来どおりの
 *      「常に空」スタブ**（T1 単独ビルドのバイト列を変えない）。
 *      読み口の選定根拠は 非公開作業記録/20260814-arduino-t15-serial-rx/AC.md §1。
 *
 *  意味論の差（利用者向けに明記）:
 *    - begin(baud) の baud は**無視**する。コンソールはカーネルが初期化済みで、
 *      本ファサードは既存のコンソール口へ書くだけである。
 *    - CoreS3 等では「Serial=USB CDC」が Arduino の慣用だが、本ポートは
 *      USJ/UART コンソールで代用する（DECISION §1-3）。
 */
#ifndef ARDUINO_T1_HARDWARESERIAL_H
#define ARDUINO_T1_HARDWARESERIAL_H

#include "Print.h"

class HardwareSerial : public Print {
public:
	void begin(unsigned long baud) { (void) baud; }
	void end(void) {}

	using Print::write;
	size_t write(uint8_t c) override;

#ifdef ARDUINO_T15_SERIAL_RX
	/*  T1.5（A-5）: 受信。いずれもタスク文脈のみ・ブロックしない。
	 *  readBytes は Arduino 純正と違いタイムアウトを持たない（今在るだけ読む）。  */
	int available(void);
	int read(void);
	size_t readBytes(uint8_t *buf, size_t len);
#else
	/*  T1 スタブ（常に空）。A1_ARDUINO_T15=OFF のときの従来動作。  */
	int available(void) { return 0; }
	int read(void) { return -1; }
#endif /* ARDUINO_T15_SERIAL_RX */

	/*  Arduino の `if (Serial)` 慣用。コンソールは常に生きているので true。  */
	explicit operator bool() const { return true; }
};

extern HardwareSerial Serial;

#endif /* ARDUINO_T1_HARDWARESERIAL_H */
