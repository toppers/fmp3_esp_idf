/*
 *  preempt_sample：割込み駆動プリエンプション検証用アプリのヘッダ
 *  （非公開作業記録/20260706-interrupt-preemption/）
 */
#ifndef PREEMPT_SAMPLE_H
#define PREEMPT_SAMPLE_H

extern void task_low(intptr_t exinf);
extern void task_high(intptr_t exinf);
extern void tick_cyclic_handler(intptr_t exinf);

#endif /* PREEMPT_SAMPLE_H */
