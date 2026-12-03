/*
 *  Level-3割込み経路の検証テスト（ヘッダ）
 *
 *  ESP32-S3(LX7)/ESP32(LX6)のXtensaコアでは、割込みの「レベル」は割込み番号
 *  ごとにハードウェアで固定されている（XCHAL_INTn_LEVEL）。CFG_INTのintpriは
 *  config_int（arch/xtensa_gcc/common/core_kernel_impl.c）が読み捨てるため、
 *  レベルの選択＝割込み番号の選択そのものである。
 *
 *      INT6  = CCOMPARE0（タイマ）  Level-1  ... カーネルのtick（既存）
 *      INT7  = ソフトウェア         Level-1  ... target_test.hのINTNO1（既存）
 *      INT15 = CCOMPARE1（タイマ）  Level-3  ... 本テストのL3タイマ
 *      INT29 = ソフトウェア         Level-3  ... 本テストのL3ソフト割込み
 *
 *  すなわち「タイマ割込みをLevel-3に上げる」は、tick(CCOMPARE0/INT6)とは別の
 *  CCOMPARE1(INT15)を使うことで、arch層に一切手を入れずに実現できる。
 *  BLEのblob（ESP_INTR_FLAG_LEVEL3を要求）を一切リンクせずにLevel-3経路
 *  （_kernel_l3int_entry → _kernel_l3int_dispatch → _kernel_inh_handler_tbl[]）
 *  を検証することが本テストの目的である。
 *
 *  ■検証する5フェーズ
 *   P1: タスク文脈からのL3発火（基本動作＋ウィンドウ健全性）
 *   P2: CPUロック中のL3は保留され、unl_cpuで配送されること
 *   P3: L1ハンドラ実行中にL3を要求したときの挙動
 *       （_kernel_l1int_entryのINTENABLE=0により「ネストせず後回し」になる
 *         ことを実測で確定させる。契約の固定化）
 *   P4: L3-on-L1ネストの強制（-DL3INT_FORCE_NESTでのみ有効。破壊が期待値
 *       なので通常ビルドには含めない。詳細はl3int.cのfoce_nest節を参照）
 *   P5: L3タイマ(CCOMPARE1/INT15)を高頻度で回し、L1(tick)によるL3配送遅延
 *       の最大値をサイクル単位で実測する（BLEのL3レイテンシ予算に対応する量）
 */

/* 深い再帰＋ウィンドウスピル分、スタックに余裕を持たせる（target_test.hの
   既定4KBを上書き。target_test.hはSTACK_SIZE未定義時のみ定義する） */
#define STACK_SIZE	(16 * 1024)

#include <kernel.h>

/*
 *  ターゲット依存の定義（INTNO1=7＝Level-1ソフトウェア割込み、intno1_clear()）
 */
#include "target_test.h"
#include "test_common.h"		/* MID_PRIORITY 等（FMP3のtest共通定義） */

/*
 *  Level-3ソフトウェア割込み（INT29）
 *
 *  XCHAL_INT29_TYPE=SOFTWARE / XCHAL_INT29_LEVEL=3（esp-idfのcore-isa.hで
 *  S3・LX6とも同値であることを確認済み）。INTSETで要求を立てられる
 *  （XCHAL_INTTYPE_MASK_SOFTWARE=0x20000080＝INT7とINT29）ため、ras_int/
 *  clr_intがそのまま使える。ペリフェラルも割込みマトリクスも不要。
 *
 *  intatrのTA_EDGE/intpriはconfig_intが読み捨てる（レベルはHW固定）。
 *  INTNO1と同じ書式に揃えて意図を示すためだけに書いている。
 */
#define INTNO_L3SW			29U
#define INTNO_L3SW_INTATR	(TA_ENAINT | TA_EDGE)
#define INTNO_L3SW_INTPRI	(-2)		/* 読み捨てられる。レベルはHW固定で3 */
#define intno_l3sw_clear()	clr_int(INTNO_L3SW)

/*
 *  Level-3タイマ割込み（INT15 = CCOMPARE1）
 *
 *  XCHAL_TIMER1_INTERRUPT=15 / XCHAL_INT15_LEVEL=3。tickが使うCCOMPARE0(INT6,
 *  Level-1)とは独立のコア内タイマで、CCOUNTを共有する。要求のクリアは
 *  INTCLEARではなくCCOMPARE1への再書込みで行う（Xtensaのタイマ割込みの仕様）。
 *
 *  CFG_INTではTA_ENAINTを付けない（＝禁止状態で登録する）。CCOMPARE1の
 *  リセット値は0であり、許可したままだとCCOUNTが0へラップした瞬間に予期しない
 *  L3が1回発火する。P5でCCOMPARE1を先に武装してからena_intする。
 */
#define INTNO_L3TMR			15U
#define INTNO_L3TMR_INTATR	(TA_NULL)	/* 禁止状態で登録（上記コメント参照） */
#define INTNO_L3TMR_INTPRI	(-2)		/* 読み捨てられる。レベルはHW固定で3 */

/*
 *  P5のL3タイマ周期（CCOUNTサイクル）
 *
 *  tick(1ms＝160MHzで160,000cyc)に対して十分短く、かつtick周期の約数に
 *  ならない値を選ぶ（位相を掃引してtickハンドラ実行中に当たる機会を作るため）。
 *  8191は素数。160MHzで約51.2us、240MHzで約34.1us、80MHzで約102.4us。
 */
#define L3TMR_PERIOD_CYC	8191U

/*
 *  P7のL1負荷源となる周期ハンドラの周期
 *
 *  単位はマイクロ秒（FMP3の時間単位。perf4.h/test_hrt1.hと同じ）。
 *  1000us = 1ms＝一般的なtick相当の負荷。CRE_CYCのcycphsにも同値を与える
 *  （perf4.cfg/test_hrt1.cfgの流儀）。
 */
#define P7_CYC_US			1000U

extern void	task1(EXINF exinf);
extern void	isr_l1(EXINF exinf);
extern void	isr_l3sw(EXINF exinf);
extern void	isr_l3tmr(EXINF exinf);
extern void	cyc1_handler(EXINF exinf);
