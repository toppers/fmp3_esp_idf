/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — esp-hosted vtable 経由の実機 probe（段 7b）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

#ifndef HOSTED_PROBE_H
#define HOSTED_PROBE_H

/*  logtask(PRI=3) より低優先にして、出力が詰まらないようにする（7a と同じ）。  */
#define HPROBE_TASK_PRI		10
#define HPROBE_TASK_STACK	6144

extern void hosted_probe_task(EXINF exinf);

#endif /* HOSTED_PROBE_H */
