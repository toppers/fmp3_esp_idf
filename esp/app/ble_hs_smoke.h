/*
 *  NimBLE hostスモークテスト（Phase BT-2）
 *
 *  Phase BT-1（bt_smoke）で確立したBLEコントローラの上にNimBLE host
 *  スタックを載せ，ble_hsがsyncに到達する（＝host起動）ことを狙う
 *  ビルド．ランタイム到達確認は実機UART/JTAGで行う．
 */
#ifndef BLE_HS_SMOKE_H
#define BLE_HS_SMOKE_H

#include <kernel.h>

#define MAIN_PRIORITY	10
#define STACK_SIZE		8192

/*  無印ESP32：main_task は esp_bt_controller_init 内でRF PLL較正
 *  (ram_rfpll_set_freq 等)のFPU命令を実行するため TA_FPU が必要（eager FPU
 *  保存、無いと EXCCAUSE=32=Coprocessor0Disabled）。wifi_sta.h（W1）で
 *  既に発見・修正済みの同一クラスの不具合が、W2（本ファイル）へは
 *  移植時に反映されていなかった（2026-07-15、割込みストーム調査で発覚。
 *  詳細は非公開作業記録/20260714-esp32-classic-wifi-bt/steering.mdを参照）。
 *  TOPPERS_ESP32_LX6 は chip_stddef.h 定義。S3 では 0（非退行）。 */
#if defined(TOPPERS_ESP32_LX6)
#define BLE_TA_FPU  TA_FPU
#else
#define BLE_TA_FPU  0
#endif

/*
 *  段16（2026-08-05）: コア1 のアプリタスク（射程 (i) 共存）。
 *  cfg 側が `#if TNUM_PRCID >= 2` で囲むので、1 コアでは生成されない。
 *  宣言まで囲むと `TNUM_PRCID` 未定義の TU で壊れるので、宣言は無条件に置く
 *    （未参照の extern 宣言は 1 バイトも生まない）。
 */
#ifndef TOPPERS_MACRO_ONLY
extern void main_task(EXINF exinf);
extern void core1_task(EXINF exinf);
#endif

#endif /* BLE_HS_SMOKE_H */
