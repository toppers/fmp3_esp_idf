/*
 *  Cardputer ADV sample1 展示デモ：表示タスクの定義
 */
#ifndef CARDPUTER_SAMPLE1_H
#define CARDPUTER_SAMPLE1_H

#define DEMO_TASK_PRI		6		/* main(5) より低く，HIGH(9) より高い（Tab5 版と同じ） */
#define DEMO_TASK_STACK		16384
#define DEMO_PERIOD_MS		30U

#ifndef TOPPERS_MACRO_ONLY
extern void	demo_task(EXINF exinf);
extern void	esp_shim_intr_isr(EXINF exinf);		/* m5 シムの割込み確保（esp/shim） */
#endif /* TOPPERS_MACRO_ONLY */

#endif /* CARDPUTER_SAMPLE1_H */
