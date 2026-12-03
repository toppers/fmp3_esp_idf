/*
 *  ビルド通過用の最小 shim（freertos/FreeRTOS.h の代替）。
 *  esp_eth 4 ソースが `#include "freertos/FreeRTOS.h"` で要求する範囲だけを
 *  提供する（ble_port/shim_include と同じ運用）。実機到着・統合・実 EMAC
 *  割込み配線はいずれも完了済み（2026-07-14）。本 shim は「型・マクロだけを
 *  与え、実シンボルは --wrap で FMP3 実装へ差し替える」という恒久的な設計
 *  方針のため、これ以上の見直しは不要。
 *
 *  【本 shim を real FreeRTOS ヘッダより優先させる理由】
 *  esp_eth ソースは無改変（設計方針）。real IDF の freertos ヘッダは
 *  FreeRTOSConfig.h・RISC-V ポートの asm・静的割当マクロ等の重量級の依存を
 *  引き込み、かつ scheduler 内部前提に密結合する。本ポートは
 *  「xTaskCreatePinnedToCore 等の実シンボルを --wrap で横取りし FMP3 実装へ
 *  差し替える」方式（eth_os/mapping.md 分類A）のため、esp_eth からは型・
 *  マクロだけを見せれば十分で、real ポートの実装詳細は不要。よって本 shim を
 *  include 検索で real freertos ヘッダより先に置く（build_eth_lib.sh は
 *  real freertos の include パスを一切 -I に加えない）。
 */
#ifndef ETH_OS_SHIM_FREERTOS_H
#define ETH_OS_SHIM_FREERTOS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "freertos/portmacro.h"
#include "freertos/projdefs.h"

/*
 *  タスクエントリ関数型（real FreeRTOS の TaskFunction_t と同一）。
 *  task.h でも使うためここで定義する。
 */
typedef void (*TaskFunction_t)( void * );

/*
 *  スタック深さ型（real: configSTACK_DEPTH_TYPE = uint32_t）。
 *  __wrap_xTaskCreatePinnedToCore のシグネチャ整合のため real と一致させる。
 */
typedef uint32_t configSTACK_DEPTH_TYPE;

#endif /* ETH_OS_SHIM_FREERTOS_H */
