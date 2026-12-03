/*
 *  Arduino T2 — GPIO（pinMode / digitalWrite / digitalRead）
 *
 *  胴体は m5/shim/m5_gpio_stub.c の既存実装。特に gpio_set_direction は
 *  実 IDF と同じ 3 手順（matrix 切離し -> OE -> IO_MUX を GPIO へ）を行う
 *  修正済みの経路（同ファイル 1-11 E-1 の注記）であり、ここでは呼ぶだけにする
 *  ——「胴体を二重に持たない」（T1 と同じ方針）。
 *
 *  意味論（AC.md で宣言済み）:
 *    pinMode(p, OUTPUT) は arduino-esp32 と同じく**入力バッファも有効化**する
 *    （GPIO_MODE_INPUT_OUTPUT）。ゆえに OUTPUT ピンの digitalRead は
 *    駆動中のレベルを返す——T2 probe の読返し判定はこの意味論に依存する。
 *
 *  コンソール観測ピン（G17/G18）はスタブ側のガードが黙って弾く（駆動しない）。
 *  その場合 digitalWrite は電気的に無効になるが、これはスタブの設計であり
 *  本ファサードでは上書きしない。
 */
#include <stdint.h>
#include <driver/gpio.h>

#include "Arduino.h"

void
pinMode(uint8_t pin, uint8_t mode)
{
	gpio_num_t	p = (gpio_num_t) pin;

	switch (mode) {
	case OUTPUT:
		/*  arduino-esp32 と同じく入力も有効化（読返し可能に）  */
		(void) gpio_set_direction(p, GPIO_MODE_INPUT_OUTPUT);
		(void) gpio_set_pull_mode(p, GPIO_FLOATING);
		break;
	case INPUT_PULLUP:
		(void) gpio_set_direction(p, GPIO_MODE_INPUT);
		(void) gpio_set_pull_mode(p, GPIO_PULLUP_ONLY);
		break;
	case INPUT_PULLDOWN:
		(void) gpio_set_direction(p, GPIO_MODE_INPUT);
		(void) gpio_set_pull_mode(p, GPIO_PULLDOWN_ONLY);
		break;
	case INPUT:
	default:
		(void) gpio_set_direction(p, GPIO_MODE_INPUT);
		(void) gpio_set_pull_mode(p, GPIO_FLOATING);
		break;
	}
}

void
digitalWrite(uint8_t pin, uint8_t val)
{
	(void) gpio_set_level((gpio_num_t) pin, (val != 0U) ? 1U : 0U);
}

int
digitalRead(uint8_t pin)
{
	return((gpio_get_level((gpio_num_t) pin) != 0) ? HIGH : LOW);
}
