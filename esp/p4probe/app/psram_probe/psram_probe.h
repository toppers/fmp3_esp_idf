/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — PSRAM（hex 32MB / 200MHz）の実機 probe
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

#ifndef PSRAM_PROBE_H
#define PSRAM_PROBE_H

/*  logtask(PRI=3) より低優先にして、出力が詰まらないようにする。  */
#define PSRAM_TASK_PRI		10
#define PSRAM_TASK_STACK	4096

#ifndef TOPPERS_MACRO_ONLY
extern void psram_probe_task(EXINF exinf);
#endif /* TOPPERS_MACRO_ONLY */

#endif /* PSRAM_PROBE_H */
