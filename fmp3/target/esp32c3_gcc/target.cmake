#
#		ターゲット依存部の CMake 定義（ESP32-C3・FMP3）
#
#  fmp3_core の CMakeLists.txt が FMP3_TARGET_DIR として include する
#  （fmp3/target/m5nanoc6_gcc/target.cmake と同じ分担）。
#
#  出典: asp3_esp_idf asp3/target/esp32c3_espidf/target.cmake（538 行）のうち
#  **段1 に要る部分だけ**。Wi-Fi/BT/lwIP/供給元選択（ASP3_ESPIDF_SUPPLY）・
#  PMU・cold-boot の option は持ち込まない——本 repo ではそれらを
#  cmake/a1_c3_stage1.cmake 側が持つ（C6 が m5nanoc6_gcc/target.cmake を
#  88 行に絞り、a1_c6_stage1.cmake に寄せたのと同じ分担）。
#  持ち込まなかった全文は git 履歴（本ファイルの初版）にある。
#
get_filename_component(TARGETDIR "${CMAKE_CURRENT_LIST_DIR}" REALPATH)
set(ARCHDIR ${FMP3_ROOT_DIR}/arch/riscv_gcc)
get_filename_component(CHIPDIR "${TARGETDIR}/../../arch/riscv_gcc/esp32c3" REALPATH)
get_filename_component(A1_C3_REPO "${TARGETDIR}/../../.." REALPATH)

#
#  ESP-IDF（hal/soc ヘッダの供給元）。esp-idf submodule v5.5.4。
#
if(NOT DEFINED ESP_SUP_DIR)
    set(ESP_SUP_DIR ${A1_C3_REPO}/esp-idf)
endif()
if(NOT EXISTS ${ESP_SUP_DIR}/components/hal/esp32c3/include/hal/systimer_ll.h)
    message(FATAL_ERROR
        "esp-idf submodule が空: ${ESP_SUP_DIR}/components/hal/esp32c3/include/hal/systimer_ll.h が無い。\n"
        "  git submodule update --init --recursive esp-idf を実行し、"
        "git submodule status --recursive を全件確認すること。")
endif()

list(APPEND FMP3_COMPILE_DEFS TOPPERS_OMIT_TECS)
list(APPEND FMP3_INCLUDE_DIRS
    ${TARGETDIR}
    ${A1_C3_REPO}/esp/config/esp32c3                 # sdkconfig.h（スタブ）
    #  sdkconfig.h（NuttX 向け生成物の verbatim コピー）が無条件に
    #  #include <nuttx/config.h> するため、他チップと同じ規約で最小スタブを
    #  供給する（esp/config/esp32c3/hal_stub_include/nuttx/config.h）。
    ${A1_C3_REPO}/esp/config/esp32c3/hal_stub_include
    ${ESP_SUP_DIR}/components/hal/esp32c3/include
    ${ESP_SUP_DIR}/components/hal/include
    ${ESP_SUP_DIR}/components/hal/platform_port/include
    ${ESP_SUP_DIR}/components/soc/esp32c3/include
    ${ESP_SUP_DIR}/components/soc/esp32c3/register
    ${ESP_SUP_DIR}/components/soc/include
    ${ESP_SUP_DIR}/components/esp_common/include
    ${ESP_SUP_DIR}/components/esp_rom/include
    ${ESP_SUP_DIR}/components/esp_rom/esp32c3/include
)

if(DEFINED A1_C3_DUMP_FORMAT)
    set(FMP3_DUMP_FORMAT ${A1_C3_DUMP_FORMAT})
else()
    set(FMP3_DUMP_FORMAT srec)
endif()

if(DEFINED A1_C3_LDSCRIPT)
    set(FMP3_LDSCRIPT ${A1_C3_LDSCRIPT})
else()
    set(FMP3_LDSCRIPT ${TARGETDIR}/esp32c3.ld)
endif()

list(APPEND FMP3_TARGET_C_FILES
    ${TARGETDIR}/target_kernel_impl.c
    ${TARGETDIR}/target_timer.c
    #
    #  Direct Boot ヘッダ（フラッシュ先頭 8 バイトのマジック + +8 の入口）。
    #  出典 asp3 の target.cmake と同じ扱い（ASM だがこの変数へ入れる）。
    #  ★esp32c3.ld の ENTRY は toppers_start だが、ROM は ELF の entry を
    #  見ずフラッシュ先頭 +8 へ飛ぶので、この 2 つは役割が別（段3・2026-09-23）。
    #
    ${TARGETDIR}/flash_header.S
)
list(APPEND FMP3_CFG_FILES            ${TARGETDIR}/target_kernel.cfg)
list(APPEND FMP3_KERNEL_CFG_TRB_FILES ${TARGETDIR}/target_kernel.py)
list(APPEND FMP3_CLASS_TRB_FILES      ${TARGETDIR}/target_class.py)
list(APPEND FMP3_CHECK_TRB_FILES      ${TARGETDIR}/target_check.py)

#
#  QEMU / 実機の切り替え（段4・2026-09-23）
#
#  出典 asp3 の target.cmake は既定 ON（QEMU）だが、本 repo は段3 までを
#  実機で通しているので **既定 OFF（実機）** にする。既定を変えると
#  これまでの手順が黙って別物になるため。
#
#  ON のとき変わるのは 2 点だけ:
#    - TOPPERS_USE_QEMU を定義する（target_exit がセミホスティングの
#      SYS_EXIT で QEMU を終了させる。テストランナーが完走を検出できる）
#    - コンソールの既定が uart0 になる（QEMU の -nographic は UART0 に
#      繋がる。実機 DUT は UART ブリッジを持たないので usbjtag が既定）
#
option(ESP32C3_QEMU "Build for QEMU esp32c3 machine (OFF: real board)" OFF)
if(ESP32C3_QEMU)
    list(APPEND FMP3_COMPILE_DEFS TOPPERS_USE_QEMU)
    set(_a1_c3_console_default uart0)
else()
    set(_a1_c3_console_default usbjtag)
endif()
if(NOT DEFINED ESP32C3_CONSOLE)
    set(ESP32C3_CONSOLE ${_a1_c3_console_default})
endif()

include(${CHIPDIR}/chip.cmake)

#
#  コンソール実体（chip.cmake の ESP32C3_CONSOLE に従う）
#
if(ESP32C3_CONSOLE STREQUAL "usbjtag")
    list(APPEND FMP3_SYSSVC_TARGET_C_FILES ${TARGETDIR}/esp32c3_usbjtag_hal.c)
endif()

list(APPEND FMP3_LINK_OPTIONS
    -Wl,--gc-sections
    -Wl,--build-id=none
    -L${ESP_SUP_DIR}/components/soc/esp32c3/ld
    -Wl,-T,${ESP_SUP_DIR}/components/esp_rom/esp32c3/ld/esp32c3.rom.ld
    -Wl,-T,${ESP_SUP_DIR}/components/esp_rom/esp32c3/ld/esp32c3.rom.api.ld
    -Wl,--undefined=_kernel_mpfinib_table
    -Wl,--undefined=_kernel_tinib_table
    -Wl,--undefined=_kernel_cycinib_table
    -Wl,--undefined=_kernel_alminib_table
    #
    #  Direct Boot ヘッダを確実にリンクへ引き込む（段3・2026-09-23 実測）。
    #  ld の `KEEP(*(.flash_header))` は**既に取り込まれたオブジェクトの節**しか
    #  守らない。出典 asp3 は `ENTRY(_flash_entry)` がその参照になっていたが、
    #  本 repo は ENTRY を toppers_start へ変えた（_flash_entry を指すと
    #  cfg1_out の部分リンクで「entry symbol が無い」警告が出るため）ので、
    #  参照する者が居なくなり **flash_header.o がライブラリから引き出されず、
    #  生成イメージの先頭 8 バイトにマジックが入らなかった**（ビルドは成功し、
    #  イメージも 4MB できるので、先頭バイトを見るまで気づけない）。
    #
    -Wl,--undefined=_flash_entry
)
list(APPEND FMP3_CFG1_OUT_LINK_OPTIONS -Wl,--no-gc-sections)
