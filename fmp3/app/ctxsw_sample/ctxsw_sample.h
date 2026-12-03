/*
 *  ctxsw_sample：コンテキストスイッチ（同期ディスパッチ）検証用アプリのヘッダ
 *  （非公開作業記録/20260706-context-switch/）
 */
#ifndef CTXSW_SAMPLE_H
#define CTXSW_SAMPLE_H

extern void task_low(intptr_t exinf);
extern void task_high(intptr_t exinf);
extern void tick_cyclic_handler(intptr_t exinf);

#endif /* CTXSW_SAMPLE_H */
