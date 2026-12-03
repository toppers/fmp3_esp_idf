/*
 *  ビルド通過用の最小 shim（freertos/projdefs.h の代替）。
 *  実 IDF ヘッダ（components/freertos/.../include/freertos/projdefs.h）の
 *  代替であり、esp_eth の 4 ソース（esp_eth.c / esp_eth_mac_esp*.c /
 *  esp_eth_phy_802_3.c / esp_eth_phy_ip101.c）が必要とする範囲だけを持つ
 *  （wifi_p4_module/ble_port/shim_include/ と同じ運用・同じ文体）。実機到着・
 *  統合は完了済み（2026-07-14）。
 *
 *  【設計上の注意】ここで定義するマクロ・型は、分類A の real FreeRTOS 実体
 *  （libfreertos.a）と ABI 非互換になってはならない。値は real IDF ヘッダの
 *  RISC-V ポート（portBASE_TYPE=int, configUSE_16_BIT_TICKS=0）と一致させて
 *  ある（eth_os/mapping.md・docs/unit_poe_p4_ethernet_plan.md §4 参照）。
 */
#ifndef ETH_OS_SHIM_FREERTOS_PROJDEFS_H
#define ETH_OS_SHIM_FREERTOS_PROJDEFS_H

/*  戻り値・真偽（real projdefs.h と同一値）。 */
#define pdFALSE			( ( BaseType_t ) 0 )
#define pdTRUE			( ( BaseType_t ) 1 )

#define pdPASS			( pdTRUE )
#define pdFAIL			( pdFALSE )

/*
 *  pdMS_TO_TICKS: 本 shim は「1 tick = 1 ms」で通す。esp_eth がこのマクロを
 *  使う箇所（vTaskDelay / xSemaphoreTake の待ち時間）はすべて g_fmp3_active
 *  成立後（FMP3 が CPU 掌握後）に呼ばれ、__wrap 実装側が ms として解釈して
 *  FMP3 の RELTIM(μs) へ換算する。real FreeRTOS 実体（inactive 時のデリゲート
 *  経路）へ渡る tick 値は real 側コードが real の pdMS_TO_TICKS で生成した
 *  値がそのまま素通りするだけなので、本 1:1 定義とは干渉しない
 *  （eth_os_fmp3.c 冒頭コメント参照）。
 */
#define pdMS_TO_TICKS( xTimeInMs )	( ( TickType_t ) ( xTimeInMs ) )

#endif /* ETH_OS_SHIM_FREERTOS_PROJDEFS_H */
