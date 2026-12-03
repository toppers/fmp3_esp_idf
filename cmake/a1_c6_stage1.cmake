#
#  ESP32-C6 統合 段1: 受け皿の骨格（2026-09-13）
#  正本の計画: 非公開作業記録/20260913-c6-fmp3-wifi-plan/PLAN.md §3 / §4 段1
#  型: cmake/a1_p4_stage1.cmake（段1 相当の部分のみ。seam/依存ライブラリは段2/段4 で足す）
#
#  使い方:
#    export PATH="$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin:$PATH"
#    cmake -S . -B build/c6-stage1 -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-riscv-esp32c6.cmake \
#      -DA1_CHIP=esp32c6 -DA1_C6_APP=test_int1
#    cmake --build build/c6-stage1        -> build/c6-stage1/fmp3/fmp3_core/fmp（ELF）
#  【重要】実行はしない。C6 に QEMU は無く、実機は段2 以降。
#
if(NOT A1_CHIP STREQUAL "esp32c6")
    message(FATAL_ERROR "a1_c6_stage1.cmake は A1_CHIP=esp32c6 のときだけ読む")
endif()
set(A1_CHIP "${A1_CHIP}" CACHE STRING "target chip")

get_filename_component(A1_C6_REPO "${CMAKE_CURRENT_LIST_DIR}/.." REALPATH)

project(a1_c6_stage1 C ASM)

#  __FILE__ をリポジトリ相対に畳む（Xtensa/P4 と同じ）
add_compile_options(-fmacro-prefix-map=${A1_C6_REPO}/=)
#
#  段5 Task 1（2026-09-15）: DWARF の**ソースツリー**綴りも畳む。
#  【機序】C6 の seam は esptool elf2image を通すので app_desc の app_elf_sha256 に
#   ELF 全体の sha256 が入り、ELF には DWARF（DW_AT_name / .debug_line_str）を通じて
#   ソースツリーの絶対パスが入る。段4 末尾（fix wave 2 の nit 是正時）の実測: 同じ
#   HEAD を別の綴りの scratch worktree で建てると app_xip.bin が 65 バイト差
#   （app_elf_sha256 32B + 末尾チェックサム 1B + イメージ SHA-256 32B）。
#   .text/.flash.rodata/.data は byte 同一。-fmacro-prefix-map（上）は __FILE__ に
#   しか効かず、-fdebug-prefix-map の既存行（下）は CMAKE_BINARY_DIR しか畳んで
#   いなかった。
#  【対処】-fdebug-prefix-map=${A1_C6_REPO}=/a1-src を足す（写像先は綴りにも
#   位置にも依らない定数）。P4 の cmake/a1_p4_stage1.cmake は「実ソースのパスまで
#   畳むとデバッグが壊れる」として見送っているが、C6 は S3/LX6 が 2026-07-30 に
#   到達した「ソースツリーの綴り非依存」を golden の水準に採る（段5 controller
#   ruling R1）。gdb/OpenOCD で実ソースを引くときは
#   `set substitute-path /a1-src <repo>`（ビルド dir は `/a1-build <builddir>`）。
#  【順序】GCC は後から渡した -fdebug-prefix-map を先に照合する（gcc/file-prefix-map.cc
#   の add_prefix_map は先頭挿入）。ビルド dir はソースツリーの配下（build/<preset>）
#   なので、本行（ソースツリー）を CMAKE_BINARY_DIR の行より**前**に置くこと。
#   逆にすると build 配下の生成物（generated/kernel_cfg.c 等）が /a1-src/build/... に
#   写り、ビルド dir の綴りが残る。
#  【判定基準】P4 と同じ: 「golden と一致すること」ではなく、綴りの違う 2 つの
#   ソースツリー（および 2 つのビルド dir）で app_xip.bin の sha256 が一致し、
#   -DA1_C6_DEBUG_PREFIX_MAP_TO= で畳みを切ると同じ手順で不一致に戻ること
#   （positive control）。実演: 非公開作業記録/20260913-c6-stage5/README.md 1 節。
#  【残る依存】esp/lib/*_esp32c6_espidf/*.a に焼かれた生成時の絶対パス（S3/LX6 と
#   同じ性質。CLAUDE.md「残っている依存」）と、デバッグ情報一般への敏感さ
#   （コメント 1 行でも行番号表が動けば sha が動く）。
#  【未検証の残存項目・2026-09-15 段5 Task 3 追記】A1_C6_REPO は REALPATH なので、
#   本リポジトリを symlink 経由（例: ~/TOPPERS/esp32_s3）で cmake 起動した場合に
#   symlink 綴りの __FILE__/DWARF が残るかどうかは未検証（Xtensa 側は
#   CMakeLists.txt の ~2360-2366 行で symlink 綴りと REALPATH 綴りの両方へ
#   -fmacro-prefix-map を張る二重防御を持つが、C6 側は REALPATH 単独の 1 本しか
#   張っていない）。コメントのみ、動作は変えない。
#
set(A1_C6_DEBUG_PREFIX_MAP_TO "/a1-src" CACHE STRING
    "DWARF に焼くソースツリー（A1_C6_REPO）の代替文字列（綴り非依存化。空にすると畳まない = positive control）")
if(NOT A1_C6_DEBUG_PREFIX_MAP_TO STREQUAL "")
    add_compile_options(-fdebug-prefix-map=${A1_C6_REPO}=${A1_C6_DEBUG_PREFIX_MAP_TO})
else()
    message(STATUS "a1-c6: **positive control** ソースツリーの綴りを DWARF から畳まない")
endif()
#  DWARF のビルドディレクトリ綴りを畳む（P4 段P4G と同じ理由。段5 の golden に効く）
#  （上の【順序】のとおり、ソースツリーの行より後に置く）
add_compile_options(-fdebug-prefix-map=${CMAKE_BINARY_DIR}=/a1-build)

set(FMP3_TARGET     m5nanoc6_gcc)
set(FMP3_TARGET_DIR ${A1_C6_REPO}/fmp3/target/${FMP3_TARGET})

#  プロセッサ数（単一コア固定。target_kernel.h が 1 以外を #error にする）
set(A1_C6_PRC_NUM 1)
set(FMP3_PRC_NUM ${A1_C6_PRC_NUM})

#
#  ----------------------------------------------------------------------------
#  段2（2026-09-13）: seam（実 ESP-IDF 2nd-stage bootloader -> FMP3 直行）
#  ----------------------------------------------------------------------------
#  -DA1_C6_SEAM=ON のとき、
#    (1) リンカスクリプトを flash XIP 版（esp32c6_xip.ld）へ差し替え、
#    (2) app_desc スタブ（esp/boot/seam_c6_appdesc.c）とエントリスタブ
#        （esp/boot/seam_c6_entry.S）をリンクし、
#    (3) ELF から esp_image（xip/app_xip.bin）を作って、bootloader が課す条件を
#        **焼く前に**検査する（cmake/a1_c6_seam_image.sh/fail-closed）。
#  既定は OFF＝段1 の経路（Direct Boot - test/test_ovr）は 1 バイトも変わらない。
#  型: cmake/a1_p4_stage1.cmake:250-279（P4 版）。
#
option(A1_C6_SEAM
    "Build the ESP32-C6 seam image (esp_image booted by the real ESP-IDF 2nd-stage bootloader)"
    OFF)

#
#  ----------------------------------------------------------------------------
#  段4 Task 3（2026-09-14）: Wi-Fi 構成（A1_C6_WIFI）
#  ----------------------------------------------------------------------------
#  -DA1_C6_WIFI=ON のとき、esp/shim（OS 抽象化シム。S3/LX6/P4 と共通）＋
#  esp/wifi/hal_src（esp_phy/esp_wifi の hal 版ソース）＋ esp-idf 原本の
#  modem_clock/periph_ctrl/efuse_hal ＋ esp/wifi/net（lwIP glue）を fmp へ足し、
#  ESP-IDF v5.5.4 の C6 Wi-Fi blob 6 本と Task 2 の依存ライブラリ 4 本を
#  --start-group でリンクする。ROM ld は asp3 が実機リンクで確定した 13 本
#  （段3 までの 2 本 + 11 本）。既定 OFF＝段3 までの経路は 1 バイトも変わらない。
#  型: CMakeLists.txt の S3 wifi variant（_seam_srcs、A1_HAS_BLOB の incflags
#  解析、A1_LINK_LIBGROUP）と cmake/a1_p4_stage1.cmake（A1_P4_HOSTED の creds）。
#  要 A1_C6_SEAM=ON（Direct Boot 経路には Wi-Fi を載せない）。
#  記録: 非公開作業記録/20260913-c6-stage4/README.md 3 節。
#
option(A1_C6_WIFI
    "Link the ESP-IDF v5.5.4 Wi-Fi blobs + esp/shim into the ESP32-C6 seam image (app: esp/app/wifi_sta)"
    OFF)
if(A1_C6_WIFI AND NOT A1_C6_SEAM)
    message(FATAL_ERROR "A1_C6_WIFI=ON は -DA1_C6_SEAM=ON を必要とする（Direct Boot 経路には載せない）")
endif()

if(A1_C6_SEAM)
    set(A1_C6_LDSCRIPT ${A1_C6_REPO}/fmp3/target/${FMP3_TARGET}/esp32c6_xip.ld)
    if(NOT DEFINED A1_C6_APP)
        if(A1_C6_WIFI)
            #  Wi-Fi 構成の既定アプリは S3/LX6 と同じ esp/app/wifi_sta（cfg も同名）。
            set(A1_C6_APP wifi_sta)
            set(A1_C6_APPDIR esp_app)
        else()
            set(A1_C6_APP fmp_app)
            set(A1_C6_APPDIR app)
        endif()
    endif()
    #  D1: seam は 80MHz で cold boot する設計（esp32c6.h の #ifndef CORE_CLK_MHZ
    #  参照）。非 seam（段1）はこの定義を渡さないため既定 160MHz のまま不変。
    #
    #  段4 Task 1（2026-09-14）: A1_C6_CPU_FREQ_MHZ で 80/160 を選べるように
    #  した。既定は 80（段3 までと不変）。
    #  段4 Task 3（同日）: **A1_C6_WIFI=ON のとき既定を 160 にする**（Task 1 が
    #  持ち越した義務）。明示の -DA1_C6_CPU_FREQ_MHZ=80 はキャッシュ変数として
    #  先に入るので、下の set(... CACHE ...) では上書きされず、明示が勝つ。
    #  注意: 同じ build ディレクトリで A1_C6_WIFI を後から切り替えても、
    #  キャッシュ済みの A1_C6_CPU_FREQ_MHZ は変わらない（再 configure 時は
    #  値を明示するか build ディレクトリを分けること）。
    #  実体・一次資料は esp/boot/seam_c6_clk.c。
    #
    if(A1_C6_WIFI)
        set(_a1_c6_freq_default "160")
    else()
        set(_a1_c6_freq_default "80")
    endif()
    set(A1_C6_CPU_FREQ_MHZ "${_a1_c6_freq_default}" CACHE STRING "ESP32-C6 seam CPU frequency (80 or 160 MHz)")
    if(NOT A1_C6_CPU_FREQ_MHZ STREQUAL "80" AND NOT A1_C6_CPU_FREQ_MHZ STREQUAL "160")
        message(FATAL_ERROR "A1_C6_CPU_FREQ_MHZ は 80 か 160 のみ（指定=${A1_C6_CPU_FREQ_MHZ}）")
    endif()
    list(APPEND FMP3_COMPILE_DEFS CORE_CLK_MHZ=${A1_C6_CPU_FREQ_MHZ})
    #  段4 fix wave 1 (A3): 「seam ビルドかどうか」を表す既存のコンパイル
    #  マクロが無かった（SEAM_C6_CLK_BOOST は 160MHz のときだけ、
    #  SEAM_C6_ENTRY_MARK はキャッシュ変数を空にすると消える）。fmp_app.c が
    #  esp/boot/seam_c6_clk.h を無条件 include できるかどうかは
    #  A1_C6_SEAM そのものに一致するため、新しい cmake option は増やさず
    #  既存の A1_C6_SEAM を素直にコンパイルマクロとしても渡す。
    list(APPEND FMP3_COMPILE_DEFS A1_C6_SEAM=1)
    #  seam_c6_clk.c は 80/160 どちらのビルドでも常にソースへ加える（下の
    #  「段2: seam イメージ」ブロックで target_sources する -- fmp ターゲットは
    #  add_subdirectory(fmp3/fmp3_core) の後にしか存在しないため、ここでは
    #  マクロの決定のみ行う）。リンクは -Wl,--gc-sections 有効（実測:
    #  FMP3_LINK_OPTIONS に含まれる）だが、fmp_app.c が
    #  g_seam_c6_clk_result を無条件（80/160 どちらでも）に syslog で
    #  参照するため、その .data シンボルは gc されず残る。80MHz ビルドでは
    #  entry.S が seam_c6_clk_set() を呼ばない（SEAM_C6_CLK_BOOST 未定義）
    #  ので関数本体は gc される可能性があるが、追加した syslog 呼出し・
    #  書式文字列・g_seam_c6_clk_result 分だけでも 80MHz の app_xip.bin は
    #  段3 から変わる。これは期待どおりで、非回帰の対象にしない
    #  （詳細は task-1-report.md）。SEAM_C6_CLK_BOOST は 160MHz のときだけ
    #  定義し、entry.S からの実際の呼出しをそのときだけ有効にする
    #  （esp/boot/seam_c6_entry.S 参照）。
    if(A1_C6_CPU_FREQ_MHZ STREQUAL "160")
        list(APPEND FMP3_COMPILE_DEFS SEAM_C6_CLK_BOOST=1)
    endif()
    #  fmp_app.c（アプリ側）が esp/boot/seam_c6_clk.h を #include できるように。
    list(APPEND FMP3_INCLUDE_DIRS ${A1_C6_REPO}/esp/boot)
    set(A1_C6_SEAM_ENTRY_MARK "0x53" CACHE STRING
        "ASCII code emitted to USB-Serial/JTAG at the seam entry before jumping to toppers_start (empty = no marker)")
    if(NOT A1_C6_SEAM_ENTRY_MARK STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS SEAM_C6_ENTRY_MARK=${A1_C6_SEAM_ENTRY_MARK})
    endif()
    set(A1_C6_MMU_PAGE "0x10000" CACHE STRING
        "bootloader の CONFIG_MMU_PAGE_SIZE（Task 2 の実測値）")
endif()

#
#  ----------------------------------------------------------------------------
#  段3 Task 1（2026-09-14）: USJ 1 文字落ちの計測、対照用ビルドオプション
#  ----------------------------------------------------------------------------
#  A1_C6_USJ_PROBE: esp32c6_usbjtag_hal.c にカウンタ esp32c6_usj_cnt[5] を追加する
#  （計測専用、既定 OFF で 1 バイトも変わらない）。
#  A1_C6_USJ_NOFIX: IN_EMPTY 修正（Step 3、controller ルーリングで isr_sndfail
#  による AC-1a 確定後に適用）を #ifdef で無効化し、修正前の挙動（無条件
#  irdy_snd 呼出し）へ戻す positive control 専用スイッチ（既定 OFF）。
#  どちらも add_subdirectory(fmp3/fmp3_core) より前で FMP3_COMPILE_DEFS へ
#  積む必要がある（HAL の #ifdef がコンパイル時に見えるように）。
#  詳細: 非公開作業記録/20260913-c6-stage3/README.md 1節。
#
option(A1_C6_USJ_PROBE
    "Add esp32c6_usj_cnt[5] instrumentation counters to the USJ HAL (measurement only)"
    OFF)
if(A1_C6_USJ_PROBE)
    list(APPEND FMP3_COMPILE_DEFS ESP32C6_USJ_PROBE)
endif()

option(A1_C6_USJ_NOFIX
    "Disable the IN_EMPTY writable-check fix in the USJ HAL (positive control for Task 1)"
    OFF)
if(A1_C6_USJ_NOFIX)
    list(APPEND FMP3_COMPILE_DEFS ESP32C6_USJ_NOFIX)
endif()

#
#  ----------------------------------------------------------------------------
#  段3 Task 5（2026-09-14）: SIL_DLY_TIM1/2 較正の positive control
#  ----------------------------------------------------------------------------
#  A1_C6_SIL_DLY_TIM1_HALF: esp32c6.h の CORE_CLK_MHZ==80 分岐で
#  SIL_DLY_TIM1/TIM2 の較正済み値（60/24）を半分（30/12）にする（既定 OFF、
#  1バイトも変わらない）。**実測の結果 NG を再現しない**（この方向＝
#  減らす方向は安全側にしか動かない。確認済みの記録として残す）。
#  A1_C6_SIL_DLY_TIM1_OVER: 同じ値を倍（120/48）にする。実ハードウェア
#  定数（87ns=k=0 の固定オーバヘッド、25ns=ループ単価）を超えるため NG を
#  再現する ＝ AC-4a の実働 positive control はこちら。
#  どちらも既定 OFF/同時指定不可（esp32c6.h が #error にする）。
#  詳細: `非公開作業記録/20260913-c6-stage3/README.md` 8節。
#
option(A1_C6_SIL_DLY_TIM1_HALF
    "Halve the calibrated SIL_DLY_TIM1/TIM2 at 80MHz (documented: does NOT reproduce NG)"
    OFF)
if(A1_C6_SIL_DLY_TIM1_HALF)
    list(APPEND FMP3_COMPILE_DEFS ESP32C6_SIL_DLY_HALF)
endif()

option(A1_C6_SIL_DLY_TIM1_OVER
    "Double the calibrated SIL_DLY_TIM1/TIM2 at 80MHz (the working positive control for AC-4a)"
    OFF)
if(A1_C6_SIL_DLY_TIM1_OVER)
    list(APPEND FMP3_COMPILE_DEFS ESP32C6_SIL_DLY_OVER)
endif()

#
#  アプリ選択（P4 の A1_P4_APP/APPDIR と同じ規約の部分集合）
#    A1_C6_APPDIR=test     （既定）- fmp3_core/test/<name>.c ＋ syssvc/test_svc.c
#    A1_C6_APPDIR=test_ovr - fmp3/test_ovr/<name>.c ＋ test_svc.c
#    A1_C6_APPDIR=app      - fmp3/target/m5nanoc6_gcc/app/<name>/<name>.{c,cfg}
#                            （test_svc は足さない。seam 既定の fmp_app 用）
#  既定アプリは test_int1（sample1 は対話駆動で serial RX が要るため使わない。P4 と同じ理由）
#
if(NOT DEFINED A1_C6_APPDIR)
    set(A1_C6_APPDIR test)
endif()
if(NOT DEFINED A1_C6_APP)
    set(A1_C6_APP test_int1)
endif()
set(_a1_c6_want_test_svc ON)
if(A1_C6_APPDIR STREQUAL "test")
    set(FMP3_APPLNAME ${A1_C6_APP})
    if(A1_C6_APP MATCHES "^test_cpuexc[0-9]+$")
        set(_a1_c6_gen ${CMAKE_BINARY_DIR}/c6_app)
        configure_file(${A1_C6_REPO}/fmp3/fmp3_core/test/${A1_C6_APP}.c ${_a1_c6_gen}/${A1_C6_APP}.c COPYONLY)
        configure_file(${A1_C6_REPO}/fmp3/fmp3_core/test/test_cpuexc.cfg ${_a1_c6_gen}/${A1_C6_APP}.cfg COPYONLY)
        set(FMP3_APPLDIR ${_a1_c6_gen})
        list(APPEND FMP3_INCLUDE_DIRS ${A1_C6_REPO}/fmp3/fmp3_core/test)
    else()
        set(FMP3_APPLDIR ${A1_C6_REPO}/fmp3/fmp3_core/test)
    endif()
elseif(A1_C6_APPDIR STREQUAL "test_ovr")
    set(FMP3_APPLNAME ${A1_C6_APP})
    set(FMP3_APPLDIR  ${A1_C6_REPO}/fmp3/test_ovr)
elseif(A1_C6_APPDIR STREQUAL "app")
    set(FMP3_APPLNAME ${A1_C6_APP})
    set(FMP3_APPLDIR  ${A1_C6_REPO}/fmp3/target/${FMP3_TARGET}/app/${A1_C6_APP})
    set(_a1_c6_want_test_svc OFF)
elseif(A1_C6_APPDIR STREQUAL "esp_app")
    #  段4 Task 3: esp/app/<name>.{c,cfg}（S3/LX6/P4 と共通の Wi-Fi/BT アプリ群）。
    set(FMP3_APPLNAME ${A1_C6_APP})
    set(FMP3_APPLDIR  ${A1_C6_REPO}/esp/app)
    set(_a1_c6_want_test_svc OFF)
    if(NOT A1_C6_WIFI)
        message(FATAL_ERROR "A1_C6_APPDIR=esp_app は -DA1_C6_WIFI=ON を必要とする（esp/shim 無しではリンクできない）")
    endif()
else()
    message(FATAL_ERROR "A1_C6_APPDIR は test / test_ovr / app / esp_app のみ（指定=${A1_C6_APPDIR}）")
endif()

#
#  ----------------------------------------------------------------------------
#  段4 Task 3: A1_C6_WIFI -- add_subdirectory(fmp3/fmp3_core) より前に置く分
#  （include / -D / cfg / ROM ld は fmp3 ライブラリの PUBLIC プロパティ経由で
#  fmp の全 TU（kernel も shim も）へ届く。S3 の A1_HAS_BLOB ブロックと同じ分担）。
#  ----------------------------------------------------------------------------
#
if(A1_C6_WIFI)
    set(R ${A1_C6_REPO})
    set(A1_ESPIDF ${R}/esp-idf)

    #  Task 2 の依存ライブラリ台本と同じ incflags（-I と -D の単一真実源）。
    #  S3 の A1_HAS_BLOB ブロック（CMakeLists.txt）と同じ振り分け:
    #  -I は include、それ以外（-D/-W）は compile option。
    set(_a1_c6_incflags_file ${R}/esp/boot/build_incflags_esp32c6_espidf.txt)
    file(READ ${_a1_c6_incflags_file} _a1_c6_incflags_raw)
    string(REPLACE "@REPO@"   "${R}"         _a1_c6_incflags_raw "${_a1_c6_incflags_raw}")
    string(REPLACE "@ESPIDF@" "${A1_ESPIDF}" _a1_c6_incflags_raw "${_a1_c6_incflags_raw}")
    string(STRIP "${_a1_c6_incflags_raw}" _a1_c6_incflags_raw)
    separate_arguments(_a1_c6_incflags_list UNIX_COMMAND "${_a1_c6_incflags_raw}")
    set(WIFI_INC "")
    set(WIFI_COPT "")
    set(_a1_c6_take_next OFF)
    foreach(tok ${_a1_c6_incflags_list})
        if(_a1_c6_take_next)
            list(APPEND WIFI_COPT "SHELL:-include ${tok}")
            set(_a1_c6_take_next OFF)
        elseif(tok STREQUAL "-include")
            set(_a1_c6_take_next ON)
        elseif(tok MATCHES "^-I(.+)$")
            list(APPEND WIFI_INC "${CMAKE_MATCH_1}")
        elseif(tok STREQUAL "-DTOPPERS_ESP32C6")
            #  chip_stddef.h（kernel.h 経由で全 TU に見える）が空定義で持つので、
            #  -D の値 1 と衝突して全 TU に "redefined" 警告が出る。台本
            #  （Task 2 の .a ビルド。kernel.h を含まない）ではこの -D が要るが、
            #  ここでは落とす。
        else()
            list(APPEND WIFI_COPT "${tok}")
        endif()
    endforeach()

    #  S3 wifi variant がスクリプト由来で足す追加分（CMakeLists.txt の
    #  「wifi: スクリプトが incflags の後に足す追加分」）。
    #    esp/bt/stub/include: freertos/FreeRTOS.h 等のスタブ。esp-idf 原本の
    #      modem_clock.c が #include "freertos/FreeRTOS.h" し portENTER_CRITICAL_SAFE
    #      を使う（asp3 esp_wifi.cmake の同じ理由）。
    #    TOPPERS_ESPIDF_SUPPLY: esp_shim_bt_crit_wifi.c の #if ガード。
    #    TOPPERS_ESPIDF_WIFI_BLOB / TOPPERS_BOOT_SEAM: esp_shim.c / wifi_sta.c の分岐。
    #    shared_periph_module_t / wifi_nan_sync_config_t: S3 と同じ型名読み替え。
    list(APPEND WIFI_INC "${R}/esp/bt/stub/include")
    list(APPEND WIFI_COPT
        -DTOPPERS_BOOT_SEAM -DTOPPERS_ESPIDF_SUPPLY -DTOPPERS_ESPIDF_WIFI_BLOB
        -Dshared_periph_module_t=periph_module_t
        -Dwifi_nan_sync_config_t=wifi_nan_config_t
        #  asp3 esp/c6/esp_wifi.cmake section 1c: PLL 温度追従（phy_track_pll、
        #  esp_timer 周期タイマ）を無効化する ESP-IDF 正規の Kconfig。S3 は
        #  esp_timer_shim.c で追従を動かしているが、C6 は asp3 の実績
        #  （scan/DHCP/ping まで到達）に揃えて無効化する。Task 4 以降で
        #  esp_timer_shim.c 経由の追従を試すなら外す。
        -DCONFIG_ESP_PHY_DISABLE_PLL_TRACK=1
        #  段4 Task 4（2026-09-14）: 初回焼込みで syslog リング（既定 32 本、
        #  fmp3_core/syssvc/syslog.c の #ifndef 既定）が esp_wifi_init の間に
        #  溢れて 69 本落ち、`esp_wifi_init -> N` 行や PHY 較正行が読めなかった。
        #  C6 の Wi-Fi 構成だけ 256 本にする（1 本 40 B、+9 KB。RAM 空き 161 KB）。
        #  S3/LX6/P4 はこの cmake を読まないので golden は不変。
        -DTCNT_SYSLOG_BUFFER=256
        #  同 Task 4: shim ヒープの高水位（esp_shim_heap_peak_used）と
        #  wifi_sta.c の [SHIM-HEAP] 行（AC-4e/AC-6d）。S3 側の A1_SHIM_HEAP_STATS /
        #  A1_APP_HEAP_REPORT（CMakeLists.txt）と同じ 2 マクロ。
        -DESP_SHIM_HEAP_STATS -DTOPPERS_APP_HEAP_REPORT)

    #  段4 Task 4: 真cold の切り分け用（既定 0 = 何も足さない）。USB-Serial/JTAG は
    #  host の列挙前に出た行を捨てるので、cold boot の Wi-Fi 初期化（起動後
    #  約 200ms）の行は採取できない。A1_C6_WIFI_BOOT_DELAY_MS=<ms> を渡すと
    #  wifi_sta.c の main_task 冒頭（esp_shim_initialize の前）で dly_tsk する。
    #  診断専用の軸（製品像は 0）。README 4 節に、この軸を変えた run を明記する。
    #  段4 Task 4: 真cold の切り分けに使ったリセット越しの足跡（HP SRAM 0x40868000、
    #  esp_wifi_adapter.c の A1_C6_BOOT_TRACE ブロック）。既定 OFF（製品像は
    #  リンカの知らない番地に触らない）。切り分けを再現するときだけ ON。
    #  段4 Task 5（2026-09-14）: W1 = scan。wifi_sta.c の C6 分岐で、esp_wifi_start
    #  の直後・esp_wifi_connect の前に esp_wifi_scan_start(NULL, false) を 1 回打ち、
    #  AP 数・所要時間・線 1 の割込み増分を出す（AC-5a/5c。SSID は伏字）。
    #  既定 ON（AC-8a の系列 start -> scan -> got ip -> ping に scan が入る）。
    #  OFF は Task 6 以降の A/B（scan の有無が接続に影響するか）用。
    option(A1_C6_WIFI_SCAN
        "C6 wifi: run one esp_wifi_scan_start before esp_wifi_connect and log AP count (SSIDs redacted, default ON)" ON)
    if(A1_C6_WIFI_SCAN)
        list(APPEND WIFI_COPT -DA1_C6_WIFI_SCAN=1)
        message(STATUS "A1_C6_WIFI: scan before connect ON")
    endif()
    #  段4 Task 5（2026-09-14）: APM の経路フィルタ解除（esp-idf アプリの
    #  bootloader_init_mem() 非 bootloader 側と同じ apm_hal_enable_ctrl_filter_all(false)。
    #  seam はアプリ側 cpu_start をリンクしないので誰も解除せず、modem の DMA が
    #  RAM に届かない = scan 0 AP。esp/shim/esp_wifi_adapter.c の c6_apm_unblock）。
    #  既定 ON。OFF が「外した対照」（logs/task5-160-flash3-apmctl.log = 0 AP、
    #  ON = logs/task5-160-flash4-apmfix.log = 13 AP）。
    option(A1_C6_APM_UNBLOCK
        "C6 wifi: disable APM access-path filters before the modem is enabled (IDF app startup equivalent, default ON)" ON)
    if(A1_C6_APM_UNBLOCK)
        list(APPEND WIFI_COPT -DA1_C6_APM_UNBLOCK=1)
        message(STATUS "A1_C6_WIFI: APM unblock ON")
    else()
        message(STATUS "A1_C6_WIFI: APM unblock OFF (control)")
    endif()
    option(A1_C6_BOOT_TRACE
        "C6 wifi diagnostic: keep a reset-surviving boot trace / USJ register snapshots at 0x40868000 (default OFF)" OFF)
    if(A1_C6_BOOT_TRACE)
        list(APPEND WIFI_COPT -DA1_C6_BOOT_TRACE=1)
        message(STATUS "A1_C6_WIFI: boot trace ON (diagnostic)")
    endif()
    option(A1_C6_USJ_REARM_PROBE
        "C6 wifi diagnostic: re-issue USJ WR_DONE at +6s if a TX packet is stuck (default OFF)" OFF)
    if(A1_C6_USJ_REARM_PROBE)
        list(APPEND WIFI_COPT -DA1_C6_USJ_REARM_PROBE=1)
        message(STATUS "A1_C6_WIFI: USJ re-arm probe ON (diagnostic)")
    endif()
    #  段4 最終レビュー是正（2026-09-15）: 常時 ON だった診断行（Task 6 の live 採取で
    #  562 行中 68 行）のうち、繰り返し出るものをこのオプションの下へ移した。
    #  既定 OFF で残る（= 判定に使う 1 回きりの）行:
    #    - APM/TEE 読み戻し（before/after-unblock、after-scan、終端。DMA 拒否の検出器）
    #    - 最初の wifi_clock_enable の入口/出口の modem クロック読み戻し 1 対（AC-4c）
    #    - scan の要約 `found N APs` と `<SSID-N>` 一覧（AC-5a）、[C6-SHIM] カウンタ
    #      4 行（AC-4e）、[C6-W2] 時刻（AC-6）、ena_int/set_isr の失敗行
    #  ON で戻る行: 2 回目以降の clock_enable / phy_enable / after_lpclk_select の
    #  読み戻し、set_intr / ena_int の毎回の NOTICE、esp_wifi_scan_start の戻り値
    #  （成功時）と int1_delta、[C6-SCAN]、snapshot 再表示（snap[i]）、intmtx の
    #  帳簿 [C6-INTMTX]（esp_shim_intmtx_diag_dump）。
    option(A1_C6_WIFI_DIAG
        "C6 wifi diagnostic: verbose per-event readback/NOTICE lines (default OFF; one-shot detectors stay ON)" OFF)
    if(A1_C6_WIFI_DIAG)
        list(APPEND WIFI_COPT -DA1_C6_WIFI_DIAG=1)
        message(STATUS "A1_C6_WIFI: verbose diagnostics ON (A1_C6_WIFI_DIAG)")
    endif()
    set(A1_C6_WIFI_BOOT_DELAY_MS "0" CACHE STRING
        "C6 wifi: delay (ms) before Wi-Fi init so a USB-Serial/JTAG host can attach (diagnostic, default 0)")
    if(NOT A1_C6_WIFI_BOOT_DELAY_MS STREQUAL "0")
        list(APPEND WIFI_COPT -DA1_C6_WIFI_BOOT_DELAY_MS=${A1_C6_WIFI_BOOT_DELAY_MS})
        message(STATUS "A1_C6_WIFI: boot delay ${A1_C6_WIFI_BOOT_DELAY_MS} ms (diagnostic)")
    endif()

    #  資格情報（SSID/PASS）。既定は golden dummy（A1_LIVE_CREDS=OFF）。
    #  P4（cmake/a1_p4_stage1.cmake）と同じく cmake/a1_creds.cmake の 1 本を使う。
    include(${R}/cmake/a1_creds.cmake)
    a1_creds_header_into_copt()
    message(STATUS "A1_C6_WIFI: creds = ${_a1_creds_origin}")

    #  cfg の INCLUDE("esp_shim.cfg") / INCLUDE("net.cfg") とヘッダの解決先
    #  （S3 の WIFI_ADIRS 相当）。
    list(APPEND FMP3_INCLUDE_DIRS
        ${WIFI_INC}
        ${R}/esp/app ${R}/esp/shim ${R}/esp/wifi/hal_src ${R}/esp/boot
        ${R}/esp/wifi/net ${R}/esp/wifi/net/port)
    list(APPEND FMP3_COMPILE_OPTIONS ${WIFI_COPT})

    #  blob 用 CPU 割込み線 1..15 の CFG_INT/DEF_INH（esp_shim.cfg の S3/LX6 線
    #  ブロックは C6 では #ifndef TOPPERS_ESP32C6 で外れる）。アプリの cfg より前。
    list(APPEND FMP3_CFG_FILES ${R}/esp/shim/esp_shim_intr_intmtx.cfg)

    #  ROM ld: asp3 esp/c6/esp_wifi.cmake:356-378 の 13 本。段3 までの target.cmake が
    #  esp32c6.rom.ld / esp32c6.rom.api.ld の 2 本を持つので残り 11 本をここで足す。
    #  PROVIDE 無しの素の代入（memcpy/memset/rand 等）はオブジェクト側の定義を
    #  黙って ROM 番地で置き換える（blob-supply-table.md 3 節）。勝者は nm で記録する。
    set(_a1_c6_romld ${A1_ESPIDF}/components/esp_rom/esp32c6/ld)
    foreach(_ld
            ${_a1_c6_romld}/esp32c6.rom.libc.ld
            ${_a1_c6_romld}/esp32c6.rom.libgcc.ld
            ${_a1_c6_romld}/esp32c6.rom.newlib.ld
            ${_a1_c6_romld}/esp32c6.rom.libc-suboptimal_for_misaligned_mem.ld
            ${_a1_c6_romld}/esp32c6.rom.version.ld
            ${A1_ESPIDF}/components/riscv/ld/rom.api.ld
            ${_a1_c6_romld}/esp32c6.rom.net80211.ld
            ${_a1_c6_romld}/esp32c6.rom.pp.ld
            ${_a1_c6_romld}/esp32c6.rom.phy.ld
            ${_a1_c6_romld}/esp32c6.rom.systimer.ld
            ${_a1_c6_romld}/esp32c6.rom.coexist.ld)
        if(NOT EXISTS ${_ld})
            message(FATAL_ERROR "ROM ld が無い: ${_ld}（esp-idf submodule 未 init?）")
        endif()
        list(APPEND FMP3_LINK_OPTIONS -Wl,-T,${_ld})
    endforeach()

    #  blob と依存ライブラリの実在（fail-closed。S3 と同じ検査）。
    set(_a1_c6_wifi_blob ${A1_ESPIDF}/components/esp_wifi/lib/esp32c6)
    set(_a1_c6_coex_blob ${A1_ESPIDF}/components/esp_coex/lib/esp32c6)
    set(_a1_c6_phy_blob  ${A1_ESPIDF}/components/esp_phy/lib/esp32c6)
    set(_a1_c6_wpa_dir   ${R}/esp/lib/wpa_esp32c6_espidf)
    set(_a1_c6_lwip_dir  ${R}/esp/lib/lwip_esp32c6_espidf)
    foreach(_f ${_a1_c6_wifi_blob}/libnet80211.a ${_a1_c6_wifi_blob}/libpp.a
               ${_a1_c6_wifi_blob}/libcore.a ${_a1_c6_wifi_blob}/libmesh.a
               ${_a1_c6_coex_blob}/libcoexist.a ${_a1_c6_phy_blob}/libphy.a)
        if(NOT EXISTS ${_f})
            message(FATAL_ERROR "C6 wifi blob 欠落: ${_f}（esp-idf submodule 未 init?）")
        endif()
    endforeach()
    foreach(_f ${_a1_c6_wpa_dir}/libsupplicant.a ${_a1_c6_wpa_dir}/libmbedtls.a
               ${_a1_c6_wpa_dir}/libmbedcrypto.a ${_a1_c6_lwip_dir}/liblwip.a)
        if(NOT EXISTS ${_f})
            message(FATAL_ERROR "C6 wifi 依存ライブラリ欠落: ${_f}\n"
                "  先に esp/boot/build_{wpa_libs,mbedtls_tls,lwip_lib}_espidf_esp32c6.sh を実行すること")
        endif()
    endforeach()
endif()

message(STATUS "a1-c6: target=${FMP3_TARGET} PRC_NUM=${FMP3_PRC_NUM} app=${FMP3_APPLDIR}/${FMP3_APPLNAME} seam=${A1_C6_SEAM} wifi=${A1_C6_WIFI}")

add_subdirectory(fmp3/fmp3_core)

if(_a1_c6_want_test_svc)
    target_sources(fmp PRIVATE ${A1_C6_REPO}/fmp3/fmp3_core/syssvc/test_svc.c)
endif()

if(A1_C6_APPDIR STREQUAL "test_ovr")
    #
    #  段3 Task 2 fix round 1（2026-09-14）: P4 と同じ理由、同じ対処。
    #  型: cmake/a1_p4_stage1.cmake:2456-2474。
    #
    #  `fmp3/test_ovr/test_common1.cfg`（S3/LX6/C6 が共有する override 版。
    #  banner+syslog のみで serial.cfg を意図的に含まない）を使うと、cfg 側は
    #  SERIAL_RCV_SEM1 等を定義しないのに、`fmp3_core/CMakeLists.txt` の
    #  `fmp3_add_syssvc(fmp)`（全ターゲット共通、無改変）が
    #  syssvc/serial.c、syssvc/serial_cfg.c を無条件に足すため、
    #  `spinib_table[TNUM_PORT]` の port1 初期化子（無条件、#if TNUM_PORT>=1 の
    #  ガードが無い）が SERIAL_RCV_SEM1 等未定義でビルド失敗する
    #  （fmp3_core は submodule なので fmp3_add_syssvc() 自体は書き換えない）。
    #
    #  一度は C6 専用の `test_common1.cfg`（`fmp3/target/m5nanoc6_gcc/`）で
    #  serial.cfg を足す形にしたが、これは cfg の INCLUDE() 検索順序
    #  （TARGETDIR が test_ovr より先の -I）により **test_ovr を使わない
    #  61件全部**の `INCLUDE("test_common1.cfg")` を横取りしてしまい、
    #  ATT_INI の順序、SERIAL_* の ID を全件で変えてしまう副作用があった
    #  （controller レビューで発見。fix round 1）。P4 と同じ「SOURCES から
    #  serial(_cfg).c を事後に外す」方式に揃え、`fmp3/test_ovr/test_common1.cfg`
    #  は無改変のまま、影響を A1_C6_APPDIR=test_ovr のビルドだけに限定する。
    #
    get_target_property(_a1_c6_fmp_srcs fmp SOURCES)
    list(FILTER _a1_c6_fmp_srcs EXCLUDE REGEX "/syssvc/serial(_cfg)?\\.c$")
    set_target_properties(fmp PROPERTIES SOURCES "${_a1_c6_fmp_srcs}")
endif()

#
#  ----------------------------------------------------------------------------
#  段2: seam イメージ（xip/app_xip.bin）
#  ----------------------------------------------------------------------------
#  出力先を build/<dir>/xip/app_xip.bin にするのは Xtensa/P4 側と同じ場所にするため。
#
if(A1_C6_SEAM)
    #  app_desc スタブ（.appdesc セクション。ld が .flash.appdesc 先頭へ KEEP 配置）
    target_sources(fmp PRIVATE ${A1_C6_REPO}/esp/boot/seam_c6_appdesc.c)

    #  段4 Task 1: CPU クロック昇圧（80/160MHz、A1_C6_CPU_FREQ_MHZ）。
    #  80/160 どちらのビルドでも常にソースへ加える（上の CORE_CLK_MHZ 決定
    #  ブロックのコメント参照。SEAM_C6_CLK_BOOST の有無で中身の分岐と
    #  entry.S からの呼出し有無が決まる）。
    target_sources(fmp PRIVATE ${A1_C6_REPO}/esp/boot/seam_c6_clk.c)

    #  イメージのエントリ（ld の ENTRY(seam_c6_entry)）。USJ へ1文字出してから
    #  toppers_start へ飛ぶ。「bootloader は jump したのに FMP3 が黙っている」
    #  ときに、どちらが黙っているかを切り分ける最小の証拠になる。
    #  A1_C6_SEAM_ENTRY_MARK を空にすると印字コードごと消える（素の jump になる）。
    target_sources(fmp PRIVATE ${A1_C6_REPO}/esp/boot/seam_c6_entry.S)
    #  SEAM_C6_ENTRY_MARK は :64 の FMP3_COMPILE_DEFS 経由で既に fmp へ届いている
    #  （fmp3 ライブラリの PUBLIC compile definitions を fmp がリンクで受け取る）ので、
    #  ここで target_compile_definitions(fmp ...) を重ねる必要は無い。

    #  esptool は idf5.5 の python 環境から（Xtensa/P4 側と同じ選び方）
    file(GLOB _a1_c6_pys $ENV{HOME}/tools/espressif/python_env/idf5.5_py3.*_env/bin/python)
    if(NOT _a1_c6_pys)
        message(FATAL_ERROR "idf5.5 python (esptool) が見つからない")
    endif()
    #  段4 fix wave 1 (F2): 既定の STRING 比較（辞書順）だと py3.9 > py3.12
    #  になり、複数 py3.x_env が共存すると古い env を選んでしまう
    #  （esp/boot/flash_and_capture_c6_usj.sh の同種の sort -V 化と対）。
    #  COMPARE NATURAL（CMake 3.18+、本 repo は 3.23 必須）でバージョン順に。
    #  このマシンは idf5.5_py3.12_env のみのため選択結果は before/after で
    #  不変（記録は fixwave-1-report.md）。
    list(SORT _a1_c6_pys COMPARE NATURAL)
    list(GET _a1_c6_pys -1 A1_C6_ESPTOOL_PY)

    #
    #  段4 Task 3: A1_C6_WIFI -- fmp ターゲットへ足すソースとリンク
    #
    if(A1_C6_WIFI)
        target_sources(fmp PRIVATE
            #  esp/shim（S3 wifi variant の _seam_srcs と同じ集合 + C6 の intmtx 層）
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
            ${R}/esp/shim/esp_shim_intr_intmtx.c
            #  esp/wifi/hal_src（hal 版。periph_ctrl.c は S3/LX6 改造版なので C6 では
            #  使わず、下の esp-idf 原本を使う。asp3-c6-inventory.md 6 節）
            ${R}/esp/wifi/hal_src/phy_common.c
            ${R}/esp/wifi/hal_src/phy_init.c
            #  段4 Task 5（2026-09-14）: PHY 初期化データは esp-idf 原本の
            #  esp32c6/phy_init_data.c を使う。esp/wifi/hal_src/phy_init_data.c は
            #  esp_phy/esp32s3/phy_init_data.c と byte 同一（S3 の値: 先頭 0x00 0x00、
            #  TX power 表 0x50..0x42、末尾 0x74）で、v5.5.4 では配列の実体が
            #  esp32c6/include/phy_init_data.h ではなく esp32c6/phy_init_data.c にある
            #  （Task 0 inventory 4 節の「-I で C6 版になる」は誤り）。IDF の C6 既定値に
            #  揃えるための是正で、Task 5 の scan 0 AP の原因ではない（原因は APM。
            #  S3 の値のままでも APM 解除だけで 10 AP = logs/task5-160-flash5-s3phydata.log）。
            #  asp3 esp/c6/esp_wifi.cmake:231 も原本を使う。
            ${A1_ESPIDF}/components/esp_phy/esp32c6/phy_init_data.c
            ${R}/esp/wifi/hal_src/esp_wifi_regulatory.c
            ${R}/esp/wifi/hal_src/wifi_init.c
            ${R}/esp/wifi/hal_src/wifi_lib_printf.c
            ${R}/esp/wifi/hal_src/phy_lib_printf.c
            #  esp-idf 原本（asp3 esp/c6/esp_wifi.cmake section 6 と同じ 5 本。
            #  rtc_clk.c は持ち込まず rtc_clk_xtal_freq_get を blobglue の C6 分岐に置く）
            ${A1_ESPIDF}/components/esp_hw_support/periph_ctrl.c
            ${A1_ESPIDF}/components/esp_hw_support/modem_clock.c
            ${A1_ESPIDF}/components/hal/esp32c6/modem_clock_hal.c
            ${A1_ESPIDF}/components/hal/efuse_hal.c
            ${A1_ESPIDF}/components/hal/esp32c6/efuse_hal.c
            #  esp/wifi/net（lwIP glue。liblwip.a 本体は Task 2 の台本が作る）
            ${R}/esp/wifi/net/netif_esp32s3.c
            ${R}/esp/wifi/net/port/sys_arch.c
            #  esp_shim.c / esp_shim_isr_ctx.c / netif_esp32s3.c が呼ぶ diag_event()
            #  （S3/LX6 では target 側の常設 recorder）。C6 は縮小版（Low#3-5）。
            ${A1_C6_REPO}/fmp3/target/${FMP3_TARGET}/diag_recorder.c
            #  target_hrt_get_current64() の実体（lo/hi/lo 整合ループ。target_timer.h 参照）
            ${A1_C6_REPO}/fmp3/target/${FMP3_TARGET}/target_hrt64.c)

        #  blob group（S3 の A1_LINK_LIBGROUP と同じ順）。fmp だけに付ける
        #  （FMP3_LINK_LIBS は cfg1_out にも効くので使わない）。
        target_link_directories(fmp PRIVATE
            ${_a1_c6_wifi_blob} ${_a1_c6_coex_blob} ${_a1_c6_phy_blob}
            ${_a1_c6_wpa_dir} ${_a1_c6_lwip_dir})
        target_link_libraries(fmp PRIVATE
            -Wl,--start-group
            -lnet80211 -lpp -lcore -lcoexist -lmesh -lphy
            -lsupplicant -lmbedtls -lmbedcrypto -llwip
            -Wl,--end-group
            #  floor（libpp if_hwctrl.o が要求。blob-supply-table.md 4 節 class c）は
            #  asp3 の手書き版ではなく newlib の libm から取る（全域で正しい実装）。
            -lm)
        #  S3 の A1_LINK_UFLAGS は -u psa_crypto_init と
        #  -u mbedtls_psa_crypto_init_include_impl の 2 本。後者は v5.5.4 の
        #  どのライブラリも定義しておらず（S3 の fmp_xip.elf でも `U` のまま残る
        #  =実測）、-u は未定義でもリンクエラーにならないので S3 では害が無い
        #  だけだった。C6 は AC-3a「nm -u が空」を満たすため前者だけにする
        #  （psa_crypto_init は esp_shim.c の esp_shim_initialize が直接呼ぶので
        #  -u 無しでもリンクされるが、S3 と同じ意図を残す）。
        target_link_options(fmp PRIVATE -Wl,-u,psa_crypto_init)
        set_property(TARGET fmp APPEND PROPERTY LINK_DEPENDS
            ${_a1_c6_wpa_dir}/libsupplicant.a ${_a1_c6_wpa_dir}/libmbedtls.a
            ${_a1_c6_wpa_dir}/libmbedcrypto.a ${_a1_c6_lwip_dir}/liblwip.a)
    endif()

    set(A1_C6_XIP_BIN ${CMAKE_BINARY_DIR}/xip/app_xip.bin)
    add_custom_command(
        OUTPUT ${A1_C6_XIP_BIN}
        COMMENT "C6 seam: elf2image + bootloader 要件の検査 -> xip/app_xip.bin"
        COMMAND ${CMAKE_COMMAND} -E env PY=${A1_C6_ESPTOOL_PY} PAGE=${A1_C6_MMU_PAGE}
                OBJCOPY=${CMAKE_OBJCOPY}
                bash ${A1_C6_REPO}/cmake/a1_c6_seam_image.sh
                     $<TARGET_FILE:fmp> ${A1_C6_XIP_BIN}
        DEPENDS fmp ${A1_C6_REPO}/cmake/a1_c6_seam_image.sh
        VERBATIM)
    add_custom_target(app_xip ALL DEPENDS ${A1_C6_XIP_BIN})
endif()
