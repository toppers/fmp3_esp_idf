/*
 *  ESP32-C6 FMP3 移植 / 段3 Task 1: USJ 1 文字落ち計測用アプリ
 *
 *  出典: fmp3/target/m5nanoc6_gcc/app/fmp_app/fmp_app.c の複製。差分は
 *  tick 本文で esp32c6_usj_cnt[6]（HAL 側 ESP32C6_USJ_PROBE カウンタ）を
 *  毎 tick 出す 1 行を追加したことのみ
 *  （.superpowers/sdd/PLAN-stage3-impl/task-1-brief.md Step 1、
 *  controller ルーリングで isr_sndfail=cnt[4] を追加。段4 fix wave 1 (G) で
 *  poll_rearm=cnt[5] を追加）。
 *
 *  esp32c6_usj_cnt は fmp3/target/m5nanoc6_gcc/esp32c6_usbjtag_hal.c が
 *  ESP32C6_USJ_PROBE 定義時にのみ実体を持つ（本アプリは
 *  -DA1_C6_USJ_PROBE=ON と組で使うことを前提とする）。
 */
#include "usj_probe.h"
#include <sil.h>
#include "esp32c6.h"

#ifndef ESP32C6_USJ_PROBE
#error "usj_probe requires -DA1_C6_USJ_PROBE=ON"
#endif

extern volatile uint32_t	esp32c6_usj_cnt[6];

void
tick_task(EXINF exinf)
{
	int_t   n = 0;
	ID      prcid;
	uint32_t sysclk_conf, cpu_freq_conf;

	(void) get_pid(&prcid);

	/*
	 *  PCR 読出し（D1 の証拠。書換えは行わない。fmp_app.c と同一）。
	 */
	sysclk_conf   = sil_rew_mem((const uint32_t *) ESP32C6_PCR_SYSCLK_CONF);
	cpu_freq_conf = sil_rew_mem((const uint32_t *) ESP32C6_PCR_CPU_FREQ_CONF);
	syslog(LOG_NOTICE, "pcr sysclk_conf=0x%08x cpu_freq_conf=0x%08x",
	       (uint_t) sysclk_conf, (uint_t) cpu_freq_conf);

	syslog(LOG_NOTICE, "fmp_app: task started on prc%d (exinf=%d)",
	       (int_t) prcid, (int_t) exinf);
	while (true) {
		(void) get_pid(&prcid);
		syslog(LOG_NOTICE, "tick prc%d #%d", (int_t) prcid, n);
		syslog(LOG_NOTICE,
		       "usj cnt in_empty=%u notwritable=%u stale=%u sndfail=%u isr_sndfail=%u poll_rearm=%u",
		       (uint_t) esp32c6_usj_cnt[0], (uint_t) esp32c6_usj_cnt[1],
		       (uint_t) esp32c6_usj_cnt[2], (uint_t) esp32c6_usj_cnt[3],
		       (uint_t) esp32c6_usj_cnt[4], (uint_t) esp32c6_usj_cnt[5]);
		n++;
		dly_tsk(TICK_PERIOD);
	}
}
