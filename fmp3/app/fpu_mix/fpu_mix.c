/*
 *  fpu_mix：FPU（Xtensa LX7コプロセッサCP0）eager保存方式の
 *  コンテキストスイッチ検証（設計はfpu_mix.h冒頭コメント参照）。
 *
 *  期待値の設計（丸め誤差ゼロで整数照合できる理由）：
 *   - 各累算器 acc_j（j=0..7）は (j+1).0f から開始し、1周期毎に
 *     step*(j+1) を加算する（stepはAが0.25f、Bが0.125f）。
 *   - 増分・初期値とも2の冪の和で表せる値×小さい整数のため、
 *     加算結果が2^24（floatの仮数精度）未満に収まる限り丸めは
 *     一切発生せず、acc_j = (j+1)*(1 + step*N) が厳密に成り立つ。
 *   - よって (int32) acc_j を整数期待値と == 照合できる（丸めモード
 *     にも依存しない）。
 *
 *  レジスタ混合の検出力：
 *   - AとBはstepが異なるため、コンテキストスイッチでf0〜f15の
 *     どれか1本でも相手タスクの値と入れ替わる／保存漏れで巻き戻る／
 *     復元漏れで相手の値が残ると、最終値が期待値からずれてFAILする。
 *   - FCRは各タスクが専用の丸めモード値を保持し、チャンク毎に読み
 *     戻して照合する（FCR/FSRの保存・復元検証。演算は丸め誤差ゼロ
 *     設計のため丸めモードを変えても結果は不変）。
 */
#include "kernel.h"
#include "fpu_mix.h"
#include "syssvc/syslog.h"

/*
 *  進捗カウンタ（相手タスクと実際に交互実行されたことの証跡）
 */
static volatile uint32_t prog_a = 0U;
static volatile uint32_t prog_b = 0U;

/*
 *  結果（0=未完, 1=PASS, 2=FAIL）
 */
static volatile uint32_t result_a = 0U;
static volatile uint32_t result_b = 0U;
static volatile uint32_t result_i = 0U;

/*
 *  FCR（丸めモード等）アクセス。丸めモードはFCR[1:0]。
 */
static inline void
set_fcr(uint32_t v)
{
	__asm__ volatile("wur.fcr %0" :: "a"(v));
}

static inline uint32_t
get_fcr(void)
{
	uint32_t v;
	__asm__ volatile("rur.fcr %0" : "=a"(v));
	return v;
}

/*
 *  floatチャンク計算：acc[0..7]をレジスタに載せ、iters周期の漸化式を
 *  回して書き戻す。累算器8本＋増分8本で丁度f0〜f15を使い切る想定
 *  （-O2。一部がスピルしても大半はFPUレジスタに残る）。noinlineで
 *  チャンク間の合成・定数畳み込みを防ぐ。float加算は-ffast-math無し
 *  ではGCCは a+=c のN回加算を a+=c*N に変換しない（非結合性）ため、
 *  ループ本体のFPU演算が実際に実行される。
 */
static void __attribute__((noinline))
fpu_chunk(float *acc, float step, uint_t iters)
{
	float a0 = acc[0], a1 = acc[1], a2 = acc[2], a3 = acc[3];
	float a4 = acc[4], a5 = acc[5], a6 = acc[6], a7 = acc[7];
	const float c0 = step * 1.0f, c1 = step * 2.0f;
	const float c2 = step * 3.0f, c3 = step * 4.0f;
	const float c4 = step * 5.0f, c5 = step * 6.0f;
	const float c6 = step * 7.0f, c7 = step * 8.0f;
	uint_t i;

	for (i = 0U; i < iters; i++) {
		a0 += c0;  a1 += c1;  a2 += c2;  a3 += c3;
		a4 += c4;  a5 += c5;  a6 += c6;  a7 += c7;
	}
	acc[0] = a0;  acc[1] = a1;  acc[2] = a2;  acc[3] = a3;
	acc[4] = a4;  acc[5] = a5;  acc[6] = a6;  acc[7] = a7;
}

/*
 *  acc[0..7]を整数化して期待値 (j+1)*expect_unit と照合
 */
static uint_t
check_acc(const char *tag, float *acc, int32_t expect_unit)
{
	uint_t ok = 1U;
	int32_t j;

	for (j = 0; j < 8; j++) {
		int32_t got = (int32_t) acc[j];
		int32_t expect = (j + 1) * expect_unit;
		if (got != expect) {
			syslog(LOG_ERROR, "%s: acc[%d] mismatch got=%d expect=%d",
			       tag, j, got, expect);
			ok = 0U;
		}
	}
	return ok;
}

/*
 *  FPU_TASK_A：高優先度。1000周期の小チャンク×40回、チャンク毎に
 *  dly_tsk(1000)。dly満了のtick割込みが低優先度Bの計算ループの
 *  真っ最中を割込み復帰ディスパッチでプリエンプトする（＝割込み経路の
 *  FPU保存の直接検証）。N=40000, step=0.25 → acc_j=(j+1)*(1+10000)。
 */
#define A_CHUNKS		40U
#define A_CHUNK_ITERS	1000U
#define A_EXPECT_UNIT	10001				/* (1 + 0.25*40000) = 10001 */
#define A_FCR			1U					/* 丸めモードRZ（値照合用） */

void
fpu_task_a(EXINF exinf)
{
	float acc[8];
	uint32_t b_start = prog_b;
	uint_t n, ok = 1U;
	int32_t j;

	for (j = 0; j < 8; j++) {
		acc[j] = (float)(j + 1);
	}
	set_fcr(A_FCR);
	for (n = 0U; n < A_CHUNKS; n++) {
		fpu_chunk(acc, 0.25f, A_CHUNK_ITERS);
		prog_a++;
		if ((get_fcr() & 0x3U) != A_FCR) {
			syslog(LOG_ERROR, "A: FCR mismatch got=%d expect=%d",
			       (int_t)(get_fcr() & 0x3U), (int_t) A_FCR);
			ok = 0U;
		}
		dly_tsk(1000);
	}
	if (check_acc("A", acc, A_EXPECT_UNIT) == 0U) {
		ok = 0U;
	}
	if (prog_b == b_start) {
		/* Bが1チャンクも進んでいない＝交互実行されていない */
		syslog(LOG_ERROR, "A: no interleave with B (prog_b=%d)", prog_b);
		ok = 0U;
	}
	result_a = ok ? 1U : 2U;
	syslog(LOG_NOTICE, "A: done %s (acc[7]=%d expect=%d)",
	       ok ? "OK" : "NG", (int32_t) acc[7], 8 * A_EXPECT_UNIT);
}

/*
 *  FPU_TASK_B：低優先度。30000周期の大チャンク（数ms）×8回。
 *  チャンク実行中にA/INTのdly満了・tickで何度もプリエンプトされる。
 *  N=240000, step=0.125 → acc_j=(j+1)*(1+30000)。
 */
#define B_CHUNKS		8U
#define B_CHUNK_ITERS	30000U
#define B_EXPECT_UNIT	30001				/* (1 + 0.125*240000) = 30001 */
#define B_FCR			2U					/* 丸めモードRU（Aと異なる値） */

void
fpu_task_b(EXINF exinf)
{
	float acc[8];
	uint32_t a_start = prog_a;
	uint_t n, ok = 1U;
	int32_t j;

	for (j = 0; j < 8; j++) {
		acc[j] = (float)(j + 1);
	}
	set_fcr(B_FCR);
	for (n = 0U; n < B_CHUNKS; n++) {
		fpu_chunk(acc, 0.125f, B_CHUNK_ITERS);
		prog_b++;
		if ((get_fcr() & 0x3U) != B_FCR) {
			syslog(LOG_ERROR, "B: FCR mismatch got=%d expect=%d",
			       (int_t)(get_fcr() & 0x3U), (int_t) B_FCR);
			ok = 0U;
		}
		dly_tsk(500);
	}
	if (check_acc("B", acc, B_EXPECT_UNIT) == 0U) {
		ok = 0U;
	}
	if (prog_a == a_start) {
		syslog(LOG_ERROR, "B: no interleave with A (prog_a=%d)", prog_a);
		ok = 0U;
	}
	result_b = ok ? 1U : 2U;
	syslog(LOG_NOTICE, "B: done %s (acc[7]=%d expect=%d)",
	       ok ? "OK" : "NG", (int32_t) acc[7], 8 * B_EXPECT_UNIT);
}

#ifdef FPU_NEG_TEST
/*
 *  負性テスト用のCoprocessor0Disabled（EXCCAUSE=32）CPU例外ハンドラ。
 *  捕捉回数・EXCCAUSE・発生PCを記録し、障害FPU命令（lsi/ssi/mul.s、
 *  いずれも3バイト）をスキップして復帰する（test_cpuexcの
 *  PREPARE_RETURN_CPUEXCと同じフレームpc書換え方式）。
 */
static volatile uint32_t neg_hits = 0U;
static volatile uint32_t neg_exccause = 0U;
static volatile uint32_t neg_pc = 0U;

void
cp0_disabled_handler(void *p_excinf)
{
	T_EXCINF *p = (T_EXCINF *) p_excinf;

	neg_hits++;
	neg_exccause = p->exccause & 0x3FU;
	neg_pc = p->pc;
	p->pc += 3U;
}
#endif /* FPU_NEG_TEST */

/*
 *  INT_TASK：TA_FPU無し・整数のみ。LCG漸化式10万周期の結果照合
 *  （x0=12345, x=1664525*x+1013904223 mod 2^32 → 0x282ffbd9）。
 *  CPENABLE=0で実行され、FPU命令を使わない限り例外は起きない。
 *  -DFPU_NEG_TEST時は完了後にfloat演算を実行し、コプロセッサ例外
 *  （EXCCAUSE=32）で検出されること（負性テスト）を確認する。
 */
#define I_CHUNKS		20U
#define I_CHUNK_ITERS	5000U
#define I_EXPECT		UINT_C(0x282ffbd9)

void
int_task(EXINF exinf)
{
	uint32_t x = 12345U;
	uint_t n, ok = 1U;
	volatile uint32_t sink;

	for (n = 0U; n < I_CHUNKS; n++) {
		uint_t i;
		for (i = 0U; i < I_CHUNK_ITERS; i++) {
			x = x * 1664525U + 1013904223U;
			sink = x;	/* 最適化での一括畳み込み防止 */
		}
		dly_tsk(1500);
	}
	(void) sink;
	if (x != I_EXPECT) {
		syslog(LOG_ERROR, "I: LCG mismatch got=0x%08x expect=0x%08x",
		       x, I_EXPECT);
		ok = 0U;
	}

#ifdef FPU_NEG_TEST
	/*
	 *  負性テスト：TA_FPU無しタスクでのfloat演算。CPENABLE=0のため
	 *  最初のFPU命令（ssi/lsi/mul.s）でEXCCAUSE=32
	 *  （Coprocessor0Disabled）が発生する。DEF_EXC(32)で登録した
	 *  cp0_disabled_handlerが捕捉し、障害命令（3バイト）をスキップ
	 *  して復帰するので、ここで捕捉回数とEXCCAUSE値を照合できる
	 *  （DEF_EXC未登録の素の状態ではROMの致命例外ハンドラに落ちて
	 *  システム停止＝検出自体はされるが自動照合できないため、
	 *  負性テストビルドでのみハンドラを登録する）。
	 */
	syslog(LOG_NOTICE, "NEG: executing float insn in non-FPU task...");
	{
		volatile float f = 1.5f;
		f = f * 2.0f;
		(void) f;
	}
	if ((neg_hits > 0U) && (neg_exccause == 32U)) {
		syslog(LOG_NOTICE,
		       "NEG: OK - Coprocessor0Disabled caught (hits=%d pc=0x%08x)",
		       neg_hits, neg_pc);
	}
	else {
		syslog(LOG_ERROR, "NEG: NG - no coprocessor exception (hits=%d exccause=%d)",
		       neg_hits, neg_exccause);
		ok = 0U;
	}
#endif /* FPU_NEG_TEST */

	result_i = ok ? 1U : 2U;
	syslog(LOG_NOTICE, "I: done %s (x=0x%08x)", ok ? "OK" : "NG", x);
}

/*
 *  MAIN_TASK：全タスクの完了を待って総合判定を出力
 */
void
main_task(intptr_t exinf)
{
	uint_t t;

	syslog(LOG_NOTICE, "fpu_mix: start (A=%d chunks, B=%d chunks, I=%d chunks)",
	       (int_t) A_CHUNKS, (int_t) B_CHUNKS, (int_t) I_CHUNKS);
	for (t = 0U; t < 60U; t++) {
		if (result_a != 0U && result_b != 0U && result_i != 0U) {
			break;
		}
		dly_tsk(500000);
	}
	if (result_a == 1U && result_b == 1U && result_i == 1U) {
		syslog(LOG_NOTICE, "FPU_MIX_RESULT: PASS");
	}
	else {
		syslog(LOG_ERROR, "FPU_MIX_RESULT: FAIL (a=%d b=%d i=%d)",
		       result_a, result_b, result_i);
	}
	while (1) {
		dly_tsk(1000000);
	}
}
