/*
 *  preempt_sample：割込み駆動プリエンプション検証用アプリ
 *  （非公開作業記録/20260706-interrupt-preemption/）
 *
 *  低優先度タスクTASK_LOWは**サービスコールを一切呼ばずビジーループ**する
 *  （自発的にCPUを手放さない）。周期通知ハンドラ（tick契機・非タスク
 *  コンテキスト）が数tickごとに iwup_tsk(TASK_HIGH) で高優先度タスクを
 *  起床させる。TASK_HIGHが動く＝**割込み復帰時プリエンプションが機能**
 *  している、という二値判定。
 *
 *  検証観点（requirements.md 受入条件2〜4）：
 *   - LOWがビジーループ中にHIGHが割込み契機でプリエンプト（受入2）
 *   - プリエンプトされたLOWが再開してカウンタ・深いチェーンが壊れない（受入3・4-B）
 *   - 割込みハンドラ（＝OS呼び出しチェーンの最深部）でのウィンドウ
 *     オーバフロー/アンダーフローが正常＝周期通知側エラー0（受入4-A）
 */
#include "kernel.h"
#include "t_syslog.h"
#include "syssvc/syslog.h"
#include "target_timer.h"
#include "kernel_cfg.h"
#include "preempt_sample.h"

/* 深い呼び出しチェーン（1..nの総和）。多数のウィンドウをライブにする */
static int
deep_sum(int n)
{
	if (n <= 0) {
		return 0;
	}
	return n + deep_sum(n - 1);
}

/*
 * 低優先度タスク：サービスコールを呼ばずビジーループ。深いチェーンの
 * 結果を毎回検査し、プリエンプト・再開を跨いでも壊れないことを確認する。
 * 一定周回ごとにsyslog（低レベル出力・非ディスパッチ）で生存を示す。
 */
void
task_low(intptr_t exinf)
{
	volatile int depth = 20;   /* 定数畳み込み防止。物理ウィンドウ数を超える深さ */
	unsigned long loops = 0;
	unsigned long errors = 0;
	unsigned reported = 0;

	syslog(LOG_NOTICE, "LOW : start busy loop (never yields; exinf=0x%x)", (int) exinf);

	while (1) {
		if (deep_sum(depth) != 210) {   /* 1+..+20 = 210 */
			errors++;
		}
		loops++;
		/* 約200万周ごとに生存報告（tickは約100万CCOUNT周期なので、
		 * この間に何度もプリエンプトされているはず） */
		if ((loops % 2000000UL) == 0UL) {
			reported++;
			syslog(LOG_NOTICE,
				   "LOW : alive loops=%luM errors=%lu (expect 0)",
				   loops / 1000000UL, errors);
			if (reported >= 4) {
				break;   /* 十分観測したら終了 */
			}
		}
	}
	syslog(LOG_NOTICE, "LOW : done, total errors=%lu (expect 0)", errors);
	slp_tsk();
}

/*
 * 高優先度タスク：起動直後にslp_tskで待機し、周期通知ハンドラの
 * iwup_tskで起床する。起床＝プリエンプション成立の証拠。
 */
void
task_high(intptr_t exinf)
{
	unsigned woke = 0;

	syslog(LOG_NOTICE, "HIGH: start (exinf=0x%x), will slp_tsk and wait for preemptive wakeups", (int) exinf);
	while (1) {
		slp_tsk();
		woke++;
		syslog(LOG_NOTICE,
			   "HIGH: >>> PREEMPTED LOW and ran (wakeup #%u, ccount=%u) <<<",
			   woke, (unsigned) xtensa_get_ccount());
	}
}

/*
 * 周期通知ハンドラ（tick契機・非タスクコンテキスト＝割込みスタック上）。
 *  - deep_sumで割込みハンドラ実行中（OS呼び出しチェーンの最深部）の
 *    ウィンドウオーバフロー/アンダーフローを誘発し、結果を検査（受入4-A）。
 *  - 数tickごとに iwup_tsk(TASK_HIGH) でプリエンプションを起こす。
 */
void
tick_cyclic_handler(intptr_t exinf)
{
	static unsigned n = 0;
	static unsigned cyc_errors = 0;
	volatile int depth = 30;   /* 定数畳み込み防止・多重オーバフロー強制 */

	n++;
	if (deep_sum(depth) != 465) {   /* 1+..+30 = 465 */
		cyc_errors++;
	}

	/* 3tickごとに高優先度タスクを起床（割込み契機のプリエンプト） */
	if ((n % 3U) == 0U) {
		syslog(LOG_NOTICE, "    [tick #%u iwup_tsk(HIGH), cyc_errors=%u (expect 0)]",
			   n, cyc_errors);
		iwup_tsk(TASK_HIGH);
	}
}
