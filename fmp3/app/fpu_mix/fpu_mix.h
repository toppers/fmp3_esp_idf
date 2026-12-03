/*
 *  fpu_mix：FPU（Xtensa LX7コプロセッサCP0）eager保存方式の
 *  コンテキストスイッチ検証アプリ（l3_uart_probeの構成を雛形に作成）。
 *
 *  検証内容：
 *   (1) TA_FPU付きタスク2本（FPU_TASK_A/FPU_TASK_B）が互いに異なる
 *       float漸化式を回し、dly_tskとtick割込みで交互にプリエンプト
 *       させ、N周期後の結果を整数化して期待値照合する
 *       ＝コンテキストスイッチでFPUレジスタ（f0〜f15）が
 *       タスク間で混ざらないことの直接検証。
 *   (2) 各タスクが自分専用のFCR（丸めモード）値を設定し、チャンク毎に
 *       読み戻して照合＝FCR/FSRの保存・復元の検証。
 *   (3) TA_FPU無しタスク1本（INT_TASK、整数のみ）が並走し、整数漸化式の
 *       結果照合＋コプロセッサ例外を起こさないことの確認。
 *   (4) （-DFPU_NEG_TEST時のみ）TA_FPU無しタスクでfloat演算を実行し、
 *       コプロセッサ例外（EXCCAUSE=32）で検出されることを確認する
 *       負性テスト。default_exc_handlerのEMERG出力で判定。
 *
 *  漸化式は全て2の冪の増分（0.25/0.125の倍数）を使い、float（単精度、
 *  仮数24bit）で丸め誤差ゼロの正確な演算になるようにしてあるため、
 *  期待値は整数で厳密に照合できる（丸めモード設定にも依存しない）。
 */
#ifndef FPU_MIX_H
#define FPU_MIX_H

#include <kernel.h>

#define MAIN_PRIORITY	12
#define A_PRIORITY		9	/* Bより高優先度：Aのdly_tsk満了（tick割込み）が
							 * B のfloat計算ループの真っ最中を割込み復帰
							 * ディスパッチでプリエンプトする */
#define B_PRIORITY		10
#define ITASK_PRIORITY	8	/* 最高優先度の整数タスク：さらに切替を増やす */

#define STACK_SIZE		4096

#ifndef TOPPERS_MACRO_ONLY
extern void main_task(EXINF exinf);
extern void fpu_task_a(EXINF exinf);
extern void fpu_task_b(EXINF exinf);
extern void int_task(EXINF exinf);
#ifdef FPU_NEG_TEST
extern void cp0_disabled_handler(void *p_excinf);
#endif
#endif

#endif /* FPU_MIX_H */
