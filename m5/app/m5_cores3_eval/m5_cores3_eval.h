/*
 *  M5 評価アプリ（旧称：表示スモーク）（ESP32-S3 CoreS3 / FMP3）— 段階1（1-4）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

#ifndef M5_CORES3_EVAL_H
#define M5_CORES3_EVAL_H

#include <kernel.h>
/*  M5バリアント共通の観測基盤（m5_log_now・m5_ps_snapshot・m5_ckpt_set・m5_mark・
 *  M5_CTR_・M5_PSSITE_ 各定数・m5_route_u0txd_portc 等）。2026-08-01に旧 m5_diag.c
 *  から分離。本ヘッダは m5_cores3_eval 固有の宣言（投機的診断計装）のみ持つ。 */
#include "m5_diag_core.h"

#define MAIN_PRIORITY	10
#define STACK_SIZE		8192
/*
 *  音声 worker タスク（M5_AUDIO_TSK1/2）専用のスタックサイズ。
 *  【なぜ MAIN と分けるか】DRAM が足りないから。音声を有効にすると
 *  `.kernel_bss` が **3,944 バイト**溢れた（実測）。MAIN と同じ 8,192 を 2 本取ると
 *  16,384 バイトになるが、実際に要るのは M5Unified の計算式
 *  `1280 + dma_buf_len * 4`（既定 dma_buf_len=256 なら **約 2.3 KB**）である。
 *  ⇒ 4,096 なら約 1.8 倍の余裕があり、2 本で 8,192 バイト空く（不足分の倍以上）。
 *  `frame_buf`（153,600 B）を消す案もあったが、**カメラの解析判定が依存している**ので
 *  こちらを先に選んだ（小さい変更で足りるならそちらを採る）。
 *  要求より小さければ `esp_shim_task_create` が警告を出す（黙って溢れさせない）。
 */
#define M5_AUDIO_STACK_SIZE	4096

/*  M5GFX は単一コア固定（SHIM_LOCK 規約）。本アプリは PRC1 の 1 タスクのみ。 */

#ifndef TOPPERS_MACRO_ONLY
extern void main_task(EXINF exinf);

/*
 *  段13（2026-08-05）: コア1 のアプリタスク（射程 (i) 共存）。
 *  `TNUM_PRCID >= 2` の cfg からのみ参照される。実体は m5_cores3_eval.c。
 */
#if TNUM_PRCID >= 2
extern void core1_task(EXINF exinf);
#endif
/*  音声 worker タスクの共通エントリ（cfg の M5_AUDIO_TSK1/2 から。
 *  実体は m5/shim/m5_kernel_shim.c）。exinf = プールのスロット番号。 */
extern void m5_audio_task_entry(EXINF exinf);

/*
 *  1-12：スピン中 SPI レジスタ ダンプ用の周期ハンドラ（CRE_CYC M5_SPIN_CYC）。
 *  非タスク文脈から target_fput_log 直で出力する（安全性の根拠は
 *  m5_cores3_eval.c の当該コメント参照）。armed 中のみ動作する。
 */
extern void m5_spin_cyc_handler(EXINF exinf);
extern void m5_spin_probe_arm(void);
extern void m5_spin_probe_disarm(void);

/*
 *  G-1：ESP-IDF 割込み確保シムの ISR（esp/shim/esp_shim_intr.c）。
 *  cfg の CRE_ISR(ISR_ESPINTR0..3) が参照するので、生成された kernel_cfg.c から
 *  見えるようにここで宣言する。exinf にスロット番号(0..3)が入る。
 */
extern void esp_shim_intr_isr(EXINF exinf);

/*  AC-G6：同一 intno（線 4）に載せる 2 本目の ISR。実体は m5_gdma_m2m.c。
 *  シムとは無関係な独立関数であることが本試験の要点。 */
extern void m5_chain_probe_isr(EXINF exinf);

/*  投機的診断計装（実体は m5_diag_investigate.c。m5_cores3_demo には不要）。
 *  即時出力ログ・到達点マーカ・m5_ps_snapshot 等の恒久基盤は m5_diag_core.h。 */
extern void m5_wdt_dump(const char *tag);
/*  m5/shim/m5_gpio_stub.c が公開する「観測ピンへの書込みを阻止した回数」。 */
extern volatile unsigned int m5_gpio_console_guard;

/*
 *  1-13：割込みが生きているかを直接答えるための計装（タスク文脈から呼ぶ側）。
 *  m5_log_now_ps() … 呼んだ「その場」の PS / INTENABLE を即時出力する
 *                     （タスク文脈から呼ぶこと。ISR 文脈は INTENABLE=0 が正常）。
 */
extern void m5_log_now_ps(const char *tag);

/*
 *  1-17：UART に依存しない生存記録（.diag_noinit＝リセットを跨いで残る SRAM）。
 *  main_task の冒頭（UART 再ルーティング直後）で 1 回だけ呼ぶ。
 *    (1) 前回起動の到達点（task_alive / isr_alive / ckpt / GPIO / UART0 レジスタ像）
 *        を出力する。
 *    (2) 記録域の positive / negative control を実演する。
 *    (3) 新しい epoch を開始する（以後ホットパスと周期ハンドラが記録し続ける）。
 *  SRAM なので**電源を落とすと消える**。観測手順は「走らせる → 電源を落とさずに
 *    リセット → 次の起動で読む」。詳細は m5_diag_investigate.c の当該コメント参照。
 */
extern void m5_surv_boot_report(void);
#endif

#endif /* M5_CORES3_EVAL_H */
