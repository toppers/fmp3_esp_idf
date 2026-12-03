#
#		ターゲット依存部の CMake 定義（M5NanoC6 / ESP32-C6・FMP3）
#
#  fmp3_core の CMakeLists.txt が FMP3_TARGET_DIR として include する
#  （fmp3/target/m5stamp_esp32p4_gcc/target.cmake と同じ分担）。
#  出典: asp3_esp_idf asp3/target/esp32c6_espidf/target.cmake（590 行）のうち
#  段1 に要る部分だけ（Wi-Fi/BT/lwIP/PMU/cold-boot の option は持ち込まない）。
#
get_filename_component(TARGETDIR "${CMAKE_CURRENT_LIST_DIR}" REALPATH)
set(ARCHDIR ${FMP3_ROOT_DIR}/arch/riscv_gcc)
get_filename_component(CHIPDIR "${TARGETDIR}/../../arch/riscv_gcc/esp32c6" REALPATH)
get_filename_component(A1_C6_REPO "${TARGETDIR}/../../.." REALPATH)

#
#  ESP-IDF（hal/soc ヘッダの供給元）。esp-idf submodule v5.5.4。
#
if(NOT DEFINED ESP_SUP_DIR)
    set(ESP_SUP_DIR ${A1_C6_REPO}/esp-idf)
endif()
if(NOT EXISTS ${ESP_SUP_DIR}/components/hal/esp32c6/include/hal/systimer_ll.h)
    message(FATAL_ERROR
        "esp-idf submodule が空: ${ESP_SUP_DIR}/components/hal/esp32c6/include/hal/systimer_ll.h が無い。\n"
        "  git submodule update --init --recursive esp-idf を実行し、"
        "git submodule status --recursive を全件確認すること。")
endif()

list(APPEND FMP3_COMPILE_DEFS TOPPERS_OMIT_TECS)
list(APPEND FMP3_INCLUDE_DIRS
    ${TARGETDIR}
    ${A1_C6_REPO}/esp/config/esp32c6                 # sdkconfig.h（スタブ）
    #  sdkconfig.h（NuttX 向け生成物の verbatim コピー）が無条件に
    #  #include <nuttx/config.h> するため、esp32(LX6)/esp32s3 と同じ規約で
    #  最小スタブを供給する（実装計画 Task 5 の configure/build で発覚、esp/config/esp32c6/
    #  hal_stub_include/nuttx/config.h 参照）。
    ${A1_C6_REPO}/esp/config/esp32c6/hal_stub_include
    ${ESP_SUP_DIR}/components/hal/esp32c6/include
    ${ESP_SUP_DIR}/components/hal/include
    ${ESP_SUP_DIR}/components/hal/platform_port/include
    ${ESP_SUP_DIR}/components/soc/esp32c6/include
    ${ESP_SUP_DIR}/components/soc/esp32c6/register
    ${ESP_SUP_DIR}/components/soc/include
    ${ESP_SUP_DIR}/components/esp_common/include
    ${ESP_SUP_DIR}/components/esp_rom/include
    ${ESP_SUP_DIR}/components/esp_rom/esp32c6/include
)

if(DEFINED A1_C6_DUMP_FORMAT)
    set(FMP3_DUMP_FORMAT ${A1_C6_DUMP_FORMAT})
else()
    set(FMP3_DUMP_FORMAT srec)
endif()

if(DEFINED A1_C6_LDSCRIPT)
    set(FMP3_LDSCRIPT ${A1_C6_LDSCRIPT})
else()
    set(FMP3_LDSCRIPT ${TARGETDIR}/esp32c6.ld)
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
#  コンソール実体（chip.cmake の ESP32C6_CONSOLE に従う）
#
if(ESP32C6_CONSOLE STREQUAL "usbjtag")
    list(APPEND FMP3_SYSSVC_TARGET_C_FILES ${TARGETDIR}/esp32c6_usbjtag_hal.c)
endif()

list(APPEND FMP3_LINK_OPTIONS
    -Wl,--gc-sections
    -Wl,--build-id=none
    -L${ESP_SUP_DIR}/components/soc/esp32c6/ld
    -Wl,-T,${ESP_SUP_DIR}/components/esp_rom/esp32c6/ld/esp32c6.rom.ld
    -Wl,-T,${ESP_SUP_DIR}/components/esp_rom/esp32c6/ld/esp32c6.rom.api.ld
    -Wl,--undefined=_kernel_mpfinib_table
    -Wl,--undefined=_kernel_tinib_table
    -Wl,--undefined=_kernel_cycinib_table
    -Wl,--undefined=_kernel_alminib_table
)
list(APPEND FMP3_CFG1_OUT_LINK_OPTIONS -Wl,--no-gc-sections)
