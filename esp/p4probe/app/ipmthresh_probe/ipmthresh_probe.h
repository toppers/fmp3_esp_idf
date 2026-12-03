/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — CLIC 優先度マスク（IPM/threshold）の実機 probe
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

#ifndef IPMTHRESH_PROBE_H
#define IPMTHRESH_PROBE_H

/*  probe タスク。logtask(PRI=3) より低優先にして、出力が詰まらないようにする。  */
#define IPMTHRESH_TASK_PRI		10
#define IPMTHRESH_TASK_STACK	4096

#ifndef TOPPERS_MACRO_ONLY
extern void ipmthresh_probe_task(EXINF exinf);
extern void ipmthresh_isr(EXINF exinf);
#endif /* TOPPERS_MACRO_ONLY */

#endif /* IPMTHRESH_PROBE_H */
