/*
 *  BT Classic(BR/EDR)コントローラ起動スモークテスト（W3ミッション・前倒し
 *  チェックポイント）。ESP_BT_MODE_CLASSIC_BT単独でコントローラのみ
 *  init/enableし、VHCI経由でHCI Resetを送ってCommand Completeを確認する。
 *  BlueDroidホストにはまだ触れない（bt_smoke.cのBLE版と同じ構造）。
 */
#ifndef BT_CLASSIC_CTRL_SMOKE_H
#define BT_CLASSIC_CTRL_SMOKE_H

#include <kernel.h>

#define MAIN_PRIORITY	10
#define STACK_SIZE		8192

/*  無印ESP32：main_task は esp_bt_controller_enable() 内でPHY較正
 *  (ram_rfpll_set_freq等)のFPU命令を実行するためTA_FPUが必要（eager FPU
 *  保存、無いとEXCCAUSE=32 Coprocessor0Disabled）。wifi_sta.h/WIFI_TA_FPU
 *  と同型のパターン（2026-07-15、M5Stick実機でEXC cause=00000020
 *  pc=400ee952(ram_rfpll_set_freq)を実測して追加）。TOPPERS_ESP32_LX6は
 *  chip_stddef.h定義。S3では0（非退行）。 */
#if defined(TOPPERS_ESP32_LX6)
#define BT_CLASSIC_TA_FPU  TA_FPU
#else
#define BT_CLASSIC_TA_FPU  0
#endif

#ifndef TOPPERS_MACRO_ONLY
extern void main_task(EXINF exinf);
#endif

#endif /* BT_CLASSIC_CTRL_SMOKE_H */
