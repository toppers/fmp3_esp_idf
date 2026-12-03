/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — CLIC 欠陥 D1/D2/D3 の実機 probe
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

#ifndef IPMKERNEL_PROBE_H
#define IPMKERNEL_PROBE_H

/*  probe タスク。logtask(PRI=3) より低優先にして、出力が詰まらないようにする。  */
#define IPMK_TASK_PRI		10
#define IPMK_TASK_STACK		4096

#ifndef TOPPERS_MACRO_ONLY
extern void ipmk_probe_task(EXINF exinf);
extern void ipmk_isr(EXINF exinf);
extern void ipmk_cyc(EXINF exinf);
extern void ipmk_exc(void *p_excinf);
#endif /* TOPPERS_MACRO_ONLY */

#endif /* IPMKERNEL_PROBE_H */
