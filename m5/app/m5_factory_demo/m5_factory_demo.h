/*
 *  M5 ファクトリーデモ（TOPPERS/FMP3）— 宣言
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */
#ifndef M5_FACTORY_DEMO_H
#define M5_FACTORY_DEMO_H

/*  優先度（数値が小さいほど高優先）。単一タスク構成なので値自体に意味は無い。 */
#define MAIN_PRIORITY	10

#define STACK_SIZE		8192

/*
 *  タスクの宣言は **C 側と cfg からしか見えないようにする**
 *  （m5_cores3_demo.h と同じ作法。C++ 側は kernel.h を持ち込まない）。
 */
#if !defined(TOPPERS_MACRO_ONLY) && !defined(__cplusplus)
extern void main_task(EXINF exinf);

/*
 *  段4：ESP-IDF 割込み確保シムの ISR（esp/shim/esp_shim_intr.c）。
 *  cfg の CRE_ISR(ISR_ESPINTR0..3) が参照するので、生成された kernel_cfg.c から
 *  見えるようにここで宣言する（m5_cores3_demo.h と同じ作法）。exinf にスロット
 *  番号(0..3)が入る。
 */
extern void esp_shim_intr_isr(EXINF exinf);
#endif

#endif /* M5_FACTORY_DEMO_H */
