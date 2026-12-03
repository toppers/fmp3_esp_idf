/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5「青い画面と交互」の真因調査（段BLUE）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */
#ifndef BLUE_PROBE_H
#define BLUE_PROBE_H

#define GFX_TASK_PRI		10
#define GFX_TASK_STACK		16384

#ifndef TOPPERS_MACRO_ONLY
extern void blue_probe_task(EXINF exinf);
#endif

#endif /* BLUE_PROBE_H */
