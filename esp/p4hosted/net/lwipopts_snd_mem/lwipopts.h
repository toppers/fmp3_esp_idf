/*
 *  ESP32-P4 + ESP-Hosted — lwIP 設定の**重ね書き**: メモリだけ拡大する（条件 M）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  これは **negative control** である
 *  ============================================================================
 *  段 P4-TCPSND（`非公開作業記録/20260818-p4-tcp-sndbuf/`）の実験条件 M。
 *
 *  条件 B（`../lwipopts_snd_big/lwipopts.h`）は送信窓を上げるために
 *  **4 個のマクロ**を同時に動かしている（窓・キュー長・セグメント数・ヒープ）。
 *  ⇒ B が速くなったとして、**それが窓のおかげだと言い切れない**。
 *    「ヒープが 16 KB では足りていなかっただけ」かもしれないからである。
 *
 *  本ファイルは **B からメモリ関連の 3 個だけを取り、窓は土台のまま**にする。
 *
 *    条件 M  = B の設定 - `TCP_SND_BUF` の変更
 *            = D の設定 + メモリ関連 3 個
 *
 *  ⇒ **B と M の差は `TCP_SND_BUF` ただ 1 個**である。この 2 つを比べれば
 *    窓の効果が単独で取り出せる（段 AC §1 の表）。
 *  ⇒ **D と M に差が無い**ことが、「メモリ増加そのものは効かない」の実演になる。
 *    ここに差が出たら、B の結果を窓に帰属できない。そう書く。
 *
 *  ============================================================================
 *  使い方
 *  ============================================================================
 *    (1) PORT_EXTRA=$PWD/esp/p4hosted/net/lwipopts_snd_mem \
 *        OUT_DIR=$PWD/esp/lib/lwip_esp32p4_espidf_snd_mem \
 *          bash esp/boot/build_lwip_lib_espidf_esp32p4.sh
 *    (2) `-DA1_P4_HOSTED_DNS=ON -DA1_P4_HOSTED_TCP_SND=mem`
 */
#ifndef P4HOSTED_LWIPOPTS_SND_MEM_H
#define P4HOSTED_LWIPOPTS_SND_MEM_H

#include "../lwipopts_dns/lwipopts.h"

/*  ---- 条件 B と**同一の値**にすること（1 因子実験の前提が崩れる）----  */
#undef MEM_SIZE
#define MEM_SIZE					(160 * 1024)

#undef MEMP_NUM_TCP_SEG
#define MEMP_NUM_TCP_SEG			180

#undef TCP_SND_QUEUELEN
#define TCP_SND_QUEUELEN			180

/*  `TCP_SND_BUF` は**触らない**（土台の 4 * TCP_MSS = 5 840 のまま）。  */

#endif /* P4HOSTED_LWIPOPTS_SND_MEM_H */
