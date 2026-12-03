/*
 *  TOPPERS Software
 *      Toyohashi Open Platform for Embedded Real-Time Systems
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  テストプログラムのターゲット依存部（ESP32-C3用）
 *
 *  pico2_riscv_gcc版からの流用。RP2350版はTIMER0 ALARM1（実ハード）を
 *  ras_int（Xh3irqの割込み強制ビット）で使っていたが，ESP32-C3では
 *  ソフトウェアでアサートできるFROM_CPU_1ソースを割り当てたCPU割込み
 *  線3をINTNO1とする（ras_int／clr_intはこの線で使用可能．
 *  intmtx_kernel_impl.h参照）．
 */

#ifndef TOPPERS_TARGET_TEST_H
#define TOPPERS_TARGET_TEST_H

#define STACK_SIZE (1024)

/*
 *  テスト用の割込み（FROM_CPU_1/2/3 -> 線 18/20/21。target_kernel_impl.c の
 *  esp32c3_intmtx_route と一致させる。線 19 は INTNO_UNOPTED 用に未使用の
 *  まま空ける）
 *
 *  移植元（asp3 の esp32c3_espidf）は INTNO1 だけ・優先度 (-2) だったが、
 *  FMP3 の core_test.h は INTNO1/2/3 の 3 本を要求し、
 *  fmp3/test_ovr/test_ipmmask.c は chg_ipm(-1) で INTNO1 がマスクされること
 *  を assert する。よって INTNO1_INTPRI は TMAX_INTPRI とする
 *  （C6 / P4 / S3 と同じ前提。m5nanoc6_gcc/target_test.h 参照）。
 */
#define INTNO1          18
#define INTNO1_INTATR   TA_ENAINT
#define INTNO1_INTPRI   TMAX_INTPRI
#define INTNO2          20
#define INTNO2_INTATR   TA_ENAINT
#define INTNO2_INTPRI   (-4)
#define INTNO3          21
#define INTNO3_INTATR   TA_ENAINT
#define INTNO3_INTPRI   (-4)

#ifndef TOPPERS_MACRO_ONLY
#include <sil.h>
#include "esp32c3.h"

/*
 *  ★C3 のレジスタ名は C6 と違う（C6 は INTPRI ベース、C3 は SYSTEM ベース）。
 *  生アドレス（移植元は 0x600C002C 直書き）ではなく esp32c3.h の名前で書く。
 */
Inline void
intno1_clear(void)
{
	sil_wrw_mem((void *)ESP32C3_SYSTEM_CPU_INTR_FROM_CPU_1, 0U);
}

Inline void
intno2_clear(void)
{
	sil_wrw_mem((void *)ESP32C3_SYSTEM_CPU_INTR_FROM_CPU_2, 0U);
}

Inline void
intno3_clear(void)
{
	sil_wrw_mem((void *)ESP32C3_SYSTEM_CPU_INTR_FROM_CPU_3, 0U);
}
#endif /* TOPPERS_MACRO_ONLY */

#include "core_test.h"

#endif /* TOPPERS_TARGET_TEST_H */
