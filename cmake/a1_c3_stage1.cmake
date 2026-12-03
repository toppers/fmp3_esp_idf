#
#  ESP32-C3 統合 段1/段2: 受け皿の骨格（2026-09-23）
#  正本の計画: 非公開作業記録/20260923-c3-plan/
#  型: cmake/a1_c6_stage1.cmake の**段1 相当の部分だけ**
#      （seam / Wi-Fi / 依存ライブラリは後の段で足す）
#
#  使い方:
#    export PATH="$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin:$PATH"
#    cmake -S . -B build/c3-stage1 -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-riscv-esp32c3.cmake \
#      -DA1_CHIP=esp32c3 -DA1_C3_APP=test_int1
#    cmake --build build/c3-stage1        -> build/c3-stage1/fmp3/fmp3_core/fmp（ELF）
#
#  ★C3 は RV32IMC（A 拡張なし）。FMP3 共通部のロックが要求するアトミック命令は
#  2026-09-23 に fmp3_core へ足した非アトミック経路
#  （riscv_insn.h の riscv_tas_uint32、`#if !defined(__riscv_atomic)`）が肩代わりする。
#  単一コア限定で正しく、TNUM_PRCID>=2 は #error で止まる。
#
if(NOT A1_CHIP STREQUAL "esp32c3")
    message(FATAL_ERROR "a1_c3_stage1.cmake は A1_CHIP=esp32c3 のときだけ読む")
endif()
set(A1_CHIP "${A1_CHIP}" CACHE STRING "target chip")

get_filename_component(A1_C3_REPO "${CMAKE_CURRENT_LIST_DIR}/.." REALPATH)

project(a1_c3_stage1 C ASM)

#  __FILE__ をリポジトリ相対に畳む（他チップと同じ）
add_compile_options(-fmacro-prefix-map=${A1_C3_REPO}/=)

#  DWARF のソースツリー綴りを畳む（C6 段5 と同じ。空にすると畳まない＝positive control）
set(A1_C3_DEBUG_PREFIX_MAP_TO "/a1-src" CACHE STRING
    "DWARF に焼くソースツリー（A1_C3_REPO）の代替文字列（綴り非依存化）")
if(NOT A1_C3_DEBUG_PREFIX_MAP_TO STREQUAL "")
    add_compile_options(-fdebug-prefix-map=${A1_C3_REPO}=${A1_C3_DEBUG_PREFIX_MAP_TO})
else()
    message(STATUS "a1-c3: **positive control** ソースツリーの綴りを DWARF から畳まない")
endif()
#  ビルド dir の綴りも畳む（順序: ソースツリーの行より後）
add_compile_options(-fdebug-prefix-map=${CMAKE_BINARY_DIR}=/a1-build)

set(FMP3_ROOT_DIR   ${A1_C3_REPO}/fmp3)
set(FMP3_TARGET     esp32c3_gcc)
set(FMP3_TARGET_DIR ${A1_C3_REPO}/fmp3/target/${FMP3_TARGET})

#  プロセッサ数（単一コア固定）
set(A1_C3_PRC_NUM 1)
set(FMP3_PRC_NUM ${A1_C3_PRC_NUM})

#
#  アプリの選択（C6 と同じ 3 種。seam / esp_app は後の段で足す）
#    A1_C3_APPDIR=test     - fmp3/fmp3_core/test/<name>.c ＋ test_svc.c
#    A1_C3_APPDIR=test_ovr - fmp3/test_ovr/<name>.c ＋ test_svc.c
#    A1_C3_APPDIR=app      - fmp3/target/esp32c3_gcc/app/<name>/<name>.{c,cfg}
#
if(NOT DEFINED A1_C3_APPDIR)
    set(A1_C3_APPDIR test)
endif()
if(NOT DEFINED A1_C3_APP)
    set(A1_C3_APP test_int1)
endif()
set(_a1_c3_want_test_svc ON)
if(A1_C3_APPDIR STREQUAL "test")
    set(FMP3_APPLNAME ${A1_C3_APP})
    if(A1_C3_APP MATCHES "^test_cpuexc[0-9]+$")
        set(_a1_c3_gen ${CMAKE_BINARY_DIR}/c3_app)
        configure_file(${A1_C3_REPO}/fmp3/fmp3_core/test/${A1_C3_APP}.c ${_a1_c3_gen}/${A1_C3_APP}.c COPYONLY)
        configure_file(${A1_C3_REPO}/fmp3/fmp3_core/test/test_cpuexc.cfg ${_a1_c3_gen}/${A1_C3_APP}.cfg COPYONLY)
        set(FMP3_APPLDIR ${_a1_c3_gen})
        list(APPEND FMP3_INCLUDE_DIRS ${A1_C3_REPO}/fmp3/fmp3_core/test)
    else()
        set(FMP3_APPLDIR ${A1_C3_REPO}/fmp3/fmp3_core/test)
    endif()
elseif(A1_C3_APPDIR STREQUAL "test_ovr")
    set(FMP3_APPLNAME ${A1_C3_APP})
    set(FMP3_APPLDIR  ${A1_C3_REPO}/fmp3/test_ovr)
elseif(A1_C3_APPDIR STREQUAL "app")
    set(FMP3_APPLNAME ${A1_C3_APP})
    set(FMP3_APPLDIR  ${A1_C3_REPO}/fmp3/target/${FMP3_TARGET}/app/${A1_C3_APP})
    set(_a1_c3_want_test_svc OFF)
else()
    message(FATAL_ERROR "A1_C3_APPDIR は test / test_ovr / app のみ（指定=${A1_C3_APPDIR}）")
endif()

#
#  ----------------------------------------------------------------------------
#  seam（実 ESP-IDF 2nd-stage bootloader -> FMP3）: A1_C3_SEAM
#  ----------------------------------------------------------------------------
#  型: cmake/a1_c6_stage1.cmake の A1_C6_SEAM。ON のとき
#    (1) リンカスクリプトを flash XIP 版（esp32c3_xip.ld）へ差し替え、
#    (2) app_desc スタブ（esp/boot/seam_c3_appdesc.c）とエントリスタブ
#        （esp/boot/seam_c3_entry.S）をリンクし、
#    (3) ELF から esp_image（xip/app_xip.bin）を作って bootloader が課す
#        条件を**焼く前に**検査する。
#  既定は OFF＝段3/段4 の経路（Direct Boot）は 1 バイトも変わらない。
#
#  ★この option は add_subdirectory(fmp3/fmp3_core) **より前**に置くこと。
#  A1_C3_LDSCRIPT は target.cmake が configure 中に読むため、後ろに置くと
#  黙って Direct Boot の ld のままになる（「指定した」は「効いている」ではない）。
#
option(A1_C3_SEAM
    "Build the ESP32-C3 seam image (esp_image booted by the real ESP-IDF bootloader)"
    OFF)
if(A1_C3_SEAM)
    set(A1_C3_LDSCRIPT ${A1_C3_REPO}/fmp3/target/${FMP3_TARGET}/esp32c3_xip.ld)
    #  entry スタブの 1 文字マーク（bootloader が jump したことの最小の証拠）。
    #  既定で入れる——「FMP3 が黙っている」のか「bootloader が飛んでいない」のかを
    #  切り分けられない状態で実機へ焼くと、原因が分からないまま時間を溶かす。
    set(A1_C3_SEAM_ENTRY_MARK "0x53" CACHE STRING
        "seam_c3_entry が USJ へ出す 1 バイト（既定 'S'）。空文字で無効")
    if(NOT A1_C3_SEAM_ENTRY_MARK STREQUAL "")
        #  ★ここ（add_subdirectory より前）で FMP3_COMPILE_DEFS へ積むこと。
        #  `set_property(SOURCE ... COMPILE_DEFINITIONS)` は**ディレクトリ単位**で、
        #  fmp は fmp3/fmp3_core で定義されるため、トップレベルから設定しても
        #  届かない（2026-09-23 実測: ビルドは成功し実機も起動するが、
        #  **印字だけが黙って消えていた**——診断が黙って無効化される典型）。
        #  C6 は最初からこの形（a1_c6_stage1.cmake:181）。
        list(APPEND FMP3_COMPILE_DEFS SEAM_C3_ENTRY_MARK=${A1_C3_SEAM_ENTRY_MARK})
    endif()
endif()


message(STATUS "a1-c3: target=${FMP3_TARGET} PRC_NUM=${FMP3_PRC_NUM} app=${FMP3_APPLDIR}/${FMP3_APPLNAME}")

add_subdirectory(fmp3/fmp3_core)

if(_a1_c3_want_test_svc)
    target_sources(fmp PRIVATE ${A1_C3_REPO}/fmp3/fmp3_core/syssvc/test_svc.c)
endif()

#
#  ----------------------------------------------------------------------------
#  段3（2026-09-23）: Direct Boot フラッシュイメージ（fmp_flash.bin）
#  ----------------------------------------------------------------------------
#  出典: asp3_esp_idf asp3/target/esp32c3_espidf/run.cmake（asp 用）。
#  同じイメージ 1 種が**実機と QEMU の両方**で使える:
#    実機 : esptool write-flash 0x0 fmp_flash.bin（ROM が先頭 8 バイトの
#           マジック 0xAEDB041D x2 を見て、フラッシュ全体を MMU へ写し
#           先頭 +8 へ飛ぶ。二段 bootloader も esptool イメージ形式も不要）
#    QEMU : -drive file=fmp_flash.bin,if=mtd,format=raw
#           （esp32c3 マシンは -kernel での ELF 直ロードに対応しない）
#
#  ★なぜ seam ではなく Direct Boot から始めるか（段3 の刻み方）:
#  C3 の seam（実 ESP-IDF bootloader -> FMP3）は**どこにも無い**——asp3 の C3 は
#  Direct Boot だけで、esp32c3_xip.ld は C6 から複製したままの未完成品である
#  （ENTRY が seam_c6_entry のまま）。ここで seam を新造すると「FMP3 が C3 実機で
#  動くか」と「新造した seam 配線が正しいか」の 2 つを同時に変えることになる。
#  まず既に通っている Direct Boot で前者だけを確かめ、seam は後段で足す。
#
#  -j でセクションを明示するのは、.data が空のとき LMA が RAM 番地へ落ちて
#  巨大なイメージができるのを防ぐため（出典のコメント）。--pad-to も LMA と
#  同じ DROM 基準で 4MB（0x3C000000 + 0x400000）。
#
#  `add_custom_command(TARGET fmp ...)` は fmp を作った階層
#  （fmp3/fmp3_core）でしか書けないので、C6 の app_xip と同じく
#  OUTPUT + add_custom_target の形にする（fmp3_core は submodule で無改変）。
set(A1_C3_FLASH_IMAGE ${CMAKE_BINARY_DIR}/fmp_flash.bin)
add_custom_command(OUTPUT ${A1_C3_FLASH_IMAGE}
    COMMENT "C3 Direct Boot: objcopy -> fmp_flash.bin（4MB・0xff 埋め）"
    COMMAND ${CMAKE_OBJCOPY} -O binary
            -j .text -j .rodata -j .data
            --pad-to=0x3C400000 --gap-fill=0xff
            $<TARGET_FILE:fmp> ${A1_C3_FLASH_IMAGE}
    DEPENDS fmp
    VERBATIM)
add_custom_target(fmp_flash ALL DEPENDS ${A1_C3_FLASH_IMAGE})

#  実機へ焼く用の**実使用分だけ**の像（--pad-to を付けない＝LMA の実区間ちょうど）。
#  4MB 版を毎回焼くと 1 本あたり約 2 分かかり、テスト 61 本で 2 時間になる
#  （2026-09-23 実測）。0xff 埋めを削るだけなので中身は同一で、Direct Boot は
#  フラッシュ全体を MMU へ写すだけだから末尾の未書込み領域は誰も参照しない。
#  **末尾 0xff を機械的に削る**やり方は取らない——実データの末尾がたまたま
#  0xff だと消えるため。objcopy に区間を決めさせるのが唯一の正しい根拠。
set(A1_C3_FLASH_IMAGE_MIN ${CMAKE_BINARY_DIR}/fmp_flash_min.bin)
add_custom_command(OUTPUT ${A1_C3_FLASH_IMAGE_MIN}
    COMMENT "C3 Direct Boot: objcopy -> fmp_flash_min.bin（実使用分のみ・書込み用）"
    COMMAND ${CMAKE_OBJCOPY} -O binary
            -j .text -j .rodata -j .data
            $<TARGET_FILE:fmp> ${A1_C3_FLASH_IMAGE_MIN}
    DEPENDS fmp
    VERBATIM)
add_custom_target(fmp_flash_min ALL DEPENDS ${A1_C3_FLASH_IMAGE_MIN})

#
#  seam のソース（add_subdirectory の後＝fmp ターゲットが在る所で積む）
#
if(A1_C3_SEAM)
    target_sources(fmp PRIVATE
        ${A1_C3_REPO}/esp/boot/seam_c3_appdesc.c
        ${A1_C3_REPO}/esp/boot/seam_c3_entry.S)
    #  entry は誰からも参照されない（ld の ENTRY と KEEP でしか繋がらない）ので、
    #  Direct Boot ヘッダと同じ理由で --undefined が要る。段3 の実測参照:
    #  KEEP は既に取り込まれたオブジェクトの節しか守らない。
    target_link_options(fmp PRIVATE -Wl,--undefined=seam_c3_entry)

    #  esptool は idf5.5 の python 環境から（C6/P4 と同じ選び方）。
    #  COMPARE NATURAL なのは辞書順だと py3.9 > py3.12 になるため（C6 の実測）。
    file(GLOB _a1_c3_pys $ENV{HOME}/tools/espressif/python_env/idf5.5_py3.*_env/bin/python)
    if(NOT _a1_c3_pys)
        message(FATAL_ERROR "idf5.5 python (esptool) が見つからない")
    endif()
    list(SORT _a1_c3_pys COMPARE NATURAL)
    list(GET _a1_c3_pys -1 A1_C3_ESPTOOL_PY)

    #  MMU ページサイズ。C3 は固定 64KB（SOC_MMU_PAGE_SIZE_CONFIGURABLE を
    #  定義しない）。bootloader の sdkconfig 実測も CONFIG_MMU_PAGE_SIZE=0x10000
    #  （esp/boot/build_seam_c3_bootloader_esp32c3.sh が毎回印字する）。
    set(A1_C3_MMU_PAGE "0x10000" CACHE STRING "C3 の MMU ページサイズ（固定 64KB）")

    set(A1_C3_XIP_BIN ${CMAKE_BINARY_DIR}/xip/app_xip.bin)
    add_custom_command(
        OUTPUT ${A1_C3_XIP_BIN}
        COMMENT "C3 seam: elf2image + bootloader 要件の検査 -> xip/app_xip.bin"
        COMMAND ${CMAKE_COMMAND} -E env PY=${A1_C3_ESPTOOL_PY} PAGE=${A1_C3_MMU_PAGE}
                OBJCOPY=${CMAKE_OBJCOPY}
                bash ${A1_C3_REPO}/cmake/a1_c3_seam_image.sh
                     $<TARGET_FILE:fmp> ${A1_C3_XIP_BIN}
        DEPENDS fmp ${A1_C3_REPO}/cmake/a1_c3_seam_image.sh
        VERBATIM)
    add_custom_target(app_xip ALL DEPENDS ${A1_C3_XIP_BIN})
endif()

if(A1_C3_APPDIR STREQUAL "test_ovr")
    #
    #  C6（cmake/a1_c6_stage1.cmake:498-524）と同じ理由・同じ対処。
    #  `fmp3/test_ovr/test_common1.cfg` は banner+syslog だけで serial.cfg を
    #  意図的に含まないのに、`fmp3_core/CMakeLists.txt` の `fmp3_add_syssvc(fmp)`
    #  （全ターゲット共通・無改変）が syssvc/serial.c と syssvc/serial_cfg.c を
    #  無条件に足すため、`spinib_table[TNUM_PORT]` の port1 初期化子が
    #  SERIAL_RCV_SEM1 等未定義でビルドできない（実測 2026-09-23: test_ipmmask。
    #  C3 の 61 件中これ 1 件だけが test_ovr）。
    #
    #  ★C3 専用の test_common1.cfg を置いて serial.cfg を足す手は**取らない**。
    #  cfg の INCLUDE() 検索順序（TARGETDIR が test_ovr より先の -I）により
    #  test_ovr を使わない残り全件の `INCLUDE("test_common1.cfg")` を横取りし、
    #  ATT_INI の順序と SERIAL_* の ID を全件で変えてしまう（C6 が fix round 1 で
    #  踏んで撤回した）。SOURCES から事後に外す形なら影響が
    #  A1_C3_APPDIR=test_ovr のビルドだけに閉じる。
    #
    get_target_property(_a1_c3_fmp_srcs fmp SOURCES)
    list(FILTER _a1_c3_fmp_srcs EXCLUDE REGEX "/syssvc/serial(_cfg)?\\.c$")
    set_target_properties(fmp PROPERTIES SOURCES "${_a1_c3_fmp_srcs}")
endif()
