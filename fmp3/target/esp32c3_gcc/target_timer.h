/*
 *  TOPPERS/FMP Kernel
 *      Toyohashi Open Platform for Embedded Real-Time Systems/
 *      Flexible MultiProcessor Kernel
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  タイマドライバのターゲット依存部（ESP32-C3 esp-hal LL層版）
 *
 *  asp3_core の target/esp32c3_gcc/target_timer.h（レジスタ直叩き版）
 *  のSYSTIMERアクセスを，esp-hal-3rdparty の LL 層
 *  （hal/systimer_ll.h＝static inline・RTOS非依存）で置き換えたもの
 *  （Phase B-1：esp-hal統合の実証）：
 *    - HRTCNT（μs）はカウント値の1/16（16MHz固定）．
 *    - 割込みの強制（過去時刻設定時のペンディング・raise_event）は，
 *      同じCPU割込み線に多重マップしたFROM_CPU_0ソースで行う（ASP3
 *      固有の機構のためLL化せずレジスタ直書きのまま）．
 *  SYSTIMERデバイス構造体インスタンスは esp-hal の
 *  esp32c3.peripherals.ld（リンカスクリプトからINCLUDE）が提供する．
 */

#ifndef TOPPERS_TARGET_TIMER_H
#define TOPPERS_TARGET_TIMER_H

#include <sil.h>
#include "esp32c3.h"

/*
 *  タイマ割込みハンドラ登録のための定数
 *  （SYSTIMER_TARGET0とFROM_CPU_0の両ソースをCPU割込み線16に多重マップ（線1〜15はWi-Fi blob用に開放））
 */
#define INTNO_TIMER  16                           /* 割込み番号 */
#define INHNO_TIMER_PRC1 ((PRC1 << 16) | 16)   /* 割込みハンドラ番号（FMP3: prcid を上位 16 ビットへ） */
#define INTPRI_TIMER (TMAX_INTPRI - 1)            /* 割込み優先度 */
#define INTATR_TIMER TA_NULL                      /* 割込み属性 */

#ifndef TOPPERS_MACRO_ONLY

#include "hal/systimer_ll.h"

/*
 *  TOPPERS の assert() を復旧する（C3 固有・2026-09-23 実測）
 *
 *  C3 の hal/systimer_ll.h だけが soc/system_struct.h を引き（C6 は
 *  soc/pcr_struct.h）、その先が soc/soc.h -> esp_assert.h -> newlib の
 *  <assert.h> へ繋がる。newlib の <assert.h> は**マクロガードを持たず
 *  毎回 assert を #undef して定義し直す**ので、後から include した側が
 *  勝つ。本ヘッダは time_event.h 経由でカーネル全 TU に入るため、
 *  放置するとカーネル全体の assert() が newlib 版へ化け、
 *  __assert_func -> __getreent/_exit… が一斉に未定義参照になって
 *  リンクできない（実測: startup/task/wait/time_event/task_sync/mutex/
 *  interrupt の 7 TU が __assert_func を参照した）。
 *
 *  同じ罠は Xtensa 側でも踏んでおり、そちらの対処は「libc のヘッダを
 *  共通ヘッダへ持ち込まない」（arch/xtensa_gcc/common/core_kernel_impl.h
 *  の TSKCTXB_REENT_DWORDS 付近のコメント）。ここでは ESP-IDF の LL 層を
 *  inline で使うために持ち込まざるを得ないので、直後に TOPPERS 版へ
 *  戻す。定義は fmp3_core/include/t_stddef.h:240-246 と同一
 *  （TOPPERS_assert_fail は t_syslog.h、TOPPERS_assert_abort は
 *  target_stddef.h。どちらも本ヘッダの時点で見えている）。
 */
#undef assert
#ifndef NDEBUG
#define assert(exp)		((void)((exp) ? 0 : (TOPPERS_assert_fail(#exp, \
							__FILE__, __LINE__), TOPPERS_assert_abort(), 0)))
#else /* NDEBUG */
#define assert(exp)		((void) 0)
#endif /* NDEBUG */

/*
 *  高分解能タイマの起動処理
 */
extern void target_hrt_initialize(intptr_t exinf);

/*
 *  高分解能タイマの停止処理
 */
extern void target_hrt_terminate(intptr_t exinf);

/*
 *  SYSTIMERの52bitカウンタの読出し（unit0．スナップショット方式）
 */
Inline uint64_t
esp32c3_systimer_read(void)
{
	uint32_t hi, lo;

	systimer_ll_counter_snapshot(&SYSTIMER, 0U);
	while (!systimer_ll_is_counter_value_valid(&SYSTIMER, 0U)) ;
	hi = systimer_ll_get_counter_value_high(&SYSTIMER, 0U);
	lo = systimer_ll_get_counter_value_low(&SYSTIMER, 0U);
	return(((uint64_t)hi << 32) | (uint64_t)lo);
}

/*
 *  高分解能タイマの現在のカウント値の読出し（μs単位・下位32bit）
 */
Inline HRTCNT
target_hrt_get_current(void)
{
	return((HRTCNT)(esp32c3_systimer_read()
					/ ESP32C3_SYSTIMER_TICKS_PER_US));
}

/*
 *  タイマ割込みの強制（FROM_CPU_0ソースのアサート．levelソースの
 *  ため，タイマ割込みハンドラでクリア（0書込み）するまで保持される）
 */
Inline void
target_timer_force_int(void)
{
	sil_wrw_mem((void *)ESP32C3_SYSTEM_CPU_INTR_FROM_CPU_0, 1U);
}

/*
 *  高分解能タイマへの割込みタイミングの設定
 *
 *  高分解能タイマを，hrtcntで指定した値カウントアップしたら割込みを発
 *  生させるように設定する．
 */
Inline void
target_hrt_set_event(ID prcid, HRTCNT hrtcnt)
{
	(void) prcid;

	uint64_t	current = esp32c3_systimer_read();
	uint64_t	target = current
					+ (uint64_t)hrtcnt * ESP32C3_SYSTIMER_TICKS_PER_US;

	/*
	 *  target0コンパレータへ比較値を設定する
	 *
	 *  ★「no time event」氾濫の根治（C6実施04の統一移植）：oneshotアラームは
	 *  発火後もWORK_ENが残り，comparator targetが過去になるとlevel再ラッチ
	 *  してスプリアス再発火を繰り返す（handler→signal_time→time event無し→
	 *  syslog氾濫）．再arm毎にdisable→set→apply→enableの«クリーン再arm»で
	 *  古いlevel-latchをクリアしてから未来targetを武装する．
	 */
	systimer_ll_enable_alarm(&SYSTIMER, 0U, false);
	systimer_ll_set_alarm_target(&SYSTIMER, 0U, target);
	systimer_ll_apply_alarm_value(&SYSTIMER, 0U);
	systimer_ll_enable_alarm(&SYSTIMER, 0U, true);

	/*
	 *  設定完了時点で比較値を過ぎていたら割込みを強制する
	 *  （oneshotのコンパレータは過去時刻に対して発火しないため）
	 */
	if (esp32c3_systimer_read() >= target) {
		target_timer_force_int();
	}
}

/*
 *  高分解能タイマ割込みの要求
 */
Inline void
target_hrt_raise_event(ID prcid)
{
	(void) prcid;

	target_timer_force_int();
}

/*
 *  高分解能タイマ割込み要求のクリア
 */
Inline void
target_hrt_clear_event(ID prcid)
{
	(void) prcid;

	systimer_ll_enable_alarm(&SYSTIMER, 0U, false);
	systimer_ll_clear_alarm_int(&SYSTIMER, 0U);
	/*  ★C6 は INTPRI ベースだが C3 は SYSTEM ベース。C6 の差分をそのまま
	 *  当てると存在しない名前（ESP32C3_INTPRI_...）になる。  */
	sil_wrw_mem((void *)ESP32C3_SYSTEM_CPU_INTR_FROM_CPU_0, 0U);
}

/*
 *  割込みタイミングに指定する最大値
 */
#define HRTCNT_BOUND 4000000002U

/*
 *  高分解能タイマ割込みハンドラ
 */
extern void target_hrt_handler(void);

/*
 *  現在時刻の 64bit 読出し（us）
 *
 *  段4 Task 3（2026-09-14）: esp/shim/esp_shim.c の esp_shim_time_us()
 *  （ESP-IDF の esp_timer_get_time() 相当＝単調増加する 64bit マイクロ秒）が
 *  呼ぶ（diag_recorder.c は本マクロを呼ばない: MIE=0 の下で 32bit の
 *  esp32c3_systimer_read() を使う。2026-09-15 訂正）。S3/LX6 は CCOUNT の 32bit ラップを
 *  64bit 累積器で補う実装だが、C6 の SYSTIMER は 52bit・16MHz のフリーラン
 *  カウンタなので us へ割るだけでよい（2^52 / 16MHz = 8.9 年でラップ）。
 *
 *  実体は target_hrt64.c（esp32c3_systimer_read64()）。上の
 *  esp32c3_systimer_read() は hi -> lo を 1 回ずつ読むだけで、カーネル内の
 *  呼び手（CPU ロック下）では十分だが、本マクロの呼び手はタスク文脈・Wi-Fi ISR
 *  からで、hi と lo の間で割り込まれて別の snapshot が挟まると lo のラップ
 *  （268 秒ごと）を跨いで 2^32 ずれた値になる。esp32c3_systimer_read64() は
 *  esp-idf hal/systimer_hal.c の systimer_hal_get_counter_value() と同じ
 *  lo -> hi -> lo の再読ループで整合を取る（Task 3 minor round）。
 *
 *  マクロ + 別 TU にしてある理由: 本ヘッダはカーネル全 TU に入り、Inline 関数を
 *  1 つ足すと未使用でも GCC の関数番号（.LFBnnn）がずれて ELF の sha256 が変わる
 *  （C6 seam は app_desc に ELF の sha256 を入れるので hello の app_xip.bin まで
 *  変わる。Task 3 で実測）。ただし hello は preset golden ではないので、この理由は
 *  「変えない方が比較が楽」という緩いもの（soft）であり、必要なら Inline 関数に
 *  戻してよい。target_hrt64.c は cmake の A1_C6_WIFI ブロックだけがリンクする。
 */
extern int64_t esp32c3_systimer_read64_us(void);
#define target_hrt_get_current64()	esp32c3_systimer_read64_us()

#endif /* TOPPERS_MACRO_ONLY */

#endif /* TOPPERS_TARGET_TIMER_H */
