/*
 *  Arduino T1 ファサード — 中核ヘッダ
 *
 *  方針（非公開作業記録/20260805-arduino-p4-scope/DECISION.md §1）:
 *    「API の顔は Arduino 純正、実装の胴体は esp32_s3 の既存資産」。
 *    arduino-esp32 の実装は持ち込まない。T1 の範囲は
 *    Serial(TX)/delay/delayMicroseconds/millis/micros のみ
 *    （合格条件と出さないものの一覧は 非公開作業記録/20260813-arduino-t1/AC.md）。
 *
 *  時間系の胴体:
 *    millis/micros  -> get_tim()（FMP3 のシステム時刻。単位 us）
 *    delay          -> dly_tsk()（下限保証つきタスク遅延）
 *    delayMicroseconds -> sil_dly_nse()（ビジー待ち）
 */
#ifndef ARDUINO_T1_ARDUINO_H
#define ARDUINO_T1_ARDUINO_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*  Arduino 純正と同じ符号・幅（unsigned long は本ターゲットで 32bit）  */
unsigned long millis(void);
unsigned long micros(void);
void delay(unsigned long ms);
void delayMicroseconds(unsigned int us);

/*  T2: GPIO（値は arduino-esp32 互換。意味論の宣言は
 *  非公開作業記録/20260813-arduino-t2/AC.md——特に OUTPUT が入力バッファも
 *  有効化する点）  */
#define HIGH 0x1
#define LOW  0x0
#define INPUT          0x01
#define OUTPUT         0x03
#define INPUT_PULLUP   0x05
#define INPUT_PULLDOWN 0x09

void pinMode(uint8_t pin, uint8_t mode);
void digitalWrite(uint8_t pin, uint8_t val);
int digitalRead(uint8_t pin);

/*  T3: 外部割込み（値は IDF の gpio_int_type_t と同値＝写像は恒等。
 *  attachInterrupt はタスク文脈からのみ。線と設計判断は
 *  非公開作業記録/20260813-arduino-t3/AC.md）  */
#define RISING  0x01
#define FALLING 0x02
#define CHANGE  0x03
#define ONLOW   0x04
#define ONHIGH  0x05
#define digitalPinToInterrupt(p) (p)

void attachInterrupt(uint8_t pin, void (*fn)(void), int mode);
void detachInterrupt(uint8_t pin);

#ifdef __cplusplus
}
#endif

/*  Arduino の慣用型（T1 で使う最小限。T2 で GPIO 定数などを足す）。
 *  C の TU（arduino_time.c）からも include されるので bool は stdbool 経由。  */
#ifndef __cplusplus
#include <stdbool.h>
#endif
typedef bool boolean;
typedef uint8_t byte;

#ifdef __cplusplus
#include "HardwareSerial.h"
#endif

#endif /* ARDUINO_T1_ARDUINO_H */
