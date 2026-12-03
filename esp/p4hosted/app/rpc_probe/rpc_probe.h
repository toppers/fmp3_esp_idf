/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — esp-hosted RPC(protobuf) の実機 probe（段 7c）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

#ifndef RPC_PROBE_H
#define RPC_PROBE_H

/*  logtask(PRI=3) より低優先にして、出力が詰まらないようにする（7a/7b と同じ）。  */
#define RPROBE_TASK_PRI		10
#define RPROBE_TASK_STACK	6144

extern void rpc_probe_task(EXINF exinf);

#endif /* RPC_PROBE_H */
