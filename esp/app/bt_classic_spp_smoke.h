/*
 *  BT Classic(BR/EDR) SPPプロファイル・スモークテスト（無印ESP32/LX6、
 *  W3ミッション④：esp_spp_enhanced_init→esp_spp_start_srv→データ送受信
 *  の実機到達目標）。bt_classic_bluedroid_smoke.c（②到達済み：
 *  esp_bluedroid_init/enable完走）の続き。BlueDroidホストが立ち上がった
 *  後、SPPサーバを起動しRFCOMMシリアルの双方向データ疎通を確認する。
 */
#ifndef BT_CLASSIC_SPP_SMOKE_H
#define BT_CLASSIC_SPP_SMOKE_H

#include <kernel.h>

#define MAIN_PRIORITY	10
#define STACK_SIZE		8192

/*  無印ESP32：main_task は esp_bt_controller_enable() 内でPHY較正
 *  (ram_rfpll_set_freq等)のFPU命令を実行するためTA_FPUが必要（eager FPU
 *  保存、無いとEXCCAUSE=32 Coprocessor0Disabled）。bt_classic_bluedroid_
 *  smoke.hと同型のパターン。 */
#if defined(TOPPERS_ESP32_LX6)
#define BT_CLASSIC_TA_FPU  TA_FPU
#else
#define BT_CLASSIC_TA_FPU  0
#endif

#ifndef TOPPERS_MACRO_ONLY
extern void main_task(EXINF exinf);
#endif

#endif /* BT_CLASSIC_SPP_SMOKE_H */
