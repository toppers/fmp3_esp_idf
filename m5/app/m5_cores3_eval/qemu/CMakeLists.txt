#
#  M5 評価アプリ QEMU ハーネス（m5/app/m5_cores3_eval/qemu）：自己完結ビルド。
#
#  run_tests_cmake.sh（51件）や seam XIP（root CMakeLists）とは独立。SRAM plain ELF
#    （fmp）を作り QEMU(esp32s3, PRC2) で走らせ、C++ ランタイム＋.ctors 走査＋
#    表示シーケンス（DisplayModel）を実行検証する。土台は m5/compat/test/
#    CMakeLists.txt（1-3）と同一で、リンクする C++ 実体を M5 アプリのものに替えた。
#
#  使い方: m5/app/m5_cores3_eval/qemu/run.sh
#
cmake_minimum_required(VERSION 3.23)

get_filename_component(R "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." REALPATH)
set(TESTDIR ${CMAKE_CURRENT_SOURCE_DIR})
set(M5DIR   ${R}/m5/app/m5_cores3_eval)

#  1-14：tick(CCOMPARE0) 診断計装。seam 側は root CMakeLists.txt の
#  A1_VARIANT=m5 分岐で -D される。QEMU でも target_timer.{h,c}（libfmp3 側で
#  コンパイルされる）に同じ -D を届けないと計装が入らないので
#  FMP3_COMPILE_DEFS へも入れる（test_common だけでは libfmp3 に届かない）。
set(FMP3_COMPILE_DEFS TOPPERS_QEMU TOPPERS_M5_TICK_DIAG)
set(FMP3_INCLUDE_DIRS ${R}/fmp3/test_ovr ${R}/fmp3/fmp3_core/test ${TESTDIR})

project(m5_cores3_eval_qemu C CXX ASM)

set(FMP3_TARGET       esp32s3_devkitc_gcc)
set(FMP3_TARGET_DIR   ${R}/fmp3/target/esp32s3_devkitc_gcc)
set(FMP3_LIBRARY_ONLY ON)
#  BL-H-4（2026-08-08）: 1コアへ変更した。TNUM_PRCID=2 が唯一必要としていたのは
#  crit_nest_test.c の test(F)（PRC2から意図的にM5CRIT規約違反を起こし、コア0
#  単一文脈規約の検出器が発火することを見る）だけで、IPI/SMPディスパッチ自体の
#  検証はこのハーネスに元々無い（test_objs/m5gfx_objsのどちらにもchip_ipi.c等が
#  列挙されていない）。2コアのままだと2つの理由で最後まで通らなかった：
#  (1) m5_heap.c がM5_HEAP_XCORE_LOCK未設定で#error（別件・単独では解消可）。
#  (2) BL-H-2でM5CRITの2コア実装をper-core化した結果、test(A)-(E)が直接参照する
#  大域スカラ（esp_shim_m5_crit_nest等）が1コア専用分岐にしか無くなり、(1)を
#  直してもリンクできなくなった。test(A)-(E)は本番実装が実際に出荷される経路
#  （1コア）を検証しており、test(F)より価値が高いと判断し1コア化を選んだ。
#  test(F)専用のPRC2機構（m5_crit_viol_prc2_task/m5_crit_core_viol_test）は
#  crit_nest_test.c・m5_qemu.cfg・m5_qemu_main.c側で`#if TNUM_PRCID>=2`により
#  除外した（BL-H-2でM5CRITの「単一コア専用実装への意図的な2コアアクセス」
#  という検証対象自体が2コア分岐から消えたため、復活させる意義も薄い）。
#  詳細 非公開作業記録/20260808-m5crit-lx6-xcore-safe/README.md §3-2。
set(FMP3_PRC_NUM      1)

set(FMP3_APPLDIR  ${TESTDIR})
set(FMP3_APPLNAME m5_qemu)

add_subdirectory(${R}/fmp3/fmp3_core ${CMAKE_BINARY_DIR}/fmp3_core_build)

set(GEN_DIR ${CMAKE_BINARY_DIR}/generated)

#  共通 include / 定義（fmp3/test_cmake と同じ）
add_library(test_common INTERFACE)
target_compile_definitions(test_common INTERFACE
    TOPPERS_QEMU TOPPERS_OMIT_TECS OMIT_DATA_INIT TNUM_PRCID=1
    #  M5_QEMU_HARNESS：本ハーネス**だけ**で定義される識別マクロ。
    #    m5_cores3_eval_gfx.cpp の (a) 冒頭 USJ 起動待ち ~2.6s と
    #    (b) liveness ループ 60s を QEMU 用に短縮するのに使う。
    #    esp_rom_delay_us は CCOUNT ビジーウェイトで、QEMU では実時間の
    #    ~4-5 倍のウォールクロックを消費する（実測：40s 採取で FMP3 時間 ~9s）。
    #    seam 実機ビルド（root CMakeLists.txt）では未定義＝実機挙動は不変。
    M5_QEMU_HARNESS
    #  1-14：tick(CCOMPARE0) 診断計装。seam 側は CMakeLists.txt の
    #  A1_VARIANT=m5 分岐で -D される。QEMU でも同じコードを踏ませて
    #  「計装そのものが動く」ことの positive control を取る。
    TOPPERS_M5_TICK_DIAG)
target_include_directories(test_common INTERFACE
    ${R}/fmp3/fmp3_core/include
    ${R}/fmp3/target/esp32s3_devkitc_gcc
    ${R}/fmp3/arch/xtensa_gcc/esp32s3
    ${R}/fmp3/arch/xtensa_gcc/common
    ${R}/fmp3/fmp3_core/arch/gcc
    ${R}/fmp3/fmp3_core
    ${R}/fmp3/test_ovr
    ${R}/fmp3/fmp3_core/test
    ${R}/esp/shim              # esp_shim.h / esp_shim_public.h
    ${R}/m5/shim               # m5_diag_core.h（2026-08-01に旧m5_diag.cから分離）
    ${R}/m5/compat         # cxx_runtime.h
    ${M5DIR}
    ${GEN_DIR}
    ${R}/fmp3/fmp3_core/tecs_kernel)

#  C オブジェクト（driver + heap + syssvc + library + chip_serial + stub）。
#  ヒープは M5 の実ヒープ（m5_heap.c（旧 m5_display_smoke_heap.c））を使う（1-3 の bump 版
#    shim_arena.c ではなく、seam XIP と同じ first-fit・free 結合）。
add_library(test_objs OBJECT
    ${TESTDIR}/m5_qemu_main.c
    #  1-13：診断計装（m5_log_now / m5_wdt_dump / m5_mark* / m5_spin_cyc_handler /
    #    m5_ctr[]）。m5/shim/*.c と m5_heap.c（旧 m5_display_smoke_heap.c） がこれらを参照するので
    #    本ハーネスにも必要。1-12 まではここに実体が無く、QEMU ハーネスは
    #    undefined reference でリンクできない状態だった（1-13 で復旧）。
    #    2026-08-01：m5_diag.c を共有基盤(m5_diag_core.c)と投機的診断
    #    (m5_diag_investigate.c)へ分離。両方とも必要。
    ${R}/m5/shim/m5_diag_core.c
    ${M5DIR}/m5_diag_investigate.c
    ${R}/m5/shim/m5_heap.c		# 旧 m5_display_smoke_heap.c（2026-08-01 m5/shim/ へ移動）
    #  B-3（2026-07-21）：クリティカルセクションのネスト検証
    #    （positive control ＝本番マクロ経路／negative control ＝欠陥実装の複製）。
    #    実体（esp_shim_int_disable/restore ＋ ネスト対応 enter/exit）は
    #      m5/compat/esp_shim_m5_ext.c にあり、本ファイル下方の m5gfx_objs が
    #      既に列挙している（root CMakeLists.txt の m5_gfx_objs も同様）。
    #      ここで再列挙すると重複定義になるので**足さないこと**。
    ${R}/m5/compat/test/crit_nest_test.c
    ${R}/fmp3/fmp3_core/syssvc/syslog.c
    ${R}/fmp3/fmp3_core/syssvc/banner.c
    ${R}/fmp3/fmp3_core/syssvc/test_svc.c
    ${R}/fmp3/arch/xtensa_gcc/esp32s3/chip_serial.c
    ${R}/fmp3/fmp3_core/library/log_output.c
    ${R}/fmp3/fmp3_core/library/vasyslog.c
    ${R}/fmp3/fmp3_core/library/t_perror.c
    ${R}/fmp3/fmp3_core/library/strerror.c
    ${R}/fmp3/test_ovr/sio_cbr_stub.c
    ${R}/fmp3/test_ovr/rand_stub.c)
#  negative control 注入（run.sh の M5_QEMU_NC）。CMake のキャッシュ変数は
#    自動ではコンパイル定義にならないので、ここで明示的に伝播させる。
#    （これを忘れると -DM5_QEMU_NC=... が黙殺され、NC が全部 PASS する＝
#      2026-07-21 実測でこの罠を踏んだ。）
if(DEFINED M5_QEMU_NC AND NOT M5_QEMU_NC STREQUAL "0")
    target_compile_definitions(test_objs PRIVATE M5_QEMU_NC=${M5_QEMU_NC})
    message(STATUS "M5 QEMU harness: negative control M5_QEMU_NC=${M5_QEMU_NC} 有効")
endif()
#  ------------------------------------------------------------------------
#  S6（2026-07-21）観測系の修復スイッチ。root CMakeLists.txt（seam）の
#    同名 option と**同じ既定・同じ意味**にしてある。理由と実測根拠は
#    非公開作業記録/20260721-m5-stage2/S5-analysis.md §7・§9 と root 側のコメント。
#    ここに置く目的は、seam（実機）へ焼く前に **QEMU で before/after を実測比較**
#    できるようにすることである（片方だけ直すと「QEMU で確かめた」が実機で
#    成り立たなくなる）。
#  ------------------------------------------------------------------------
option(M5_DIAG_VERBOSE "段階1 の周期ダンプ（[WT]/[HB]/[CON]/[I2C]/[PS]/[SPIN]）を出す" OFF)
option(M5_DIAG_STAGE1  "段階1 の調査用診断（[DIAG-*]/[RECAP]/[PC-*]）を出す" OFF)
set(M5_DIAG_DEFS "")
if(M5_DIAG_VERBOSE)
    list(APPEND M5_DIAG_DEFS M5_DIAG_VERBOSE)
endif()
if(M5_DIAG_STAGE1)
    list(APPEND M5_DIAG_DEFS M5_DIAG_STAGE1)
endif()
if(M5_DIAG_DEFS)
    target_compile_definitions(test_objs PRIVATE ${M5_DIAG_DEFS})
endif()
#  S6-c #3（2026-07-22）：診断スイッチを **m5gfx_objs にも**届ける。
#    m5_cores3_eval_gfx.cpp は test_objs ではなく m5gfx_objs 側に居るため、
#    従来 M5_DIAG_STAGE1 が**一度も届いていなかった**（＝同ファイルの m5_log_now 直書き
#    が既定 OFF の網から漏れて常に出ていた理由）。ゲートを足すだけだと「-D を渡しても
#    復活しない＝再実演できない死んだコード」になるので、伝播も同時に直す。
#    m5gfx_objs は下方で定義されるので、伝播は同ターゲット定義の直後で行う
#      （ここでは変数を用意するだけ）。実際の適用箇所を検索しやすいよう
#      M5_DIAG_DEFS という同じ変数名を使う。
#  「-D が黙って無視される」罠（本日 3 件の無効 NC のうち 1 件）の検出用に、
#    実際に付いた定義を configure ログへ必ず出す。run.sh がこの行を grep する。
message(STATUS "M5 QEMU harness: diag defs = [${M5_DIAG_DEFS}]")
target_compile_options(test_objs PRIVATE -O2 -Wall -g -mlongcalls)
target_link_libraries(test_objs PRIVATE test_common)
#  B-3：crit_nest_test.c が m5/compat/freertos/FreeRTOS.h を include する。
target_include_directories(test_objs PRIVATE ${R}/m5/compat/freertos)
add_dependencies(test_objs generate_cfg_gen_files)

#  C++ オブジェクト（実 cxx_runtime.cpp + M5 アプリ C++）。seam XIP と同一フラグ。
add_library(test_cxx OBJECT
    ${R}/m5/compat/cxx_runtime.cpp
    ${M5DIR}/m5_display_smoke_app.cpp)
target_compile_options(test_cxx PRIVATE
    -O2 -Wall -g -mlongcalls
    -fno-exceptions -fno-rtti -fno-threadsafe-statics -std=gnu++17)
target_link_libraries(test_cxx PRIVATE test_common)
add_dependencies(test_cxx generate_cfg_gen_files)

#  start.S（ALLFUNC + -I kernel）
add_library(test_start OBJECT
    ${R}/fmp3/arch/xtensa_gcc/common/start.S)
target_compile_options(test_start PRIVATE -O2 -g -mlongcalls)
target_link_libraries(test_start PRIVATE test_common)
target_compile_definitions(test_start PRIVATE ALLFUNC)
target_include_directories(test_start PRIVATE ${R}/fmp3/fmp3_core/kernel)
add_dependencies(test_start generate_cfg_gen_files)

#  ------------------------------------------------------------------------
#  実 M5GFX（1-5）：M5GFX.cpp + lgfx 全 TU（e-paper 除く）＋ §4/§6 スタブを
#  ESP-IDF ヘッダ集合＋force-include prelude でビルドし，SRAM ELF へ足す。
#  root CMakeLists の m5_gfx_objs と同一構成（QEMU 実行検証用）。
#  ------------------------------------------------------------------------
file(READ ${R}/esp/boot/build_incflags_esp32s3_espidf.txt _m5inc_raw)
string(REPLACE "@REPO@"   "${R}"        _m5inc_raw "${_m5inc_raw}")
string(REPLACE "@ESPIDF@" "${R}/esp-idf" _m5inc_raw "${_m5inc_raw}")
string(STRIP "${_m5inc_raw}" _m5inc_raw)
separate_arguments(_m5inc_list UNIX_COMMAND "${_m5inc_raw}")
set(M5_IDF_INC "")
set(M5_IDF_DEFS "")
set(_m5_skipnext OFF)
foreach(tok ${_m5inc_list})
    if(_m5_skipnext)
        set(_m5_skipnext OFF)
    elseif(tok STREQUAL "-include")
        set(_m5_skipnext ON)
    elseif(tok MATCHES "^-I(.+)$")
        if(NOT CMAKE_MATCH_1 STREQUAL "${R}/esp/config/esp32/hal_stub_include")
            list(APPEND M5_IDF_INC ${CMAKE_MATCH_1})
        endif()
    elseif(tok MATCHES "^-D")
        list(APPEND M5_IDF_DEFS ${tok})
    endif()
endforeach()
list(APPEND M5_IDF_INC
    ${R}/esp-idf/components/esp_driver_i2c/include
    ${R}/esp-idf/components/driver/i2c/include
    ${R}/esp-idf/components/esp_driver_spi/include
    ${R}/esp-idf/components/esp_driver_gpio/include
    ${R}/esp-idf/components/esp_hw_support/dma/include
    ${R}/esp-idf/components/nvs_flash/include
    ${R}/esp-idf/components/esp_driver_ledc/include
    ${R}/m5/idf_compat
    ${R}/m5/M5GFX/src)

file(GLOB _m5gfx_cpp
    ${R}/m5/M5GFX/src/*.cpp
    ${R}/m5/M5GFX/src/lgfx/v1/*.cpp
    ${R}/m5/M5GFX/src/lgfx/v1/misc/*.cpp
    ${R}/m5/M5GFX/src/lgfx/v1/panel/*.cpp
    ${R}/m5/M5GFX/src/lgfx/v1/platforms/esp32/*.cpp
    ${R}/m5/M5GFX/src/lgfx/v1/platforms/esp32c3/*.cpp
    ${R}/m5/M5GFX/src/lgfx/v1/platforms/esp32s2/*.cpp
    ${R}/m5/M5GFX/src/lgfx/v1/platforms/esp32s3/*.cpp
    ${R}/m5/M5GFX/src/lgfx/v1/platforms/esp32p4/*.cpp
    ${R}/m5/M5GFX/src/lgfx/v1/touch/*.cpp)
list(FILTER _m5gfx_cpp EXCLUDE REGEX "platforms/esp32/(Bus_EPD|Panel_EPD)\\.cpp$")
file(GLOB _m5gfx_c
    ${R}/m5/M5GFX/src/lgfx/Fonts/efont/*.c
    ${R}/m5/M5GFX/src/lgfx/Fonts/IPA/*.c
    ${R}/m5/M5GFX/src/lgfx/utility/*.c)

add_library(m5gfx_objs OBJECT
    ${_m5gfx_cpp} ${_m5gfx_c}
    ${M5DIR}/m5_cores3_eval_gfx.cpp
    ${R}/m5/shim/m5_spi_bus_stub.c
    ${R}/m5/shim/m5_gpio_stub.c
    ${R}/m5/shim/m5_idf_stubs.c
    ${R}/m5/shim/m5_kernel_shim.c
    #  libc の free() と M5 アリーナの橋渡し（2026-07-26）。
    #    QEMU に入れておかないと、この変更に対して QEMU は**何の検査にもならない**。
    ${R}/m5/shim/m5_libc_alloc_bridge.c
    #  S2：スタブ踏破トレース（m5_idf_stubs.c の M5_STUB_HIT が要求）。
    #  seam m5 ビルド（root CMakeLists.txt の m5_gfx_objs）と同じファイル。
    ${R}/m5/shim/m5_stub_trace.c
    ${R}/m5/shim/m5_libcxx_glue.c
    ${R}/m5/compat/esp_shim_m5_ext.c
    ${R}/esp-idf/components/soc/esp32s3/i2c_periph.c
    ${R}/esp-idf/components/soc/esp32s3/gpio_periph.c)
target_link_libraries(m5gfx_objs PRIVATE test_common)
target_include_directories(m5gfx_objs PRIVATE
    ${R}/m5/compat/freertos ${R}/m5/compat ${R}/esp/shim
    ${R}/fmp3/fmp3_core/kernel
    ${M5_IDF_INC})
target_compile_definitions(m5gfx_objs PRIVATE ${M5_IDF_DEFS})
#  S6-c #3：診断スイッチ（M5_DIAG_STAGE1/M5_DIAG_VERBOSE）を m5_cores3_eval_gfx.cpp
#    へ届ける。M5GFX submodule 側はこれらのマクロ名を一切使わないので影響しない
#    （実測: grep で 0 件）。既定は空リストなので既定ビルドの出力は不変。
if(M5_DIAG_DEFS)
    target_compile_definitions(m5gfx_objs PRIVATE ${M5_DIAG_DEFS})
endif()
target_compile_options(m5gfx_objs PRIVATE
    -O2 -g -mlongcalls -ffunction-sections -fdata-sections
    "SHELL:$<$<COMPILE_LANGUAGE:CXX>:-include ${R}/m5/idf_compat/m5_idf_prelude.h>"
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>
    $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>)
add_dependencies(m5gfx_objs generate_cfg_gen_files)

#  ------------------------------------------------------------------------
#  S3（2026-07-21）：M5Unified を QEMU ハーネスへリンクする。
#
#  S2 の申し送り（S2-stubs.md §8-1）＝「QEMU ハーネスに M5Unified はまだ入って
#  いない」への対応。root CMakeLists.txt の A1_VARIANT=m5 分岐の m5_unified_objs
#  と**同一構成**（同じソース集合・同じ include・同じ force-include）にする。
#
#  option M5U_QEMU（既定 ON）で丸ごと外せる＝S2 以前（M5GFX 直叩きのみ）の
#  構成へ戻せる。
#  ------------------------------------------------------------------------
option(M5U_QEMU "QEMU ハーネスに M5Unified をリンクし M5.begin() を実行する" ON)
if(M5U_QEMU)
    file(GLOB _m5uni_cpp
        ${R}/m5/M5Unified/src/*.cpp
        ${R}/m5/M5Unified/src/utility/*.cpp
        ${R}/m5/M5Unified/src/utility/imu/*.cpp
        ${R}/m5/M5Unified/src/utility/led/*.cpp
        ${R}/m5/M5Unified/src/utility/power/*.cpp
        ${R}/m5/M5Unified/src/utility/rtc/*.cpp)
    #  Speaker/Mic は ulTaskNotifyTake/xTaskNotifyGive 未宣言で**コンパイル**が
    #  落ちる（S1 §3 実測）。root と同じく除外する。
    list(FILTER _m5uni_cpp EXCLUDE REGEX "utility/(Speaker|Mic)_Class\\.cpp$")

    add_library(m5uni_objs OBJECT ${_m5uni_cpp}
        ${M5DIR}/m5_unified_smoke.cpp
        #  2026-07-22 分離: センサ読み出し（IMU/RTC/AW9523/LTR）。
        #  由来も目的も違うものが 1,352 行に同居していたため。
        ${M5DIR}/m5_sensors.cpp        # M5.begin() アンカー（S2 と同一 TU）
        #  LTR-553ALS 最小ドライバ（2026-07-22）。M5Unified のヘッダを使うので
        #  m5_unified_objs 側に置く（m5_gfx_objs では include 集合が違う）。
        ${R}/m5/drivers/m5_ltr553.cpp
        ${R}/m5/shim/m5_unified_stubs.c) # S2 の 18 本 + esp_restart
    target_link_libraries(m5uni_objs PRIVATE test_common)
    target_include_directories(m5uni_objs PRIVATE
        ${R}/m5/compat/freertos ${R}/m5/compat ${R}/esp/shim
        ${R}/fmp3/fmp3_core/kernel
        ${R}/m5/M5Unified/src
        #  S1 実測: M5Unified.hpp は Speaker/Mic ヘッダを無条件 include する。
        ${R}/esp-idf/components/esp_driver_i2s/include
        ${R}/esp-idf/components/esp_driver_rmt/include
        ${R}/esp-idf/components/driver/deprecated
        ${R}/esp-idf/components/esp_adc/include
        ${R}/esp-idf/components/esp_adc/deprecated/include
        ${R}/esp-idf/components/esp_adc/interface
        ${R}/esp-idf/components/esp_adc/esp32s3/include
        ${M5_IDF_INC})
    #  S6-a：描画＋生存ループ（m5_unified_smoke.cpp の m5_unified_draw_s6a）。
    #    root CMakeLists.txt と同名の option。QEMU 既定は **OFF**（実機 seam 側は ON）。
    #    ここを書き忘れると `-DM5U_S6A_DRAW=ON` が**黙って無視され**、
    #      「[S6A] が 1 行も出ない」＝「経路が無い」と誤読する。実際に 1 度踏んだ。
    #      下の message(STATUS) と run.sh の DIAG CHECK がこれを検出する。
    option(M5U_S6A_DRAW "S6-a: M5.begin() 後に描画＋生存ループ" OFF)
    #  S6-b：タッチ実操作（NC 窓／PC 窓）。QEMU 既定は OFF。
    #    QEMU にタッチパネルは無いので「押下ゼロ」が**正常**である。
    #      run.sh の合否は従来どおり M5_QEMU_RESULT: PASS の有無で決め、
    #      押下件数では**判定しない**（QEMU で FAIL に見えてはならない）。
    option(M5U_S6B_TOUCH "S6-b: タッチ実操作（NC/PC 窓）" OFF)
    #  S6-b の negative control（合成タッチ注入）。**実機へ焼くビルドでは必ず OFF**。
    option(M5U_S6B_NC_FAKE "S6-b NC: 合成タッチを注入（HW 無しで判定ロジックを実演）" OFF)
    set(M5U_DRAW_DEFS "")
    if(M5U_S6A_DRAW)
        list(APPEND M5U_DRAW_DEFS M5U_S6A_DRAW)
    endif()
    if(M5U_S6B_TOUCH)
        list(APPEND M5U_DRAW_DEFS M5U_S6B_TOUCH)
    endif()
    if(M5U_S6B_NC_FAKE)
        list(APPEND M5U_DRAW_DEFS M5U_S6B_NC_FAKE)
    endif()
    message(STATUS "M5 QEMU harness: s6a draw = [${M5U_DRAW_DEFS}]")
    target_compile_definitions(m5uni_objs PRIVATE ${M5_IDF_DEFS} ${M5U_DRAW_DEFS})
    target_compile_options(m5uni_objs PRIVATE
        -O2 -g -mlongcalls -ffunction-sections -fdata-sections
        "SHELL:$<$<COMPILE_LANGUAGE:CXX>:-include ${R}/m5/idf_compat/m5_idf_prelude.h>"
        #  S1 実測: Power_Class.cpp は esp_restart() を <esp_system.h> 無しで呼ぶ。
        "SHELL:$<$<COMPILE_LANGUAGE:CXX>:-include esp_system.h>"
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>
        $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>)
    add_dependencies(m5uni_objs generate_cfg_gen_files)
    #  m5_qemu_main.c から m5_unified_run() を呼ぶ（root の seam_objs と同じ流儀）。
    target_compile_definitions(test_objs PRIVATE TOPPERS_M5_UNIFIED)

    #  begin() 段階トレース（m5/shim/m5_begin_trace.c）。
    #    submodule 無改変で `M5.begin()` の内部進行を観測するため、リンカの
    #    --wrap で begin() が呼ぶ非 inline メンバ関数を横取りする。
    #    mangled 名が実在しなければ __real_* が未定義のまま残り**リンクが落ちる**
    #    ＝「-D が黙殺される」型の無効 NC にはなり得ない（fail-closed）。
    add_library(m5bt_objs OBJECT ${R}/m5/shim/trace/m5_begin_trace.c)
    target_link_libraries(m5bt_objs PRIVATE test_common)
    target_compile_options(m5bt_objs PRIVATE -O2 -Wall -g -mlongcalls)
    if(DEFINED M5_QEMU_NC AND NOT M5_QEMU_NC STREQUAL "0")
        target_compile_definitions(m5bt_objs PRIVATE M5_QEMU_NC=${M5_QEMU_NC})
    endif()
    add_dependencies(m5bt_objs generate_cfg_gen_files)

    set(M5_BEGIN_WRAP_SYMS
        _ZN5m5gfx5M5GFX9init_implEbb
        _ZN2m59M5Unified16_check_boardtypeEN4lgfx6boards7board_tE
        _ZN2m59M5Unified13_setup_pinmapEN4lgfx6boards7board_tE
        _ZN2m59M5Unified10_setup_i2cEN4lgfx6boards7board_tE
        _ZN2m59M5Unified10_setup_ledEN4lgfx6boards7board_tE
        _ZN2m59M5Unified6_beginERKNS0_8config_tE
        _ZN2m511Power_Class5beginEv
        _ZN2m59M5Unified12_begin_audioERNS0_8config_tE
        _ZN2m59M5Unified6updateEv
        _ZN2m59M5Unified14_begin_rtc_imuERKNS0_8config_tE
        _ZN2m59RTC_Class5beginEPNS_9I2C_ClassEN4lgfx6boards7board_tE
        _ZN2m59IMU_Class5beginEPNS_9I2C_ClassEN4lgfx6boards7board_tE
        _ZN4lgfx2v112Touch_FT5x064initEv)
    #  NC=5：wrap 名を 1 文字壊す（fail-closed の実演。リンクが落ちるはず）。
    if(DEFINED M5_QEMU_NC AND M5_QEMU_NC STREQUAL "5")
        list(TRANSFORM M5_BEGIN_WRAP_SYMS REPLACE "^_ZN2m511Power_Class5beginEv$"
             "_ZN2m511Power_Class5beginEX")
        message(STATUS "M5 QEMU harness: negative control M5_QEMU_NC=5 有効"
                       "（--wrap 名を意図的に破壊：リンクが落ちるべき）")
    endif()
    set(M5_BEGIN_WRAP_OPTS "")
    foreach(_s ${M5_BEGIN_WRAP_SYMS})
        list(APPEND M5_BEGIN_WRAP_OPTS -Wl,--wrap=${_s})
    endforeach()
    message(STATUS "M5 QEMU harness: M5Unified linked (M5U_QEMU=ON), "
                   "begin-trace wraps=${M5_BEGIN_WRAP_SYMS}")
else()
    set(M5_BEGIN_WRAP_OPTS "")
    message(STATUS "M5 QEMU harness: M5U_QEMU=OFF（M5Unified を外す＝S2 以前の構成）")
endif()

#  plain fmp ELF（SRAM リンク・devkitc.ld＝.ctors 集約版）。C++ を含むので CXX ドライバ。
#  S3：M5Unified を足すと既定 ld（IRAM 160k）では .text が 35,480B 溢れる（実測）。
#    既定 ld は QEMU 機能テスト 51 件が共有する資産なので**触らず**、本ハーネス
#    専用のコピー（MEMORY だけ差し替え・SECTIONS 同一）を使う。詳細は同ファイル冒頭。
if(M5U_QEMU)
    set(LDSCRIPT ${TESTDIR}/m5_qemu_sram.ld)
else()
    set(LDSCRIPT ${R}/fmp3/target/esp32s3_devkitc_gcc/esp32s3_devkitc.ld)
endif()
#  実 M5GFX は register-block シンボル（GPIO/I2C0/SYSTEM/SPI2）を参照するので
#  peripherals.ld も併用（SRAM でも register 絶対アドレスは同一）。
set(PERIPHLD ${R}/esp-idf/components/soc/esp32s3/ld/esp32s3.peripherals.ld)
#  ROM 関数（esp_rom_delay_us / gpio_matrix_out / esp_rom_gpio_connect_*）は
#  ROM リンカスクリプトで解決（seam 既定と同じ）。SRAM ハーネスは従来 ROM 関数を
#  使わなかったため未リンクだった。
set(ROMLD    ${R}/esp-idf/components/esp_rom/esp32s3/ld/esp32s3.rom.ld)
set(ROMAPILD ${R}/esp-idf/components/esp_rom/esp32s3/ld/esp32s3.rom.api.ld)

set(M5_EXTRA_OBJS "")
if(M5U_QEMU)
    list(APPEND M5_EXTRA_OBJS $<TARGET_OBJECTS:m5uni_objs> $<TARGET_OBJECTS:m5bt_objs>)
endif()

add_executable(fmp
    $<TARGET_OBJECTS:test_start>
    $<TARGET_OBJECTS:test_objs>
    $<TARGET_OBJECTS:test_cxx>
    $<TARGET_OBJECTS:m5gfx_objs>
    ${M5_EXTRA_OBJS})
set_target_properties(fmp PROPERTIES LINKER_LANGUAGE CXX)
#  実 M5GFX は std::list/__throw_*（libstdc++）と roundf/sqrt（libm）を要する。
#  operator new/delete は cxx_runtime.cpp が strong 定義（libstdc++ 版は不使用）。
#  未参照フォント/コードは --gc-sections で除去（CJK フォント ~40MB > SRAM 対策）。
target_link_libraries(fmp PRIVATE fmp3 stdc++ m c gcc)
target_link_options(fmp PRIVATE -nostdlib -mlongcalls
    ${M5_BEGIN_WRAP_OPTS}
    -Wl,--gc-sections
    -Wl,-T,${LDSCRIPT} -Wl,-T,${PERIPHLD} -Wl,-T,${ROMLD} -Wl,-T,${ROMAPILD})
set_property(TARGET fmp APPEND PROPERTY LINK_DEPENDS ${LDSCRIPT} ${PERIPHLD} ${ROMLD} ${ROMAPILD})
