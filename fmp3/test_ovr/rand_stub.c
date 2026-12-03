/*
 *  rand()/srand()の自前実装（newlib回避スタブ）
 *
 *  TTSP機能テストの一部（test_mtrans2/5等）は乱数遅延にstdlib.hの
 *  rand()を使う。newlibのrand()はreentrancy機構（__getreent）経由で
 *  実装されており、リンクすると_sbrk/_write/_exit等のsyscallスタブ群
 *  まで芋づる式に要求されてリンクエラーになる（本テストビルドはOSレス
 *  相当でnewlib syscallsを提供しない）。ここで単純なLCGのrand/srandを
 *  提供し、newlibのrandオブジェクト自体を引き込まないようにする。
 *
 *  - 弱シンボル：本物のrandを持つビルドが後で現れても衝突しない
 *    （アーカイブ検索は未解決シンボルに対してのみ行われるため、本
 *    オブジェクトが先にリンクされればnewlib側は引き込まれない）。
 *  - 乱数品質はテストの遅延ゆらぎ用途（x % scale）に足りれば十分。
 *    RAND_MAX（newlibでは0x7FFFFFFF）に対して31bit全域を返す。
 *  - SMP：状態はコア間排他無しの単一変数。テスト側はloc_cpu()（自コア
 *    割込み禁止のみ）で囲んで呼ぶが、コア間の競合は起こり得る。競合時
 *    も「任意の値が返る」だけで用途上無害なため、排他は行わない。
 */
#include <stdint.h>

static uint64_t rand_state = 1U;

int __attribute__((weak))
rand(void)
{
	/*
	 *  64bit LCG（MMIX由来の乗数）。上位32bitのうち31bitを返す。
	 */
	rand_state = rand_state * 6364136223846793005ULL + 1442695040888963407ULL;
	return (int)((rand_state >> 33) & 0x7FFFFFFFU);
}

void __attribute__((weak))
srand(unsigned int seed)
{
	rand_state = (uint64_t)seed;
}
