/*
 *  ESP32-C5 FMP3 移植 / 段3 Task 1: USJ 1 文字落ち計測用アプリ
 *
 *  出典: fmp3/target/m5nanoc6_gcc/app/usj_probe/usj_probe.c（C6 段3 Task 1）の
 *  写し。C5 名（esp32c5_usj_cnt / ESP32C5_USJ_PROBE / ESP32C5_PCR_*）に置換した
 *  だけで構造は同一。C5 では段2 で C6 の 3 修正入り hal ドライバを写してある
 *  ので、本アプリは「drop が出るか」の計測のみに使う（S3-3。0 なら修正不要）。
 *
 *  fmp_app.c との差分は tick 本文で esp32c5_usj_cnt[6]（HAL 側 ESP32C5_USJ_PROBE
 *  カウンタ）を毎 tick 出す 1 行のみ。tick 行は C6 版と同じ "tick prc1 #n"
 *  （fmp_app の hrt=/delta= を付けない。位置合わせ式の drop 検出器
 *  usj_drop_count.py が期待する固定文字列に揃えるため）。
 *
 *  esp32c5_usj_cnt は fmp3/target/m5stampc5_gcc/esp32c5_usbjtag_hal.c が
 *  ESP32C5_USJ_PROBE 定義時にのみ実体を持つ（-DA1_C5_USJ_PROBE=ON と組で使う）。
 */
#include "usj_probe.h"
#include <sil.h>
#include "esp32c5.h"

#ifndef ESP32C5_USJ_PROBE
#error "usj_probe requires -DA1_C5_USJ_PROBE=ON"
#endif

extern volatile uint32_t	esp32c5_usj_cnt[6];

void
tick_task(EXINF exinf)
{
	int_t   n = 0;
	ID      prcid;
	uint32_t sysclk_conf, cpu_freq_conf;

	(void) get_pid(&prcid);

	/*
	 *  PCR 読出し（書換えは行わない。fmp_app.c と同一）。
	 */
	sysclk_conf   = sil_rew_mem((const uint32_t *) ESP32C5_PCR_SYSCLK_CONF);
	cpu_freq_conf = sil_rew_mem((const uint32_t *) ESP32C5_PCR_CPU_FREQ_CONF);
	syslog(LOG_NOTICE, "pcr sysclk_conf=0x%08x cpu_freq_conf=0x%08x",
	       (uint_t) sysclk_conf, (uint_t) cpu_freq_conf);

	syslog(LOG_NOTICE, "fmp_app: task started on prc%d (exinf=%d)",
	       (int_t) prcid, (int_t) exinf);
	while (true) {
		(void) get_pid(&prcid);
		syslog(LOG_NOTICE, "tick prc%d #%d", (int_t) prcid, n);
		/*
		 *  syslog は書式文字列を含めて TNUM_LOGPAR=6 個の LOGPAR しか運べない
		 *  （t_syslog.h、tt_syslog が logpar[0] に書式を置く）ので、引数は 5 個
		 *  まで。C6 版 usj_probe.c の 6 引数（poll_rearm）は実機で "poll_rearm=%u"
		 *  と書式のまま印字される（C5 の 1 回目の採取で確認、
		 *  stage3/logs/task1/usj-flash1-v0.log）。C6 側は不変ディレクトリなので
		 *  直さず、C5 では 2 行に分ける。1 行目は C6 段3 の usj_drop_count.py と
		 *  同じ 5 カウンタ、2 行目に poll_rearm。
		 */
		syslog(LOG_NOTICE,
		       "usj cnt in_empty=%u notwritable=%u stale=%u sndfail=%u isr_sndfail=%u",
		       (uint_t) esp32c5_usj_cnt[0], (uint_t) esp32c5_usj_cnt[1],
		       (uint_t) esp32c5_usj_cnt[2], (uint_t) esp32c5_usj_cnt[3],
		       (uint_t) esp32c5_usj_cnt[4]);
		syslog(LOG_NOTICE, "usj poll_rearm=%u", (uint_t) esp32c5_usj_cnt[5]);
		n++;
		dly_tsk(TICK_PERIOD);
	}
}
