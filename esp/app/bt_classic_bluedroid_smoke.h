/*
 *  BT Classic(BR/EDR)：BlueDroidホスト静的統合スモークテスト（無印ESP32/LX6、
 *  W3ミッション②：esp_bluedroid_init()→esp_bluedroid_enable()の実機完走
 *  確認）。bt_classic_ctrl_smoke.c（コントローラ単体、③到達済み）の続き。
 *  コントローラをCLASSIC_BT単独で有効化した後、esp_vhci_host_*を自前で
 *  叩く代わりにBlueDroidホスト（hci_hal_h4.c経由でesp_vhci_host_*を
 *  自動的に使う）へ委ねる点がbt_classic_ctrl_smoke.cとの違い。
 */
#ifndef BT_CLASSIC_BLUEDROID_SMOKE_H
#define BT_CLASSIC_BLUEDROID_SMOKE_H

#include <kernel.h>

#define MAIN_PRIORITY	10
#define STACK_SIZE		8192

/*  無印ESP32：main_task は esp_bt_controller_enable() 内でPHY較正
 *  (ram_rfpll_set_freq等)のFPU命令を実行するためTA_FPUが必要（eager FPU
 *  保存、無いとEXCCAUSE=32 Coprocessor0Disabled）。bt_classic_ctrl_smoke.h
 *  と同型のパターン。 */
#if defined(TOPPERS_ESP32_LX6)
#define BT_CLASSIC_TA_FPU  TA_FPU
#else
#define BT_CLASSIC_TA_FPU  0
#endif

#ifndef TOPPERS_MACRO_ONLY
extern void main_task(EXINF exinf);
#endif

#endif /* BT_CLASSIC_BLUEDROID_SMOKE_H */
