/*
 *  Arduino T1 — 時間系（millis/micros/delay/delayMicroseconds）
 *
 *  胴体:
 *    millis/micros      -> get_tim()（FMP3 SYSTIM。単位 us・単調）
 *    delay              -> dly_tsk()（RELTIM 単位 us。下限保証）
 *    delayMicroseconds  -> sil_dly_nse()（ビジー待ち。タスクを譲らない
 *                          ——Arduino 純正と同じ意味論）
 *
 *  micros() は Arduino 純正と同じく 32bit へ切り詰める（約 71 分でラップ。
 *  純正の意味論そのもの）。millis() は us/1000 を 32bit へ（約 49.7 日でラップ）。
 *
 *  **C の TU にする**（.cpp ではなく .c）。m5 の C++ 側は kernel.h を
 *  include しない規約がある（t_stddef.h の alignof マクロが libstdc++ を
 *  汚染するため。m5_cores3_eval.c:91-92 の注記）。時間系 4 関数は
 *  もともと extern "C" の顔なので、C で書けばこの罠を丸ごと避けられる。
 *  esp_shim には依存しない（wifi/ble を積まない m5 単体構成でも成立させる）。
 */
#include <kernel.h>
#include <sil.h>
#include "Arduino.h"

unsigned long
millis(void)
{
	SYSTIM	t = 0;

	(void) get_tim(&t);
	return (unsigned long)(t / 1000U);
}

unsigned long
micros(void)
{
	SYSTIM	t = 0;

	(void) get_tim(&t);
	return (unsigned long) t;
}

void
delay(unsigned long ms)
{
	if (ms == 0U) {
		return;
	}
	/*  RELTIM は us（32bit）。ms*1000 のオーバーフローと TMAX_RELTIM 超えを
	 *  避けるため 1,000,000 ms（約 16.7 分）ずつに分割する——長い delay も
	 *  Arduino の意味論では合法なので黙って切り詰めない。  */
	while (ms > 1000000U) {
		(void) dly_tsk((RELTIM) 1000000U * 1000U);
		ms -= 1000000U;
	}
	(void) dly_tsk((RELTIM) ms * 1000U);
}

void
delayMicroseconds(unsigned int us)
{
	if (us == 0U) {
		return;
	}
	sil_dly_nse((ulong_t) us * 1000U);
}
