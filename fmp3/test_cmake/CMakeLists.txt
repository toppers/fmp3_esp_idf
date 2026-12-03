#
#  A1 gate: FMP3 機能テスト（fmp3_core/test/test_*.c）を CMake で plain fmp ELF
#  としてビルドするための外部コンシューマ。
#
#  これは seam（app_xip.bin）とは別物である。テストは SRAM リンク
#    （esp32s3_devkitc.ld）で plain な `fmp` ELF を作り、QEMU で TTSP_RESULT を
#    採る。classic の scripts/run_tests.sh が configure.rb で作るものの CMake 版。
#
#  classic 対応（scripts/run_tests.sh の 1 テスト分）:
#    ruby configure.rb -T esp32s3_devkitc_gcc -D $FMP3 -w \
#      -a "$REPO/test_ovr $FMP3/test" -A <test> [-c test_cpuexc.cfg] \
#      -S "syslog.o banner.o test_svc.o sio_cbr_stub.o rand_stub.o" \
#      -o "-DTOPPERS_QEMU" PRC_NUM=2
#    → 最終リンク（実測 build.log）:
#      start.o <test>.o log_output.o vasyslog.o t_perror.o strerror.o
#      chip_serial.o syslog.o banner.o test_svc.o sio_cbr_stub.o rand_stub.o
#      kernel_cfg.o  -lkernel -lc -lgcc  （-nostdlib -mlongcalls -Wl,-T,SRAM.ld）
#
#  fmp3_core は無改変（FMP3_LIBRARY_ONLY=ON で add_subdirectory）。三点セット
#    （repo-root target/arch）・toolchain も無改変。fmp3_add_syssvc() は使わない
#    （それは serial/serial_cfg/logtask を積むが、テストは test_ovr の
#    test_common1.cfg 差し替え版で serial.cfg を外し、代わりに test_svc+stub を使う）。
#
#  使い方:
#    cmake -S fmp3/test_cmake -B build/tcmake/<test> -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-xtensa-esp32s3.cmake \
#      -DTEST_NAME=<test>
#    cmake --build build/tcmake/<test>
#    → build/tcmake/<test>/fmp が plain ELF。scripts/run_qemu.sh で実行。
#
cmake_minimum_required(VERSION 3.23)

if(NOT DEFINED TEST_NAME)
    message(FATAL_ERROR "-DTEST_NAME=<test>（例: test_int1）を指定すること")
endif()

#  repo-root（この CMakeLists の 2 つ上。2026-08-01 に test_ovr と共に fmp3/ 配下へ移動）
get_filename_component(R "${CMAKE_CURRENT_SOURCE_DIR}/../.." REALPATH)

#  アプリソースは fmp3_core/test/<TEST_NAME>.c。無ければ test_ovr/<TEST_NAME>.c
#  （repo-local override 側のテスト。例: test_ipmmask）を試す。
#  classic の -a "$REPO/test_ovr $FMP3/test" が両方探していたのと同じ探索順。
#  2026-08-05（段9）: 第 3 の探索先として fmp3/app/<TEST_NAME>/ を足した
#  （ポート側 probe 用。例: dynisr_probe）。run_tests_cmake.sh の対象一覧は
#  test_*.c の glob なので、名前が test_ で始まらない probe が 53 件へ
#  紛れ込むことは無い（対象集合は不変）。
set(APPDIR ${R}/fmp3/fmp3_core/test)
set(APP_SRC ${APPDIR}/${TEST_NAME}.c)
if(NOT EXISTS ${APP_SRC})
    set(APPDIR ${R}/fmp3/test_ovr)
    set(APP_SRC ${APPDIR}/${TEST_NAME}.c)
endif()
if(NOT EXISTS ${APP_SRC})
    set(APPDIR ${R}/fmp3/app/${TEST_NAME})
    set(APP_SRC ${APPDIR}/${TEST_NAME}.c)
endif()
if(NOT EXISTS ${APP_SRC})
    message(FATAL_ERROR "テストソースが無い: ${R}/fmp3/fmp3_core/test/${TEST_NAME}.c にも ${R}/fmp3/test_ovr/${TEST_NAME}.c にも ${R}/fmp3/app/${TEST_NAME}/${TEST_NAME}.c にも無い")
endif()

#  cfg のベース名。classic は `-c` 未指定なら APPLNAME.cfg（configure.rb:247）。
#  test_cpuexc[N] は共通の test_cpuexc.cfg（fmp3_core/test 固定）を使う
#  （run_tests.sh の -c 指定に相当）。それ以外は APP_SRC と同じディレクトリの
#  cfg を使う（test_ovr 由来のテストは test_ovr/<name>.cfg）。
if(TEST_NAME MATCHES "^test_cpuexc[0-9]+$")
    set(CFG_BASE test_cpuexc)
    set(CFGDIR ${R}/fmp3/fmp3_core/test)
else()
    set(CFG_BASE ${TEST_NAME})
    set(CFGDIR ${APPDIR})
endif()
if(NOT EXISTS ${CFGDIR}/${CFG_BASE}.cfg)
    message(FATAL_ERROR "cfg が無い: ${CFGDIR}/${CFG_BASE}.cfg")
endif()

#
#  ---- fmp3_core（libfmp3.a まで）へ渡す設定（add_subdirectory より前） ----
#
#  classic の -o "-DTOPPERS_QEMU" は全 .o に効く（kernel/arch/target 含む）。
#  三点セットが TOPPERS_OMIT_TECS(target.cmake) / OMIT_DATA_INIT(chip.cmake) を、
#  FMP3_PRC_NUM=2 が TNUM_PRCID=2 を後で APPEND する。
set(FMP3_COMPILE_DEFS TOPPERS_QEMU)

#  cfg パス1/2 が INCLUDE("test_common1.cfg") を test_ovr の差し替え版で解決できるよう
#  test_ovr を include 探索路の先頭に置く（classic の -a "$REPO/test_ovr $FMP3/test" 相当）。
set(FMP3_INCLUDE_DIRS ${R}/fmp3/test_ovr ${R}/fmp3/fmp3_core/test)

#  2026-08-05（段12）: shim probe は INCLUDE("esp_shim.cfg") を解決する必要がある
#  （esp_shim.c のコンパイルに静的プールの ID が要る。実測）。
#  add_subdirectory より前でなければ効かない。
if(XCORE_SHIM_PROBE)
    list(APPEND FMP3_INCLUDE_DIRS ${R}/esp/shim)
endif()

project(fmp3_test_consumer C ASM)

#
#  ソースパス非依存化（repo-root CMakeLists.txt と同じ処置・理由もそちらのコメント参照）。
#  ここは repo-root とは**別の独立したエントリポイント**なので、同じ処置を各々に置く
#  必要がある（root の add_compile_options はここには届かない）。
#  マップ元は CMAKE_SOURCE_DIR（=<repo>/test_cmake）ではなく ${R}（=repo-root）である。
#    ソースは全て ${R}/fmp3/… で渡されるため。BINARY_DIR を**後**に置く理由も root と同じ
#    （gcc は後に現れたマップが勝つ。実測 14.2.0）。
#
#
#  2026-08-07（BL-C-1 / LM-W-6）: **`${R}` だけでは足りなかった。**
#
#  `${R}` は REALPATH（物理パス）である。ところが symlink の綴りで起動すると、
#  ソースは**起動時の綴りのまま**コンパイラへ渡る経路がある
#  （`CMAKE_HOME_DIRECTORY` が symlink 綴りになり、`add_subdirectory` 側の
#   `CMAKE_CURRENT_SOURCE_DIR` がそれを引き継ぐ）。
#  ⇒ マップ元（物理）と実際のパス（symlink 綴り）が一致せず、`__FILE__` が畳まれない。
#
#  実測（修正前）: 同じ 1 件を 2 つの綴りで建てると
#    - 各綴りは**それぞれ決定的**（同じ綴りで 2 回建てるとバイト同一）
#    - **綴りを変えるとバイトが変わる**（603,864 B ↔ 608,196 B）
#    - symlink 綴りのバイナリには**その綴りが 56 箇所**焼かれていた
#  ⇒ 台帳が「前進（`${R}` は REALPATH ＝自己整合）」と書いていたのは**誤り**だった。
#    自己整合しているのはマップ元だけで、**マップ先の実パスとは整合していない**。
#
#  ⇒ **起動時の綴り（ABSOLUTE＝symlink を解決しない）も併せてマップする。**
#    物理綴りで起動したときは両者が一致するので、その場合は足さない
#    （コマンドラインを不必要に変えない）。
#
get_filename_component(R_ASINVOKED "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
add_compile_options(-fmacro-prefix-map=${R}/=)
if(NOT R_ASINVOKED STREQUAL R)
    add_compile_options(-fmacro-prefix-map=${R_ASINVOKED}/=)
endif()
add_compile_options(-fmacro-prefix-map=${CMAKE_BINARY_DIR}/=)   # 後ろが勝つ

set(FMP3_TARGET       esp32s3_devkitc_gcc)
set(FMP3_TARGET_DIR   ${R}/fmp3/target/esp32s3_devkitc_gcc)
set(FMP3_LIBRARY_ONLY ON)
set(FMP3_PRC_NUM      2)

#  fmp3_core が cfg パス1/2 で使う .cfg（= ${FMP3_APPLDIR}/${FMP3_APPLNAME}.cfg）。
#  LIBRARY_ONLY=ON なので fmp3_core は app.c をコンパイルしない（cfg にだけ効く）。
set(FMP3_APPLDIR  ${CFGDIR})
set(FMP3_APPLNAME ${CFG_BASE})

add_subdirectory(${R}/fmp3/fmp3_core ${CMAKE_BINARY_DIR}/fmp3_core_build)

#  fmp3_core の生成物（kernel_cfg.h / offset.h）置き場。
#  fmp3_core/CMakeLists.txt は CFG_GEN_DIR=${CMAKE_BINARY_DIR}/generated を使う。
#    add_subdirectory 内でも CMAKE_BINARY_DIR は「トップレベル」の binary dir
#    （＝ここ）を指す（CMAKE_CURRENT_BINARY_DIR ではない）ので fmp3_core_build/
#    ではなくトップ直下の generated/ になる。
set(GEN_DIR ${CMAKE_BINARY_DIR}/generated)

#
#  ---- 消費側（最終 ELF を作る側）のオブジェクト群 ----
#  classic の -S SOBJS ＋ library ＋ chip_serial ＋ app ＋ start に相当。
#
add_library(test_common INTERFACE)
target_compile_options(test_common INTERFACE -O2 -Wall -g -mlongcalls)
target_compile_definitions(test_common INTERFACE
    TOPPERS_QEMU TOPPERS_OMIT_TECS OMIT_DATA_INIT TNUM_PRCID=2)
target_include_directories(test_common INTERFACE
    ${R}/fmp3/fmp3_core/include
    ${R}/fmp3/target/esp32s3_devkitc_gcc
    ${R}/fmp3/arch/xtensa_gcc/esp32s3
    ${R}/fmp3/arch/xtensa_gcc/common
    ${R}/fmp3/fmp3_core/arch/gcc
    ${R}/fmp3/fmp3_core
    ${R}/fmp3/test_ovr
    ${R}/fmp3/fmp3_core/test
    ${GEN_DIR}
    ${R}/fmp3/fmp3_core/tecs_kernel)

#  app + syssvc(-S SOBJS) + library + chip_serial（すべて非 ALLFUNC・同一フラグ）
add_library(test_objs OBJECT
    ${APP_SRC}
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
target_link_libraries(test_objs PRIVATE test_common)
add_dependencies(test_objs generate_cfg_gen_files)

#  start.S（ALLFUNC + -I kernel。テストは SRAM なので TOPPERS_FLASH_XIP は付けない）
add_library(test_start OBJECT
    ${R}/fmp3/arch/xtensa_gcc/common/start.S)
target_link_libraries(test_start PRIVATE test_common)
target_compile_definitions(test_start PRIVATE ALLFUNC)
target_include_directories(test_start PRIVATE ${R}/fmp3/fmp3_core/kernel)
add_dependencies(test_start generate_cfg_gen_files)

#
#  ---- plain fmp ELF（SRAM リンク） ----
#
set(LDSCRIPT ${R}/fmp3/target/esp32s3_devkitc_gcc/esp32s3_devkitc.ld)

add_executable(fmp
    $<TARGET_OBJECTS:test_start>
    $<TARGET_OBJECTS:test_objs>)
target_link_libraries(fmp PRIVATE fmp3 c gcc)
target_link_options(fmp PRIVATE -nostdlib -mlongcalls -Wl,-T,${LDSCRIPT})
set_property(TARGET fmp APPEND PROPERTY LINK_DEPENDS ${LDSCRIPT})

#
#  2026-08-05（段10）: newlib malloc のクロスコア排他（opt-in）
#
#  -DXCORE_MALLOC_LOCK=ON で `fmp3/arch/xtensa_gcc/common/xtensa_newlib_locks.c`
#  をリンクし、`--wrap` を張る。既定 OFF＝**既存のテストの出力に一切影響しない**
#  （61 件の回帰が段9 と件別一致することで確認する）。
#  wrap する層は -DXCORE_MALLOC_LOCK_LAYER=1|2 で選ぶ（1=__malloc_lock、
#  2=__retarget_lock_*_recursive）。どちらを採るかは実測で決める。
#
if(XCORE_MALLOC_LOCK)
    if(NOT DEFINED XCORE_MALLOC_LOCK_LAYER)
        set(XCORE_MALLOC_LOCK_LAYER 1)
    endif()
    target_sources(test_objs PRIVATE
        ${R}/fmp3/arch/xtensa_gcc/common/xtensa_newlib_locks.c)
    target_compile_definitions(test_objs PRIVATE
        XNL_WRAP_LAYER=${XCORE_MALLOC_LOCK_LAYER} XMLK_LOCK=1)
    target_include_directories(test_objs PRIVATE ${R}/fmp3/fmp3_core/kernel)
    if(XCORE_MALLOC_LOCK_LAYER EQUAL 1)
        target_link_options(fmp PRIVATE
            -Wl,--wrap=__malloc_lock -Wl,--wrap=__malloc_unlock)
    else()
        target_link_options(fmp PRIVATE
            -Wl,--wrap=__retarget_lock_acquire_recursive
            -Wl,--wrap=__retarget_lock_release_recursive)
    endif()
    message(STATUS "xcore malloc lock: ON (wrap layer ${XCORE_MALLOC_LOCK_LAYER})")
endif()

#
#  2026-08-05（段12）: esp_shim のクロスコア排他 probe（opt-in）
#
#  -DXCORE_SHIM_PROBE=ON で **本物の esp/shim/esp_shim.c とその分割 4 本**を
#  リンクする（AC 0-3 の道 (a)。replica ではない）。
#  既定 OFF＝既存 61 件の出力に一切影響しない（G-1 で確認する）。
#  ロックの有無は -DXCORE_SHIM_LOCK=ON、positive control は
#  -DXCORE_SHIM_SINGLE=ON。
#
#  esp_shim.c は 107 個の include を要する（実測）。ここでは probe に要る
#    最小限だけを渡し、blob 世界は引き込まない。
#
if(XCORE_SHIM_PROBE)
    target_sources(test_objs PRIVATE
        ${R}/esp/shim/esp_shim.c
        ${R}/esp/shim/esp_shim_tsk.c
        ${R}/esp/shim/esp_shim_sem.c
        ${R}/esp/shim/esp_shim_dtq.c)
    target_include_directories(test_objs PRIVATE
        ${R}/esp/shim
        ${R}/esp/config/esp32s3
        ${R}/esp/bt/stub/include)
    #  シムヒープを縮める: 既定 124KB は テスト用 SRAM リンクの DRAM に
    #    収まらない（実測: .bss が 73,852 バイト超過）。probe が使うのは
    #    8 ブロック × 128B × 2 コア なので 16KB で十分に余る。
    #    縮めても「排他が無い」という性質は変わらない（守る状態の大きさの話）。
    target_compile_definitions(test_objs PRIVATE ESP_SHIM_HEAP_SIZE=16384)
    #  M5_USE_ESP_SHIM: esp_shim_heap_init_once() の実体がこのゲートの中に在る
    #    （実測。未定義だとリンクで未解決になる）。probe だけに効く。
    target_compile_definitions(test_objs PRIVATE M5_USE_ESP_SHIM=1)
    #  XCORE_SHIM_LOCK … probe の**呼出し側**で囲う（実演用）
    #  XCORE_SHIM_INNER … **esp_shim.c 本体**の SHIM_LOCK をクロスコア化する（本命）
    if(XCORE_SHIM_LOCK)
        target_compile_definitions(test_objs PRIVATE XSHIM_LOCK=1)
    endif()
    if(XCORE_SHIM_INNER)
        target_compile_definitions(test_objs PRIVATE ESP_SHIM_XCORE_LOCK=1)
    endif()
    if(XCORE_SHIM_SINGLE)
        target_compile_definitions(test_objs PRIVATE XSHIM_SINGLE=1)
    endif()
    message(STATUS "xcore shim probe: ON (lock=${XCORE_SHIM_LOCK} single=${XCORE_SHIM_SINGLE})")
endif()
