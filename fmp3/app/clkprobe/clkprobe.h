/*
 *  CPU クロック実測 probe（ヘッダ）
 *
 *  W-1（AC: 非公開作業記録/20260805-w1n3-preflight/AC.md）。
 *
 *  何を測るか: 独立な 2 つの方法で CPU クロックを決める。
 *    M-a  レジスタ直読（SYSTEM_CPU_PER_CONF / SYSTEM_SYSCLK_CONF）＝**設定値**
 *    M-b  生 CCOUNT を周期的に出し、**ホスト側の壁時計**で割る＝**挙動**
 *  esp_clk_cpu_freq() の自己申告は判定に使わない（在る構成でのみ OBSERVE）。
 *
 *  なぜ 2 つ要るか: レジスタの解読を誤っても M-b は影響されず、
 *  tick が TCYC_PER_HRT の誤りでズレていても CCOUNT 差÷実時間差は真値を返す。
 *  ⇒ 一致して初めて値を主張できる。一致しなければ AC 5-1 で止まる。
 */

#ifndef CLKPROBE_H
#define CLKPROBE_H

#include <kernel.h>
#include "target_test.h"

/*
 *  seam ビルドには test_common.h が無い（あれは test_cmake 経路のみ）。
 *  dynisr_probe.h と同じく自前で既定を持つ。
 */
#ifndef STACK_SIZE
#define STACK_SIZE		4096
#endif
#ifndef MID_PRIORITY
#define MID_PRIORITY	9
#endif

/*  何秒ぶん CCOUNT を採るか（ホストの採取窓より短くすること）  */
#ifndef CLKPROBE_SAMPLES
#define CLKPROBE_SAMPLES	12U
#endif

/*
 *  1 サンプルあたりの待ち（tick 由来＝TCYC_PER_HRT に依存する）。
 *  依存していてよい: M-b は「CCOUNT 差 ÷ ホストの実時間差」で測るので、
 *  この待ちがズレても真の周波数は出る（ズレ自体も観測量になる）。
 */
#ifndef CLKPROBE_MS
#define CLKPROBE_MS			1000U
#endif

#ifndef TOPPERS_MACRO_ONLY
extern void	task1(EXINF exinf);
#endif

#endif /* CLKPROBE_H */
