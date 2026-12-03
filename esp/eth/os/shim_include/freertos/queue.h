/*
 *  ビルド通過用の最小 shim（freertos/queue.h の代替）。
 *  esp_eth は queue.h を直接 include しないが、semphr.h のマクロ展開が
 *  QueueHandle_t 型と xQueue* 実シンボルを参照するため、その最小分だけを
 *  ここに持つ（ble_port/shim_include と同じ運用）。実機到着・統合は
 *  完了済み（2026-07-14）。
 *
 *  【重要・eth_os/mapping.md §1】esp_eth ソース上の xSemaphore* は関数マクロで
 *  あり、リンクされる実シンボルは xQueueCreateMutex / xQueueSemaphoreTake /
 *  xQueueGenericSend / vQueueDelete である。これらは分類A（real 実装が既に
 *  libfreertos.a(queue.c.obj) からリンク済み）のため、eth_os_fmp3.c で
 *  --wrap により横取りする。本ヘッダはその実シンボルの宣言（プロトタイプ）を
 *  real FreeRTOS と ABI 一致で与える。
 */
#ifndef ETH_OS_SHIM_FREERTOS_QUEUE_H
#define ETH_OS_SHIM_FREERTOS_QUEUE_H

#include "freertos/FreeRTOS.h"

/*  不透明ハンドル（real: typedef struct QueueDefinition * QueueHandle_t）。
 *  eth_os_fmp3.c 側では自前プールスロットへのポインタとして扱う。 */
typedef void * QueueHandle_t;

/*  real queue.h のキュー種別・送信位置定数（semphr.h マクロ展開が使う値）。 */
#define queueQUEUE_TYPE_BASE			( ( uint8_t ) 0U )
#define queueQUEUE_TYPE_MUTEX			( ( uint8_t ) 1U )
#define queueQUEUE_TYPE_COUNTING_SEMAPHORE	( ( uint8_t ) 2U )
#define queueQUEUE_TYPE_BINARY_SEMAPHORE	( ( uint8_t ) 3U )
#define queueQUEUE_TYPE_RECURSIVE_MUTEX		( ( uint8_t ) 4U )

#define queueSEND_TO_BACK				( ( BaseType_t ) 0 )
#define queueSEND_TO_FRONT				( ( BaseType_t ) 1 )

/*  semGIVE_BLOCK_TIME は semphr.h の xSemaphoreGive マクロ展開が使う（=0）。 */

/*
 *  実シンボルのプロトタイプ（real FreeRTOS と同一シグネチャ）。実体は
 *  --wrap により eth_os_fmp3.c の __wrap_* / __real_* へ解決される。
 */
extern QueueHandle_t	xQueueCreateMutex( const uint8_t ucQueueType );
extern BaseType_t		xQueueSemaphoreTake( QueueHandle_t xQueue, TickType_t xTicksToWait );
extern BaseType_t		xQueueGenericSend( QueueHandle_t xQueue, const void * const pvItemToQueue,
							TickType_t xTicksToWait, const BaseType_t xCopyPosition );
extern void				vQueueDelete( QueueHandle_t xQueue );

#endif /* ETH_OS_SHIM_FREERTOS_QUEUE_H */
