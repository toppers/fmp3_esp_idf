/*
 *  Tab5 sample1 展示デモ：表示タスクの定義
 */
#ifndef TAB5_SAMPLE1_H
#define TAB5_SAMPLE1_H

#define DEMO_TASK_PRI		6		/* main(5) より低く，HIGH(9) より高い */
#define DEMO_TASK_STACK		16384
#define DEMO_PERIOD_MS		30U		/* 表示タスクの周期 */

#ifndef TOPPERS_MACRO_ONLY
extern void	demo_task(EXINF exinf);
#endif /* TOPPERS_MACRO_ONLY */

#endif /* TAB5_SAMPLE1_H */
