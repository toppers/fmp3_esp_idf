/*
 *  IPM（割込み優先度マスク）の実ハードウェアマスク検証テスト（ヘッダ）
 *
 *  chg_ipm() が設定する割込み優先度マスクが、実際にハードウェア割込みを
 *  マスクするかを検証する（カテゴリA＝真のマスク検証）。上流・S3の既存
 *  スイートにはこの検証が構造的に存在しない
 *  （非公開作業記録/20260717-s3-ipm-contract-violation/README.md §3）。
 *
 *  Xtensa の割込みレベルは割込み番号ごとにHW固定。INTNO1=INT7 は Level-1
 *  ソフトウェア割込み（target_test.h）。chg_ipm(-1) は Level-1 をマスクする
 *  ため、INT7 を ras_int しても発火しないことが期待値。
 *
 *  このテストは vpri マスク実装「前」は必ず FAIL する（現行 t_set_ipm は
 *  変数記録のみで INTENABLE を触らないため、マスク中でも INT7 が発火する）。
 *  実装「後」に PASS する。この before-FAIL / after-PASS が positive control。
 */

#define STACK_SIZE	4096

#include <kernel.h>
#include "target_test.h"		/* INTNO1=7（Level-1ソフト割込み）, intno1_clear() */

/* 優先度（test_int1.h と同一） */
#define HIGH_PRIORITY	9
#define MID_PRIORITY	10
#define LOW_PRIORITY	11

#ifndef TOPPERS_MACRO_ONLY
extern void	task1(EXINF exinf);
extern void	isr_ipm(EXINF exinf);
#endif /* TOPPERS_MACRO_ONLY */
