/*
 *  C++ ランタイム smoke テスト：タスク関数宣言（cfg / C 双方が include）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 */
#ifndef CXX_SMOKE_H
#define CXX_SMOKE_H

#ifndef TOPPERS_MACRO_ONLY
extern void main_task(EXINF exinf);
extern void worker1(EXINF exinf);
extern void worker2(EXINF exinf);
#endif /* TOPPERS_MACRO_ONLY */

#endif /* CXX_SMOKE_H */
