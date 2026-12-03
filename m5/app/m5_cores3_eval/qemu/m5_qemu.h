/*
 *  M5 表示スモーク QEMU ハーネス：タスク関数宣言（cfg / C 双方が include）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 */
#ifndef M5_QEMU_H
#define M5_QEMU_H

#ifndef TOPPERS_MACRO_ONLY
extern void main_task(EXINF exinf);
/*  1-13：seam 版と同一の周期ハンドラ（実体は m5_diag_investigate.c、
 *  2026-08-01に旧 m5_diag.c から分離）。QEMU 上で
 *  「周期ハンドラが CCOUNT ビジーウェイト中のタスクを横取りできる」ことを
 *  実機を使わずに実証するために、こちらの cfg にも同じ CRE_CYC を置く。 */
extern void m5_spin_cyc_handler(EXINF exinf);
/*  A-1 是正の positive control（m5/compat/test/crit_nest_test.c）：
 *  PRC2 タスク。cfg 生成の kernel_cfg.c から参照されるため cfg 側にも見える
 *  必要がある（m5_qemu.cfg が本ヘッダを include）。 */
extern void m5_crit_viol_prc2_task(EXINF exinf);
#endif /* TOPPERS_MACRO_ONLY */

#endif /* M5_QEMU_H */
