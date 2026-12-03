/*
 *  ビルド通過用の最小 shim（freertos/portmacro.h の代替）。
 *  esp_eth 4 ソースが要求する基本型・ポートマクロだけを持つ（ble_port/
 *  shim_include と同じ運用）。実機到着・統合は完了済み（2026-07-14）。
 *
 *  【ABI 整合】BaseType_t/UBaseType_t/TickType_t/portMAX_DELAY は real IDF の
 *  RISC-V ポート（portBASE_TYPE=int, configUSE_16_BIT_TICKS=0）と厳密に
 *  一致させる。分類A の __wrap_* は real FreeRTOS 実体（libfreertos.a）へ
 *  デリゲートする際に同一シグネチャで呼ぶため、ここでズレると ABI 不整合に
 *  なる（eth_os/mapping.md 参照）。
 */
#ifndef ETH_OS_SHIM_FREERTOS_PORTMACRO_H
#define ETH_OS_SHIM_FREERTOS_PORTMACRO_H

#include <stdint.h>

/*  real: portBASE_TYPE = int（RISC-V ポート portmacro.h）。 */
typedef int				BaseType_t;
typedef unsigned int	UBaseType_t;

/*  real: configUSE_16_BIT_TICKS == 0 のため uint32_t。 */
typedef uint32_t		TickType_t;
#define portMAX_DELAY	( ( TickType_t ) 0xffffffffUL )

/*
 *  portYIELD_FROM_ISR: 本 shim では no-op。esp_eth の EMAC ISR
 *  （emac_isr_default_handler、実 EMAC 割込みトランポリン経由で実際に
 *  呼ばれる。eth_os/mapping.md §6 参照）末尾で high_task_woken 時に呼ばれるが、
 *  FMP3 の ISR→タスク起床は __wrap_vTaskGenericNotifyGiveFromISR 内の
 *  isig_sem で既に行われ、FMP3 のディスパッチャがリターン時に自然に
 *  再スケジュールするため、明示的な yield マクロは不要。実 EMAC 割込み配線
 *  済み・実機確認済み（2026-07-14）の上での設計判断として no-op のままで
 *  正しい（見直し不要）。
 */
#define portYIELD_FROM_ISR( ... )	( ( void ) 0 )

#endif /* ETH_OS_SHIM_FREERTOS_PORTMACRO_H */
