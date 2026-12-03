#ifndef WIFI_STA_H
#define WIFI_STA_H
#include <kernel.h>
#define MAIN_PRIORITY   10
#define STACK_SIZE      8192

/*  無印ESP32：main_task は esp_wifi_start 内で PHY 較正(ram_rfpll_set_freq 等)の
 *  FPU 命令を実行するため TA_FPU が必要（eager FPU 保存、無いと EXCCAUSE=32）。
 *  TOPPERS_ESP32_LX6 は chip_stddef.h 定義。S3 では 0（非退行）。 */
#if defined(TOPPERS_ESP32_LX6)
#define WIFI_TA_FPU  TA_FPU
#else
#define WIFI_TA_FPU  0
#endif
#ifndef TOPPERS_MACRO_ONLY
extern void main_task(EXINF exinf);
extern void core1_task(EXINF exinf);	/* コア1(PRC2)専用デモタスク */
#endif
#endif /* WIFI_STA_H */
