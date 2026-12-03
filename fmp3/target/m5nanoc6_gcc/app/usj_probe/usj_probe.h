/*
 *  ESP32-C6 FMP3 移植 / 段3 Task 1: USJ 1 文字落ち計測用アプリ ヘッダ
 *
 *  出典: fmp3/target/m5nanoc6_gcc/app/fmp_app/fmp_app.h の複製。
 *  差分は tick 本文（esp32c6_usj_cnt[5] を毎 tick 出す）のみ
 *  （.superpowers/sdd/PLAN-stage3-impl/task-1-brief.md Step 1、
 *  controller ルーリングで isr_sndfail=cnt[4] を追加）。
 */
#ifndef USJ_PROBE_H
#define USJ_PROBE_H

#include <kernel.h>
#include <t_syslog.h>

/*
 *  タスクの優先度とスタックサイズ
 *    LOGTASK_PRIORITY(=3) より低い優先度にし，本タスクが dly_tsk でブロック
 *    した隙に logtask が走ってログを flush できるようにする．
 */
#define TICK_PRIORITY   10
#define STACK_SIZE      4096

/*
 *  周期(マイクロ秒)
 */
#define TICK_PERIOD     500000      /* 500 ms */

#ifndef TOPPERS_MACRO_ONLY
extern void tick_task(EXINF exinf);
#endif /* TOPPERS_MACRO_ONLY */

#endif /* USJ_PROBE_H */
