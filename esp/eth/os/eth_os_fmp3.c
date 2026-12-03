/*
 *  ESP32-P4 Unit PoE-P4 Ethernet 対応 - esp_eth OS シム FMP3 実装（本体）
 *
 *  esp_eth（IDF v5.5、無改変流用）が要求する FreeRTOS / esp_timer /
 *  esp_pm / esp_intr_alloc の各 API を、FMP3 プリミティブ（静的プール払い出し）
 *  へ橋渡しする。切り分け（実測ベース）は eth_os/mapping.md、設計背景は
 *  docs/unit_poe_p4_ethernet_plan.md §4 を参照。
 *
 *  【本 TU の独立性（重要）】本ファイルは IDF ヘッダを一切 include しない。
 *  esp_eth 側との接点である IDF 由来の型（esp_err_t / intr_handle_t /
 *  esp_timer_handle_t 等）は、下記で ABI 互換のローカルミラーとして最小定義
 *  する（C は名前マングルしないため、実シンボル名とポインタ/整数のサイズが
 *  合っていればリンク時に esp_eth 側の実 IDF ヘッダ視点と ABI 整合する）。
 *  これにより本ファイルは wifi_p4_module/os_adapter/fmp3_crit_wrap.c と同様、
 *  標準の FMP3 configure.rb/make 経路（IDF include パス不要）でそのまま
 *  コンパイルできる。esp_eth 本体（libeth.a）だけが実 IDF ヘッダを要する。
 *
 *  【分類A（--wrap 必須）】real FreeRTOS/esp_hw_support 実体が既にリンク済みで
 *  IDF 自身の起動シーケンスからも使われるため、単純な強シンボル提供では多重
 *  定義になる。--wrap で real を __real_* として温存しつつ横取りし、グローバル
 *  フラグ g_fmp3_active で分岐する（mapping.md §3）:
 *    未設定（IDF 起動中・real スケジューラ動作中）: __real_* へデリゲート。
 *    設定済み（toppers_start 到達後・FMP3 が CPU 掌握）: FMP3 実装を実行。
 *  対象: xTaskCreatePinnedToCore / xQueueCreateMutex / xQueueSemaphoreTake /
 *        xQueueGenericSend / vQueueDelete / vTaskDelay / vTaskDelete /
 *        vTaskGenericNotifyGiveFromISR / ulTaskGenericNotifyTake /
 *        esp_intr_alloc / esp_intr_enable / esp_intr_free /
 *        esp_timer_create / esp_timer_start_periodic / esp_timer_stop /
 *        esp_timer_delete（esp_timer_* は最終リンク実測で分類B→Aへ昇格。下記）。
 *
 *  【分類B（通常の強シンボル提供でよい・--wrap 不要）】real 実装が未リンク
 *  （pm_locks.c.obj はプレーンな FMP3 ローダ殻に現れない）のため、我々の実装を
 *  素直に提供する。対象: esp_pm_lock_create/acquire/release/delete。
 *  ※ esp_timer_get_time（別オブジェクト・既リンク・レジスタ直読み）は触らない。
 *  ※ esp_timer_create 等は当初分類B（mapping.md §4）だったが、libeth.a を最終
 *    リンクへ入れると libesp_timer.a が libfmp3.a より前に引き込まれ強シンボル
 *    提供が multiple definition になると実測。--wrap（分類A）へ昇格した。
 *
 *  【g_fmp3_active をどこで立てるか（設計判断・要確認）】mapping.md §5 の
 *  未決事項。ISR からも参照されるため volatile な単純変数とする。立てる箇所は
 *  「FMP3 が CPU を掌握し、かつ esp_eth を使い始める前」であれば十分で、
 *  アプリ初期化（本ファイルの fmp3_eth_os_mark_active() 呼出し）で一度だけ
 *  立てる方式にした（chip_initialize に埋めず、Ethernet を使うアプリだけが
 *  明示的に立てられるようにするため。Ethernet 非使用のビルドでは本シムは
 *  リンクされても g_fmp3_active=false のままで real への素通しに徹し、無害）。
 *  フェーズ1 実機投入時に、esp_eth_driver_install より前に必ず呼ばれることを
 *  確認すること（probe アプリの probe_task 冒頭で呼ぶ想定）。
 */
#include <kernel.h>
#include <t_syslog.h>
#include <stdint.h>
#include <stddef.h>
#include <sil.h>

#include "fmp3_eth_pools.h"

/*  shim freertos の型・マクロ（BaseType_t/TickType_t/各ハンドル/pd*等）。 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"

/*
 *  =====================================================================
 *  IDF 由来型の ABI 互換ローカルミラー（本 TU は IDF ヘッダを include しない）
 *  =====================================================================
 *  値・サイズは実 IDF ヘッダと一致させる（esp_err.h: esp_err_t=int/ESP_OK=0、
 *  esp_intr_types.h: intr_handle_t/intr_handler_t、esp_timer.h/esp_pm.h の
 *  各不透明ハンドル）。esp_eth 側は実 IDF ヘッダでこれらを見るが、リンク時に
 *  合致するのは「シンボル名」と「引数の機械表現」だけなので、ポインタ/整数の
 *  サイズが合っていれば整合する。
 */
typedef int esp_err_t;
#define ESP_OK			0
#define ESP_FAIL		-1
#define ESP_ERR_NO_MEM	0x101

typedef void (*intr_handler_t)(void *arg);
typedef struct intr_handle_data_t *intr_handle_t;

typedef struct esp_timer *esp_timer_handle_t;
typedef struct esp_pm_lock *esp_pm_lock_handle_t;
/*  esp_pm_lock_type_t は enum（int 幅）。値は使わないため int で受ける。 */
typedef int esp_pm_lock_type_t;

/*
 *  esp_timer_create_args_t の先頭2フィールド（callback / arg）だけを読むための
 *  ABI 互換ミラー。実 IDF ヘッダ（esp_timer.h）の定義は
 *    { esp_timer_cb_t callback; void *arg; esp_timer_dispatch_t dispatch_method;
 *      const char *name; bool skip_unhandled_events; }
 *  であり、callback は offset 0・arg は offset sizeof(void*)。本ミラーは先頭2つ
 *  のみ持てば十分（後続フィールドは参照しない）。esp_eth の check_link_timer
 *  生成引数（esp_eth.c: eth_check_link_timer_cb / arg=eth_driver）を取り出す。
 */
typedef void (*esp_timer_cb_t)(void *arg);
typedef struct {
	esp_timer_cb_t	callback;
	void			*arg;
} eth_timer_create_args_mirror_t;

/*
 *  esp_timer_get_time は real 実装（esp_timer_impl_systimer.c.obj、レジスタ直読み・
 *  スケジューラ非依存）をそのまま使う（mapping.md §4 の注意書き。--wrap 対象外）。
 *  FMP3 周期タスクが満了判定に使う現在時刻（マイクロ秒）を得る。
 */
extern int64_t esp_timer_get_time(void);

/*
 *  =====================================================================
 *  g_fmp3_active フラグ
 *  =====================================================================
 */
static volatile bool_t g_fmp3_active = false;

void
fmp3_eth_os_mark_active(void)
{
	g_fmp3_active = true;
}

/*
 *  =====================================================================
 *  EMAC RX タスクのハンドル捕捉（RX ポーラが起こす相手）
 *  =====================================================================
 *  esp_eth（esp_eth_mac_esp.c: emac_esp_alloc_driver_obj）は RX タスクを
 *    xTaskCreatePinnedToCore(emac_esp32_rx_task, "emac_rx", ...)
 *  で生成する（IDF v5.5 実測、name="emac_rx"）。EMAC 割込みが stub のため、
 *  この RX タスクは通知が来ず永久に眠る。そこで __wrap_xTaskCreatePinnedToCore
 *  が name="emac_rx" の生成を捕捉してハンドル（＝プールスロットポインタ）を
 *  保存し、RX ポーラ（fmp3_eth_rxpoll_task）が周期的に notify_give で起こす。
 *
 *  【emac_esp32_rx_task の drain 挙動・実測（IDF v5.5、esp_eth_mac_esp.c 444-492）】
 *    while (1) {
 *      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);   // 1回の通知で起床
 *      do {                                       // ★保留 RX 記述子を全部 drain
 *        buffer = emac_esp_dma_alloc_recv_buf(...);
 *        ... stack_input_info(...); ...
 *        emac_esp_dma_get_remain_frames(&frames_remain, ...);
 *      } while (emac->frames_remain);             // ★残フレームが尽きるまで反復
 *    }
 *  → 1回の起床で「その時点の全保留フレームを drain」する（1フレーム/1通知では
 *    ない）。よって ~2ms 周期で空振り込みで notify_give すれば、DHCP/ping 程度の
 *    レートでは取りこぼさない。RX タスクの空振り起床（受信ゼロ）も
 *    alloc_recv_buf が NULL/0 を返し frames_remain=0 で do-while を即抜けるだけで
 *    無害（許容される）。
 */
static void * volatile g_eth_rx_task_handle = NULL;

/*  pcName が "emac_rx" と一致するか（string.h 非依存の最小比較）。 */
static bool_t
eth_name_is_emac_rx(const char *name)
{
	static const char want[] = "emac_rx";
	int i;

	if (name == NULL) {
		return false;
	}
	for (i = 0; want[i] != '\0'; i++) {
		if (name[i] != want[i]) {
			return false;
		}
	}
	return (name[i] == '\0');
}

/*
 *  =====================================================================
 *  時間単位換算（本モジュール内でここ1箇所に閉じる。lwIP/ble_port と同じ方針）
 *  =====================================================================
 *  shim の pdMS_TO_TICKS は「1 tick = 1 ms」。FMP3 の TMO/RELTIM はマイクロ秒。
 *  portMAX_DELAY(=0xffffffff) は TMO_FEVR(=同値) へ。ticks==0 は TMO_POL(=0)。
 */
static TMO
fmp3_eth_ticks_to_tmo(TickType_t ticks)
{
	uint32_t ms;
	uint32_t max_ms = TMAX_RELTIM / 1000U;

	if (ticks == portMAX_DELAY) {
		return TMO_FEVR;
	}
	ms = (uint32_t) ticks;			/* 1 tick = 1 ms */
	if (ms > max_ms) {
		ms = max_ms;
	}
	return (TMO) (ms * 1000U);
}

/*
 *  =====================================================================
 *  分類A: __real_* 前方宣言（--wrap により real 実装へ解決される）
 *  =====================================================================
 */
extern BaseType_t __real_xTaskCreatePinnedToCore(TaskFunction_t pxTaskCode,
		const char * const pcName, const configSTACK_DEPTH_TYPE usStackDepth,
		void * const pvParameters, UBaseType_t uxPriority,
		TaskHandle_t * const pxCreatedTask, const BaseType_t xCoreID);
extern void __real_vTaskDelay(const TickType_t xTicksToDelay);
extern void __real_vTaskDelete(TaskHandle_t xTaskToDelete);
extern void __real_vTaskGenericNotifyGiveFromISR(TaskHandle_t xTaskToNotify,
		UBaseType_t uxIndexToNotify, BaseType_t *pxHigherPriorityTaskWoken);
extern uint32_t __real_ulTaskGenericNotifyTake(UBaseType_t uxIndexToWaitOn,
		BaseType_t xClearCountOnExit, TickType_t xTicksToWait);
extern QueueHandle_t __real_xQueueCreateMutex(const uint8_t ucQueueType);
extern BaseType_t __real_xQueueSemaphoreTake(QueueHandle_t xQueue, TickType_t xTicksToWait);
extern BaseType_t __real_xQueueGenericSend(QueueHandle_t xQueue,
		const void * const pvItemToQueue, TickType_t xTicksToWait,
		const BaseType_t xCopyPosition);
extern void __real_vQueueDelete(QueueHandle_t xQueue);

extern esp_err_t __real_esp_intr_alloc(int source, int flags, intr_handler_t handler,
		void *arg, intr_handle_t *ret_handle);
extern esp_err_t __real_esp_intr_enable(intr_handle_t handle);
extern esp_err_t __real_esp_intr_free(intr_handle_t handle);

/*
 *  =====================================================================
 *  分類A: タスク（xTaskCreatePinnedToCore / vTaskDelay / vTaskDelete）
 *  =====================================================================
 */
BaseType_t
__wrap_xTaskCreatePinnedToCore(TaskFunction_t pxTaskCode, const char * const pcName,
		const configSTACK_DEPTH_TYPE usStackDepth, void * const pvParameters,
		UBaseType_t uxPriority, TaskHandle_t * const pxCreatedTask,
		const BaseType_t xCoreID)
{
	void *handle;

	if (!g_fmp3_active) {
		return __real_xTaskCreatePinnedToCore(pxTaskCode, pcName, usStackDepth,
				pvParameters, uxPriority, pxCreatedTask, xCoreID);
	}

	/*
	 *  スタックサイズ・優先度・コア固定・名前は静的 CRE_TSK（fmp3_eth_pools.cfg、
	 *  FMP3_ETH_RX_TASK_PRI/STACK・CLS_PRC1）で確定済みのため、esp_eth からの
	 *  引数は使わない。特に uxPriority（FreeRTOS 流・数値大が高優先）を FMP3
	 *  （数値小が高優先）へ機械変換すると tcpip_thread(PRI=9) との優先度逆転を
	 *  招くため、あえて捨てる（plan §8・HANDOFF §31 の必須確認事項）。
	 */
	(void) usStackDepth;
	(void) uxPriority;
	(void) xCoreID;

	handle = fmp3_eth_pool_task_alloc((void (*)(void *)) pxTaskCode, pvParameters);
	if (handle == NULL) {
		return pdFAIL;
	}
	if (pxCreatedTask != NULL) {
		*pxCreatedTask = (TaskHandle_t) handle;
	}
	/*
	 *  EMAC RX タスク（name="emac_rx"）なら、RX ポーラが起こせるように
	 *  ハンドルを保存する。EMAC 割込みが stub の間、このハンドルへ周期的に
	 *  notify_give することで DMA 記述子を drain させる。
	 */
	if (eth_name_is_emac_rx(pcName)) {
		g_eth_rx_task_handle = handle;
	}
	return pdPASS;
}

void
__wrap_vTaskDelay(const TickType_t xTicksToDelay)
{
	RELTIM us;

	if (!g_fmp3_active) {
		__real_vTaskDelay(xTicksToDelay);
		return;
	}

	/* PHY リセット/オートネゴ待ち等のポーリング遅延。tick(=ms)→us。 */
	us = (RELTIM) fmp3_eth_ticks_to_tmo(xTicksToDelay);
	if (us == (RELTIM) TMO_FEVR) {
		/* 永久 delay は意味を成さないので最小遅延に丸める（防御的）。 */
		us = 1000U;
	}
	(void) dly_tsk(us);
}

void
__wrap_vTaskDelete(TaskHandle_t xTaskToDelete)
{
	if (!g_fmp3_active) {
		__real_vTaskDelete(xTaskToDelete);
		return;
	}

	if (xTaskToDelete == NULL) {
		/* FreeRTOS 契約では「自タスク削除」。esp_eth はこの用途で呼ばないが
		 * 防御的に ext_tsk へ。 */
		(void) ext_tsk();
		return;
	}
	/*
	 *  【Major 修正】削除対象が RX タスク（g_eth_rx_task_handle が保持する
	 *  ハンドル）と一致する場合、ここでクリアしておく。emac_esp_free_driver_obj()
	 *  が RX タスクを vTaskDelete で消した後も RX ポーラ
	 *  （fmp3_eth_rxpoll_task）が stale ハンドルへ notify_give し続けるのを
	 *  防ぐ（ポーラ側は NULL ガード済み。fmp3_eth_rxpoll_task 参照）。
	 */
	if ((void *) xTaskToDelete == g_eth_rx_task_handle) {
		g_eth_rx_task_handle = NULL;
	}
	fmp3_eth_pool_task_free((void *) xTaskToDelete);
}

/*
 *  =====================================================================
 *  分類A: タスク通知（ISR→RX タスク起床）
 *  =====================================================================
 */
void
__wrap_vTaskGenericNotifyGiveFromISR(TaskHandle_t xTaskToNotify,
		UBaseType_t uxIndexToNotify, BaseType_t *pxHigherPriorityTaskWoken)
{
	if (!g_fmp3_active) {
		__real_vTaskGenericNotifyGiveFromISR(xTaskToNotify, uxIndexToNotify,
				pxHigherPriorityTaskWoken);
		return;
	}

	(void) uxIndexToNotify;		/* 単一通知インデックスのみ使用 */
	fmp3_eth_pool_task_notify_give((void *) xTaskToNotify);
	if (pxHigherPriorityTaskWoken != NULL) {
		/* FMP3 側でディスパッチは自動。yield 要求は不要（portYIELD_FROM_ISR は
		 * shim で no-op）。 */
		*pxHigherPriorityTaskWoken = pdFALSE;
	}
}

uint32_t
__wrap_ulTaskGenericNotifyTake(UBaseType_t uxIndexToWaitOn,
		BaseType_t xClearCountOnExit, TickType_t xTicksToWait)
{
	ER ercd;

	if (!g_fmp3_active) {
		return __real_ulTaskGenericNotifyTake(uxIndexToWaitOn, xClearCountOnExit,
				xTicksToWait);
	}

	(void) uxIndexToWaitOn;
	/*
	 *  xClearCountOnExit（RX タスクは pdTRUE で呼ぶ）: バイナリセマフォ（max 1）
	 *  を twai_sem で1つ取ると資源数は0に戻るため、受信で0クリアという契約が
	 *  そのまま満たされる（fmp3_eth_pools.cfg の CRE_SEM 参照）。
	 */
	(void) xClearCountOnExit;
	ercd = fmp3_eth_pool_current_task_notify_take(fmp3_eth_ticks_to_tmo(xTicksToWait));
	/* 通知の有無を返す（>0 で「通知あり」。RX タスクは戻り値を待機解除の
	 * 合図としてのみ使う）。 */
	return (ercd == E_OK) ? 1U : 0U;
}

/*
 *  =====================================================================
 *  分類A: ミューテックス（esp_eth の multi_reg_mutex / transmit_mutex）
 *  =====================================================================
 *  ソース上の xSemaphoreCreateMutex/xSemaphoreTake/xSemaphoreGive/
 *  vSemaphoreDelete は shim semphr.h により xQueueCreateMutex/
 *  xQueueSemaphoreTake/xQueueGenericSend/vQueueDelete へ展開される。
 */
QueueHandle_t
__wrap_xQueueCreateMutex(const uint8_t ucQueueType)
{
	if (!g_fmp3_active) {
		return __real_xQueueCreateMutex(ucQueueType);
	}
	(void) ucQueueType;		/* esp_eth は MUTEX 種別のみ生成 */
	/* プール枯渇時は NULL（esp_eth 側が ESP_ERR_NO_MEM で失敗検知）。 */
	return (QueueHandle_t) fmp3_eth_pool_mutex_alloc();
}

BaseType_t
__wrap_xQueueSemaphoreTake(QueueHandle_t xQueue, TickType_t xTicksToWait)
{
	ER ercd;

	if (!g_fmp3_active) {
		return __real_xQueueSemaphoreTake(xQueue, xTicksToWait);
	}
	ercd = fmp3_eth_pool_mutex_lock((void *) xQueue, fmp3_eth_ticks_to_tmo(xTicksToWait));
	return (ercd == E_OK) ? pdTRUE : pdFALSE;
}

BaseType_t
__wrap_xQueueGenericSend(QueueHandle_t xQueue, const void * const pvItemToQueue,
		TickType_t xTicksToWait, const BaseType_t xCopyPosition)
{
	ER ercd;

	if (!g_fmp3_active) {
		return __real_xQueueGenericSend(xQueue, pvItemToQueue, xTicksToWait, xCopyPosition);
	}
	/* esp_eth はミューテックスの give（=unlock）としてのみ使う。 */
	(void) pvItemToQueue;
	(void) xTicksToWait;
	(void) xCopyPosition;
	ercd = fmp3_eth_pool_mutex_unlock((void *) xQueue);
	return (ercd == E_OK) ? pdTRUE : pdFALSE;
}

void
__wrap_vQueueDelete(QueueHandle_t xQueue)
{
	if (!g_fmp3_active) {
		__real_vQueueDelete(xQueue);
		return;
	}
	fmp3_eth_pool_mutex_free((void *) xQueue);
}

/*
 *  =====================================================================
 *  分類A: 割込み（esp_intr_alloc / esp_intr_enable / esp_intr_free）
 *  =====================================================================
 *  【フェーズ2: 実 EMAC 割込みの配線（上級レビュー確定・トランポリン方式）】
 *  esp_eth_driver_install() 実行時に esp_eth_mac_esp.c 内部が
 *    esp_intr_alloc(ETS_ETH_MAC_INTR_SOURCE, ..., emac_isr_default_handler,
 *                   &(emac->hal), &(emac->intr_hdl))
 *  を呼ぶ。emac_isr_default_handler（esp_eth_mac_esp.c 627-659行目、無改変
 *  流用）は既に IDF がテスト済みの実装で、DMA 割込みステータスレジスタを
 *  W1C クリアし RX タスクへ vTaskNotifyGiveFromISR で通知するだけの単純な
 *  処理（esp_event_post 等は一切呼ばない）。
 *
 *  本関数はこれを新規に書き起こさず「捕捉して再利用」する:
 *    (1) source == ETS_ETH_MAC_INTR_SOURCE の場合のみ handler/arg を
 *        静的変数（s_emac_captured_handler/arg）へ保存する。
 *    (2) 割込みマトリクス（0x500D6000 + 92*4, core0）をソース92→CLIC線46
 *        （INTNO_EMAC、fmp3_eth_pools.h）へ配線する。
 *    (3) esp_intr_reserve(INTNO_EMAC, 0/1) で IDF の動的割込みアロケータとの
 *        競合防止を試みる（fmp3_sdmmc.c の前例と同じベストプラクティス。
 *        効果に限界があることは同ファイルのコメントに記録済み——過信しない）。
 *  一方、fmp3_eth_pools.cfg 側で INTNO_EMAC に CFG_INT(TA_ENAINT) +
 *  CRE_ISR(fmp3_emac_isr_trampoline) をコンパイル時静的に登録しておく。
 *  トランポリン（本ファイル下部）が実行時に (1) で捕捉したハンドラを呼び出す
 *  ことで、IDF 実装と FMP3 静的割込みの橋渡しをする。
 *
 *  それ以外の source（本 probe では実質発生しない）は従来どおりダミーの
 *  非 NULL ハンドルを返す stub のまま。
 *
 *  【ポーリングとの共存】fmp3_eth_rxpoll_task（~2ms 周期）は削除・無効化しない
 *  （割込みは「追加」であり「置換」ではない）。RX タスクの通知セマフォは2値
 *  （max1）で受信毎に0クリアされる契約（fmp3_eth_pool_task_notify_give の
 *  コメント参照）なので、両方から notify_give されても実害はない。
 */
#include "esp_intr_alloc.h"		/* esp_intr_reserve() */
#include "soc/interrupts.h"		/* ETS_ETH_MAC_INTR_SOURCE(=92) */

/*  割込みマトリクス（core0 用）: ソース src を CLIC 線へ割付け（fmp3_sdmmc.c の
 *  P4_INTMTX_CORE0 と同一定義。RX タスク等ネットワーク関連タスクは全て
 *  CLS_PRC1 固定＝受けコアは core0 なので CORE1 版は不要）。 */
#define P4_INTMTX_CORE0(src)	((uint32_t *)(0x500D6000UL + (src) * 4UL))

static int g_eth_intr_dummy;

/*  esp_eth_driver_install() 実行時に捕捉した IDF 実 ISR ハンドラ（トランポリン
 *  から呼ぶ）。捕捉前にトランポリンが発火してもクラッシュしないよう NULL 初期化
 *  ＋トランポリン側で NULL ガードする。 */
static intr_handler_t volatile s_emac_captured_handler = NULL;
static void * volatile s_emac_captured_arg = NULL;

/*  トランポリンの累積呼出し回数（ストーム検知用の診断カウンタ）。 */
static volatile uint32_t s_emac_isr_count;

esp_err_t
__wrap_esp_intr_alloc(int source, int flags, intr_handler_t handler, void *arg,
		intr_handle_t *ret_handle)
{
	if (!g_fmp3_active) {
		return __real_esp_intr_alloc(source, flags, handler, arg, ret_handle);
	}
	(void) flags;
	if (source == ETS_ETH_MAC_INTR_SOURCE) {
		s_emac_captured_handler = handler;
		s_emac_captured_arg = arg;
		/*  割込みマトリクス配線（ソース92→CLIC線46, core0）。 */
		sil_wrw_mem(P4_INTMTX_CORE0(ETS_ETH_MAC_INTR_SOURCE), (uint32_t) INTNO_EMAC);
		/*  IDF の動的割込みアロケータとの競合防止（両コア分。fmp3_sdmmc.c の
		 *  前例と同じベストプラクティス）。 */
		(void) esp_intr_reserve(INTNO_EMAC, 0);
		(void) esp_intr_reserve(INTNO_EMAC, 1);
	} else {
		/*  未対応の割込みソース。ESP_OK を返しダミーハンドルを渡す既存の
		 *  動作は変更しないが、想定外のソースが要求されたことを記録する
		 *  （EMAC 以外は本 probe/sta では実質発生しない想定）。 */
		syslog(LOG_WARNING, "fmp3_eth: esp_intr_alloc: 未対応の割込みソース %d が要求された (dummy handle を返す)",
				source);
	}
	if (ret_handle != NULL) {
		*ret_handle = (intr_handle_t) &g_eth_intr_dummy;
	}
	return ESP_OK;
}

/*
 *  =====================================================================
 *  EMAC ISR トランポリン（CFG_INT/CRE_ISR で INTNO_EMAC に静的登録。
 *  fmp3_eth_pools.cfg 参照）
 *  =====================================================================
 */
void
fmp3_emac_isr_trampoline(EXINF exinf)
{
	(void) exinf;
	s_emac_isr_count++;
	if (s_emac_captured_handler != NULL) {
		s_emac_captured_handler(s_emac_captured_arg);
	}
}

uint32_t
fmp3_eth_isr_count(void)
{
	return s_emac_isr_count;
}

esp_err_t
__wrap_esp_intr_enable(intr_handle_t handle)
{
	if (!g_fmp3_active) {
		return __real_esp_intr_enable(handle);
	}
	/*
	 *  INTNO_EMAC の CLIC 線は fmp3_eth_pools.cfg の CFG_INT(TA_ENAINT) で
	 *  起動時から静的に有効化済み（CRE_ISR(fmp3_emac_isr_trampoline) と
	 *  合わせて実 EMAC 割込み配線済み）のため、esp_intr_enable() 側で
	 *  やることはない（no-op のままでよい。動的な割込み有効化/無効化に
	 *  対応する必要が生じた場合のみ見直す）。
	 */
	(void) handle;
	return ESP_OK;
}

esp_err_t
__wrap_esp_intr_free(intr_handle_t handle)
{
	if (!g_fmp3_active) {
		return __real_esp_intr_free(handle);
	}
	/*
	 *  【Critical 修正】EMAC 用ダミーハンドル（&g_eth_intr_dummy。
	 *  __wrap_esp_intr_alloc が ETS_ETH_MAC_INTR_SOURCE の場合に返したもの）
	 *  であれば、捕捉済みハンドラ/引数をクリアする。esp_eth_driver_uninstall()
	 *  （現状どのアプリも呼んでいないが将来呼ばれ得る）経由で emac 構造体が
	 *  解放された後、CLIC線46に残留信号が届いても
	 *  fmp3_emac_isr_trampoline() の NULL ガードにより安全に no-op 化される
	 *  （dangling pointer 経由の呼出しを防ぐ）。他ソース用の呼出し（ダミー
	 *  ハンドル不一致）には影響しない。
	 */
	if (handle == (intr_handle_t) &g_eth_intr_dummy) {
		s_emac_captured_handler = NULL;
		s_emac_captured_arg = NULL;
	}
	return ESP_OK;
}

/*
 *  =====================================================================
 *  分類A（実測で昇格）: esp_timer（check_link_timer。--wrap 必須・実体化）
 *  =====================================================================
 *  【mapping.md §4 からの訂正・実測】当初 esp_timer_* は「分類B（real 未リンク・
 *  強シンボル提供でよい）」としていた。これはプレーンな fmp_loader 殻での実測
 *  だったが、libeth.a を最終リンクへ入れると esp_eth の check_link_timer が
 *  esp_timer_create/start_periodic/stop/delete を参照し、libesp_timer.a
 *  (esp_timer.c.obj) が libfmp3.a より前にリンクへ引き込まれる。そこへ強シンボル
 *  提供すると multiple definition になる。よって FreeRTOS 群と同じく --wrap へ
 *  昇格した（--wrap では real 定義 esp_timer_create と __wrap_esp_timer_create は
 *  別シンボルになるため多重定義が解消する）。
 *
 *  【本フェーズで stub から「実体のある FMP3 周期」へ実体化した（最重要）】
 *  esp_eth_start() は autoneg 再起動後、周期タイマ check_link_timer
 *  （period=check_link_period_ms*1000、既定 2000ms）で eth_check_link_timer_cb を
 *  回し、その中の phy->get_link → mediator on_state_changed(ETH_STATE_LINK) →
 *  mac->set_link(speed/duplex) で「autoneg 完了後のリンクアップ」を反映する。
 *  esp_eth_transmit() は driver->link==ETH_LINK_UP を満たすまで送信を弾く
 *  （esp_eth.c）。したがって周期が回らないと autoneg 完了を取りこぼし MAC が
 *  設定されず、RMII 障害と誤認する（これが最大の落とし穴）。real esp_timer は
 *  コールバック配送に凍結済みの real FreeRTOS ディスパッチタスクを使うため
 *  使えない（plan §4）ので、下記の専用 FMP3 タスク（fmp3_eth_timer_task）で
 *  周期満了を判定し callback をタスク文脈で呼ぶ。get_link は multi_reg_mutex
 *  （tloc_mtx）と MDIO 読みを行うため、タスク文脈で実行して安全。
 *
 *  【__real_ へ委譲しない理由（実測・重要／不変）】FreeRTOS 群の __wrap_* は
 *  !g_fmp3_active 時に __real_* へ委譲するが、esp_timer_* はそうしない。
 *  (1) mapping.md §4 の実測で、プレーンな fmp_loader の起動シーケンスには
 *  esp_timer_create の呼出し元が 0 件（esp_timer.c.obj は未リンク）。よって
 *  IDF 起動中に本 __wrap_esp_timer_create が呼ばれることは無く、委譲は不要。
 *  (2) 逆に __real_esp_timer_* を参照すると、idf_link_stubs.c の weak スタブが
 *  その参照を先に満たし、スタブが最終 ELF に採用される（.map 検証で実測・NG）。
 *  よって本実装も __real_esp_timer_* を一切参照しない（esp_timer_get_time だけは
 *  別オブジェクトの real 実装・--wrap 対象外なので直接使う）。--wrap 自体は維持。
 *
 *  【スロット排他】create/start/stop/delete（esp_eth 側＝probe/driver 文脈）と
 *  fmp3_eth_timer_task が同一 PE(CLS_PRC1) 上で並走する。スロットのスカラ
 *  フィールド更新・スナップショットは短い loc_cpu/unl_cpu（タスク文脈で可）で
 *  保護する。コールバック本体（get_link=mutex+MDIO）は loc_cpu の外で呼ぶ。
 */
#define ETH_TIMER_POOL_NUM		4		/* esp_eth は check_link_timer を1個だけ使う。余裕 */
#define ETH_TIMER_POLL_US		100000	/* 満了ポーリング周期 100ms（最短 period 2000ms に対し十分細かい） */

typedef struct {
	volatile bool_t	in_use;
	volatile bool_t	active;
	esp_timer_cb_t	cb;
	void			*arg;
	uint64_t		period_us;
	uint64_t		next_due_us;
} eth_timer_slot_t;

static eth_timer_slot_t g_eth_timer_pool[ETH_TIMER_POOL_NUM];

esp_err_t
__wrap_esp_timer_create(const void *create_args, esp_timer_handle_t *out_handle)
{
	const eth_timer_create_args_mirror_t *a =
			(const eth_timer_create_args_mirror_t *) create_args;
	eth_timer_slot_t *slot = NULL;
	int i;

	loc_cpu();
	for (i = 0; i < ETH_TIMER_POOL_NUM; i++) {
		if (!g_eth_timer_pool[i].in_use) {
			slot = &g_eth_timer_pool[i];
			slot->in_use = true;
			slot->active = false;
			slot->cb = (a != NULL) ? a->callback : NULL;
			slot->arg = (a != NULL) ? a->arg : NULL;
			slot->period_us = 0;
			slot->next_due_us = 0;
			break;
		}
	}
	unl_cpu();

	if (slot == NULL) {
		syslog(LOG_ERROR, "fmp3_eth: esp_timer pool exhausted (increase ETH_TIMER_POOL_NUM)");
		return ESP_ERR_NO_MEM;
	}
	if (out_handle != NULL) {
		*out_handle = (esp_timer_handle_t) slot;
	}
	return ESP_OK;
}

esp_err_t
__wrap_esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period)
{
	eth_timer_slot_t *slot = (eth_timer_slot_t *) timer;
	uint64_t now;

	if (slot == NULL) {
		return ESP_FAIL;
	}
	now = (uint64_t) esp_timer_get_time();
	loc_cpu();
	slot->period_us = period;
	slot->next_due_us = now + period;
	slot->active = true;
	unl_cpu();
	return ESP_OK;
}

esp_err_t
__wrap_esp_timer_stop(esp_timer_handle_t timer)
{
	eth_timer_slot_t *slot = (eth_timer_slot_t *) timer;

	if (slot == NULL) {
		return ESP_FAIL;
	}
	loc_cpu();
	slot->active = false;
	unl_cpu();
	return ESP_OK;
}

esp_err_t
__wrap_esp_timer_delete(esp_timer_handle_t timer)
{
	eth_timer_slot_t *slot = (eth_timer_slot_t *) timer;

	if (slot == NULL) {
		return ESP_FAIL;
	}
	loc_cpu();
	slot->active = false;
	slot->in_use = false;
	slot->cb = NULL;
	slot->arg = NULL;
	unl_cpu();
	return ESP_OK;
}

/*
 *  =====================================================================
 *  esp_timer 周期ディスパッチタスク（cfg: CRE_TSK(FMP3_ETH_TIMER_TASK)）
 *  =====================================================================
 *  ETH_TIMER_POLL_US 間隔で全 active スロットの満了を判定し、満了スロットの
 *  callback をタスク文脈で呼ぶ。callback（eth_check_link_timer_cb）は
 *  phy->get_link 経由で MDIO 読み + multi_reg_mutex を行うため、タスク文脈で
 *  実行して安全。fmp3_eth_start_pollers()（pools.c）が act_tsk で起こす。
 */
void
fmp3_eth_timer_task(EXINF exinf)
{
	int i;

	(void) exinf;

	for (;;) {
		uint64_t now = (uint64_t) esp_timer_get_time();

		for (i = 0; i < ETH_TIMER_POOL_NUM; i++) {
			eth_timer_slot_t *slot = &g_eth_timer_pool[i];
			esp_timer_cb_t cb = NULL;
			void *arg = NULL;

			loc_cpu();
			if (slot->in_use && slot->active && now >= slot->next_due_us) {
				cb = slot->cb;
				arg = slot->arg;
				/* 次回満了を再武装。処理遅延で連続満了が積み上がるのを防ぐため、
				 * まだ過去なら now 基準へ追従させる（周期タイマの標準的な扱い）。 */
				slot->next_due_us += slot->period_us;
				if (slot->period_us == 0U || slot->next_due_us <= now) {
					slot->next_due_us = now + (slot->period_us ? slot->period_us : ETH_TIMER_POLL_US);
				}
			}
			unl_cpu();

			if (cb != NULL) {
				cb(arg);	/* eth_check_link_timer_cb: phy->get_link → set_link */
			}
		}

		(void) dly_tsk((RELTIM) ETH_TIMER_POLL_US);
	}
}

/*
 *  =====================================================================
 *  RX ポーラタスク（cfg: CRE_TSK(FMP3_ETH_RXPOLL_TASK)）
 *  =====================================================================
 *  EMAC 割込みが stub の間、~2ms 周期で emac_esp32_rx_task を notify_give で
 *  起こし、保留 RX 記述子を drain させる（drain 挙動の実測は g_eth_rx_task_handle
 *  の宣言コメント参照。1回の起床で全保留フレームを drain するため、~2ms 周期で
 *  DHCP/ping には十分）。ハンドル未捕捉（driver_install 前）の間は no-op。
 */
#define ETH_RXPOLL_US		2000	/* RX ポーリング周期 2ms */

void
fmp3_eth_rxpoll_task(EXINF exinf)
{
	(void) exinf;

	for (;;) {
		void *h = g_eth_rx_task_handle;
		if (h != NULL) {
			fmp3_eth_pool_task_notify_give(h);
		}
		(void) dly_tsk((RELTIM) ETH_RXPOLL_US);
	}
}

/*
 *  =====================================================================
 *  分類B: esp_pm ロック（CONFIG_PM_ENABLE 時のみ esp_eth が参照。強シンボル提供）
 *  =====================================================================
 *  P4/FMP3 構成では電源管理（DFS/light sleep）を使わないため、ロックは no-op で
 *  よい（取得/解放とも何もしない）。CONFIG_PM_ENABLE 無効時はそもそも esp_eth
 *  から参照されないが、提供しておいても未リンクのままで無害（分類B）。
 *  【注意】本実装は g_fmp3_active で分岐しない（real 実装への委譲なし）。
 *  CONFIG_PM_ENABLE が有効化される場合は要見直し（real esp_pm と FMP3 側の
 *  電源管理の整合を再検討すること）。
 */
static int g_eth_pm_dummy;

esp_err_t
esp_pm_lock_create(esp_pm_lock_type_t lock_type, int arg, const char *name,
		esp_pm_lock_handle_t *out_handle)
{
	(void) lock_type;
	(void) arg;
	(void) name;
	if (out_handle != NULL) {
		*out_handle = (esp_pm_lock_handle_t) &g_eth_pm_dummy;
	}
	return ESP_OK;
}

esp_err_t
esp_pm_lock_acquire(esp_pm_lock_handle_t handle)
{
	(void) handle;
	return ESP_OK;
}

esp_err_t
esp_pm_lock_release(esp_pm_lock_handle_t handle)
{
	(void) handle;
	return ESP_OK;
}

esp_err_t
esp_pm_lock_delete(esp_pm_lock_handle_t handle)
{
	(void) handle;
	return ESP_OK;
}
