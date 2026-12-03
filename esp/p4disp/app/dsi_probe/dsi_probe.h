/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5 最小表示の実機 probe（段v-2 フェーズB）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */
#ifndef DSI_PROBE_H
#define DSI_PROBE_H

#define DSI_TASK_PRI		10
#define DSI_TASK_STACK		8192

#ifndef TOPPERS_MACRO_ONLY
extern void dsi_probe_task(EXINF exinf);
#endif

#endif /* DSI_PROBE_H */
