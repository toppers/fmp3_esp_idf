/*
 *		IPM（割込み優先度マスク）の実ハードウェアマスク検証テスト
 *
 * 【テストの目的】
 *
 *  chg_ipm() が設定する割込み優先度マスクが、実際にハードウェア割込みを
 *  マスクすることを検証する（カテゴリA＝真のマスク検証）。上流・S3の既存
 *  スイートにはこの検証が構造的に存在しない
 *  （非公開作業記録/20260717-s3-ipm-contract-violation/README.md §3）。
 *
 * 【テスト項目】
 *
 *  (A) chg_ipm(-1)（Level-1 をマスク）中は、Level-1 のソフトウェア割込み
 *      INT7(INTNO1) を ras_int しても ISR が発火しない。
 *  (B) chg_ipm(TIPM_ENAALL) でマスクを解除すると、保留されていた INT7 が
 *      直ちに発火する。
 *
 * 【期待挙動と実装依存】
 *
 *  vpri マスク実装「前」（t_set_ipm が変数記録のみ）は (A) で ISR が
 *    発火してしまい、check_point(2) の check_assert(isr_count == 0) で FAIL する。
 *  実装「後」は (A) で発火せず PASS する。この before-FAIL/after-PASS が
 *    positive control（非公開作業記録/20260720-s3-vpri-ipm-mask/design.md §3.1）。
 *
 * 【テストシーケンス】
 *
 *	== TASK1（優先度：中）==
 *	1:	chg_ipm(-1)                          ... Level-1 をマスク
 *		ras_int(INTNO1)                      ... INT7 を要求
 *	2:	check_assert(isr_count == 0)         ... (A) マスク中は未発火
 *		prb_int(INTNO1) -> true              ... 保留されている
 *	3:	chg_ipm(TIPM_ENAALL)                 ... マスク解除→保留の INT7 が発火
 *		check_assert(isr_count == 1)         ... (B) 発火した
 *		prb_int(INTNO1) -> false             ... ISR がクリアした
 *	END
 */

#include <kernel.h>
#include <t_syslog.h>
#include "syssvc/test_svc.h"
#include "kernel_cfg.h"
#include "test_ipmmask.h"

static volatile uint_t	isr_count = 0;

void
isr_ipm(EXINF exinf)
{
	isr_count++;
	intno1_clear();			/* エッジ要求をクリア（test_int1 の isr1 と同じ） */
}

void
task1(EXINF exinf)
{
	ER_UINT	ercd;

	test_start(__FILE__);

	/*
	 *  (A) Level-1 をマスクした状態で INT7 を要求する。
	 */
	check_point(1);
	ercd = chg_ipm(-1);				/* -1 = TMAX_INTPRI（Level-1 をマスク） */
	check_ercd(ercd, E_OK);

	ercd = ras_int(INTNO1);			/* INT7（Level-1）を要求 */
	check_ercd(ercd, E_OK);

	/*
	 *  マスク中なので ISR は発火していないはず。
	 *  現行実装（vpri 未適用）ではここで発火済みとなり FAIL する。
	 */
	check_point(2);
	check_assert(isr_count == 0);

	ercd = prb_int(INTNO1);			/* 要求は保留されている */
	check_ercd(ercd, true);

	/*
	 *  (B) マスクを解除すると、保留の INT7 が直ちに発火する。
	 */
	check_point(3);
	ercd = chg_ipm(TIPM_ENAALL);
	check_ercd(ercd, E_OK);

	check_assert(isr_count == 1);

	ercd = prb_int(INTNO1);			/* ISR がクリア済み */
	check_ercd(ercd, false);

	check_finish(4);
	check_point(0);
}
