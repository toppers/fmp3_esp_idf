/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5: M5Unified API（M5.begin/Display/Touch）の
 *  実機 probe（段T7）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */
#ifndef M5U_PROBE_H
#define M5U_PROBE_H

#define M5U_TASK_PRI		10
#define M5U_TASK_STACK		16384

#ifndef TOPPERS_MACRO_ONLY
extern void m5u_probe_task(EXINF exinf);
#endif

#endif /* M5U_PROBE_H */
