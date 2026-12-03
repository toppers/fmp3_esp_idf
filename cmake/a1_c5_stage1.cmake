#
#  ESP32-C5 統合 段1: 受け皿の骨格（2026-09-15）
#  正本の計画: 非公開作業記録/20260915-c5-plan/PLAN.md 1 節 段1 / PLAN-stage1-impl.md Task 1
#  型: cmake/a1_c6_stage1.cmake（C6）。段1 に要る部分だけを写した。
#
#  【射程（PROVENANCE 相当の申告）】
#   C6 の同名ファイル（657 行）は seam（A1_C6_SEAM）、Wi-Fi（A1_C6_WIFI）、USJ 計測、
#   SIL_DLY positive control の option を持つ。本ファイルは段1 で「段1 相当だけ」
#   （アプリ選択 + fmp3_core の add_subdirectory + test_svc）を写し、
#   **段2（2026-09-16）で seam（A1_C5_SEAM）を C6 の型から足した**。Wi-Fi は段4。
#
#  seam の使い方（段2）:
#    cmake -S . -B build/c5-seam -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-riscv-esp32c5.cmake \
#      -DA1_CHIP=esp32c5 -DA1_C5_SEAM=ON
#    cmake --build build/c5-seam        -> build/c5-seam/xip/app_xip.bin（検査済み）
#
#  使い方:
#    export PATH="$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin:$PATH"
#    cmake -S . -B build/c5-stage1 -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-riscv-esp32c5.cmake \
#      -DA1_CHIP=esp32c5 -DA1_C5_APP=test_int1
#    cmake --build build/c5-stage1        -> build/c5-stage1/fmp3/fmp3_core/fmp（ELF）
#  【重要】実行はしない。C5 に QEMU は無く、実機は段2 以降。
#
if(NOT A1_CHIP STREQUAL "esp32c5")
    message(FATAL_ERROR "a1_c5_stage1.cmake は A1_CHIP=esp32c5 のときだけ読む")
endif()
set(A1_CHIP "${A1_CHIP}" CACHE STRING "target chip")

get_filename_component(A1_C5_REPO "${CMAKE_CURRENT_LIST_DIR}/.." REALPATH)

project(a1_c5_stage1 C ASM)

#  __FILE__ をリポジトリ相対に畳む（Xtensa/P4/C6 と同じ）
add_compile_options(-fmacro-prefix-map=${A1_C5_REPO}/=)
#
#  DWARF のソースツリー綴りとビルドディレクトリ綴りを畳む（C6 段5 と同じ 2 本。
#  C6 の a1_c6_stage1.cmake 冒頭の【機序】【順序】参照: ソースツリーの行を
#  CMAKE_BINARY_DIR の行より**前**に置くこと。GCC は後から渡した
#  -fdebug-prefix-map を先に照合する）。
#
set(A1_C5_DEBUG_PREFIX_MAP_TO "/a1-src" CACHE STRING
    "DWARF に焼くソースツリー（A1_C5_REPO）の代替文字列（綴り非依存化。空にすると畳まない = positive control）")
if(NOT A1_C5_DEBUG_PREFIX_MAP_TO STREQUAL "")
    add_compile_options(-fdebug-prefix-map=${A1_C5_REPO}=${A1_C5_DEBUG_PREFIX_MAP_TO})
else()
    message(STATUS "a1-c5: **positive control** ソースツリーの綴りを DWARF から畳まない")
endif()
add_compile_options(-fdebug-prefix-map=${CMAKE_BINARY_DIR}=/a1-build)

set(FMP3_TARGET     m5stampc5_gcc)
set(FMP3_TARGET_DIR ${A1_C5_REPO}/fmp3/target/${FMP3_TARGET})

#  プロセッサ数（単一コア固定。target_kernel.h が 1 以外を #error にする）
set(A1_C5_PRC_NUM 1)
set(FMP3_PRC_NUM ${A1_C5_PRC_NUM})

#
#  ----------------------------------------------------------------------------
#  段4 Task 3（2026-09-16）: Wi-Fi 構成（A1_C5_WIFI）。要 A1_C5_SEAM=ON。
#  ----------------------------------------------------------------------------
#  -DA1_C5_WIFI=ON のとき、esp/shim（OS 抽象化シム。S3/LX6/P4/C6 と共通。C5 分岐は
#  esp/shim/*_c5.inc + esp_shim_intr_c5.*）+ esp/wifi/hal_src + esp-idf 原本の
#  modem_clock/periph_ctrl/efuse_hal + esp/wifi/net（lwIP glue）を fmp へ足し、
#  ESP-IDF v5.5.4 の C5 Wi-Fi blob 6 本（dual-band）と Task 2 の依存ライブラリ 4 本
#  （esp/lib/{wpa,lwip}_esp32c5_espidf）を --start-group でリンクする。ROM ld は
#  段1 の 13 本（eco3 無し = D14）。既定 OFF = 段3 までの経路は 1 バイトも変わらない。
#  型: cmake/a1_c6_stage1.cmake の A1_C6_WIFI（C6 段4 Task 3）。option の宣言は
#  下の CPU クロック節が既定を決めるために先に置く。本体は「段4 Task 3: A1_C5_WIFI」
#  ブロック（add_subdirectory の前後）。記録: 非公開作業記録/20260915-c5-plan/stage4/README.md 3 節。
#
option(A1_C5_WIFI
    "Link the ESP-IDF v5.5.4 Wi-Fi blobs + esp/shim into the ESP32-C5 seam image (app: esp/app/wifi_sta, CPU 240 MHz default)"
    OFF)
#
#  ----------------------------------------------------------------------------
#  CPU クロック（PLAN.md D5）
#  ----------------------------------------------------------------------------
#  段1 の既定は 80（seam の bootloader が PLL_F240M/3 で渡す値。CORE_CLK_MHZ を
#  esp32c5.h へ渡す）。SIL_DLY_TIM1/2 は 80 MHz を段3 Task 5 で較正済み（40/32）。
#
#  段4 Task 1（2026-09-16）: 240 = seam の entry で分周 3->1 だけを書く
#  （esp/boot/seam_c5_clk.c。ソース切替はしない = PLAN.md D5 / F1）。
#  A1_C5_SEAM=ON のときだけ意味を持つ（非 seam は CORE_CLK_MHZ の値だけが変わる）。
#  **既定（auto）は 80、A1_C5_WIFI=ON のとき 240**（configure ごとに導く。明示の
#  -DA1_C5_CPU_FREQ_MHZ=80/240 が勝つ）。240 のときだけ SEAM_C5_CLK_BOOST を定義し、
#  seam_c5_clk.{c,cfg} をリンクして entry を seam_c5_entry_boost にする
#  （seam_c5_entry.S 末尾）。**80 の像は段3 から 1 バイトも変わらない**
#  （AC-1a/1e。C6 は 80 側も動いたが、C5 は 240 用のものを 240 の像だけに入れる）。
#  SIL_DLY_TIM1/2 の 240 MHz 値は段4 Task 1 で test_dlynse から較正
#  （esp32c5.h の CORE_CLK_MHZ==240 分岐）。
#
#  【dispatch B step 0、レビュー finding 3】既定はキャッシュに固定しない: キャッシュ変数
#  A1_C5_CPU_FREQ_MHZ の既定値は "auto" で、configure のたびに A1_C5_WIFI から
#  240/80 を導く（同じ build dir で後から -DA1_C5_WIFI=ON にしても 80 が残らない）。
#  明示の 80/240 はそのまま使う。以降の判定は解決後の _a1_c5_cpu_mhz を見る。
set(A1_C5_CPU_FREQ_MHZ "auto" CACHE STRING "ESP32-C5 CPU frequency passed as CORE_CLK_MHZ: 80, 240, or auto (= 240 when A1_C5_WIFI=ON, else 80; re-derived at every configure)")
if(A1_C5_CPU_FREQ_MHZ STREQUAL "auto")
    if(A1_C5_WIFI)
        set(_a1_c5_cpu_mhz "240")
    else()
        set(_a1_c5_cpu_mhz "80")
    endif()
    message(STATUS "a1-c5: A1_C5_CPU_FREQ_MHZ=auto -> ${_a1_c5_cpu_mhz} MHz (A1_C5_WIFI=${A1_C5_WIFI})")
elseif(A1_C5_CPU_FREQ_MHZ STREQUAL "80" OR A1_C5_CPU_FREQ_MHZ STREQUAL "240")
    set(_a1_c5_cpu_mhz "${A1_C5_CPU_FREQ_MHZ}")
    if(A1_C5_WIFI AND _a1_c5_cpu_mhz STREQUAL "80")
        message(STATUS "a1-c5: **A1_C5_WIFI=ON with an explicit 80 MHz** (1-axis experiment; the Wi-Fi default is 240)")
    endif()
else()
    message(FATAL_ERROR "A1_C5_CPU_FREQ_MHZ は 80 / 240 / auto のみ（指定=${A1_C5_CPU_FREQ_MHZ}）")
endif()
list(APPEND FMP3_COMPILE_DEFS CORE_CLK_MHZ=${_a1_c5_cpu_mhz})

#
#  ----------------------------------------------------------------------------
#  CLIC 閾値の経路（PLAN.md D4）
#  ----------------------------------------------------------------------------
#  既定 OFF = CSR mintthresh（0x347）。ON = メモリマップド CLIC_INT_THRESH_REG
#  （0x20800008、P4 と同じ経路）。**段3 Task 4（2026-09-16）で実機確定: 効くのは
#  CSR**（test_ipmmask が CSR 版 PASS / MMIO 版 FAIL。IDF v5.5.4 も C5 で CSR しか
#  使わない: components/riscv/include/esp_private/interrupt_clic.h の
#  INTTHRESH_STANDARD=1）。ON は「起動は壊さないが閾値として効かない」経路の
#  実測記録用（非公開作業記録/20260915-c5-plan/stage3/README.md 4 節）。実体は
#  fmp3/arch/riscv_gcc/esp32c5/{esp32c5_clic_kernel_impl.h,chip_support.S} の
#  TOPPERS_ESP32C5_CLIC_THRESH_MMIO 分岐。
#
option(A1_C5_CLIC_THRESH_MMIO
    "Use the memory-mapped CLIC_INT_THRESH_REG (0x20800008) instead of the mintthresh CSR (0x347) for the interrupt priority mask (measured on hardware 2026-09-16: does NOT mask; CSR is the working default)"
    OFF)
if(A1_C5_CLIC_THRESH_MMIO)
    list(APPEND FMP3_COMPILE_DEFS TOPPERS_ESP32C5_CLIC_THRESH_MMIO)
endif()

#
#  ----------------------------------------------------------------------------
#  ROM ld（記録。段1 では target.cmake の 2 本（esp32c5.rom.ld / esp32c5.rom.api.ld）
#  だけを使う）
#  ----------------------------------------------------------------------------
#  段4（Wi-Fi）で足す残り 11 本は C6 の a1_c6_stage1.cmake と同名の esp32c5.rom.*.ld
#  （libc / libgcc / newlib / libc-suboptimal_for_misaligned_mem / version /
#  riscv/ld/rom.api.ld / net80211 / pp / phy / systimer / coexist）。
#  **esp32c5.rom.eco3.ld は使わない**（PLAN.md D14: M5Stamp-C5 は rev v1.0 = 100 で、
#  IDF も CONFIG_ESP32C5_REV_MIN_FULL >= 102 のときだけリンクする。asp3 は eco3 を入れて
#  ROM の PHY 関数が blob の RAM 版を上書きする store fault を踏んだ）。ここでは
#  一覧を絶対パス（C6 の a1_c6_stage1.cmake:451-461 と同じ形。riscv/ld/rom.api.ld だけ
#  別ディレクトリ）の変数として持ち、実在だけを検査する。段1 ではリンクしない。
#
set(_a1_c5_romld ${A1_C5_REPO}/esp-idf/components/esp_rom/esp32c5/ld)
set(A1_C5_ROM_LD_WIFI_LIST
    ${_a1_c5_romld}/esp32c5.rom.libc.ld
    ${_a1_c5_romld}/esp32c5.rom.libgcc.ld
    ${_a1_c5_romld}/esp32c5.rom.newlib.ld
    ${_a1_c5_romld}/esp32c5.rom.libc-suboptimal_for_misaligned_mem.ld
    ${_a1_c5_romld}/esp32c5.rom.version.ld
    ${A1_C5_REPO}/esp-idf/components/riscv/ld/rom.api.ld
    ${_a1_c5_romld}/esp32c5.rom.net80211.ld
    ${_a1_c5_romld}/esp32c5.rom.pp.ld
    ${_a1_c5_romld}/esp32c5.rom.phy.ld
    ${_a1_c5_romld}/esp32c5.rom.systimer.ld
    ${_a1_c5_romld}/esp32c5.rom.coexist.ld)
foreach(_ld ${A1_C5_ROM_LD_WIFI_LIST})
    if(NOT EXISTS ${_ld})
        message(FATAL_ERROR "ROM ld が無い: ${_ld}（esp-idf submodule 未 init?）")
    endif()
endforeach()

#
#  ----------------------------------------------------------------------------
#  段2（2026-09-16）: seam（実 ESP-IDF 2nd-stage bootloader @0x2000 -> FMP3 直行）
#  ----------------------------------------------------------------------------
#  -DA1_C5_SEAM=ON のとき、
#    (1) app_desc スタブ（esp/boot/seam_c5_appdesc.c）とエントリスタブ
#        （esp/boot/seam_c5_entry.S）をリンクし、エントリを -Wl,-e,seam_c5_entry で
#        seam_c5_entry にする（ld の ENTRY(toppers_start) はコマンドラインが優先。
#        esp32c5_xip.ld 冒頭 (4)。非 seam の ELF は 1 バイトも変わらない）、
#    (2) ELF から esp_image（xip/app_xip.bin）を作って、bootloader が課す条件を
#        **焼く前に**検査する（cmake/a1_c5_seam_image.sh、C-1..C-9、fail-closed）。
#  既定は OFF = 段1 の経路（test/test_ovr）は 1 バイトも変わらない。
#  型: cmake/a1_c6_stage1.cmake の A1_C6_SEAM（段2 部分。CPU 昇圧 seam_c6_clk は
#  持ち込まない = C5 の 240 MHz は段4）。
#
option(A1_C5_SEAM
    "Build the ESP32-C5 seam image (esp_image booted by the real ESP-IDF 2nd-stage bootloader at 0x2000)"
    OFF)
if(A1_C5_WIFI AND NOT A1_C5_SEAM)
    message(FATAL_ERROR "A1_C5_WIFI=ON は -DA1_C5_SEAM=ON を必要とする（seam 以外の経路には載せない）")
endif()
if(A1_C5_SEAM)
    if(NOT DEFINED A1_C5_APP)
        if(A1_C5_WIFI)
            #  Wi-Fi 構成の既定アプリは S3/LX6/C6 と同じ esp/app/wifi_sta（cfg も同名）。
            set(A1_C5_APP wifi_sta)
            set(A1_C5_APPDIR esp_app)
        else()
            set(A1_C5_APP fmp_app)
            set(A1_C5_APPDIR app)
        endif()
    endif()
    #  seam ビルドであることをソースへも伝える（C6 の A1_C6_SEAM=1 と同じ）。
    list(APPEND FMP3_COMPILE_DEFS A1_C5_SEAM=1)
    #  段4 Task 1: 240MHz 昇圧（上の CPU クロック節）。cfg（報告タスク）は
    #  add_subdirectory より前に FMP3_CFG_FILES へ、ソースと entry は下の
    #  「段2: seam イメージ」ブロックで fmp ターゲットへ。
    if(_a1_c5_cpu_mhz STREQUAL "240")
        list(APPEND FMP3_COMPILE_DEFS SEAM_C5_CLK_BOOST=1)
        list(APPEND FMP3_INCLUDE_DIRS ${A1_C5_REPO}/esp/boot)
        list(APPEND FMP3_CFG_FILES ${A1_C5_REPO}/esp/boot/seam_c5_clk.cfg)
    endif()
    set(A1_C5_SEAM_ENTRY_MARK "0x53" CACHE STRING
        "ASCII code emitted to USB-Serial/JTAG at the seam entry before jumping to toppers_start (empty = no marker)")
    if(NOT A1_C5_SEAM_ENTRY_MARK STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS SEAM_C5_ENTRY_MARK=${A1_C5_SEAM_ENTRY_MARK})
    endif()
    #  bootloader の CONFIG_MMU_PAGE_SIZE（esp/boot/build_seam_c5_bootloader_esp32c5.sh の
    #  実測表示 = 0x10000）。C5 は SOC_MMU_PAGE_SIZE_CONFIGURABLE を持たないので
    #  app_desc からは読まれず、bootloader はこの値を無条件に使う。
    set(A1_C5_MMU_PAGE "0x10000" CACHE STRING
        "bootloader の CONFIG_MMU_PAGE_SIZE（build_seam_c5_bootloader_esp32c5.sh の実測値）")
endif()

#
#  ----------------------------------------------------------------------------
#  段3 Task 1（2026-09-16）: USJ 1 文字落ちの計測用ビルドオプション（S3-3）
#  ----------------------------------------------------------------------------
#  A1_C5_USJ_PROBE: esp32c5_usbjtag_hal.c にカウンタ esp32c5_usj_cnt[6] を追加する
#  （計測専用、既定 OFF で 1 バイトも変わらない）。C6 の A1_C6_USJ_PROBE と同形。
#  C5 の HAL は段2 で C6 の 3 修正入りを写してあるので、段3 では「drop が出るか」
#  を hard_reset 4 回で計測するだけ（0 なら修正は要らない）。C6 の A1_C6_USJ_NOFIX
#  （修正を外す positive control）は drop が出た場合にだけ足す（HAL 側の
#  ESP32C5_USJ_NOFIX 分岐は写してあるが cmake の口は持たせない = 1 軸ずつ）。
#  add_subdirectory(fmp3/fmp3_core) より前で FMP3_COMPILE_DEFS へ積む必要がある。
#
option(A1_C5_USJ_PROBE
    "Add esp32c5_usj_cnt[6] instrumentation counters to the USJ HAL (measurement only)"
    OFF)
if(A1_C5_USJ_PROBE)
    list(APPEND FMP3_COMPILE_DEFS ESP32C5_USJ_PROBE)
endif()

#
#  ----------------------------------------------------------------------------
#  段3 Task 5（2026-09-16）: SIL_DLY_TIM1/2 較正の positive control（C6 と同形）
#  ----------------------------------------------------------------------------
#  A1_C5_SIL_DLY_TIM1_OVER: esp32c5.h の CORE_CLK_MHZ==80 分岐で較正値（40/32）を
#  倍（80/64）にする。実ハードウェア定数（k=0: 62 ns、b=37.5 ns/loop）を超えるため
#  test_dlynse に NG が出る = AC-4a の実働 positive control。
#  A1_C5_SIL_DLY_TIM1_HALF: 半分（20/16）にする。安全側にしか動かず NG は出ない
#  （C6 段3 8-3 節の知見）。「小さくしても壊れない」確認記録用。
#  名前は C6 に揃えて TIM1 だが、実装は TIM1/TIM2 の両方を変える（C6 と同じ）。
#  どちらも既定 OFF（1 バイトも変わらない）、同時指定は esp32c5.h が #error。段4 Task 1 で
#  240 MHz 分岐にも同じ 2 option を効かせた（倍 = 26/20、半分 = 6/5）。
#
option(A1_C5_SIL_DLY_TIM1_OVER
    "Double the calibrated SIL_DLY_TIM1/TIM2 at 80MHz (positive control: reproduces NG in test_dlynse)"
    OFF)
if(A1_C5_SIL_DLY_TIM1_OVER)
    list(APPEND FMP3_COMPILE_DEFS ESP32C5_SIL_DLY_OVER)
endif()

option(A1_C5_SIL_DLY_TIM1_HALF
    "Halve the calibrated SIL_DLY_TIM1/TIM2 at 80MHz (documented: does NOT reproduce NG)"
    OFF)
if(A1_C5_SIL_DLY_TIM1_HALF)
    list(APPEND FMP3_COMPILE_DEFS ESP32C5_SIL_DLY_HALF)
endif()

#
#  アプリ選択（C6 の A1_C6_APP/APPDIR と同じ規約の部分集合）
#    A1_C5_APPDIR=test     （既定）- fmp3_core/test/<name>.c + syssvc/test_svc.c
#    A1_C5_APPDIR=test_ovr - fmp3/test_ovr/<name>.c + test_svc.c
#    A1_C5_APPDIR=app      - fmp3/target/m5stampc5_gcc/app/<name>/<name>.{c,cfg}
#                            （test_svc は足さない。seam 既定の fmp_app 用）
#  既定アプリは test_int1（sample1 は対話駆動で serial RX が要るため使わない。P4/C6 と同じ理由）
#
if(NOT DEFINED A1_C5_APPDIR)
    set(A1_C5_APPDIR test)
endif()
if(NOT DEFINED A1_C5_APP)
    set(A1_C5_APP test_int1)
endif()
set(_a1_c5_want_test_svc ON)
if(A1_C5_APPDIR STREQUAL "test")
    set(FMP3_APPLNAME ${A1_C5_APP})
    if(A1_C5_APP MATCHES "^test_cpuexc[0-9]+$")
        set(_a1_c5_gen ${CMAKE_BINARY_DIR}/c5_app)
        configure_file(${A1_C5_REPO}/fmp3/fmp3_core/test/${A1_C5_APP}.c ${_a1_c5_gen}/${A1_C5_APP}.c COPYONLY)
        configure_file(${A1_C5_REPO}/fmp3/fmp3_core/test/test_cpuexc.cfg ${_a1_c5_gen}/${A1_C5_APP}.cfg COPYONLY)
        set(FMP3_APPLDIR ${_a1_c5_gen})
        list(APPEND FMP3_INCLUDE_DIRS ${A1_C5_REPO}/fmp3/fmp3_core/test)
    else()
        set(FMP3_APPLDIR ${A1_C5_REPO}/fmp3/fmp3_core/test)
    endif()
elseif(A1_C5_APPDIR STREQUAL "test_ovr")
    set(FMP3_APPLNAME ${A1_C5_APP})
    set(FMP3_APPLDIR  ${A1_C5_REPO}/fmp3/test_ovr)
elseif(A1_C5_APPDIR STREQUAL "app")
    set(FMP3_APPLNAME ${A1_C5_APP})
    set(FMP3_APPLDIR  ${A1_C5_REPO}/fmp3/target/${FMP3_TARGET}/app/${A1_C5_APP})
    set(_a1_c5_want_test_svc OFF)
elseif(A1_C5_APPDIR STREQUAL "esp_app")
    #  段4 Task 3: esp/app/<name>.{c,cfg}（S3/LX6/P4/C6 と共通の Wi-Fi/BT アプリ群）。
    set(FMP3_APPLNAME ${A1_C5_APP})
    set(FMP3_APPLDIR  ${A1_C5_REPO}/esp/app)
    set(_a1_c5_want_test_svc OFF)
    if(NOT A1_C5_WIFI)
        message(FATAL_ERROR "A1_C5_APPDIR=esp_app は -DA1_C5_WIFI=ON を必要とする（esp/shim 無しではリンクできない）")
    endif()
else()
    message(FATAL_ERROR "A1_C5_APPDIR は test / test_ovr / app / esp_app のみ（指定=${A1_C5_APPDIR}）")
endif()

#
#  ----------------------------------------------------------------------------
#  段4 Task 3: A1_C5_WIFI -- add_subdirectory(fmp3/fmp3_core) より前に置く分
#  （include / -D / cfg / ROM ld は fmp3 ライブラリの PUBLIC プロパティ経由で
#  fmp の全 TU へ届く。C6 の同名ブロックと同じ分担）。
#  ----------------------------------------------------------------------------
#
if(A1_C5_WIFI)
    set(R ${A1_C5_REPO})
    set(A1_ESPIDF ${R}/esp-idf)

    #  Task 2 の依存ライブラリ台本と同じ incflags（-I と -D の単一真実源）。
    #  -I は include、それ以外（-D/-W）は compile option。
    #  -DTOPPERS_ESP32C5 は落とす（chip_stddef.h の空定義と衝突して全 TU に
    #  redefined 警告が出る。台本ではこの -D が要る。C6 と同じ扱い）。
    #  -DCONFIG_IDF_TARGET_ESP32C5=1 は残す（esp/wifi/hal_src/wifi_init.c の
    #  esp32c5_eco3_rom_ptr_init 空実装と wifi_os_adapter.h の C5 分岐が見る。
    #  esp/config/esp32c5/sdkconfig.h には無い）。
    set(_a1_c5_incflags_file ${R}/esp/boot/build_incflags_esp32c5_espidf.txt)
    file(READ ${_a1_c5_incflags_file} _a1_c5_incflags_raw)
    string(REPLACE "@REPO@"   "${R}"         _a1_c5_incflags_raw "${_a1_c5_incflags_raw}")
    string(REPLACE "@ESPIDF@" "${A1_ESPIDF}" _a1_c5_incflags_raw "${_a1_c5_incflags_raw}")
    string(STRIP "${_a1_c5_incflags_raw}" _a1_c5_incflags_raw)
    separate_arguments(_a1_c5_incflags_list UNIX_COMMAND "${_a1_c5_incflags_raw}")
    set(WIFI_INC "")
    set(WIFI_COPT "")
    set(_a1_c5_take_next OFF)
    foreach(tok ${_a1_c5_incflags_list})
        if(_a1_c5_take_next)
            list(APPEND WIFI_COPT "SHELL:-include ${tok}")
            set(_a1_c5_take_next OFF)
        elseif(tok STREQUAL "-include")
            set(_a1_c5_take_next ON)
        elseif(tok MATCHES "^-I(.+)$")
            list(APPEND WIFI_INC "${CMAKE_MATCH_1}")
        elseif(tok STREQUAL "-DTOPPERS_ESP32C5")
            #  chip_stddef.h が空定義で持つ（上記）。
        else()
            list(APPEND WIFI_COPT "${tok}")
        endif()
    endforeach()

    #  S3/C6 wifi 構成がスクリプト由来で足す追加分（C6 の同名ブロックと同じ）。
    list(APPEND WIFI_INC "${R}/esp/bt/stub/include")
    list(APPEND WIFI_COPT
        -DTOPPERS_BOOT_SEAM -DTOPPERS_ESPIDF_SUPPLY -DTOPPERS_ESPIDF_WIFI_BLOB
        -Dshared_periph_module_t=periph_module_t
        -Dwifi_nan_sync_config_t=wifi_nan_config_t
        #  asp3 esp/c5/esp_wifi_v8.cmake section 1c と同じ（PLL 温度追従を無効化）。
        -DCONFIG_ESP_PHY_DISABLE_PLL_TRACK=1
        #  C6 段4 Task 4 と同じ: syslog リング 256 本、shim ヒープ高水位の計器。
        -DTCNT_SYSLOG_BUFFER=256
        -DESP_SHIM_HEAP_STATS -DTOPPERS_APP_HEAP_REPORT)

    #  W1 = scan（dispatch B、esp/app/wifi_sta.c の C5 分岐が見る。既定 ON）。
    option(A1_C5_WIFI_SCAN
        "C5 wifi: run one esp_wifi_scan_start before esp_wifi_connect and log AP count (SSIDs redacted, default ON)" ON)
    if(A1_C5_WIFI_SCAN)
        list(APPEND WIFI_COPT -DA1_C5_WIFI_SCAN=1)
    endif()
    #  APM/TEE の解除（PLAN.md D9 / F5。esp/shim/esp_wifi_adapter_c5.inc の c5_apm_unblock）。
    #  IDF アプリの bootloader_init_mem() は C5 で (1) 4 controller の FUNC_CTRL=0 と
    #  (2) 全 master の TEE 昇格の両方を行う。asp3 実施43 はどちらか単独で足りると
    #  実機確定。既定は IDF と同じ両方 ON。dispatch B の対照は 1 軸ずつ:
    #    -DA1_C5_APM_UNBLOCK=OFF              何もしない（読み戻しだけ）
    #    -DA1_C5_APM_TEE=OFF                  (1) だけ
    #    -DA1_C5_APM_FUNC_CTRL=OFF            (2) だけ
    option(A1_C5_APM_UNBLOCK
        "C5 wifi: unblock APM/TEE before the modem is enabled (IDF app startup equivalent, default ON; OFF = control)" ON)
    option(A1_C5_APM_FUNC_CTRL
        "C5 wifi: with A1_C5_APM_UNBLOCK, clear FUNC_CTRL of HP_APM/LP_APM0/LP_APM/CPU_APM (default ON)" ON)
    option(A1_C5_APM_TEE
        "C5 wifi: with A1_C5_APM_UNBLOCK, set all 32 TEE masters to TEE mode (default ON)" ON)
    if(A1_C5_APM_UNBLOCK)
        list(APPEND WIFI_COPT -DA1_C5_APM_UNBLOCK=1)
        if(A1_C5_APM_FUNC_CTRL)
            list(APPEND WIFI_COPT -DA1_C5_APM_FUNC_CTRL=1)
        endif()
        if(A1_C5_APM_TEE)
            list(APPEND WIFI_COPT -DA1_C5_APM_TEE=1)
        endif()
        message(STATUS "A1_C5_WIFI: APM unblock ON (func_ctrl=${A1_C5_APM_FUNC_CTRL} tee=${A1_C5_APM_TEE})")
    else()
        message(STATUS "A1_C5_WIFI: APM unblock OFF (control)")
    endif()
    #  繰り返し出る診断行（C6 の A1_C6_WIFI_DIAG と同じ方針。既定 OFF）。
    option(A1_C5_WIFI_DIAG
        "C5 wifi diagnostic: verbose per-event readback/NOTICE lines (default OFF; one-shot detectors stay ON)" OFF)
    if(A1_C5_WIFI_DIAG)
        list(APPEND WIFI_COPT -DA1_C5_WIFI_DIAG=1)
        message(STATUS "A1_C5_WIFI: verbose diagnostics ON (A1_C5_WIFI_DIAG)")
    endif()

    #  資格情報（SSID/PASS）。既定は golden dummy（A1_LIVE_CREDS=OFF）。P4/C6 と同じ 1 本。
    include(${R}/cmake/a1_creds.cmake)
    a1_creds_header_into_copt()
    message(STATUS "A1_C5_WIFI: creds = ${_a1_creds_origin}")

    #  cfg の INCLUDE("esp_shim.cfg") / INCLUDE("net.cfg") とヘッダの解決先。
    list(APPEND FMP3_INCLUDE_DIRS
        ${WIFI_INC}
        ${R}/esp/app ${R}/esp/shim ${R}/esp/wifi/hal_src ${R}/esp/boot
        ${R}/esp/wifi/net ${R}/esp/wifi/net/port)
    list(APPEND FMP3_COMPILE_OPTIONS ${WIFI_COPT})

    #  blob 用 CLIC 線 25..39 の CFG_INT/DEF_INH（esp/shim/esp_shim_intr_c5.cfg。
    #  esp_shim.cfg の S3/LX6 線ブロックは C5 では #if で外れる）。アプリの cfg より前。
    list(APPEND FMP3_CFG_FILES ${R}/esp/shim/esp_shim_intr_c5.cfg)

    #  ROM ld: 段1 の一覧（A1_C5_ROM_LD_WIFI_LIST、11 本。target.cmake の 2 本と合わせて
    #  13 本 = asp3 esp_wifi_v8.cmake の集合。eco3 は無い = D14）。素の代入
    #  （memcpy/memset/rand 等）はオブジェクト側の定義を黙って ROM 番地で置き換える
    #  （blob-supply-table.md 3-1 節）。勝者は nm で記録する（AC-3f/3j）。
    foreach(_ld ${A1_C5_ROM_LD_WIFI_LIST})
        list(APPEND FMP3_LINK_OPTIONS -Wl,-T,${_ld})
    endforeach()

    #  blob と依存ライブラリの実在（fail-closed）。
    set(_a1_c5_wifi_blob ${A1_ESPIDF}/components/esp_wifi/lib/esp32c5)
    set(_a1_c5_coex_blob ${A1_ESPIDF}/components/esp_coex/lib/esp32c5)
    set(_a1_c5_phy_blob  ${A1_ESPIDF}/components/esp_phy/lib/esp32c5)
    set(_a1_c5_wpa_dir   ${R}/esp/lib/wpa_esp32c5_espidf)
    set(_a1_c5_lwip_dir  ${R}/esp/lib/lwip_esp32c5_espidf)
    foreach(_f ${_a1_c5_wifi_blob}/libnet80211.a ${_a1_c5_wifi_blob}/libpp.a
               ${_a1_c5_wifi_blob}/libcore.a ${_a1_c5_wifi_blob}/libmesh.a
               ${_a1_c5_coex_blob}/libcoexist.a ${_a1_c5_phy_blob}/libphy.a)
        if(NOT EXISTS ${_f})
            message(FATAL_ERROR "C5 wifi blob 欠落: ${_f}（esp-idf submodule 未 init?）")
        endif()
    endforeach()
    foreach(_f ${_a1_c5_wpa_dir}/libsupplicant.a ${_a1_c5_wpa_dir}/libmbedtls.a
               ${_a1_c5_wpa_dir}/libmbedcrypto.a ${_a1_c5_lwip_dir}/liblwip.a)
        if(NOT EXISTS ${_f})
            message(FATAL_ERROR "C5 wifi 依存ライブラリ欠落: ${_f}\n"
                "  先に esp/boot/build_{wpa_libs,mbedtls_tls,lwip_lib}_espidf_esp32c5.sh を実行すること")
        endif()
    endforeach()
endif()

if(A1_C5_CLIC_THRESH_MMIO)
    set(_a1_c5_thresh_kind mmio)
else()
    set(_a1_c5_thresh_kind csr)
endif()
message(STATUS "a1-c5: target=${FMP3_TARGET} PRC_NUM=${FMP3_PRC_NUM} app=${FMP3_APPLDIR}/${FMP3_APPLNAME} cpu=${_a1_c5_cpu_mhz}MHz clic_thresh=${_a1_c5_thresh_kind} seam=${A1_C5_SEAM} wifi=${A1_C5_WIFI}")

add_subdirectory(fmp3/fmp3_core)

if(_a1_c5_want_test_svc)
    target_sources(fmp PRIVATE ${A1_C5_REPO}/fmp3/fmp3_core/syssvc/test_svc.c)
endif()

if(A1_C5_APPDIR STREQUAL "test_ovr")
    #
    #  C6 段3 Task 2 fix round 1 / P4 と同じ理由、同じ対処
    #  （cmake/a1_c6_stage1.cmake の同名ブロック参照）: fmp3/test_ovr/test_common1.cfg は
    #  serial.cfg を含まないのに fmp3_add_syssvc(fmp) が serial.c / serial_cfg.c を無条件に
    #  足すため、SERIAL_RCV_SEM1 未定義でビルドが落ちる。SOURCES から事後に外す。
    #
    get_target_property(_a1_c5_fmp_srcs fmp SOURCES)
    list(FILTER _a1_c5_fmp_srcs EXCLUDE REGEX "/syssvc/serial(_cfg)?\\.c$")
    set_target_properties(fmp PROPERTIES SOURCES "${_a1_c5_fmp_srcs}")
endif()

#
#  ----------------------------------------------------------------------------
#  段2: seam イメージ（xip/app_xip.bin）
#  ----------------------------------------------------------------------------
#  出力先を build/<dir>/xip/app_xip.bin にするのは Xtensa/P4/C6 側と同じ場所にするため。
#
if(A1_C5_SEAM)
    #  app_desc スタブ（.appdesc セクション。ld が .flash.appdesc 先頭へ KEEP 配置）
    target_sources(fmp PRIVATE ${A1_C5_REPO}/esp/boot/seam_c5_appdesc.c)
    #  イメージのエントリ。USJ へ 1 文字出してから toppers_start へ飛ぶ。
    #  A1_C5_SEAM_ENTRY_MARK を空にすると印字コードごと消える（素の jump になる）。
    target_sources(fmp PRIVATE ${A1_C5_REPO}/esp/boot/seam_c5_entry.S)
    #  エントリの差替え（esp32c5_xip.ld 冒頭 (4)）。fmp だけに付ける
    #  （FMP3_LINK_OPTIONS は cfg1_out にも効くので使わない）。
    #  段4 Task 1: 240 は昇圧つきエントリ seam_c5_entry_boost（seam_c5_entry.S 末尾。
    #  gp/sp -> seam_c5_clk_set() -> seam_c5_entry）。80 は従来どおり。
    if(_a1_c5_cpu_mhz STREQUAL "240")
        target_sources(fmp PRIVATE ${A1_C5_REPO}/esp/boot/seam_c5_clk.c)
        target_link_options(fmp PRIVATE -Wl,-e,seam_c5_entry_boost)
    else()
        target_link_options(fmp PRIVATE -Wl,-e,seam_c5_entry)
    endif()

    #
    #  段4 Task 3: A1_C5_WIFI -- fmp ターゲットへ足すソースとリンク（C6 の同名ブロックの写し。
    #  差: esp_shim_intr_intmtx.c -> esp_shim_intr_c5.c、esp-idf 原本と PHY 初期化データの
    #  esp32c5 ディレクトリ、target は m5stampc5_gcc）
    #
    if(A1_C5_WIFI)
        target_sources(fmp PRIVATE
            #  esp/shim（S3/C6 wifi 構成と同じ集合 + C5 の CLIC 線シム）
            ${R}/esp/shim/esp_shim_bt_crit_wifi.c
            ${R}/esp/shim/esp_shim.c
            ${R}/esp/shim/esp_shim_mtx.c
            ${R}/esp/shim/esp_shim_sem.c
            ${R}/esp/shim/esp_shim_tsk.c
            ${R}/esp/shim/esp_wifi_adapter.c
            ${R}/esp/shim/esp_shim_libc.c
            ${R}/esp/shim/esp_shim_blobglue.c
            ${R}/esp/shim/esp_event_shim.c
            ${R}/esp/shim/esp_timer_shim.c
            ${R}/esp/shim/wifi_stubs.c
            ${R}/esp/shim/esp_coex_adapter.c
            ${R}/esp/shim/esp_shim_isr_ctx.c
            ${R}/esp/shim/esp_shim_ring.c
            ${R}/esp/shim/esp_shim_intr_c5.c
            #  esp/wifi/hal_src（hal 版。periph_ctrl.c は S3/LX6 改造版なので C5 では
            #  使わず esp-idf 原本を使う = C6 と同じ）
            ${R}/esp/wifi/hal_src/phy_common.c
            ${R}/esp/wifi/hal_src/phy_init.c
            #  PHY 初期化データは esp-idf 原本の esp32c5/phy_init_data.c（345 行、2.4G/5G）。
            #  esp/wifi/hal_src/phy_init_data.c は S3 の値（C6 段4 Task 5 の取り違え）。
            #  AC-3i: nm -S phy_init_data のサイズを原本の単独コンパイルと比べる。
            ${A1_ESPIDF}/components/esp_phy/esp32c5/phy_init_data.c
            ${R}/esp/wifi/hal_src/esp_wifi_regulatory.c
            ${R}/esp/wifi/hal_src/wifi_init.c
            ${R}/esp/wifi/hal_src/wifi_lib_printf.c
            ${R}/esp/wifi/hal_src/phy_lib_printf.c
            #  esp-idf 原本（C6 と同じ 5 本を esp32c5 で。asp3 が C5 で足していた
            #  rtc_clk.c / esp_clk_tree.c 等 6 本は持ち込まず、blobglue の C5 分岐が
            #  rtc_clk_xtal_freq_get / esp_clk_tree_enable_src を同じ意味で持つ）
            ${A1_ESPIDF}/components/esp_hw_support/periph_ctrl.c
            ${A1_ESPIDF}/components/esp_hw_support/modem_clock.c
            ${A1_ESPIDF}/components/hal/esp32c5/modem_clock_hal.c
            ${A1_ESPIDF}/components/hal/efuse_hal.c
            ${A1_ESPIDF}/components/hal/esp32c5/efuse_hal.c
            #  esp/wifi/net（lwIP glue。liblwip.a 本体は Task 2 の台本が作る）
            ${R}/esp/wifi/net/netif_esp32s3.c
            ${R}/esp/wifi/net/port/sys_arch.c
            #  diag_event() の縮小実装と target_hrt_get_current64() の実体（段1 で C6 から写した）
            ${A1_C5_REPO}/fmp3/target/${FMP3_TARGET}/diag_recorder.c
            ${A1_C5_REPO}/fmp3/target/${FMP3_TARGET}/target_hrt64.c)

        target_link_directories(fmp PRIVATE
            ${_a1_c5_wifi_blob} ${_a1_c5_coex_blob} ${_a1_c5_phy_blob}
            ${_a1_c5_wpa_dir} ${_a1_c5_lwip_dir})
        target_link_libraries(fmp PRIVATE
            -Wl,--start-group
            -lnet80211 -lpp -lcore -lcoexist -lmesh -lphy
            -lsupplicant -lmbedtls -lmbedcrypto -llwip
            -Wl,--end-group
            #  floor / log10（libpp が要求。blob-supply-table.md 4 節 class c）は
            #  newlib の libm_nano.a から（asp3 の手書き版は持ち込まない）。
            -lm)
        target_link_options(fmp PRIVATE -Wl,-u,psa_crypto_init)
        set_property(TARGET fmp APPEND PROPERTY LINK_DEPENDS
            ${_a1_c5_wpa_dir}/libsupplicant.a ${_a1_c5_wpa_dir}/libmbedtls.a
            ${_a1_c5_wpa_dir}/libmbedcrypto.a ${_a1_c5_lwip_dir}/liblwip.a)
    endif()

    #  esptool は idf5.5 の python 環境から（C6 と同じ選び方。COMPARE NATURAL で
    #  py3.9 < py3.12 の順にする）。elf2image は esptool v4.12.0（IDF v5.5.4 同梱）が
    #  esp32c5 を受理することを確認済み（段2 README）。
    file(GLOB _a1_c5_pys $ENV{HOME}/tools/espressif/python_env/idf5.5_py3.*_env/bin/python)
    if(NOT _a1_c5_pys)
        message(FATAL_ERROR "idf5.5 python (esptool) が見つからない")
    endif()
    list(SORT _a1_c5_pys COMPARE NATURAL)
    list(GET _a1_c5_pys -1 A1_C5_ESPTOOL_PY)

    set(A1_C5_XIP_BIN ${CMAKE_BINARY_DIR}/xip/app_xip.bin)
    add_custom_command(
        OUTPUT ${A1_C5_XIP_BIN}
        COMMENT "C5 seam: elf2image + bootloader 要件の検査（C-1..C-9）-> xip/app_xip.bin"
        COMMAND ${CMAKE_COMMAND} -E env PY=${A1_C5_ESPTOOL_PY} PAGE=${A1_C5_MMU_PAGE}
                OBJCOPY=${CMAKE_OBJCOPY}
                bash ${A1_C5_REPO}/cmake/a1_c5_seam_image.sh
                     $<TARGET_FILE:fmp> ${A1_C5_XIP_BIN}
        DEPENDS fmp ${A1_C5_REPO}/cmake/a1_c5_seam_image.sh
        VERBATIM)
    add_custom_target(app_xip ALL DEPENDS ${A1_C5_XIP_BIN})
endif()
