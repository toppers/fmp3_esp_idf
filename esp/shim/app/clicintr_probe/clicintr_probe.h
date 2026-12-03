/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — CLIC 割込み確保シムの実機 probe（C-1）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

#ifndef CLICINTR_PROBE_H
#define CLICINTR_PROBE_H

/*  probe タスク。logtask(PRI=3) より低優先にして、出力が詰まらないようにする。  */
#define CLICINTR_TASK_PRI		10
#define CLICINTR_TASK_STACK		4096

extern void clicintr_probe_task(EXINF exinf);

#endif /* CLICINTR_PROBE_H */
