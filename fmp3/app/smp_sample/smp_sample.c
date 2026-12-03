/*
 *  smp_sample：ESP32-S3デュアルコア（SMP）クロスコアIPI検証
 *  （非公開作業記録/20260706-smp/）
 *
 *  検証内容：
 *   - TASK_PRC1（コア0）が dly_tsk で待機（per-core tick=PRC1）した後、
 *     PRC2に固定した高優先度 TASK_WORKER2 を act_tsk で起こす。
 *   - TASK_WORKER2 はPRC2で busy 実行中の TASK_PRC2_BUSY を横取り（cross-core
 *     IPIによる遅延ディスパッチ）して動作する → コア間スケジューリングの確認。
 *   - get_pid で各タスクが動いたコアを表示。
 */
#include "kernel.h"
#include "t_syslog.h"
#include "syssvc/syslog.h"
#include "target_timer.h"
#include "kernel_cfg.h"
#include "smp_sample.h"

static void
busy_wait(uint32_t cycles)
{
	uint32_t t0 = xtensa_get_ccount();
	while ((xtensa_get_ccount() - t0) < cycles) {
	}
}

void
task_prc1(intptr_t exinf)
{
	ID pid;
	unsigned n = 0;
	(void) get_pid(&pid);
	syslog(LOG_NOTICE, "TASK_PRC1 START on PRC%d", pid);
	while (1) {
		n++;
		(void) get_pid(&pid);
		syslog(LOG_NOTICE, "[PRC%d] round %u: act_tsk(WORKER on PRC2) then dly_tsk", pid, n);
		(void) act_tsk(TASK_WORKER2);	/* PRC2固定タスク→request_dispatch_prc(PRC2)→IPI */
		(void) dly_tsk(500000);			/* 0.5s待機（PRC1のtickが必要） */
		if (n >= 5) {
			syslog(LOG_NOTICE, "*** SMP cross-core IPI test DONE (5 rounds) ***");
			(void) ext_tsk();
		}
	}
}

void
task_prc2_busy(intptr_t exinf)
{
	ID pid;
	unsigned n = 0;
	(void) get_pid(&pid);
	syslog(LOG_NOTICE, "TASK_PRC2_BUSY START on PRC%d (low prio, busy loop)", pid);
	while (1) {
		busy_wait(40000000U);
		(void) get_pid(&pid);
		syslog(LOG_NOTICE, "  [PRC%d] busy alive %u", pid, ++n);
	}
}

void
task_worker2(intptr_t exinf)
{
	ID pid;
	(void) get_pid(&pid);
	syslog(LOG_NOTICE, ">>> WORKER (high prio) preempted BUSY, ran on PRC%d via cross-core <<<", pid);
	(void) ext_tsk();
}
