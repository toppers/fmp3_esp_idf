/*
 *  ESP32-P4 供給ビルドのダミー main（段v-2・2026-08-16）
 *
 *  **このアプリは焼かない。** 目的は ../CMakeLists.txt の冒頭コメントを読むこと。
 *  esp_psram / esp_lcd(dsi) をビルド対象に入れるためだけに参照する。
 */
#include "esp_lcd_mipi_dsi.h"
#include "esp_psram.h"

void app_main(void)
{
	/*  参照するだけ。実行はしない（焼かないので実行され得ない）。  */
	(void) esp_psram_get_size();
}
