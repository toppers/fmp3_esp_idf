#
#  esp_event（IDF 組込み `esp_event` コンポーネントの上書き・同期ディスパッチ版）
#  ==========================================================================
#  段E（2026-08-15）。実装 `esp_event_override.c` は P4 repo
#  `wifi_p4_module/esp_event/esp_event_override.c` からのバイト同一の取り込み
#  （出典・sha256 は ../IMPORT_PROVENANCE.md）。本 CMakeLists は本 repo 用に書き直した。
#
#  【理由（これを外すと Ethernet が 263 で止まる）】
#  本物の esp_event は FreeRTOS のバックグラウンド配送タスクとキューで動く。
#  方式(a) では FMP3 が `toppers_start()` でコアを握り、しかも eth シムが
#  `xQueue*`/`xTask*` を `--wrap` で横取りするので、その配送タスクは実際には走らない。
#  結果 `esp_eth_start()` の中の `esp_event_post(ETHERNET_EVENT_START)` が
#  **`ESP_ERR_TIMEOUT`(263)** で落ちる（移植元の実測。`esp32_p4/HANDOFF.md:1263-1276`）。
#  ⇒「静的レジストリ ＋ 呼出し元コンテキストでの同期直接呼出し」へ置き換える。
#
#  【ヘッダは submodule の実物を指す（移植元との差）】P4 repo は IDF の
#  esp_event ヘッダ 3 本を複製していたが、本 repo は submodule から直に供給する。
#
#  【WHOLE_ARCHIVE が要る理由】アプリ側 `idf_link_stubs.c` は cfg pass3 の検証リンク用に
#  `esp_event_loop_create_default` 等の **weak スタブ**（失敗を返す）を持つ。
#  whole-archive にしないと、他コンポーネントからの参照が libfmp3.a 内の weak スタブで
#  先に解決され、本 override の strong 実装がリンクへ引き込まれない
#  ——`esp_event_loop_create_default` が黙って -1 を返す no-op に化ける（移植元の実測）。
#

get_filename_component(_eth_repo "${CMAKE_CURRENT_LIST_DIR}/../../.." REALPATH)
set(_ee_root "${CMAKE_CURRENT_LIST_DIR}")
set(_ee_idf_inc "${_eth_repo}/esp-idf/components/esp_event/include")

if(NOT EXISTS "${_ee_idf_inc}/esp_event.h")
    message(FATAL_ERROR "esp_event(override): IDF のヘッダが見つからない: ${_ee_idf_inc}")
endif()

#  esp_event_override.c は FMP3 の <kernel.h>/<t_syslog.h> を直接使う。
#  本 repo の配置（fmp3/ 集約後）に合わせる。
set(_ee_fmp3_inc
    "${_eth_repo}/fmp3/fmp3_core/include"
    "${_eth_repo}/fmp3/target/m5stamp_esp32p4_gcc"
    "${_eth_repo}/fmp3/arch/riscv_gcc/esp32p4"
    "${_eth_repo}/fmp3/fmp3_core/arch/riscv_gcc/common"
    "${_eth_repo}/fmp3/fmp3_core/arch/gcc"
)
foreach(_d ${_ee_fmp3_inc})
    if(NOT EXISTS "${_d}")
        message(FATAL_ERROR "esp_event(override): FMP3 include dir が無い: ${_d}")
    endif()
endforeach()

idf_component_register(
    SRCS "${_ee_root}/esp_event_override.c"
    INCLUDE_DIRS "${_ee_idf_inc}"
    PRIV_INCLUDE_DIRS ${_ee_fmp3_inc}
    REQUIRES esp_common
)

idf_component_set_property(${COMPONENT_NAME} WHOLE_ARCHIVE TRUE)
