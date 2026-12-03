/*
 *  ctxsw_sample：Xtensaコンテキストスイッチ（同期ディスパッチ）検証用アプリ
 *  （非公開作業記録/20260706-context-switch/）
 *
 *  低優先度タスク(TASK_LOW, TA_ACTで自動起動)と高優先度タスク(TASK_HIGH)が
 *  サービスコール経由で切り替わることを確認する。期待するsyslog順序は
 *  requirements.md/tasklist.md参照。周期通知(tick_cyclic_handler)を併設し、
 *  タスク実行中もtick割込みが発火し続けること（コンテキストスイッチ機構と
 *  tick割込み経路の共存）を確認する。
 *
 *  検証観点：
 *   - start_dispatch経由の最初のタスク起動（LOW）
 *   - act_tskによる高優先度タスクへの即時プリエンプト（LOW→HIGH）
 *   - slp_tskによるブロックとディスパッチバック（HIGH→LOW）
 *   - wup_tskによる起床・プリエンプト（LOW→HIGH）
 *   - ext_tskによる正常終了とディスパッチ（HIGH→LOW）
 *   - アイドル（LOWがslp_tskで全タスクブロック）
 *   - レジスタウィンドウ非破壊（深い呼び出しチェーンdeep_sumと、
 *     コンテキストスイッチを跨ぐローカル変数a/b/cの整合）
 *   - タスク起動引数exinfの受け渡し（cfgで設定した値がタスクに届くか）
 */
#include "kernel.h"
#include "t_syslog.h"
#include "syssvc/syslog.h"
#include "target_timer.h"
#include "kernel_cfg.h"
#include "ctxsw_sample.h"

/*
 * tick割込み回数（周期通知ハンドラが加算、タスクが参照）。
 * タスク実行中に非同期tick割込みが発生したことの計測に使う。
 */
volatile unsigned g_tick_count = 0;

/*
 * レジスタウィンドウを深く使う呼び出しチェーン（1..nの総和）。
 * windowed ABIでウィンドウのオーバフロー/アンダーフローを誘発し、
 * スピル/フィルが正しく機能していることを確認する。
 */
static int
deep_sum(int n)
{
	if (n <= 0) {
		return 0;
	}
	return n + deep_sum(n - 1);
}

void
task_low(intptr_t exinf)
{
	syslog(LOG_NOTICE, "LOW : start (exinf=0x%x)", (int) exinf);

	syslog(LOG_NOTICE, "LOW : act_tsk(TASK_HIGH) -> expect preempt to HIGH");
	act_tsk(TASK_HIGH);

	syslog(LOG_NOTICE, "LOW : resumed after act_tsk");
	syslog(LOG_NOTICE, "LOW : wup_tsk(TASK_HIGH) -> expect preempt to HIGH");
	wup_tsk(TASK_HIGH);

	syslog(LOG_NOTICE, "LOW : resumed after wup_tsk (HIGH has terminated)");
	syslog(LOG_NOTICE, "LOW : slp_tsk -> expect idle (tick continues)");
	slp_tsk();

	syslog(LOG_NOTICE, "LOW : woken (unexpected in this sample)");
	while (1) {
	}
}

void
task_high(intptr_t exinf)
{
	volatile int a = 111, b = 222, c = 333;
	int r;

	syslog(LOG_NOTICE, "HIGH: start (exinf=0x%x)", (int) exinf);

	r = deep_sum(10);
	syslog(LOG_NOTICE, "HIGH: deep_sum(10)=%d (expect 55)", r);

	/*
	 * 非同期tick割込みがwindowed ABIのタスク実行中に発生しても、
	 * レジスタウィンドウが壊れないことを確認する。約3tick周期分の時間、
	 * 深い呼び出しチェーンdeep_sumを回し続け（depthをvolatileにして
	 * 定数畳み込みを防ぎ、実際にウィンドウのオーバフロー/アンダーフローを
	 * 誘発）、各回の結果が正しいことを検査する。ループ中にtick割込みが
	 * 発生した回数も測り、「タスク実行中に非同期割込みが入っても結果が
	 * 壊れない」ことを示す。
	 */
	{
		volatile int depth = 10;   /* 定数畳み込み防止（deep_sumを実呼び出しさせる） */
		int errors = 0;
		unsigned ticks_before = g_tick_count;
		uint32_t t0 = xtensa_get_ccount();
		while ((xtensa_get_ccount() - t0) < 3000000U) {
			if (deep_sum(depth) != 55) {
				errors++;
			}
		}
		syslog(LOG_NOTICE,
			   "HIGH: busy loop done, errors=%d (expect 0), ticks during loop=%u (expect >=1)",
			   errors, g_tick_count - ticks_before);
	}

	syslog(LOG_NOTICE, "HIGH: slp_tsk -> expect dispatch back to LOW");
	slp_tsk();

	/* 起床後：コンテキストスイッチを跨いでローカル変数が保たれているか */
	syslog(LOG_NOTICE, "HIGH: woken, locals a=%d b=%d c=%d (expect 111/222/333)",
		   a, b, c);

	syslog(LOG_NOTICE, "HIGH: ext_tsk -> expect dispatch to LOW");
	ext_tsk();
}

/*
 * 周期通知ハンドラ（tick割込みがタスク実行中も発火し続けることの確認）。
 * 出力過多を避けるため50tickごとに出力する。
 */
void
tick_cyclic_handler(intptr_t exinf)
{
	g_tick_count++;
	if ((g_tick_count % 50U) == 0U) {
		syslog(LOG_NOTICE, "        [tick #%u ccount=%u]", g_tick_count,
			   (unsigned) xtensa_get_ccount());
	}
}
