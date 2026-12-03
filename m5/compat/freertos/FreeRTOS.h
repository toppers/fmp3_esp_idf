/*
 *  TOPPERS/FMP3 ESP32-S3/LX6 移植 — M5ライブラリ用 FreeRTOS 互換ヘッダ
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  M5GFX/M5Unified が include する FreeRTOS API を，本ポート既存の esp_shim_*
 *  へ写像する互換ヘッダ（ヘッダオンリー・static inline）。
 *  設計：非公開作業記録/20260710-m5-arduino-idf-mode/design.md §2。
 *
 *  ■なぜ esp/bt/stub/include/freertos/ を再利用しないか（重複回避の判断）
 *    既に BT コントローラ（bt.c）用の FreeRTOS 互換ヘッダが
 *    esp/bt/stub/include/freertos/ に存在するが，そちらは
 *      - 型を <platform/os.h>（Wi-Fi/BT HAL スタブ）に依存し，
 *      - クリティカルセクションを esp_shim_bt_enter/exit_critical（実装は
 *        esp/bt/bt_shim.c＝BT ビルド専用）へ写像する
 *    ため，BT を含まない M5 単体ビルドに BT 依存を持ち込んでしまう。
 *    M5 経路（M0 棚卸し：M5GFX 単体は vTaskDelay のみ使用，mutex/queue は0件）
 *    には BT スピンロックは不要で，クリティカルセクションは design.md §2 の
 *    とおり esp_shim_int_disable/restore（コア0固定規約）へ写像するのが正しい。
 *    そこで M5 用は本ファイル群（自己完結・esp_shim 直写像）を別途用意する。
 *    両者は include パスが排他（BT ビルド or M5 ビルド）なので衝突しない。
 *
 *  ■写像先はすべて既存 esp_shim_*（esp/shim/esp_shim.c）。新プリミティブは
 *    実装しない（＝「重複実装しない」。宣言は esp_shim_public.h に集約）。
 */

#ifndef TOPPERS_M5_FREERTOS_H
#define TOPPERS_M5_FREERTOS_H

#include <stdint.h>
#include <stddef.h>

#include "esp_shim_public.h"		/* esp_shim_* 宣言（single source of truth） */

/*  FreeRTOS 基本型（ESP-IDF/本ポート BT スタブと同一の実体幅に合わせる：
 *  esp/config/esp32/hal_stub_include/platform/os.h と一致）。 */
#ifndef TOPPERS_M5_FREERTOS_TYPES
#define TOPPERS_M5_FREERTOS_TYPES
typedef uint32_t	TickType_t;
typedef uint32_t	UBaseType_t;
typedef int32_t		BaseType_t;
typedef void (*TaskFunction_t)(void *);
#endif /* TOPPERS_M5_FREERTOS_TYPES */

#define pdFALSE		((BaseType_t) 0)
#define pdTRUE		((BaseType_t) 1)
#define pdPASS		((BaseType_t) 1)
#define pdFAIL		((BaseType_t) 0)

/*  tick=1ms（esp_shim 側も 1ms 前提。ESP_SHIM_BLOCK_FOREVER と同値） */
#define portMAX_DELAY		((TickType_t) 0xffffffffUL)
#define portTICK_PERIOD_MS	((TickType_t) 1)
#ifndef configTICK_RATE_HZ
#define configTICK_RATE_HZ	1000
#endif
#ifndef pdMS_TO_TICKS
#define pdMS_TO_TICKS(ms)	((TickType_t)(ms))	/* tick=1ms */
#endif

/*  コア数（ESP32-S3 デュアルコア。M5 は原則コア0固定＝SHIM_LOCK 規約） */
#ifndef portNUM_PROCESSORS
#define portNUM_PROCESSORS	2
#endif
#ifndef configNUM_CORES
#define configNUM_CORES		portNUM_PROCESSORS
#endif

/*
 *  クリティカルセクション（design.md §2／B-3 修正 2026-07-21）：
 *
 *  ■修正前の欠陥（B-3）
 *    退避状態を mux に持つ実装だった：
 *      enter: mux->saved = esp_shim_int_disable();
 *      exit : esp_shim_int_restore(mux->saved);
 *    同一 mux でネストすると **内側 enter が saved を「割込み禁止状態」で
 *    上書き**するため，**外側 exit が禁止状態を復元し割込みが二度と開かない**。
 *    M5Unified は FreeRTOS のクリティカルセクションを使うため，実体を
 *    供給した瞬間にこの欠陥が有効化される。
 *    ※`非公開作業記録/20260721-branch-review-m5-stage1/README.md` Part B の B-3 は
 *      「内側 exit が復元しない」と書いているが逆である
 *      （`非公開作業記録/20260720-m5-core-cores3-libs/1-11-followup-notes.md` で訂正済み）。
 *
 *  ■修正後
 *    退避状態は **ネストカウンタ付きの大域**（m5/compat/esp_shim_m5_ext.c）で
 *    持ち，最外の enter でのみ退避・最外の exit でのみ復元する。
 *    mux は無視する（＝異なる mux をまたぐネストも正しく動く）。
 *    設計根拠・loc_cpu/unl_cpu を使わない理由は同ファイルの詳細コメント参照。
 *    1コア（TNUM_PRCID<2，golden 10 構成すべて）ではコア間排他は「M5 タスクは
 *      コア0固定」規約で担保する（本写像は割込み禁止のみでコア間ロックは
 *      しない）。規約が破れた場合は esp_shim_m5_crit_viol_core に記録され，
 *      テストが検出する。
 *    2コア（TNUM_PRCID>=2）では 2026-08-08 に per-core 実装へ切り替えた
 *      （esp_shim_xcore_crit.h・詳細は esp_shim_m5_ext.c）。これで直ったのは
 *      「割込み禁止状態の退避・復元がコアをまたいで破損する」ことだけ——
 *      mux は渡さない（NULL）ため**コア間の相互排他は依然として「M5
 *      タスクはコア0固定」規約に依存したまま**である。規約が破れる条件・
 *      検出できないことの注意は esp_shim_m5_ext.c 冒頭コメント参照。
 *      esp_shim_m5_crit_viol_core は 1コア専用分岐にのみ存在する
 *      （2コア分岐に対称な検出カウンタは無い）。
 *    区間内でブロッキング API を呼ばないこと（本ポートの E_CTX 特性）。
 *
 *  ■検証
 *    m5/compat/test/crit_nest_test.c が positive/negative control 込みで
 *    実証する（QEMU: m5/app/m5_cores3_eval/qemu/run.sh）。
 */
#ifdef __cplusplus
extern "C" {
#endif
extern void esp_shim_m5_enter_critical(void);
extern void esp_shim_m5_exit_critical(void);
extern uint32_t esp_shim_m5_read_ps(void);
extern volatile uint32_t esp_shim_m5_crit_nest;
extern volatile uint32_t esp_shim_m5_crit_viol_core;
extern volatile uint32_t esp_shim_m5_crit_viol_under;
#ifdef __cplusplus
}
#endif

/*  portMUX_TYPE は **ダミー**（実体はネストカウンタ側。mux は無視される）。 */
typedef struct {
	uint32_t	dummy;		/* 未使用（退避状態は大域ネストカウンタが持つ） */
} portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED	{ 0U }
/*  IDF は「宣言済みの mux を後から初期化する」関数形マクロも使う
 *  （`esp_hw_support/esp_clock_output.c` 等）。本互換層では portMUX_TYPE は
 *  ダミーなので**中身を潰すだけ**でよい。これが無いと暗黙関数呼出しになり
 *  `undefined reference to portMUX_INITIALIZE` でリンクが落ちる
 *  （LX6 の libi2s.a を作ったときに実際に踏んだ・2026-08-13・BL-B-2）。 */
#define portMUX_INITIALIZE(mux)		do { (mux)->dummy = 0U; } while (0)

static inline void
vPortEnterCritical(portMUX_TYPE *mux)
{
	(void) mux;
	esp_shim_m5_enter_critical();
}
static inline void
vPortExitCritical(portMUX_TYPE *mux)
{
	(void) mux;
	esp_shim_m5_exit_critical();
}

#define taskENTER_CRITICAL(mux)			vPortEnterCritical(mux)
#define taskEXIT_CRITICAL(mux)			vPortExitCritical(mux)
#define taskENTER_CRITICAL_ISR(mux)		vPortEnterCritical(mux)
#define taskEXIT_CRITICAL_ISR(mux)		vPortExitCritical(mux)
#define portENTER_CRITICAL(mux)			vPortEnterCritical(mux)
#define portEXIT_CRITICAL(mux)			vPortExitCritical(mux)

/*  ISR 文脈からの明示 yield は不要（ASP3 は割込み出口で自動再スケジュール）。 */
#define portYIELD_FROM_ISR(...)			((void) 0)


/*  `portENTER_CRITICAL_SAFE` / `portEXIT_CRITICAL_SAFE`
 *  **ここにも置く理由**: `portmacro.h` にも同じ定義があるが、
 *  **本ヘッダは `portmacro.h` を include していない**。ESP-IDF の `gdma.c` は
 *  `FreeRTOS.h` しか include しないので、そちらだけに置くと**届かない**
 *  （実測: `undefined reference to portENTER_CRITICAL_SAFE`）。
 *  `#ifndef` で守ってあるので二重定義にはならない。
 *
 *  2026-07-27（レビュー m5-2）：`loc_cpu()`/`unl_cpu()` 直写像を廃止した。
 *    旧定義:
 *      #define portENTER_CRITICAL_SAFE(mux)  do { (void)(mux); loc_cpu(); } while (0)
 *      #define portEXIT_CRITICAL_SAFE(mux)   do { (void)(mux); unl_cpu(); } while (0)
 *
 *    【欠陥（実測で確認した本体）：ネスト安全でない／呼び手の状態を壊す】
 *      `unl_cpu()`（fmp3/fmp3_core/kernel/sys_manage.c:565-580）は
 *        if (sense_lock() && p_locspn == NULL) unlock_cpu();
 *      であり、**ネスト深さを持たない**。`unlock_cpu()`
 *      （fmp3/arch/xtensa_gcc/common/core_kernel_impl.h:284-302）は
 *      `rsil 0` で PS.INTLEVEL を**無条件に 0 へ落とす**（＝退避値の復元では
 *      ない）。対する `loc_cpu()`（同 sys_manage.c:536-549）は
 *      「既にロック中なら何もしない」。したがって
 *          ENTER(a)  → rsil 15
 *            ENTER(b) → sense_lock() が真なので **no-op**
 *            EXIT(b)  → rsil 0  **外側 a の区間ごとロックが解ける**
 *            …以降 a の区間は無防備
 *          EXIT(a)   → sense_lock() が偽なので no-op
 *      となる。同じ理由で、**呼び手が既に CPU ロック中だった場合も
 *      EXIT がそれを解いてしまう**。
 *      これは B-3（2026-07-21・本ファイル上部のコメント参照）で一度直した
 *      のとまったく同じ欠陥型の**再導入**である。ネストする呼び手は実在する
 *      （`spi_bus_lock.c` の `acquire_core`/`acquire_end_core` は SAFE 区間を
 *      持ち、その外側で `spi_master.c` が ISR 用マクロ区間を張る）。
 *
 *    【レビュー m5-2 の「ISR 文脈では loc_cpu が E_CTX を返し排他ゼロ」は
 *      本ポートでは**成り立たない**（2026-07-27 実測・訂正）】
 *      この版の `loc_cpu()`/`unl_cpu()` に文脈チェック（CHECK_TSKCTX_UNL）は
 *      **無い**（上記行番号の実体を参照）。さらに本ポートは割込みハンドラ本体を
 *      **INTLEVEL=0** で走らせる（core_support.S:330 `rsil a2,0`、擬似 call4 の
 *      PS_START_TASK、L3 も :902-909 で同じ）ため、ISR 内では `sense_lock()` は
 *      偽になり `lock_cpu()` は**実際に実行される**。よって「ISR で無排他」では
 *      なかった。ただし上のネスト欠陥は ISR 経路にもそのまま効くので、
 *      差し替えの必要性は変わらない。
 *
 *    【修正】4 マクロとも上の `vPortEnterCritical`/`vPortExitCritical` と
 *      **同じ実体**（`esp_shim_m5_enter_critical`/`_exit_critical`、
 *      m5/compat/esp_shim_m5_ext.c）へ写像する。こちらは
 *        ・大域ネストカウンタで**最外だけ**退避／復元する（ネスト欠陥に対処）
 *        ・復元は `wsr.ps` で**退避した PS を丸ごと戻す**（`rsil 0` で潰さない
 *          ＝呼び手が持っていた INTLEVEL を壊さない）
 *        ・`rsil`／`wsr.ps`／`rsr.prid` のみで、カーネルサービスコールを一切
 *          経由しない（ISR 文脈・CPU 例外文脈でも同じ効き目）
 *      1コア（TNUM_PRCID<2）ではコア間排他はしない（「M5 はコア0固定」規約で
 *        担保し、破れたら `esp_shim_m5_crit_viol_core` に記録される）。
 *      2コア（TNUM_PRCID>=2）は 2026-08-08 に per-core 実装（上の■修正後の
 *        該当節参照）へ切り替え済み——「SMP 化するなら見直すこと」という
 *        旧但し書きはもう残作業ではない。 */
#ifndef portENTER_CRITICAL_SAFE
#define portENTER_CRITICAL_SAFE(mux)	do { (void)(mux); esp_shim_m5_enter_critical(); } while (0)
#define portEXIT_CRITICAL_SAFE(mux)		do { (void)(mux); esp_shim_m5_exit_critical(); } while (0)
#endif

/*
 *  `portENTER_CRITICAL_ISR` / `portEXIT_CRITICAL_ISR` も**ここに置く**（2026-07-26）。
 *  `spi_master.c` は `portmacro.h` を直接 include せず `FreeRTOS.h` だけを include する
 *  ——gdma.c で同じことが起きた（`portENTER_CRITICAL_SAFE` を両方に置いた前例）。
 *  **「片方に置けば足りる」は成り立たない。**
 *  2026-07-27（m5-2）: 写像先は上と同じ（`loc_cpu`/`unl_cpu` からの差し替え理由は
 *    直前のコメント参照）。ISR から呼ぶ実在の経路は
 *    `spi_master.c:939 spi_post_sct_trans`（`SPI_MASTER_ISR_ATTR`）。
 */
#ifndef portENTER_CRITICAL_ISR
#define portENTER_CRITICAL_ISR(mux)   do { (void)(mux); esp_shim_m5_enter_critical(); } while (0)
#endif
#ifndef portEXIT_CRITICAL_ISR
#define portEXIT_CRITICAL_ISR(mux)    do { (void)(mux); esp_shim_m5_exit_critical(); } while (0)
#endif

#endif /* TOPPERS_M5_FREERTOS_H */
