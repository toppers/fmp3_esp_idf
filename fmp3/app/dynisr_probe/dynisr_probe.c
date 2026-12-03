/*
 *  動的 ISR（acre_isr/del_isr + ENA_DYNISR）のポート側 probe（本体）
 *
 *  段9（P3）。判定表は 非公開作業記録/20260805-dcre-stage9-dynisr/AC.md の 4 節。
 *  カーネル機能の検証は fmp3_core/test/test_dcre5 が済ませている。ここで見るのは
 *  「本ポートの製品側 cfg 構造・INT29 の L3 経路・実機」での成立だけ。
 *
 *  発火のたびに走る ISR（isrpri 順）:
 *    静的 'S'(pri1・clr_int 担当) → 動的 'A'(pri2) → 動的 'B'(pri3)
 *  実行順は seq[] に 1 文字ずつ積んで、区間ごとに照合する。
 *
 *  出力規約: 判定 1 行 = "DYNISR <判定名>=PASS|FAIL"。最後に
 *  "DYNISR_RESULT ALL=PASS|FAIL"。採取側はこの行だけ拾えばよい。
 *  （syslog の可変引数は 5 個上限。ここでは 2 個までしか使わない。）
 */

#include <kernel.h>
#include <t_syslog.h>
#include "dynisr_probe.h"

/*
 *  ISR 実行の記録（全部 volatile。ISR とタスクの間で共有する）
 */
static volatile uint_t	n_static;		/*  静的 ISR の実行回数  */
static volatile uint_t	n_dyn_a;		/*  動的 ISR 'A' の実行回数  */
static volatile uint_t	n_dyn_b;		/*  動的 ISR 'B' の実行回数  */
static volatile uint_t	n_dyn_c;		/*  動的 ISR 'C'（再生成）の実行回数  */
static volatile uint_t	n_dyn_other;	/*  exinf が想定外だった回数（0 のはず）  */

#define SEQ_MAX		32U
static volatile char	seq[SEQ_MAX + 1];
static volatile uint_t	seq_n;

static void
seq_put(char c)
{
	if (seq_n < SEQ_MAX) {
		seq[seq_n] = c;
		seq_n++;
		seq[seq_n] = '\0';
	}
}

/*
 *  静的 ISR（isrpri=1 で先頭に走る）。要求のクリアはここで 1 回だけ行う。
 */
void
static_isr(EXINF exinf)
{
	(void) clr_int(INTNO_DYN);
	n_static++;
	seq_put((char)(intptr_t) exinf);	/*  'S'  */
}

/*
 *  動的 ISR（'A'/'B'/'C' を同じ関数で受け、exinf で見分ける）。
 *  exinf の配線そのものが判定 3 の対象なので、カウンタは exinf 経由でしか増えない。
 */
void
dyn_isr(EXINF exinf)
{
	char	c = (char)(intptr_t) exinf;

	switch (c) {
	case 'A':	n_dyn_a++;	break;
	case 'B':	n_dyn_b++;	break;
	case 'C':	n_dyn_c++;	break;
	default:	n_dyn_other++;	c = '?';	break;
	}
	seq_put(c);
}

/*
 *  1 回発火させ、静的 ISR が走る（= 発火が配送された）まで bounded で待つ。
 *  戻り値: 配送されたら true。
 */
static bool_t
fire_once(void)
{
	uint_t		before = n_static;
	volatile uint_t	spin;
	ER			ercd;

	ercd = ras_int(INTNO_DYN);
	if (ercd != E_OK) {
		syslog_1(LOG_ERROR, "DYNISR ras_int failed ercd=%d", ercd);
		return false;
	}
	for (spin = 0U; spin < 1000000U && n_static == before; spin++) {
		/*  L3 は通常 ras_int 直後に配送済み。保険の bounded 待ち。  */
	}
	return (bool_t)(n_static == before + 1U);
}

/*
 *  区間照合: 直前の発火で seq に積まれた文字列が expect と一致するか。
 */
static uint_t	seq_mark;

static bool_t
seq_tail_is(const char *expect)
{
	uint_t		i = seq_mark;
	const char	*p = expect;

	while (*p != '\0') {
		if (i >= seq_n || seq[i] != *p) {
			return false;
		}
		i++;
		p++;
	}
	if (i != seq_n) {
		return false;			/*  余計な ISR が走った  */
	}
	seq_mark = seq_n;
	return true;
}

static uint_t	n_pass, n_fail;

static void
judge(const char *name, bool_t ok)
{
	if (ok) {
		n_pass++;
		syslog_1(LOG_NOTICE, "DYNISR %s=PASS", name);
	}
	else {
		n_fail++;
		syslog_1(LOG_NOTICE, "DYNISR %s=FAIL", name);
	}
}

void
task1(EXINF exinf)
{
	T_CISR	cisr;
	ER_ID	erid_a, erid_b, erid_c;
	ER_ID	erid_over;
	ER		ercd;
	bool_t	ok;

	syslog_0(LOG_NOTICE, "DYNISR probe start (INT29, Level-3, SOFTWARE)");

	/*
	 *  (0) 基線: 動的 ISR 0 本の状態で発火。静的だけが走ること。
	 *      ENA_DYNISR で静的 ISR がランタイムキュー方式に切り替わっても
	 *      壊れていないことの対照でもある（判定 dynisr_static_alive の起点）。
	 */
	ok = fire_once();
	judge("fire_baseline", ok && seq_tail_is("S") && n_dyn_a == 0U);

	/*
	 *  (1) 判定 dynisr_acre: 1 本目 'A'（isrpri=2）
	 */
	cisr.isratr = TA_NULL;
	cisr.exinf  = (EXINF) 'A';
	cisr.intno  = INTNO_DYN;
	cisr.isr    = dyn_isr;
	cisr.isrpri = ISRPRI_DYN_A;
	erid_a = acre_isr(&cisr);
	syslog_1(LOG_NOTICE, "DYNISR acre_isr(A) erid=%d", (int_t) erid_a);
	judge("dynisr_acre", (bool_t)(erid_a > 0));

	/*
	 *  (2) 判定 dynisr_fire: 発火で S→A の順に走り、exinf 'A' が届く
	 *      （n_dyn_a が増えること自体が exinf 配線の証明。dyn_isr 参照）
	 */
	ok = fire_once();
	judge("dynisr_fire", ok && seq_tail_is("SA") && n_dyn_a == 1U && n_dyn_other == 0U);

	/*
	 *  (3) 判定 dynisr_two: 2 本目 'B'（isrpri=3）。1 発火で S→A→B
	 */
	cisr.exinf  = (EXINF) 'B';
	cisr.isrpri = ISRPRI_DYN_B;
	erid_b = acre_isr(&cisr);
	syslog_1(LOG_NOTICE, "DYNISR acre_isr(B) erid=%d", (int_t) erid_b);
	ok = (bool_t)(erid_b > 0 && erid_b != erid_a);
	if (ok) {
		ok = fire_once();
		ok = (bool_t)(ok && seq_tail_is("SAB") && n_dyn_a == 2U && n_dyn_b == 1U);
	}
	judge("dynisr_two", ok);

	/*
	 *  (4) 判定 dynisr_noid: AID_ISR(2) を使い切った 3 本目は E_NOID
	 */
	cisr.exinf  = (EXINF) 'X';
	cisr.isrpri = 4;
	erid_over = acre_isr(&cisr);
	syslog_1(LOG_NOTICE, "DYNISR acre_isr(3rd) erid=%d (expect E_NOID)", (int_t) erid_over);
	judge("dynisr_noid", (bool_t)(erid_over == E_NOID));

	/*
	 *  (5) 判定 dynisr_del: 'A' を削除。発火で S→B だけが走り、n_dyn_a 不変
	 */
	ercd = del_isr((ID) erid_a);
	syslog_1(LOG_NOTICE, "DYNISR del_isr(A) ercd=%d", ercd);
	ok = (bool_t)(ercd == E_OK);
	if (ok) {
		ok = fire_once();
		ok = (bool_t)(ok && seq_tail_is("SB") && n_dyn_a == 2U && n_dyn_b == 2U);
	}
	judge("dynisr_del", ok);

	/*
	 *  (6) 判定 dynisr_reuse: 空いたスロットへ 'C'（isrpri=2）。発火で S→C→B
	 */
	cisr.exinf  = (EXINF) 'C';
	cisr.isrpri = ISRPRI_DYN_A;
	erid_c = acre_isr(&cisr);
	syslog_1(LOG_NOTICE, "DYNISR acre_isr(C) erid=%d", (int_t) erid_c);
	ok = (bool_t)(erid_c > 0);
	if (ok) {
		ok = fire_once();
		ok = (bool_t)(ok && seq_tail_is("SCB") && n_dyn_c == 1U && n_dyn_b == 3U);
	}
	judge("dynisr_reuse", ok);

	/*
	 *  (7) 判定 dynisr_static_alive: 静的 ISR は 5 回の発火すべてで走った
	 *      （発火は (0)(2)(3)(5)(6) の 5 回。初版はここを 6 と書いており、
	 *      QEMU 1 回目で「壊れていたのは判定器の側」を自分でも踏んだ。
	 *      seq=SSASABSBSCB＝5 発火分すべて正しく、誤っていたのは期待値だった）
	 */
	syslog_2(LOG_NOTICE, "DYNISR n_static=%d n_other=%d", n_static, n_dyn_other);
	judge("dynisr_static_alive", (bool_t)(n_static == 5U && n_dyn_other == 0U));

	syslog_1(LOG_NOTICE, "DYNISR seq=%s", (intptr_t) seq);
	if (n_fail == 0U) {
		syslog_1(LOG_NOTICE, "DYNISR_RESULT ALL=PASS pass=%d/8", n_pass);
	}
	else {
		syslog_2(LOG_NOTICE, "DYNISR_RESULT ALL=FAIL pass=%d fail=%d", n_pass, n_fail);
	}

	syslog_0(LOG_NOTICE, "DYNISR probe end");
	(void) slp_tsk();
}
