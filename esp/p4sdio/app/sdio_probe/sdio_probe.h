/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — SDIO トランスポート（C6）の実機 probe（段 7a）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

#ifndef SDIO_PROBE_H
#define SDIO_PROBE_H

/*  logtask(PRI=3) より低優先にして、出力が詰まらないようにする。  */
#define SDIO_TASK_PRI		10
#define SDIO_TASK_STACK		8192

extern void sdio_probe_task(EXINF exinf);

#endif /* SDIO_PROBE_H */
