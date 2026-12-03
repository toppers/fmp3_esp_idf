#
#		ターゲット依存部の CMake 定義（M5Stamp-C5 / ESP32-C5/FMP3）
#
#  fmp3_core の CMakeLists.txt が FMP3_TARGET_DIR として include する
#  （fmp3/target/m5nanoc6_gcc/target.cmake と同じ分担）。
#  出典: fmp3/target/m5nanoc6_gcc/target.cmake（C6 段1）。差分:
#   (1) esp32c6 -> esp32c5（IDF の hal/soc/esp_rom ディレクトリ、ROM ld）
#   (2) esp/config/esp32c6/hal_stub_include を積まない（C5 の sdkconfig.h は
#       asp3 の手書きスタブで nuttx/config.h を include しない）
#   (3) 既定 ld は esp32c5_xip.ld（seam 前提。C6 の Direct Boot 用 esp32c6.ld
#       相当は作らない = PLAN.md D2）
#
get_filename_component(TARGETDIR "${CMAKE_CURRENT_LIST_DIR}" REALPATH)
set(ARCHDIR ${FMP3_ROOT_DIR}/arch/riscv_gcc)
get_filename_component(CHIPDIR "${TARGETDIR}/../../arch/riscv_gcc/esp32c5" REALPATH)
get_filename_component(A1_C5_REPO "${TARGETDIR}/../../.." REALPATH)

#
#  ESP-IDF（hal/soc ヘッダの供給元）。esp-idf submodule v5.5.4。
#
if(NOT DEFINED ESP_SUP_DIR)
    set(ESP_SUP_DIR ${A1_C5_REPO}/esp-idf)
endif()
if(NOT EXISTS ${ESP_SUP_DIR}/components/hal/esp32c5/include/hal/systimer_ll.h)
    message(FATAL_ERROR
        "esp-idf submodule が空: ${ESP_SUP_DIR}/components/hal/esp32c5/include/hal/systimer_ll.h が無い。\n"
        "  git submodule update --init --recursive esp-idf を実行し、"
        "git submodule status --recursive を全件確認すること。")
endif()

list(APPEND FMP3_COMPILE_DEFS TOPPERS_OMIT_TECS)
list(APPEND FMP3_INCLUDE_DIRS
    ${TARGETDIR}
    ${A1_C5_REPO}/esp/config/esp32c5                 # sdkconfig.h（スタブ）
    ${ESP_SUP_DIR}/components/hal/esp32c5/include
    ${ESP_SUP_DIR}/components/hal/include
    ${ESP_SUP_DIR}/components/hal/platform_port/include
    ${ESP_SUP_DIR}/components/soc/esp32c5/include
    ${ESP_SUP_DIR}/components/soc/esp32c5/register
    ${ESP_SUP_DIR}/components/soc/include
    ${ESP_SUP_DIR}/components/esp_common/include
    ${ESP_SUP_DIR}/components/esp_rom/include
    ${ESP_SUP_DIR}/components/esp_rom/esp32c5/include
)

if(DEFINED A1_C5_DUMP_FORMAT)
    set(FMP3_DUMP_FORMAT ${A1_C5_DUMP_FORMAT})
else()
    set(FMP3_DUMP_FORMAT srec)
endif()

if(DEFINED A1_C5_LDSCRIPT)
    set(FMP3_LDSCRIPT ${A1_C5_LDSCRIPT})
else()
    set(FMP3_LDSCRIPT ${TARGETDIR}/esp32c5_xip.ld)
endif()

list(APPEND FMP3_TARGET_C_FILES
    ${TARGETDIR}/target_kernel_impl.c
    ${TARGETDIR}/target_timer.c
)
list(APPEND FMP3_CFG_FILES            ${TARGETDIR}/target_kernel.cfg)
list(APPEND FMP3_KERNEL_CFG_TRB_FILES ${TARGETDIR}/target_kernel.py)
list(APPEND FMP3_CLASS_TRB_FILES      ${TARGETDIR}/target_class.py)
list(APPEND FMP3_CHECK_TRB_FILES      ${TARGETDIR}/target_check.py)

include(${CHIPDIR}/chip.cmake)

#
#  コンソール実体（chip.cmake の ESP32C5_CONSOLE に従う）
#
if(ESP32C5_CONSOLE STREQUAL "usbjtag")
    list(APPEND FMP3_SYSSVC_TARGET_C_FILES ${TARGETDIR}/esp32c5_usbjtag_hal.c)
endif()

#
#  ROM ld は段1 では 2 本（esp32c5.rom.ld / esp32c5.rom.api.ld。
#  esp_rom_set_cpu_ticks_per_us 等の ROM API を解決する）。eco3 は使わない
#  （PLAN.md D14）。残り 11 本は段4（cmake/a1_c5_stage1.cmake の
#  A1_C5_ROM_LD_WIFI_LIST）。
#
list(APPEND FMP3_LINK_OPTIONS
    -Wl,--gc-sections
    -Wl,--build-id=none
    -L${ESP_SUP_DIR}/components/soc/esp32c5/ld
    -Wl,-T,${ESP_SUP_DIR}/components/esp_rom/esp32c5/ld/esp32c5.rom.ld
    -Wl,-T,${ESP_SUP_DIR}/components/esp_rom/esp32c5/ld/esp32c5.rom.api.ld
    -Wl,--undefined=_kernel_mpfinib_table
    -Wl,--undefined=_kernel_tinib_table
    -Wl,--undefined=_kernel_cycinib_table
    -Wl,--undefined=_kernel_alminib_table
)
list(APPEND FMP3_CFG1_OUT_LINK_OPTIONS -Wl,--no-gc-sections)
