/*
 *  C++ ランタイム smoke テスト（C側：起動・検証・SMPワーカ起動）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  m5/compat/1-3 の検証ドライバ：
 *    (g) .init_array positive control（ABSENT→PRESENT を1実行で観測）
 *    (c) std::shared_ptr / std::atomic を 2 コア（S3 SMP, PRC2）から同時操作
 */

#include <kernel.h>
#include <t_syslog.h>
#include "syssvc/test_svc.h"
#include "kernel_cfg.h"
#include "test_common.h"

/*  実 cxx_runtime.cpp（m5/compat/cxx_runtime.cpp）が提供 */
extern void esp_run_init_array(void);

/*  cxx_smoke_cpp.cpp（C++側）が提供 */
extern uint32_t	cxx_pc_probe_value(void);
extern void		cxx_atomic_setup(void);
extern void		cxx_atomic_hammer(uint32_t n);
extern uint32_t	cxx_atomic_value(void);
extern long		cxx_shared_use_count(void);
extern uint32_t	cxx_shared_magic(void);

#define HAMMER_N	50000U		/* 各コアの反復回数（合計 2*N の加算を期待） */

/*
 *  SMP ワーカ（PRC1/PRC2 各1本）：共有 shared_ptr / atomic を叩く。
 */
void
worker1(EXINF exinf)
{
	(void) exinf;
	cxx_atomic_hammer(HAMMER_N);
	(void) sig_sem(DONE_SEM);
}

void
worker2(EXINF exinf)
{
	(void) exinf;
	cxx_atomic_hammer(HAMMER_N);
	(void) sig_sem(DONE_SEM);
}

/*
 *  メインタスク（PRC1）：検証本体。
 */
void
main_task(EXINF exinf)
{
	uint32_t	pc_before;
	uint32_t	pc_after;
	uint32_t	atom;
	long		uc;
	uint32_t	magic;

	(void) exinf;
	test_start(__FILE__);

	/* ---- (g) .init_array positive control（fail-closed）---- */
	pc_before = cxx_pc_probe_value();		/* 走査「前」：ABSENT のはず（0） */
	syslog(LOG_NOTICE, "[PC] before esp_run_init_array(): probe=0x%08x (expect 0)",
		   pc_before);
	check_assert(pc_before == 0U);

	esp_run_init_array();					/* .init_array 走査（グローバル ctor 実行） */

	pc_after = cxx_pc_probe_value();		/* 走査「後」：PRESENT のはず（0xC0DECAFE） */
	syslog(LOG_NOTICE, "[PC] after  esp_run_init_array(): probe=0x%08x (expect 0xC0DECAFE)",
		   pc_after);
	check_assert(pc_after == 0xC0DECAFEU);

	/* ---- (c) アトミック参照カウント：2コア同時 ---- */
	cxx_atomic_setup();
	(void) act_tsk(WORKER1);				/* PRC1 */
	(void) act_tsk(WORKER2);				/* PRC2 */
	(void) wai_sem(DONE_SEM);
	(void) wai_sem(DONE_SEM);

	atom  = cxx_atomic_value();
	uc    = cxx_shared_use_count();
	magic = cxx_shared_magic();
	syslog(LOG_NOTICE,
		   "[ATOMIC] atomic=%u (expect %u), shared use_count=%d (expect 1), magic=0x%08x",
		   atom, 2U * HAMMER_N, (int) uc, magic);
	check_assert(atom == 2U * HAMMER_N);	/* アトミック加算が壊れていない */
	check_assert(uc == 1L);					/* 参照カウントが基準へ戻った（inc/dec 整合） */
	check_assert(magic == 0xA5A5A5A5U);		/* オブジェクト健全（早期解放/破壊なし） */

	check_finish(0);						/* TTSP_RESULT: PASS を出力し終了 */
}
