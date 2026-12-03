/*
 *  m5 + Wi-Fi 合成構成（段階1(a)）のアプリ定義
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ------------------------------------------------------------------
 *  この構成は何か
 *  ------------------------------------------------------------------
 *  CoreS3 で **表示・センサ（＝m5 の判定一式）と Wi-Fi を同じバイナリに載せる**
 *  合成構成である。設計は `非公開作業記録/20260728-cores3-wireless/design.md`。
 *
 *  段階1(a) は **カメラを積まない**（`A1_M5_WITH_CAM=OFF`）。
 *    ⇒ `frame_buf`(153,600) と `cam_dma_buf`(15,360) が落ちて DRAM に収まる。
 *    カメラは段階2(b) で PSRAM へ出して同居させる。**捨てたのではない。**
 *
 *  `main_task` は **m5 側（`m5_cores3_eval.c`）が持つ**。Wi-Fi は
 *    m5 の判定を全部出し切ってから `wifi_sta_run()` で起こす
 *    （設計 §4-2「優先度でなく時間で分ける」）。
 *
 *  ------------------------------------------------------------------
 *  `MAIN_PRIORITY` / `STACK_SIZE` について（衝突しない理由）
 *  ------------------------------------------------------------------
 *  `m5_cores3_eval.h`（10 / 8192）と `esp/app/wifi_sta.h`（10 / 8192）は
 *  **既に同値**である（実測）。記録は「値を揃えるか一方を改名」としていたが、
 *  揃える作業は不要だった。ここでも同じ値を使う。
 */

#ifndef M5_WIFI_SMOKE_H
#define M5_WIFI_SMOKE_H

#define MAIN_PRIORITY	10
#define STACK_SIZE		8192

/*
 *  以下は `m5_cores3_eval.cfg` と同じもの（合成 cfg が参照する）。
 *  **値を変えない**——変えると m5 側の挙動が既定構成と別物になり、
 *    「非退行の比較」が成立しなくなる。
 */
#ifndef TOPPERS_MACRO_ONLY

extern void	main_task(EXINF exinf);
extern void	m5_spin_cyc_handler(EXINF exinf);
extern void	esp_shim_intr_isr(EXINF exinf);
extern void	m5_chain_probe_isr(EXINF exinf);

/*  段3-2b（opt-in・既定 OFF）。m5_xcore_crit_probe.c 参照。 */
#if (TNUM_PRCID >= 2) && defined(M5_XCP_PROBE)
extern void	core1_xcp_task(EXINF exinf);
#endif

/*  段3-4c（opt-in・既定 OFF）。m5_prc2_wifi_scan.c 参照。 */
#if (TNUM_PRCID >= 2) && defined(M5_PRC2_WIFI_SCAN)
extern void	core1_wifi_scan_task(EXINF exinf);
#endif

#endif /* TOPPERS_MACRO_ONLY */
#endif /* M5_WIFI_SMOKE_H */
