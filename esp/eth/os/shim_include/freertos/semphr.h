/*
 *  ビルド通過用の最小 shim（freertos/semphr.h の代替）。
 *  esp_eth（esp_eth.c / esp_eth_mac_esp.c）が使うセマフォ/ミューテックス
 *  マクロだけを持つ（ble_port/shim_include と同じ運用）。実機到着・統合は
 *  完了済み（2026-07-14）。
 *
 *  【eth_os/mapping.md §1】ソース上の xSemaphoreCreateMutex/xSemaphoreTake/
 *  xSemaphoreGive/vSemaphoreDelete は関数マクロで、real 実シンボルへ展開される。
 *  本 shim は real semphr.h と同一の展開規則を再現し、リンク対象を
 *  xQueueCreateMutex / xQueueSemaphoreTake / xQueueGenericSend / vQueueDelete に
 *  揃える（これらを eth_os_fmp3.c で --wrap する）。
 */
#ifndef ETH_OS_SHIM_FREERTOS_SEMPHR_H
#define ETH_OS_SHIM_FREERTOS_SEMPHR_H

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

/*  不透明ハンドル（real: typedef QueueHandle_t SemaphoreHandle_t）。 */
typedef QueueHandle_t SemaphoreHandle_t;

/*  xSemaphoreGive の待ち時間（real semphr.h と同一値 0）。 */
#define semGIVE_BLOCK_TIME	( ( TickType_t ) 0U )

/*
 *  マクロ展開（real semphr.h と同一）。左辺はソース上の名前、右辺が実際に
 *  リンクされる実シンボル（--wrap 対象）。
 */
#define xSemaphoreCreateMutex()	xQueueCreateMutex( queueQUEUE_TYPE_MUTEX )

#define xSemaphoreTake( xSemaphore, xBlockTime )	\
	xQueueSemaphoreTake( ( xSemaphore ), ( xBlockTime ) )

#define xSemaphoreGive( xSemaphore )	\
	xQueueGenericSend( ( QueueHandle_t ) ( xSemaphore ), NULL, semGIVE_BLOCK_TIME, queueSEND_TO_BACK )

#define vSemaphoreDelete( xSemaphore )	\
	vQueueDelete( ( QueueHandle_t ) ( xSemaphore ) )

#endif /* ETH_OS_SHIM_FREERTOS_SEMPHR_H */
