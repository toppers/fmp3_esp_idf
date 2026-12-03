/*
 *  ESP32-C3 FMP3 移植 / 段3 Task 1: USJ 1 文字落ち計測用アプリ
 *
 *  出典: fmp3/target/esp32c3_gcc/app/fmp_app/fmp_app.c の複製。差分は
 *  tick 本文で esp32c3_usj_cnt[6]（HAL 側 ESP32C3_USJ_PROBE カウンタ）を
 *  毎 tick 出す 1 行を追加したことのみ
 *  （.superpowers/sdd/PLAN-stage3-impl/task-1-brief.md Step 1、
 *  controller ルーリングで isr_sndfail=cnt[4] を追加。段4 fix wave 1 (G) で
 *  poll_rearm=cnt[5] を追加）。
 *
 *  esp32c3_usj_cnt は fmp3/target/esp32c3_gcc/esp32c3_usbjtag_hal.c が
 *  ESP32C3_USJ_PROBE 定義時にのみ実体を持つ（本アプリは
 *  -DA1_C3_USJ_PROBE=ON と組で使うことを前提とする）。
 */
#include "usj_probe.h"
#include <sil.h>
#include "esp32c3.h"

/*
 *  ★このアプリは現状ビルドできない（意図的に fail-closed）。
 *  前提の計器 esp32c3_usj_cnt[] は C3 の esp32c3_usbjtag_hal.c にまだ無く
 *  （出典 asp3 とバイト同一のまま）、A1_C3_USJ_PROBE という option も
 *  cmake/a1_c3_stage1.cmake に無い。C6 の段3 Task 1 で作った計器を C3 へ
 *  移すときに、HAL のカウンタ・option・本アプリを 3 点セットで揃えること。
 *  足場として残してあるだけなので、黙って通さず #error で止める。
 */
#ifndef ESP32C3_USJ_PROBE
#error "usj_probe requires the USJ counters in esp32c3_usbjtag_hal.c and -DA1_C3_USJ_PROBE=ON (neither exists yet)"
#endif

extern volatile uint32_t	esp32c3_usj_cnt[6];

void
tick_task(EXINF exinf)
{
	int_t   n = 0;
	ID      prcid;
	uint32_t sysclk_conf, cpu_freq_conf;

	(void) get_pid(&prcid);

	/*
	 *  クロック設定の読出し（書換えは行わない。fmp_app.c と同一）。
	 *  ★C3 にクロック制御の PCR は無い（SYSTEM ベース）。fmp_app.c 参照。
	 */
	sysclk_conf   = sil_rew_mem((const uint32_t *) ESP32C3_SYSTEM_SYSCLK_CONF);
	cpu_freq_conf = sil_rew_mem((const uint32_t *) ESP32C3_SYSTEM_CPU_PER_CONF);
	syslog(LOG_NOTICE, "clk sysclk_conf=0x%08x cpu_per_conf=0x%08x",
	       (uint_t) sysclk_conf, (uint_t) cpu_freq_conf);

	syslog(LOG_NOTICE, "fmp_app: task started on prc%d (exinf=%d)",
	       (int_t) prcid, (int_t) exinf);
	while (true) {
		(void) get_pid(&prcid);
		syslog(LOG_NOTICE, "tick prc%d #%d", (int_t) prcid, n);
		syslog(LOG_NOTICE,
		       "usj cnt in_empty=%u notwritable=%u stale=%u sndfail=%u isr_sndfail=%u poll_rearm=%u",
		       (uint_t) esp32c3_usj_cnt[0], (uint_t) esp32c3_usj_cnt[1],
		       (uint_t) esp32c3_usj_cnt[2], (uint_t) esp32c3_usj_cnt[3],
		       (uint_t) esp32c3_usj_cnt[4], (uint_t) esp32c3_usj_cnt[5]);
		n++;
		dly_tsk(TICK_PERIOD);
	}
}
