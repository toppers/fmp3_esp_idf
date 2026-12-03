/*
 *  クロスコア `SHIM_LOCK` 排他の probe（ヘッダ）
 *
 *  段12（AC: 非公開作業記録/20260805-dcre-stage12-shim-lock/AC.md）。
 *
 *  何を撃つか: `esp/shim/esp_shim.c` の `SHIM_LOCK` は自コアの PS.INTLEVEL
 *  マスクだけで、コア間の相互排他を一切提供しない（同ファイル 190 行の
 *  コメントが明言）。それが 2 コアで実際に壊れることを、**本物の
 *  esp_shim.c をリンクして**示す（AC 0-3 の道 (a)）。
 *
 *  対象は AC 1 節の G1（ヒープ = heap_area[] の自由リスト）と
 *  G5（キュー = 割付表）。G4(notify) はタスク生成を要するため本 probe の
 *  射程外（RESULT に「実演していない」と書く）。
 *
 *  ビルドの 3 腕:
 *      XSHIM_LOCK=0 XSHIM_SINGLE=0（既定）… 2 コア・ロック無し。壊れる想定
 *      XSHIM_LOCK=0 XSHIM_SINGLE=1        … positive control。PRC2 は働かない
 *                                            ＝競合が無い。ここで PASS しなければ
 *                                            「壊れた」のは probe 自身である
 *      XSHIM_LOCK=1 XSHIM_SINGLE=0        … CAS スピンロック有り
 */

#ifndef XCORE_SHIM_PROBE_H
#define XCORE_SHIM_PROBE_H

#include <kernel.h>
#include "target_test.h"

#ifndef STACK_SIZE
#define STACK_SIZE		4096
#endif
#ifndef MID_PRIORITY
#define MID_PRIORITY	9
#endif

#ifndef XSHIM_LOCK
#define XSHIM_LOCK		0
#endif
#ifndef XSHIM_SINGLE
#define XSHIM_SINGLE	0
#endif

/*  1 コアあたりの周回数と 1 周の確保数  */
#ifndef XSHIM_ROUNDS
#define XSHIM_ROUNDS	200U
#endif
#define XSHIM_NBLK		8U

/*  1 ブロックの大きさの範囲（LCG で振る）  */
#define XSHIM_MINSZ		16U
#define XSHIM_MAXSZ		128U

#ifndef TOPPERS_MACRO_ONLY

extern void	task_core1(EXINF exinf);
extern void	task_core2(EXINF exinf);

#endif /* TOPPERS_MACRO_ONLY */

#endif /* XCORE_SHIM_PROBE_H */
