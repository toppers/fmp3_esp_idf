/*
 *  ビルド通過用の最小 shim（freertos/task.h の代替）。
 *  esp_eth（esp_eth_mac_esp.c / esp_eth_phy_802_3.c）が使うタスク API・
 *  タスク通知マクロだけを持つ（ble_port/shim_include と同じ運用）。実機到着・
 *  統合は完了済み（2026-07-14）。
 *
 *  【eth_os/mapping.md §1・分類A】xTaskCreatePinnedToCore / vTaskDelay /
 *  vTaskDelete は素の関数、vTaskNotifyGiveFromISR / ulTaskNotifyTake は関数
 *  マクロで vTaskGenericNotifyGiveFromISR / ulTaskGenericNotifyTake へ展開
 *  される。いずれも real 実装が既にリンク済み（tasks.c.obj）のため
 *  eth_os_fmp3.c で --wrap して FMP3 実装へ差し替える。
 */
#ifndef ETH_OS_SHIM_FREERTOS_TASK_H
#define ETH_OS_SHIM_FREERTOS_TASK_H

#include "freertos/FreeRTOS.h"

/*  不透明ハンドル（real: typedef struct tskTaskControlBlock * TaskHandle_t）。
 *  eth_os_fmp3.c 側では自前タスクプールスロットへのポインタとして扱う。 */
typedef void * TaskHandle_t;

/*  real: tskNO_AFFINITY はコア無指定（0x7FFFFFFF）。esp_eth は
 *  ETH_MAC_FLAG_PIN_TO_CORE 未指定時にこれを xCoreID へ渡す。 */
#define tskNO_AFFINITY	( ( BaseType_t ) 0x7FFFFFFF )

/*  タスク通知インデックス既定値（real task.h と同一）。 */
#define tskDEFAULT_INDEX_TO_NOTIFY	( 0 )

/*
 *  xTaskCreatePinnedToCore（素の関数。real と同一シグネチャ）。
 *  実体は --wrap で eth_os_fmp3.c の __wrap_/__real_ へ解決される。
 */
extern BaseType_t xTaskCreatePinnedToCore( TaskFunction_t pxTaskCode,
		const char * const pcName,
		const configSTACK_DEPTH_TYPE usStackDepth,
		void * const pvParameters,
		UBaseType_t uxPriority,
		TaskHandle_t * const pxCreatedTask,
		const BaseType_t xCoreID );

extern void vTaskDelay( const TickType_t xTicksToDelay );
extern void vTaskDelete( TaskHandle_t xTaskToDelete );

/*
 *  タスク通知（マクロ）。real task.h と同一の展開規則で、実シンボル
 *  vTaskGenericNotifyGiveFromISR / ulTaskGenericNotifyTake へ落とす。
 */
extern void vTaskGenericNotifyGiveFromISR( TaskHandle_t xTaskToNotify,
		UBaseType_t uxIndexToNotify, BaseType_t * pxHigherPriorityTaskWoken );
extern uint32_t ulTaskGenericNotifyTake( UBaseType_t uxIndexToWaitOn,
		BaseType_t xClearCountOnExit, TickType_t xTicksToWait );

#define vTaskNotifyGiveFromISR( xTaskToNotify, pxHigherPriorityTaskWoken )	\
	vTaskGenericNotifyGiveFromISR( ( xTaskToNotify ), ( tskDEFAULT_INDEX_TO_NOTIFY ), ( pxHigherPriorityTaskWoken ) )

#define ulTaskNotifyTake( xClearCountOnExit, xTicksToWait )	\
	ulTaskGenericNotifyTake( ( tskDEFAULT_INDEX_TO_NOTIFY ), ( xClearCountOnExit ), ( xTicksToWait ) )

#endif /* ETH_OS_SHIM_FREERTOS_TASK_H */
