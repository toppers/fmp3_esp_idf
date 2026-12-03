/*
 *  動的 ISR（acre_isr/del_isr + ENA_DYNISR）のポート側 probe（ヘッダ）
 *
 *  段9（P3: ENA_DYNISR の下地）。AC は 非公開作業記録/20260805-dcre-stage9-dynisr/AC.md。
 *
 *  何を実証するか: fmp3_core の test_dcre5 は「カーネルの機能」を検証済み。
 *  本 probe は「本ポートの製品側 cfg 構造（クラス囲み・-2 の intpri 規約・
 *  INT29 の L3 経路）で同じ機能が回ること」を検証する。実機（CoreS3/Core
 *  Basic）でも走らせる——動的ディスパッチ（ランタイムキュー）は QEMU でしか
 *  走ったことが無い（引き継ぎ 6 節の未解決）。
 *
 *  線の選択: INT29（SOFTWARE・Level-3）。ras_int で発火を作れる唯一の空き線
 *  （SOFTWARE 型は INT7/INT29 の 2 本だけで、INT7 は L1 かつテストの INTNO1 慣用）。
 *  根拠と経緯は fmp3/app/l3int/l3int.h および target_test.h のコメント。
 */

#ifndef DYNISR_PROBE_H
#define DYNISR_PROBE_H

#include <kernel.h>

/*
 *  ターゲット依存の定義（スタックサイズ等）
 */
#include "target_test.h"

#ifndef STACK_SIZE
#define STACK_SIZE		4096
#endif

#ifndef MID_PRIORITY
#define MID_PRIORITY	9
#endif

/*
 *  INT29 = SOFTWARE / Level-3（S3・LX6 で同値。coreisa.txt 実測）。
 *  intatr の TA_EDGE / intpri は config_int が読み捨てる（レベルは HW 固定）。
 *  l3int.h の INTNO_L3SW と同じ書式（同一 cfg には同居しないので衝突しない）。
 */
#define INTNO_DYN			29U
#define INTNO_DYN_INTATR	(TA_ENAINT | TA_EDGE)
#define INTNO_DYN_INTPRI	(-2)

/*
 *  isrpri: 小さいほど先に走る（TMIN_ISRPRI=1）。
 *  静的 ISR を 1（先頭）に置き、そこで clr_int する。
 */
#define ISRPRI_STATIC	1
#define ISRPRI_DYN_A	2
#define ISRPRI_DYN_B	3

#ifndef TOPPERS_MACRO_ONLY

extern void	task1(EXINF exinf);
extern void	static_isr(EXINF exinf);
extern void	dyn_isr(EXINF exinf);

#endif /* TOPPERS_MACRO_ONLY */

#endif /* DYNISR_PROBE_H */
