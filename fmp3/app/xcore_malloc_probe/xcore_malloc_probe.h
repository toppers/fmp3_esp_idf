/*
 *  クロスコア malloc 排他の probe（ヘッダ）
 *
 *  段10（AC: 非公開作業記録/20260805-dcre-stage10-xcore-lock/AC.md）。
 *
 *  何を撃つか: 2 コアから newlib malloc/free を同時に叩き、
 *  排他が無いと壊れることを実演し（N-1）、CAS スピンロックで直ることを
 *  実演する（N-2）。P4（esp32_p4/wifi_p4_module/os_adapter/fmp3_newlib_locks.c）が
 *  実機ハングで踏んだのと同じ型を Xtensa で確かめる。
 *  P4 の観測（sbrk_aligned 滞留）を S3 の観測として引用しないこと。
 *
 *  ビルドの 3 腕:
 *      XMLK_LOCK=0 XMLK_SINGLE=0（既定）… 2 コア・ロック無し。**壊れることを期待する**
 *      XMLK_LOCK=0 XMLK_SINGLE=1        … **positive control**。PRC2 は働かない
 *                                          ＝競合が無い。ここで PASS しなければ
 *                                          「壊れた」のは probe 自身である
 *      XMLK_LOCK=1 XMLK_SINGLE=0        … CAS スピンロック有り（N-2。枠のみ）
 */

#ifndef XCORE_MALLOC_PROBE_H
#define XCORE_MALLOC_PROBE_H

#include <kernel.h>
#include "target_test.h"

/*
 *  `test_common.h` は **include しない**。seam ビルド（実機）の include パスに
 *  `fmp3/fmp3_core/test` が無いためである（QEMU の test_cmake には在る）。
 *  段9 の `dynisr_probe.h` と同じ扱いにして、必要な定数だけ自前で持つ。
 *  （cfg 側の `INCLUDE("test_common1.cfg")` は cfg ツールの探索パスで解決されるので
 *   そのままでよい——落ちるのは C プリプロセッサの `#include` だけ。）
 */
#ifndef STACK_SIZE
#define STACK_SIZE		4096
#endif
#ifndef MID_PRIORITY
#define MID_PRIORITY	10
#endif

/*  ロックの有無（-DXMLK_LOCK=1 で有効化）  */
#ifndef XMLK_LOCK
#define XMLK_LOCK		0
#endif

/*  positive control（-DXMLK_SINGLE=1 で PRC2 の作業を止める）  */
#ifndef XMLK_SINGLE
#define XMLK_SINGLE		0
#endif

/*  1 コアあたりの周回数と 1 周の確保数（両コア同じ）  */
#ifndef XMLK_ROUNDS
#define XMLK_ROUNDS		200U
#endif
#define XMLK_NBLK		8U

/*  1 ブロックの大きさの範囲（LCG で振る）  */
#define XMLK_MINSZ		16U
#define XMLK_MAXSZ		128U

/*
 *  _sbrk 用アリーナ。m5/shim/m5_libcxx_glue.c:117 と同じ形（バンプ・縮まない）。
 *  実物に忠実にするため**無保護のまま**にする（そこが N-1 の観測点の 1 つ）。
 */
#define XMLK_ARENA_SIZE		(32U * 1024U)
#define XMLK_GUARD_SIZE		64U
#define XMLK_GUARD_BYTE		0x5AU

#ifndef TOPPERS_MACRO_ONLY

extern void	task_core1(EXINF exinf);
extern void	task_core2(EXINF exinf);

#endif /* TOPPERS_MACRO_ONLY */

#endif /* XCORE_MALLOC_PROBE_H */
