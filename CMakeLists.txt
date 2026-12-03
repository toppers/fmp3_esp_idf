#
#  A1: seam 最終ELF の外部コンシューマ CMakeLists（objs 生成 → XIP リンク → app_xip.bin）
#
#  目的: classic seam フローが生成する app_xip.bin と、CMake が生成する app_xip.bin を
#  バイト同一にする。fmp3_core（submodule）は pristine + 派生であり無改変で
#  add_subdirectory する。CMake 三点セット（target/<board>/target.cmake →
#  arch/xtensa_gcc/<chip>/chip.cmake → arch/xtensa_gcc/common/arch.cmake）も無改変。
#
#  ============================================================================
#  構成の2軸（直交）
#  ============================================================================
#   A1_CHIP    : esp32s3(LX7) | esp32(LX6)      ← チップ/ld/rom.ld/2パス有無
#   A1_VARIANT : smp(既定) | wifi | ble          ← アプリ・SOBJS・blob リンクの有無
#
#   - A1_VARIANT=smp  : classic `build_seam_s3_smp_esp32{s3,}.sh` 相当。
#       app=test_int1(PRC_NUM=2) / SOBJS=最小 / blob リンク無し。
#   - A1_VARIANT=wifi : classic `build_seam_s3_wifi_espidf3_esp32s3.sh`（S3）／
#       `build_seam_s3_wifi_espidf_esp32.sh`（LX6）相当。
#       app=wifi_sta(PRC_NUM=1) / SOBJS=esp/esp shim 一式 /
#       Wi-Fi blob(net80211/pp/core/mesh)・coex・phy・wpa・mbedtls・lwip を
#       --start-group で group リンク。依存ライブラリ(wpa/mbedtls/lwip)は
#       classic の build_{wpa_libs,mbedtls_tls,lwip_lib}_espidf_esp32{s3,}.sh を
#       事前実行して esp/lib/ に供給しておくこと（本 CMake は生成しない）。
#       LX6(esp32) は単パス（esp32_xip_wifi.ld）＋ librtc リンク＋ rom ld 末尾が
#         .blexip.ld。start.o は plain（FLASH_XIP 無し）。
#   - A1_VARIANT=ble  : classic `build_seam_s3_ble_espidf_esp32s3.sh` 相当（S3 のみ）。
#       app=ble_hs_smoke(PRC_NUM=1) / SOBJS=NimBLE host 一式＋bt shim /
#       BT blob(btdm_app)・btbb・phy・coex＋libbt_hal.a を group リンク。
#       追加 ld: esp32s3.rom.bt_funcs.ld ＋ esp32s3.peripherals.ld。
#       依存ライブラリ libbt_hal.a は build_bt_hal_lib_espidf_esp32s3.sh を事前実行。
#
#  使い方:
#    # S3 SMP (LX7)
#    cmake -S . -B build/a1_consumer -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-xtensa-esp32s3.cmake
#    cmake --build build/a1_consumer
#
#    # LX6 SMP (esp32)
#    cmake -S . -B build/a1_consumer_lx6 -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-xtensa-esp32.cmake -DA1_CHIP=esp32
#    cmake --build build/a1_consumer_lx6
#
#    # S3 Wi-Fi (LX7)  ※先に依存ライブラリを供給:
#    #   bash esp/boot/build_wpa_libs_espidf_esp32s3.sh
#    #   bash esp/boot/build_mbedtls_tls_espidf_esp32s3.sh
#    #   bash esp/boot/build_lwip_lib_espidf_esp32s3.sh
#    cmake -S . -B build/a1_consumer_wifi -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-xtensa-esp32s3.cmake -DA1_VARIANT=wifi
#    cmake --build build/a1_consumer_wifi
#
#    # LX6 Wi-Fi (esp32)  ※先に依存ライブラリを供給:
#    #   bash esp/boot/build_wpa_libs_espidf_esp32.sh
#    #   bash esp/boot/build_lwip_lib_espidf_esp32.sh
#    #   （mbedtls は classic 同様、成果物 esp/lib/wpa_esp32_espidf/libmbedtls.a を用意）
#    cmake -S . -B build/a1_consumer_lx6_wifi -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-xtensa-esp32.cmake \
#      -DA1_CHIP=esp32 -DA1_VARIANT=wifi
#    cmake --build build/a1_consumer_lx6_wifi
#
#    # S3 BLE (LX7)  ※先に依存ライブラリを供給:
#    #   bash esp/boot/build_bt_hal_lib_espidf_esp32s3.sh
#    cmake -S . -B build/a1_consumer_ble -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-xtensa-esp32s3.cmake -DA1_VARIANT=ble
#    cmake --build build/a1_consumer_ble
#
cmake_minimum_required(VERSION 3.23)

#
#  ============================================================================
#  ESP32-P4（RISC-V）の分岐 — 段1「受け皿の骨格」（2026-08-14）
#  ============================================================================
#  本ファイルの以降 4,600 行は **seam boot（Xtensa 前提）の消費側**である
#  （-mlongcalls が無条件、arch/xtensa_gcc のリテラルパス、esptool/XIP/2 パス
#  PADDR、golden 汚染 assert が (chip, variant) 対を直書き）。P4 の段1 は
#  「カーネル ELF がリンクできる」ところまでで seam ではないので、その経路には
#  入らない。ここで分岐して独立の最小 consumer へ渡し、return する。
#
#  【重要】既存 12 preset への影響は**構造的にゼロ**である: どの preset も A1_CHIP を
#    esp32p4 にしないのでこの if は必ず偽になり、以降の 1 行も変わらない。
#    実測でも段1 の前後で 12 構成の app_xip.bin sha256 が完全一致することを
#    確かめた（非公開作業記録/20260814-p4-stage1/README.md 非回帰の節）。
#
#  【重要】段1 では preset を足さない（判断点 F-1）。直接指定で建てる:
#      cmake -S . -B build/p4-stage1 -G Ninja \
#        -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-riscv-esp32p4.cmake \
#        -DA1_CHIP=esp32p4
#
if(DEFINED A1_CHIP AND A1_CHIP STREQUAL "esp32p4")
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/a1_p4_stage1.cmake)
    return()
endif()

#
#  ESP32-C6（RISC-V 単一コア）の分岐 -- 段1「カーネル ELF がリンクできる」（2026-09-13）
#  P4 と同じ型: 既存 preset は A1_CHIP を esp32c6 にしないので、この if は必ず偽。
#  計画: 非公開作業記録/20260913-c6-fmp3-wifi-plan/PLAN.md
#
if(DEFINED A1_CHIP AND A1_CHIP STREQUAL "esp32c6")
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/a1_c6_stage1.cmake)
    return()
endif()

#
#  ESP32-C5（RISC-V 単一コア・CLIC）の分岐 -- 段1「カーネル ELF がリンクできる」（2026-09-15）
#  P4/C6 と同じ型: 既存 preset は A1_CHIP を esp32c5 にしないので、この if は必ず偽。
#  計画: 非公開作業記録/20260915-c5-plan/PLAN.md
#
if(DEFINED A1_CHIP AND A1_CHIP STREQUAL "esp32c5")
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/a1_c5_stage1.cmake)
    return()
endif()

#
#  ESP32-C3（RISC-V 単一コア・**A 拡張なし**）の分岐 -- 段1/段2（2026-09-23）
#  P4/C6/C5 と同じ型: 既存 preset は A1_CHIP を esp32c3 にしないので、この if は必ず偽。
#  計画: 非公開作業記録/20260923-c3-plan/
#
if(DEFINED A1_CHIP AND A1_CHIP STREQUAL "esp32c3")
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/a1_c3_stage1.cmake)
    return()
endif()

#
#  ---- バリアント選択 ----
#
if(NOT DEFINED A1_VARIANT)
    set(A1_VARIANT smp)
endif()
set(A1_VARIANT "${A1_VARIANT}" CACHE STRING "build variant: smp, wifi, ble or btclassic")

#  ble は S3 のみ（LX6 BLE は別作業）。A1_CHIP を強制。
if(A1_VARIANT STREQUAL "ble")
    if(DEFINED A1_CHIP AND NOT A1_CHIP STREQUAL "esp32s3")
        message(FATAL_ERROR "A1_VARIANT=ble は現状 A1_CHIP=esp32s3 のみ（指定=${A1_CHIP}）")
    endif()
    set(A1_CHIP esp32s3)
endif()

#  LM-D-4（後半・2026-08-08）: btclassic（BT Classic/SPP、Bluedroidホスト）は
#  LX6(esp32) のみ。archiveの静的検証（非公開作業記録/20260808-lm-d4-btclassic-probe/）で
#  コントローラ層・Bluedroidホスト107ファイルの現行ピンでのビルド健全性は
#  確認済み。A1_CHIP を強制（ble と対称の扱い）。
if(A1_VARIANT STREQUAL "btclassic")
    if(DEFINED A1_CHIP AND NOT A1_CHIP STREQUAL "esp32")
        message(FATAL_ERROR "A1_VARIANT=btclassic は現状 A1_CHIP=esp32(LX6) のみ（指定=${A1_CHIP}）")
    endif()
    set(A1_CHIP esp32)
endif()

#  m5（M5 評価/デモ・段階1/1-4）は既定 S3(CoreS3) だが、2026-08-01よりLX6
#  （M5Stack Core Basic向け・Phase H M0C）も明示指定で受け付ける。
#  m5 は blob 非リンクの smp 系（PRC1）だが、C++（M5 C++ ランタイム）を含み，
#    .ctors 集約リンカ変種（esp32s3_xip_m5.ld／esp32_xip_m5.ld）を使う点が
#    smp と異なるため独立バリアントにする（golden smp ブロックを一切変更しないため）。
if(A1_VARIANT STREQUAL "m5")
    if(DEFINED A1_CHIP AND NOT A1_CHIP STREQUAL "esp32s3" AND NOT A1_CHIP STREQUAL "esp32")
        message(FATAL_ERROR "A1_VARIANT=m5 は A1_CHIP=esp32s3 か esp32 のみ（指定=${A1_CHIP}）")
    endif()
    if(NOT DEFINED A1_CHIP)
        set(A1_CHIP esp32s3)
    endif()
endif()

#
#  ============================================================================
#  A1_M5_APP（m5 のアプリ選択）— ここで確定させる理由
#  ============================================================================
#  従来は下（FMP3_APPLDIR を決める所）で確定させていたが、`A1_M5_APP=wifi`
#  （m5＋Wi-Fi の合成構成・段階1(a)）は **blob をリンクする**ので、
#  `A1_HAS_BLOB` と incflags の読込みより**前**に値が要る。
#    -DA1_M5_APP=eval （既定）… m5/app/m5_cores3_eval（診断・評価アプリ。
#      旧称 m5_display_smoke。2026-08-01 に改称）
#    -DA1_M5_APP=demo          … m5/app/m5_cores3_demo（使い方デモ）
#    -DA1_M5_APP=wifi          … m5/app/m5_wifi_smoke（表示＋センサ＋Wi-Fi）
#  既定は eval のまま＝**引数を足さなければ 1 バイトも変わらない**（golden 保護）。
#  設計: 非公開作業記録/20260728-cores3-wireless/design.md §6
#  ============================================================================
if(NOT DEFINED A1_M5_APP)
    set(A1_M5_APP eval)
endif()
if(NOT A1_M5_APP MATCHES "^(eval|demo|wifi|factory|cardputer)$")
    message(FATAL_ERROR "A1_M5_APP は eval|demo|wifi|factory|cardputer のいずれか（指定=${A1_M5_APP}）")
endif()
#  m5 以外で A1_M5_APP を指定するのは意味が無い（キャッシュ残留の温床）。
if(NOT A1_VARIANT STREQUAL "m5" AND NOT A1_M5_APP STREQUAL "eval")
    message(FATAL_ERROR
        "A1_M5_APP は A1_VARIANT=m5 のみ（指定 variant=${A1_VARIANT} app=${A1_M5_APP}）。"
        "他 variant で指定すると効果が無いままキャッシュに残留し、"
        "以後の golden 照合を黙って壊す。")
endif()
#  合成構成の印。M5_USE_ESP_SHIM = m5 の mini シムを落として esp/shim を使う、
#    M5_WITH_WIFI = esp/app/wifi_sta.c の main_task を wifi_sta_run() へ改名する
#    （呼ぶのは wifi 構成なら m5_cores3_eval.c、factory 構成なら代わりに
#    esp/app/wifi_scan_run.c の wifi_scan_run() ——マクロ自体はどちらが呼ぶかを
#    問わない）。A1_M5_APP=wifi または factory のときに定義される＝
#    golden 5 保護構成には届かない。
#  ここでは印を立てるだけ。**`A1_EXTRA_DEFS` への追加はここでは行わない**——
#    A1_EXTRA_DEFS はこの下のチップ選択ブロックで `set(... "")` により
#    **初期化し直される**ので、ここで足しても消える（実際に踏んだ）。
#    実際の -D 追加は下の「m5 専用 -D」ブロックで行う。
set(A1_M5_WIFI OFF)
if(A1_M5_APP STREQUAL "wifi" OR A1_M5_APP STREQUAL "factory")
    set(A1_M5_WIFI ON)
    message(STATUS "A1: m5＋Wi-Fi 合成構成（A1_M5_APP=${A1_M5_APP}）。golden 5 保護構成とは別物である")
endif()

#
#  A1_BLE_WIFI — BLE＋Wi-Fi 合成（2026-08-07 新設・実験構成）
#
#  何のためか: ESP-IDF の coex（Wi-Fi/BT 電波共存）の**調停コードは、この移植の
#    どの構成でもコンパイル時に落ちていた**。ゲートは
#      esp/config/esp32s3/sdkconfig.h:905
#        #if defined(CONFIG_ESPRESSIF_BLE) && defined(CONFIG_ESPRESSIF_WIFI)
#    で、この 2 つは repo のどこにも定義が無い（参照されるだけ）。
#    ⇒ `coex_core_lock` はイメージに在るのに**呼ばれ得ない**状態だった
#      （記録: 非公開作業記録 20260807-p12／p13）。
#
#  何を作るか: `A1_VARIANT=ble` の上に載せるフラグで、
#    (a) coex の 2 マクロを立てる（**両方要る**。片方だけだと bt.c が
#        COEX_SCHM_CALLBACK_TYPE_BT undeclared で落ちる＝実測）、
#    (b) Wi-Fi blob 群を BLE の --start-group へ足す、
#    (c) `esp/app/wifi_coex_bringup.c` を足し、`ble_hs_smoke` から呼ばせる
#        （TOPPERS_BLE_WIFI_COEX）。
#
#  これは **golden 構成ではない**。10 構成はこのフラグを立てないので**バイト不変**。
#    立てると golden 汚染 assert に当たるので `-DA1_ALLOW_NONGOLDEN=ON` が要る。
#  到達可能性を作る**実験**であって、バグを閉じる作業ではない。
#    2026-08-04 の「coex の戻り値を 1/0 のまま据え置く」判断は覆っていない。
#  libbt_hal.a（事前生成）も同じ 2 マクロで作り直す必要がある:
#      EXTRA_OFLAGS="-DCONFIG_ESP_COEX_SW_COEXIST_ENABLE=1 -DCONFIG_ESP_COEX_ENABLED=1" \
#        bash esp/boot/build_bt_hal_lib_espidf_esp32s3.sh
#    **golden 生成物なので、実験後は必ず退避から戻して golden を確認すること。**
option(A1_BLE_WIFI "BLE＋Wi-Fi 合成（coex 調停の到達可能性を作る実験構成）" OFF)
#  A/B の B 条件: コントローラは有効のまま **advertising を出さない**。
#  A との差が「BT の電波活動だけ」になるので、
#  「BT の電波が Wi-Fi の接続維持を壊すか」を単独の変数として測れる。
option(A1_BLE_WIFI_NO_ADV "A/B の B 条件（advertising を出さない）" OFF)

#
#  BT の L3 レイテンシ計装（2026-08-07 に CMake から立てられるようにした）
#
#  何を測るか: `rsil>=3` のマスク窓（BLE は Level-3 割込み）。
#    最大値・ヒストグラム（<10us/<30us/<100us/<150us/<600us/>=600us）・
#    **窓を開けた呼出し元 PC** まで記録する（実体は esp/shim/esp_shim.c）。
#  なぜ要るか: LM-D-3（iOS の暗号化再接続が MIC failure）の最有力仮説
#    「アラームハンドラが INTENABLE=0 のまま走る」を検証するため。
#  注意: 同じ計装は **BT-4（接続維持）** については既に
#    「OS 層のレイテンシ起因ではない」と答えている（ble_hs_smoke.c:960）。
#    **BT-5／LM-D-3 は別の症状**なので測り直す価値はあるが、
#    **前科として弱めの仮説であることを承知して使うこと。**
option(A1_BT_L3LAT_DIAG "BT の L3 マスク窓を計測する（非 golden）" OFF)
#  BT-5／LM-D-3 専用の計装（ble_hs_smoke.c:157- に実装がある）。
#  ペアリング時に保存した LTK（先頭 4 バイトのみ）と peer addr/EDIV/Rand、
#  再接続時の LTK 検索（どのアドレスで引き、何を返したか）を出す。
#  鍵素材は先頭 4 バイトより多く出さない実装である（同ファイルのコメント）。
option(A1_BT_VHCI_DIAG "BT-5(LM-D-3) の LTK 保存・検索を追跡する（非 golden）" OFF)
#  LM-D-3 候補R（2026-08-08）: esp_shim_random() に純正同等のレート制限
#  （前回読み出しから APB 1778 サイクル待ち＋待つ間の読み値を XOR 蓄積）を課す。
#  純正 hw_random.c:33 が S3 に要求する待ちは 1778、LX6(無印) は 16——本ポートは
#  どちらも待ち無しの生読みだったため、S3 でだけエントロピーが枯れうる。
#  **仮説を潰すための実験装置であって修正ではない**（詳細は esp_shim.c の当該コメント）。
option(A1_RNG_RATELIMIT "LM-D-3候補R: esp_shim_random に純正同等のレート制限を課す（非 golden・実験用）" OFF)
#  LM-D-3（2026-08-08・実験）: 接続確立直後に supervision timeout の延長
#  （720ms -> 5000ms）を要求する。iOS 再接続の死亡時刻が 4 標本とも
#  787-815ms（timeout 720ms の直後）に固まっていることが因果か偶然かを切り分ける。
#  伸ばして直れば timeout が絡む。直らなければ一致は偶然。
option(A1_BLE_EXT_SUPTO "LM-D-3: 接続直後に supervision timeout 延長を要求（非 golden・実験用）" OFF)
#  LM-D-3 候補 D（2026-08-11・実験）: コントローラ cfg の `dtm_en` を純正既定
#  （true）に合わせる。S3 の cfg は手書きで、純正 BT_CONTROLLER_INIT_CONFIG_DEFAULT()
#  と機械照合したところ **46 フィールド中この 1 つだけ**が食い違っていた
#  （手書き false / 純正 true。純正の出所は Kconfig `BT_CTRL_DTM_ENABLE default y`）。
#  三元マトリクスと整合する: cfg が手書きなのは S3 だけで、LX6 は純正マクロを使い
#  （そもそも esp32 の cfg 構造体に dtm_en フィールドが無い）、ESP-IDF x S3 も純正。
#  ⇒ 「FMP3 かつ S3 のときだけ」という条件を満たす既知の差分はこれ 1 つである。
#  注意: dtm_en は BT-4（接続維持）の二分探索で「false のままでも無関係」と
#  判定済みだが、**それは接続維持についての判定**であり、暗号化再接続では
#  一度も試していない。blob 側で DTM は `ble_dtm_funcs_reset`（arch_main.o）に
#  よる関数テーブル初期化の対象であり、他の機能群（enc/con/scan…）と同じ形を
#  持つ＝「テストモード専用だから無害」とは静的には言えない。
#  **仮説を潰すための実験装置であって修正ではない。**
option(A1_BLE_DTM_STOCK "LM-D-3候補D: コントローラ cfg の dtm_en を純正既定(true)に合わせる（非 golden・実験用）" OFF)
#  LM-D-3 候補 B（2026-08-11・実験）: `esp_bt_controller_enable()` の**直後**に
#  呼んでいる `esp_wifi_clock_init_pll()` を外す。
#  なぜこれが候補なのか（交差条件）:
#    - 純正 `nimble_port_init`／`bleprph` はこの呼出しを**一切しない**
#      （そもそも esp-idf ツリーに `esp_wifi_clock_init_pll` は存在せず、
#        本ポート独自の `esp/wifi/hal_src/periph_ctrl.c:563`）。
#    - `#ifndef TOPPERS_ESP32_LX6` で **S3 限定**（LX6 は呼ばない）。
#    ⇒ 「FMP3 かつ S3 のときだけ」を満たす。設定値照合で cfg もホスト設定も
#      白になった後、交差条件を満たす候補としてはこれが残っている。
#  中身は BBPLL/regi2c を直叩きしてクロック源を切り替える処理であり、
#  コントローラ初期化の直後に走る。
#  射程の限定（重要）: 外すのは **enable 直後の 1 回だけ**である。
#    - 起動時の 1 回目（`sar_periph_ctrl_init` の直後）は**残す**。
#      これを外すと S3 では BT の PHY 較正でハングすることが判明済み。
#    - 1 秒周期の再アサートも**残す**。周期側は 2026-08-11 の実測で
#      「LTK-Req から結末までの間に 1 度も走っていない」ことを確認済みで、
#      暗号化窓を攪乱していない（外す理由が無い）。
#  既存の `A1_LMW1_NO_PLL_REASSERT` は `esp/app/wifi_sta.c` にしか効かず、
#  BLE 構成のこの呼出しは覆っていない（だから新設する）。
#  **仮説を潰すための実験装置であって修正ではない。**
option(A1_BLE_NO_PLL_AFTER_ENABLE "LM-D-3候補B: controller_enable 直後の esp_wifi_clock_init_pll() を外す（非 golden・実験用）" OFF)
if(A1_BLE_NO_PLL_AFTER_ENABLE AND NOT A1_CHIP STREQUAL "esp32s3")
    message(FATAL_ERROR
        "A1_BLE_NO_PLL_AFTER_ENABLE は A1_CHIP=esp32s3 のみ。"
        "LX6 は esp_wifi_clock_init_pll() を呼んでおらず、外す対象が無い。")
endif()
#  LM-D-4（後半・2026-08-08）: btclassic実機検証で発見した
#  assert(list != NULL)（osi/list.c:262、list_begin()内）の原因切り分け。
#  list_begin()自体を--wrapして呼び出し元アドレスをsyslogへ出す
#  （esp/bt/classic/btc_init_wrap_diag.c）。加えて__assert_func()に
#  UART送出猶予を与えるESP_SHIM_ASSERT_DRAIN_DELAYも同時に有効化する
#  （診断専用、非golden）。
option(A1_BTCLASSIC_INIT_DIAG "btclassic: list_begin() の呼び出し元を追跡する（非 golden）" OFF)
#  観測ループの長さ（既定 90 秒）。iOS の再接続手順は人の操作を挟むので足りない。
set(A1_BLE_OBS_SEC "" CACHE STRING "ble_hs_smoke の観測秒数（空なら既定 90）")
if(A1_BLE_WIFI_NO_ADV AND NOT A1_BLE_WIFI)
    message(FATAL_ERROR "A1_BLE_WIFI_NO_ADV は A1_BLE_WIFI=ON のときだけ意味がある")
endif()
if(A1_BLE_WIFI AND NOT A1_VARIANT STREQUAL "ble")
    message(FATAL_ERROR "A1_BLE_WIFI は A1_VARIANT=ble の上にだけ載る（指定=${A1_VARIANT}）")
endif()
if(A1_BLE_WIFI)
    message(STATUS "A1: BLE＋Wi-Fi 合成（実験）。golden 10 構成とは別物である")
endif()

#  wifi は esp32s3・esp32 どちらも可（LX6-wifi は段階6c で追加）。

#
#  ---- チップ選択とチップ依存パラメタ（三点セットへ渡す前に確定させる） ----
#
if(NOT DEFINED A1_CHIP)
    set(A1_CHIP esp32s3)
endif()
set(A1_CHIP "${A1_CHIP}" CACHE STRING "target chip: esp32s3 (LX7) or esp32 (LX6)")

if(A1_CHIP STREQUAL "esp32s3")
    set(A1_TARGET_NAME esp32s3_devkitc_gcc)
    set(A1_ARCH_CHIP   esp32s3)
    set(A1_EXTRA_DEFS  "")            # 追加 -D 無し
    set(A1_HAS_APPDESC ON)           # seam_s3_appdesc.o あり
    set(A1_START_XIP   ON)           # start.o を -DTOPPERS_FLASH_XIP で作る
    set(A1_TWO_PASS    ON)           # 2パス PADDR（flash_cache_init.o はドライバがコンパイル）
elseif(A1_CHIP STREQUAL "esp32")
    set(A1_TARGET_NAME esp32_devkitc_gcc)
    set(A1_ARCH_CHIP   esp32)
    set(A1_EXTRA_DEFS  TOPPERS_LX6_PROCEED_TO_KERNEL)
    set(A1_HAS_APPDESC OFF)          # LX6 は app_desc チェック無し
    set(A1_START_XIP   OFF)          # LX6 の start.o は plain（bootloader が cache をマップ）
    set(A1_TWO_PASS    OFF)          # 単パス（esp32_xip*.ld が IROM/DROM を固定）
else()
    message(FATAL_ERROR "A1_CHIP は esp32s3 か esp32 のみ（指定=${A1_CHIP}）")
endif()

#  対話コンソールを USB-Serial-JTAG(USJ) にするオプション（UART ブリッジを持たず
#  USB が USB-JTAG 1ポートの実機＝M5Stack CoreS3 等向け）。有効時 -DTOPPERS_S3_CONSOLE_USJ を
#  全 .o（libfmp3/cfg＝FMP3_COMPILE_DEFS＋消費側 seam_common）へ注入する（classic の
#  -o "-DTOPPERS_S3_CONSOLE_USJ" と同等の全域定義）。S3 専用（TOPPERS_S3_CONSOLE_USJ）。
#  使い方: cmake --preset seam-s3-smp -B <dir> -DA1_CONSOLE_USJ=ON
if(A1_CONSOLE_USJ)
    if(NOT A1_CHIP STREQUAL "esp32s3")
        message(FATAL_ERROR "A1_CONSOLE_USJ は A1_CHIP=esp32s3 のみ（USJ は S3 の USB-Serial-JTAG）")
    endif()
    list(APPEND A1_EXTRA_DEFS TOPPERS_S3_CONSOLE_USJ)
    #  USJ 起動時ホスト接続待ち（bounded・opt-in）。単一USBポート実機(CoreS3等)で
    #    リセット直後の一発起動出力を reopen-loop 採取に間に合わせる。既定=無効(高速起動)。
    #    有効化: -DA1_USJ_BOOT_WAIT=ON。headless/本番は無効のまま(遅延なし)。
    if(A1_USJ_BOOT_WAIT)
        list(APPEND A1_EXTRA_DEFS TOPPERS_S3_USJ_BOOT_WAIT)
    endif()
endif()

#  W-1/N-3 の前提確定用 opt-in 計装（非公開作業記録/20260805-w1n3-preflight/AC.md）。
#    -DA1_W1N3_PROBE=ON で有効。既定 OFF＝**golden 10 構成は 1 バイトも変わらない**
#    （AC の G-7。GATE G-1 の matrix 一致で実証する）。
#    W-1: esp_wifi_clock_init_pll() の前後でクロックレジスタを出す（blob 構成のみ）。
#    N-3: shim_tsk_prcid() が受け取った core_id の生値を出す。
#  これは計測のための計装であって修正ではない。前提が確定したら外してよい。
if(A1_W1N3_PROBE)
    list(APPEND A1_EXTRA_DEFS W1N3_PROBE)
endif()

#  LM-W-1 の A/B（2026-08-07・opt-in・既定 OFF）。
#    台帳 LM-W-1 は「回避策（esp_wifi_clock_init_pll() の再アサート）が効いている」
#    という前提で確定しているが、**回避策を外した対照を一度も取っていない**。
#    対照が無ければ「効いている」は仮説のままである。
#
#    A1_LMW1_PROBE=ON          … CCOUNT と get_tim() の二源で実クロックを測る。
#                                esp_clk_cpu_freq() は設定値を返すので落下を検出できない。
#                                A/B の**両アーム**で ON にする（測定器を揃えるため）。
#    A1_LMW1_NO_PLL_REASSERT=ON … 回避策を外す（アーム B）。S3 の wifi 構成のみ意味を持つ
#                                （LX6 は software_init_hook で昇圧済みで、この呼出しが無い）。
#  どちらも既定 OFF＝golden 10 構成は 1 バイトも変わらない。
option(A1_LMW1_PROBE "LM-W-1: measure real CPU clock via CCOUNT vs get_tim" OFF)
if(A1_LMW1_PROBE)
    list(APPEND A1_EXTRA_DEFS TOPPERS_LMW1_PROBE)
endif()

#  LM-W-1 アーム C（2026-08-11・opt-in・既定 OFF）。
#    アーム B（呼出しを丸ごと外す）は「外すと Wi-Fi が立ち上がらない」ことを示したが、
#    `esp_wifi_clock_init_pll()` は独立な 2 つの仕事——(1) CPU クロック源の切替と
#    (2) WIFI_CLK_EN（MAC クロック）有効化——をまとめて行っているため、
#    **停止の原因がどちらの欠落かを分離できていない**（p17 RESULT.md §6 が自認）。
#    アーム C は (2) だけを行う。立ち上がれば停止の原因は (2) であり、
#    「再アサートがクロック低下を防いでいる」という当初仮説は支持されない。
#    A1_LMW1_PROBE との併用を必須にはしない（アーム C の判定は「立ち上がるか」で
#    足り、実クロックの測定は独立に行えるため）。ただし併用を推奨する。
#  LM-W-1 (b)（2026-08-11・opt-in・既定 OFF・非 golden）:
#    **「稼働中にクロックが落ちる」が現在も再現するのか**を確かめる。
#    台帳 LM-W-1 の元になった観測は 2026-07-09（BT-4 調査、steering.md §8.2）の
#    **JTAG によるレジスタ直読み／CCOUNT 実測**であり、その文書自身が
#    「esp_clk_cpu_freq() のソフトウェア申告値は信用できない」と明記している。
#    ところが以後の BLE 周期ループはその**申告値だけ**を見ており、
#    p17 でも 2026-08-11 でも「低下 0 件」だったが、それは
#    **低下を検出できない計器で 0 件だった**という意味しか持たない。
#    A1_LMW1_REAL_CLK=ON        … BLE 周期ループで CCOUNT/get_tim の二源により
#                                 **実クロック**を測る（20ms 窓）。
#    A1_LMW1_NO_PERIODIC_REASSERT=ON
#                               … 周期の再アサートを外す。外さないと 1 秒ごとに
#                                 戻してしまい「再現するか」を問えない。
#                                 起動時と controller_enable 直後の再アサートは残す。
#  BL-C-2（2026-08-11）: カーネルメモリプールを意図的に使うビルドで、
#  mempool 到達性監査（cmake/a1_mempool_unreachable_audit.sh）を飛ばす。
#  既定 OFF＝**プールが有効になったら必ずビルドが止まる**。
#  止まるのは「壊れた」からではなく、BL-C-2 の潜在バグ（二重解放で freelist が
#  自己循環しカーネルロックアップ）の**前提が変わった**ことの報告である。
#  `-DA1_APP=test_dcre4` のように DEF_MPK を持つテストを建てるときは ON にする。
option(A1_ALLOW_MEMPOOL "BL-C-2: カーネルメモリプールの使用を許可し到達性監査を飛ばす" OFF)

#  BL-H-6（2026-08-11・opt-in・既定 OFF・非 golden）:
#    Wi-Fi 側の割込み発火レートを測る（動的 ISR 移行の段3＝Wi-Fi 系 L1 線の前提）。
#    BT 側は実測 31 回/秒で 3 桁の余裕があると分かったが、Wi-Fi 側は未測定である。
#    esp_shim_int_count[] は既に全線を数えているので、読み出しを足すだけ。
#    ホットパスには触れない（2 点間の差分を秒で割る）。
option(A1_BLH6_INTRATE "BL-H-6: Wi-Fi の割込み発火レートを測る（非 golden・実験用）" OFF)
if(A1_BLH6_INTRATE)
    list(APPEND A1_EXTRA_DEFS TOPPERS_BLH6_INTRATE)
endif()
#  BL-H-6: 上のレート測定を**負荷をかけた状態**で撃つための口（既定は空＝無効）。
#    アイドル時のレートだけで段3 を判断すると、最も混む局面を見落とす。
#    `wifi_sta.c` が既に持つ送信負荷試験（`WIFI_TP_RATE_KBPS` / `WIFI_TP_RATE_SECS`）を
#    ビルド時に有効化する。UDP TX なのでサーバ不在でも送信側の割込みは発生する。
set(A1_BLH6_TP_KBPS "" CACHE STRING "BL-H-6: UDP送信負荷 [kbps]（空=無効）")
set(A1_BLH6_TP_SECS "" CACHE STRING "BL-H-6: 送信負荷の秒数（空=既定）")
if(NOT A1_BLH6_TP_KBPS STREQUAL "")
    if(NOT A1_BLH6_INTRATE)
        message(FATAL_ERROR
            "A1_BLH6_TP_KBPS は A1_BLH6_INTRATE=ON と併用すること"
            "（負荷をかけても測る手段が無ければ観測にならない）。")
    endif()
    list(APPEND A1_EXTRA_DEFS WIFI_THROUGHPUT WIFI_TP_RATE_KBPS=${A1_BLH6_TP_KBPS})
    if(NOT A1_BLH6_TP_SECS STREQUAL "")
        list(APPEND A1_EXTRA_DEFS WIFI_TP_RATE_SECS=${A1_BLH6_TP_SECS})
    endif()
endif()

#  BL-H-6 段1（2026-08-11・opt-in・既定 OFF・非 golden）:
#    BT の Level-3 線（23/27）を静的 DEF_INH から動的 ISR（acre_isr）へ載せ替える。
#    段1 に 23/27 を選んだのは**実測で最も安全だから**である——線 23 の発火は
#    30-32 回/秒で、`call_isr` の追加コストを 1000 cyc と見積もっても CPU の 0.02%
#    （CPU 1% を食うには 1,600 回/秒が要る＝3 桁の余裕）。
#    Wi-Fi 系（線 0-3）のレートは未測定なので後段へ回す（A1_BLH6_INTRATE で測る）。
#    ⇒ 台帳の推奨順（L1 -> LX6 -> L3）とは**逆**。2026-08-11 ユーザー承認済み。
#    ON にすると esp_shim.cfg の DEF_INH(23/27) が ENA_DYNISR(23/27)+AID_ISR(2) に
#    替わり、esp_shim.c が起動時に acre_isr で登録する。**golden は変わる**
#    （既定 OFF なので golden 10 構成は不変）。
#  BL-H-6（2026-08-11）: L3 割込みの**入口から出口まで**を測る。
#    既存の l3ld_isr_dur_*（esp_shim.c）は shim_int_dispatch() の内側で
#    t0 を取るので、動的 ISR 化で増える call_isr のコストは計測窓の外にある。
#    実際、静的版と動的版で i23 dmax はほぼ同じ値になった（最頻値の差 33 cyc）
#    ——「コストが無い」のではなく「その計器では見えない」。
#    本 option は `_kernel_l3int_dispatch`（target_timer.c）を挟むので、
#    両方式の差が出る。A/B の**両アームで ON** にすること（計器を揃える）。
option(A1_BLH6_L3ENTRY "BL-H-6: L3割込みの入口->出口の所要を測る（非 golden・実験用）" OFF)
if(A1_BLH6_L3ENTRY)
    list(APPEND A1_EXTRA_DEFS TOPPERS_BLH6_L3ENTRY)
endif()

option(A1_BLH6_DYNISR_L3 "BL-H-6段1: BT L3線(23/27)を動的ISRへ載せ替える（既定 ON＝golden に含まれる。OFF で静的 DEF_INH へ戻る）" ON)
#  既定 ON になった（2026-08-13）ので、LX6 では **FATAL にせず黙って無視する**
#  （A1_BLH6_DYNISR_LX6 と同じ理由。opt-in だった頃は「指定したのに効かない」を
#  防ぐため FATAL にしていたが、既定 ON では全 LX6 ビルドが configure で落ちる）。
#  線23/27 は S3 の BT Level-3 配線で、`esp_shim.cfg` では LX6 ブロックの外に在る。
if(A1_BLH6_DYNISR_L3 AND A1_CHIP STREQUAL "esp32s3")
    list(APPEND A1_EXTRA_DEFS ESP_SHIM_DYNISR_L3)
endif()

#  BL-H-6 段3（2026-08-13・opt-in・既定 OFF・非 golden）:
#    Wi-Fi 系 L1 線（0-3）を動的 ISR へ載せ替える。
#    **実測に基づく可否**（非公開作業記録/20260811-blh6-dynisr/ §13）: 線 0 の発火は
#    負荷なし 29/s ／ UDP-TX 2Mbps 270/s ／ 8Mbps 754/s。追加コスト +838 cyc/回
#    なので 8Mbps でも CPU 0.4% 未満（CPU 1% の分岐点は 1,909/s＝約 20Mbps 相当で、
#    その帯域は blob の既知クラッシュ問題により運用範囲外）。
#    注意: 線 1/2/3 は測定走行で 1 度も発火しなかった（線 0 のみ）。
#    AP モード等それらを使う構成では別途確認が要る。
option(A1_BLH6_DYNISR_WIFI "BL-H-6段3: Wi-Fi系L1線(0-3)を動的ISRへ載せ替える（既定 ON＝golden に含まれる。OFF で静的 DEF_INH へ戻る）" ON)
if(A1_BLH6_DYNISR_WIFI)
    list(APPEND A1_EXTRA_DEFS ESP_SHIM_DYNISR_WIFI)
endif()

#  BL-H-6 段2（2026-08-13・opt-in・既定 OFF・非 golden）:
#    LX6 の線 5/7/8 を動的 ISR へ載せ替える。
#    **これらの線は現に使われている**（削除ではなく移行が正しい）——2026-07-15 の
#    W3 実機トレースで LX6 の BT コントローラ blob が `xt_set_interrupt_handler()` で
#    この 3 本を動的に選ぶことを確認済み。
#    **未検証**: 段1・段3 と違い**実機で確かめていない**（LX6 板が繋がっていない）。
#    発火レートも未測定。LX6 板を繋いだら、まずレートを測って分岐点 1,909 回/秒 と
#    突き合わせること。
option(A1_BLH6_DYNISR_LX6 "BL-H-6段2: LX6の線5/7/8を動的ISRへ載せ替える（既定 ON＝golden に含まれる。**実機未検証**。OFF で静的 DEF_INH へ戻る）" ON)
#  既定 ON になった（2026-08-13）ので、S3 では **FATAL にせず黙って無視する**。
#  線5/7/8 は `esp_shim.cfg` の `TOPPERS_ESP32_LX6` ブロックにしか無く
#  （S3 では線5=USART_INTNO と衝突するため元々除外）、S3 で立てても
#  cfg・C とも `defined(TOPPERS_ESP32_LX6)` で落ちるため**無害**である。
#  ⇒ opt-in だった頃は「指定したのに効かない」を防ぐため FATAL にしていたが、
#    既定 ON では**全 S3 ビルドが configure で落ちる**ことになるので改めた。
if(A1_BLH6_DYNISR_LX6 AND A1_CHIP STREQUAL "esp32")
    list(APPEND A1_EXTRA_DEFS ESP_SHIM_DYNISR_LX6)
endif()

option(A1_LMW1_REAL_CLK "LM-W-1(b): BLE周期ループで実クロックをCCOUNT実測する" OFF)
if(A1_LMW1_REAL_CLK)
    list(APPEND A1_EXTRA_DEFS BLE_SMOKE_LMW1_REAL_CLK)
endif()
#  LM-W-1(b) の **positive control**（2026-08-11・opt-in・既定は空）:
#    「実クロックを測っている」という主張は、**実際に違うクロックで走らせたとき
#    違う値を報告すること**を実演しないと検証にならない（測定器が定数を返して
#    いても「常に 159MHz」は得られてしまう）。
#    S3 の CPU クロックをビルド時に 80/160/240 から選べるので、80 で建てて
#    probe が 80 前後を報告すれば、その probe は実クロックに追従している。
#    （`A1_CPU_FREQ_MHZ` は LX6 専用なので S3 用に別途置く。）
set(A1_S3_CPU_FREQ_MHZ "" CACHE STRING
    "S3 only: TOPPERS_S3_CPU_FREQ_MHZ (80/160/240). empty=source default 160")
if(NOT A1_S3_CPU_FREQ_MHZ STREQUAL "")
    if(NOT A1_CHIP STREQUAL "esp32s3")
        message(FATAL_ERROR "A1_S3_CPU_FREQ_MHZ は A1_CHIP=esp32s3 のみ（指定=${A1_CHIP}）。")
    endif()
    if(NOT A1_S3_CPU_FREQ_MHZ MATCHES "^(80|160|240)$")
        message(FATAL_ERROR "A1_S3_CPU_FREQ_MHZ は 80/160/240 のいずれか（指定=${A1_S3_CPU_FREQ_MHZ}）。")
    endif()
    list(APPEND A1_EXTRA_DEFS TOPPERS_S3_CPU_FREQ_MHZ=${A1_S3_CPU_FREQ_MHZ})
endif()
option(A1_LMW1_NO_PERIODIC_REASSERT "LM-W-1(b): BLE周期ループのPLL再アサートを外す" OFF)
if(A1_LMW1_NO_PERIODIC_REASSERT)
    if(NOT A1_LMW1_REAL_CLK)
        message(FATAL_ERROR
            "A1_LMW1_NO_PERIODIC_REASSERT は A1_LMW1_REAL_CLK=ON と併用すること。"
            "再アサートを外しても、実クロックを測る手段が無ければ"
            "「落ちたかどうか」を観測できない（設定値を返す esp_clk_cpu_freq() は"
            "低下を検出できない）。")
    endif()
    list(APPEND A1_EXTRA_DEFS BLE_SMOKE_LMW1_NO_PERIODIC_REASSERT)
endif()

option(A1_LMW1_CLKEN_ONLY "LM-W-1 A/B arm C: CPUクロック切替だけ外し WIFI_CLK_EN は残す" OFF)
if(A1_LMW1_CLKEN_ONLY)
    if(NOT A1_CHIP STREQUAL "esp32s3")
        message(FATAL_ERROR
            "A1_LMW1_CLKEN_ONLY は A1_CHIP=esp32s3 のみ。"
            "LX6 は esp_wifi_clock_init_pll() を呼んでいない。")
    endif()
    if(A1_LMW1_NO_PLL_REASSERT)
        message(FATAL_ERROR
            "A1_LMW1_CLKEN_ONLY と A1_LMW1_NO_PLL_REASSERT は同時に指定できない"
            "（アーム B とアーム C は排他。両方立てると B が優先されて "
            "C を撃ったつもりで B を撃つ事故になる）。")
    endif()
    list(APPEND A1_EXTRA_DEFS TOPPERS_LMW1_CLKEN_ONLY)
endif()

option(A1_LMW1_NO_PLL_REASSERT "LM-W-1 A/B arm B: skip esp_wifi_clock_init_pll()" OFF)
if(A1_LMW1_NO_PLL_REASSERT)
    if(NOT A1_CHIP STREQUAL "esp32s3")
        message(FATAL_ERROR
            "A1_LMW1_NO_PLL_REASSERT は A1_CHIP=esp32s3 のみ。"
            "LX6 は esp_wifi_clock_init_pll() を呼んでおらず、外す対象が無い"
            "（esp/app/wifi_sta.c の TOPPERS_ESP32_LX6 分岐）。")
    endif()
    if(NOT A1_LMW1_PROBE)
        message(FATAL_ERROR
            "A1_LMW1_NO_PLL_REASSERT は A1_LMW1_PROBE=ON と併用すること。"
            "回避策を外しても測る手段が無ければ A/B にならない。")
    endif()
    list(APPEND A1_EXTRA_DEFS TOPPERS_LMW1_NO_PLL_REASSERT)
endif()

#  段17（2026-08-05）: blob 2 コアハングの停止位置を割る計装（opt-in・既定 OFF）。
#    -DA1_BLE_SMP_TRACE=ON で有効。`A1_EXTRA_DEFS` 経由なので **app（ble_hs_smoke.c）と
#    wifi 側 TU（periph_ctrl.c）の両方**へ届く（W1N3_PROBE と同じ経路）。
#    出力は `target_fput_log()` 直＝**logtask を経由しない**（段16 の停止位置が
#    logtask 起動の直後なので、syslog では main_task の停止と logtask の停止を
#    分離できない）。これは計測であって修正ではない。
if(A1_BLE_SMP_TRACE)
    list(APPEND A1_EXTRA_DEFS BLE_SMP_TRACE)
endif()

#  M5 専用：CPU 例外/未登録割込みの即時ダンプを有効化（TOPPERS_M5_PANIC_DUMP）。
#  arch/xtensa_gcc/common/core_kernel_impl.c の default_exc_handler /
#  default_int_handler は S3 では syslog(LOG_EMERG)+while(1) だけで、syslog は
#  logtask 経由＝while(1) 文脈では flush されない＝**例外が起きても無音**だった。
#  M5 のハング調査ではこれが致命的なので、target_fput_log 直の即時ダンプを足す。
#  golden 5 構成（smp/wifi/ble/lx6-smp/lx6-wifi）は A1_VARIANT が m5 でないので
#    このマクロが定義されず、core_kernel_impl.o は 1 バイトも変わらない。
#  M5 専用：tick（CCOMPARE0）診断計装（TOPPERS_M5_TICK_DIAG）。
#  1-13 実機で「[HB] が #7 で止まったのにタスクは動き続ける」＝**カーネル tick が
#  途中で止まった**ことが確定した。止まり方の候補は
#    (a) INTENABLE を失う（ハードマスク／_kernel_intenable_mask／vpri マスク）
#    (b) CCOMPARE0 が「過去の値」に置かれて次の一致が 2^32 サイクル（160MHz で
#        26.8 秒）先になる（target_hrt_raise_event は CCOUNT+1 を書くので構造的に
#        取りこぼす。set_hrt_event の「発生時刻を過ぎている」分岐がここへ落ちる）
#  の 2 系統で、両者は**測れば一発で分かる**。target_timer.{h,c} に読み取り専用の
#  カウンタだけを足し、m5_diag.c の [WT] 行が両方を同時に出す。
#  golden 5 構成では A1_VARIANT が m5 でないのでマクロが定義されず、
#    target_timer.o / kernel 各 .o は 1 バイトも変わらない（再ビルドで実測確認）。
#  M5 専用：UART 非依存の生存記録を .diag_noinit へ置く（TOPPERS_M5_SURV_NOINIT）。
#  1-16 実機で「タスク文脈と ISR 文脈が同時に無音になり 174 秒沈黙」した。UART という
#  単一チャネルだけでは「CPU が止まった」と「出力チャネルだけ壊れた」を区別できない。
#  m5_diag.c の生存記録をリセットを跨いで残る SRAM（esp32s3_xip_m5.ld の
#  .diag_noinit＝NOLOAD かつ start.S の BSS クリア範囲外）へ置き、次回起動時に
#  前回値を読み出せるようにする。
#  このマクロが**無い**ビルド（QEMU ハーネス＝esp32s3_devkitc.ld、SRAM plain）では
#    記録域は通常 .bss へフォールバックする（orphan section を作らない）。
#  golden 5 構成は A1_VARIANT が m5 でないので定義されず、そもそも m5_diag.c を
#    リンクしない（m5 分岐の _seam_srcs にのみ含まれる）。
if(A1_VARIANT STREQUAL "m5")
    list(APPEND A1_EXTRA_DEFS TOPPERS_M5_PANIC_DUMP TOPPERS_M5_TICK_DIAG
                              TOPPERS_M5_SURV_NOINIT)
    #  2026-08-04: 宣言をここへ移した（実体の使用箇所は下の M5Unified ソース選択）。
    #    ここで宣言する理由は、下の `if(A1_M5_WIFI)` で `M5_SHIM_AUDIO` を
    #    `A1_EXTRA_DEFS` へ足す必要があり、`A1_EXTRA_DEFS` は :1289/:1296 と
    #    :1505/:1519/:1547 で**消費済み**になるため、その前に値が確定していないと
    #    「-D が黙って効かない」（T-2 で 1 度踏んだ型）を再生産するからである。
    option(M5U_WITH_AUDIO "M5Unified の Speaker/Mic をビルドに含める（S1 positive control 用）" OFF)
    #  段3-2b（2026-08-06）: esp_shim_bt_crit_wifi.c の相互排除プローブ
    #  （opt-in・既定 OFF）。ここに置く理由は上のコメントと同じ罠——
    #  `target_compile_definitions(seam_objs PRIVATE M5_XCP_PROBE=1)` を
    #  下の方（消費側ターゲット生成の後）に置いたところ、m5_wifi_smoke.cfg の
    #  `#if defined(M5_XCP_PROBE)` を評価するのは cfg1_out（fmp3_core 側の
    #  別ターゲット）のコンパイルであり、`seam_objs` にしか届かない定義は
    #  cfg1_out には届かない＝CORE1_XCP_TASK が**黙って生成されない**という
    #  T-2 と同型の事故を実際に踏んだ（非公開作業記録/20260806-phase3-2b-...
    #  の RESULT.md に実測を記録）。`A1_EXTRA_DEFS` は `FMP3_COMPILE_DEFS`
    #  （cfg1_out を含む libfmp3/cfg 側）と消費側 seam_common の**両方**へ
    #  流れるので、ここで確定させる。
    #    A1_M5_XCP_PROBE … m5_xcore_crit_probe.c の PRC1/PRC2 プローブと、
    #                       m5_wifi_smoke.cfg の CORE1_XCP_TASK を有効にする。
    if(A1_M5_XCP_PROBE)
        list(APPEND A1_EXTRA_DEFS M5_XCP_PROBE)
    endif()
    #  段3-4c（2026-08-06・opt-in・既定 OFF）: Q1(i-b) 本題。PRC2 のアプリ
    #  タスクから esp_wifi_scan_start() を叩く。m5/app/m5_cores3_eval/
    #  m5_prc2_wifi_scan.c と m5_wifi_smoke.cfg の CORE1_WIFI_SCAN_TASK。
    #  A1_M5_XCP_PROBE と同じ理由で A1_EXTRA_DEFS 経由（seam_wifi_common・
    #  cfg1_out の両方へ届かせる）。
    if(A1_M5_PRC2_WIFI_SCAN)
        list(APPEND A1_EXTRA_DEFS M5_PRC2_WIFI_SCAN)
    endif()
    #  BL-E-3（2026-08-08・opt-in・既定 OFF）: del_tsk 回収窓プローブ。
    #  m5/app/m5_cores3_eval/m5_tsk_reap_probe.c。A1_M5_XCP_PROBE と同じ理由で
    #  A1_EXTRA_DEFS 経由（cfg1_out には無関係だが配布経路を統一しておく——
    #  本プローブは静的 cfg タスクを増やさず、esp_shim_task_create_pinned を
    #  実行時に叩くだけなので cfg1_out 側は本来不要だが、他の opt-in との
    #  一貫性のためここに置く）。
    if(A1_M5_DELTSK_PROBE)
        list(APPEND A1_EXTRA_DEFS M5_DELTSK_PROBE)
    endif()
    #  BL-E-2（2026-08-14・opt-in・既定 OFF）: 「製品構成で del_tsk が回る
    #  手段が無い」の実測。esp/shim/esp_shim.c の入口カウンタ
    #  （ESP_SHIM_DELTSK_COUNT）と m5/app/m5_cores3_eval/m5_deltsk_count.c の
    #  報告器 + positive control。BL-E-3 プローブ（A1_M5_DELTSK_PROBE）とは
    #  **別物**——あちらは 2 コアの回収窓を叩く負荷試験、こちらは
    #  「本番のワークロードで実際に何回呼ばれるか」を数えるだけの受動計装。
    if(A1_DELTSK_COUNT)
        if(NOT A1_M5_WIFI)
            message(FATAL_ERROR
                "A1_DELTSK_COUNT は m5＋Wi-Fi 合成構成（A1_M5_WIFI=ON）でのみ有効。"
                "報告器が m5_log_now（同期出力）と esp/shim 本体の双方を要求するため。"
                "対象なしで走らせると『0 回だった』が always-pass になる。")
        endif()
        list(APPEND A1_EXTRA_DEFS M5_DELTSK_COUNT ESP_SHIM_DELTSK_COUNT)
    endif()
    #  段3-4h（2026-08-06・opt-in・既定 OFF）: negative control 専用。
    #  esp_shim_bt_crit_wifi.c の TNUM_PRCID>=2 実装を、意図的に単一コア
    #  専用（mux 無視）実装へ差し替える——段3-2b の「相互排除が効いている」
    #  という主張が、そもそも壊れた実装を検出できるプローブなのかを
    #  実機で確かめる（A1_M5_XCP_PROBE と併用する）。golden には届かない
    #  （既定 OFF）。A1_EXTRA_DEFS 経由なのは他の opt-in と同じ理由
    #  （esp_shim_bt_crit_wifi.c は seam_wifi_objs/seam_wifi_common 側の
    #  普通の .c であり cfg1_out には無関係だが、配布経路を統一しておく）。
    if(A1_XCP_NC_UNSAFE_CRIT)
        list(APPEND A1_EXTRA_DEFS A1_XCP_NC_UNSAFE_CRIT)
    endif()
    #  合成構成（A1_M5_APP=wifi または factory）の印。
    #    M5_USE_ESP_SHIM … m5 の mini シムを落として esp/shim を使う（36 記号の多重定義解消）
    #    M5_WITH_WIFI    … esp/app/wifi_sta.c の main_task を wifi_sta_run() へ改名する
    #      （wifi 構成のみ呼ぶ側＝m5_cores3_eval.c があり、factory構成は代わりに
    #      esp/app/wifi_scan_run.c の wifi_scan_run() を呼ぶ。マクロの機械的効果は
    #      「関数名を替えてmain_task衝突を避ける」ことであり、呼び出す側の選択とは別）。
    #  A1_M5_APP=wifi または factory のときだけ定義＝golden 5 保護構成には 1 バイトも届かない。
    if(A1_M5_WIFI)
        list(APPEND A1_EXTRA_DEFS M5_USE_ESP_SHIM M5_WITH_WIFI)
        #  ------------------------------------------------------------------
        #  C-2-5（2026-08-04）: 合成構成の**音声プールを、使う構成にだけ持たせる**
        #  ------------------------------------------------------------------
        #  `SHIM_AUDIO_TSK1/2`（`esp/shim/esp_shim.cfg`）は従来 `M5_USE_ESP_SHIM`
        #  だけを条件に静的生成されており、**音声を 1 度も呼べない構成でも常駐**した。
        #  実測（2026-08-04・`非公開作業記録/20260804-dead-bss-reclaim/logs/m2-totals-before.txt`）:
        #    S3  : stack 4096×2 ＋ tcb 416×2 ＋ shim_audio_tsk 40 ＝ **9,064 B**
        #    LX6 : stack 4096×2 ＋ tcb 148×2 ＋ shim_audio_tsk 40 ＝ **8,528 B**
        #  を **4 preset**（s3-m5-wifi / lx6-m5-wifi / s3-m5-factory / lx6-m5-factory）が占有。
        #
        #  切り分けの条件に選んだのは `M5U_WITH_AUDIO`（`M5_AUDIO` ではない）。
        #    【なぜ】音声プールが要るのは「Speaker/Mic が**リンクされる**」ときであり、
        #    それを決めているのは `M5U_WITH_AUDIO`（下の `list(FILTER ...)`）である。
        #    `M5_AUDIO`（アプリが M5.Speaker を呼んでよい印）は T-2 で
        #    「m5 の各ターゲットへ直接付ける」形にしたばかりで、`A1_EXTRA_DEFS` には
        #    **意図的に入れていない**——そこへ戻すと T-2 が塞いだ穴の逆をやることになる。
        #    実測ではこの 2 つの ON 集合は現状一致する（`seam-s3-m5-factory` のみ）が、
        #      **依存関係として正しいのは `M5U_WITH_AUDIO` の方**である。
        #  根拠（リンク実測・`logs/m7-notify-callers.txt`）: `esp_shim_task_notify_take/give`
        #    を参照する .o は `Speaker_Class.o` / `Mic_Class.o` **だけ**で、それらが
        #    在るのは `M5U_WITH_AUDIO=ON` の構成だけ。
        #  `esp_shim_audio_names.h` との突合（C-2-1）は**この分岐の外**（下）に置いたまま
        #    ＝ 音声を積まない構成でも検査は走り続ける（弱めていない）。
        if(M5U_WITH_AUDIO)
            list(APPEND A1_EXTRA_DEFS M5_SHIM_AUDIO)
        endif()
        #  ------------------------------------------------------------------
        #  C-2-1（2026-08-03・T-5）: 音声 worker タスク名の**ビルド時突合**
        #  ------------------------------------------------------------------
        #  合成構成の `esp_shim_task_create()` は **タスク名の strcmp** で音声 worker を
        #  `TA_FPU` 専用プールへ振り分ける。名前が一致しないと blob プール
        #  （S3 では `SHIM_TA_FPU == TA_NULL`＝**FPU 無し**・`notify` 無し）へ落ちるが、
        #  従来は M5Unified 側の綴りとの突合が**ビルド時も実行時も 1 件も無かった**
        #  ＝ submodule bump で上流が名前を変えた瞬間に**黙って**壊れる（fail-open）。
        #
        #  ⇒ ここで `esp/shim/esp_shim_audio_names.h`（単一真実源）の綴りが
        #    `m5/M5Unified/src/utility/{Speaker,Mic}_Class.cpp` に**実在する**ことを確かめる。
        #  `m5/M5Unified` は無改変という不変条件は守る（読むだけ）。
        #  `CMAKE_CONFIGURE_DEPENDS` に両 .cpp と当該ヘッダを登録するので、
        #    **submodule を bump すると configure がやり直され、本検査が再実行される**。
        #  fail-closed: ファイルが無い／名前が 2 個抽出できない／一致が無い ⇒ FATAL。
        set(_audio_names_h ${CMAKE_CURRENT_SOURCE_DIR}/esp/shim/esp_shim_audio_names.h)
        set(_audio_spk_cpp ${CMAKE_CURRENT_SOURCE_DIR}/m5/M5Unified/src/utility/Speaker_Class.cpp)
        set(_audio_mic_cpp ${CMAKE_CURRENT_SOURCE_DIR}/m5/M5Unified/src/utility/Mic_Class.cpp)
        foreach(_f ${_audio_names_h} ${_audio_spk_cpp} ${_audio_mic_cpp})
            if(NOT EXISTS ${_f})
                message(FATAL_ERROR
                    "音声タスク名の突合ができない（ファイルが無い）: ${_f}\n"
                    "  検査が走らなかったことを合格にしない（C-2-1）。")
            endif()
        endforeach()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                     ${_audio_names_h} ${_audio_spk_cpp} ${_audio_mic_cpp})
        file(STRINGS ${_audio_names_h} _an_lines
             REGEX "^#define[ \t]+ESP_SHIM_AUDIO_TASK_NAME_(SPK|MIC)[ \t]+\"")
        set(_an_spk "")
        set(_an_mic "")
        foreach(_l ${_an_lines})
            if(_l MATCHES "ESP_SHIM_AUDIO_TASK_NAME_SPK[ \t]+\"([^\"]+)\"")
                set(_an_spk "${CMAKE_MATCH_1}")
            elseif(_l MATCHES "ESP_SHIM_AUDIO_TASK_NAME_MIC[ \t]+\"([^\"]+)\"")
                set(_an_mic "${CMAKE_MATCH_1}")
            endif()
        endforeach()
        if(_an_spk STREQUAL "" OR _an_mic STREQUAL "")
            message(FATAL_ERROR
                "音声タスク名を ${_audio_names_h} から抽出できなかった "
                "(SPK='${_an_spk}' MIC='${_an_mic}')\n"
                "  曖昧なまま突合しない（C-2-1）。ヘッダの書式か本抽出規則を直すこと。")
        endif()
        #  M5Unified 側の実ソースに、その綴りの文字列リテラルが在ることを確かめる。
        file(READ ${_audio_spk_cpp} _spk_src)
        file(READ ${_audio_mic_cpp} _mic_src)
        if(NOT _spk_src MATCHES "\"${_an_spk}\"")
            message(FATAL_ERROR
                "音声タスク名の不一致: esp_shim_audio_names.h は \"${_an_spk}\" だが、\n"
                "  ${_audio_spk_cpp} にその文字列が無い。\n"
                "  ⇒ 合成構成の音声 worker は TA_FPU 専用プールへ振り分けられず、\n"
                "     blob プール（S3 では TA_NULL＝FPU 無し・notify 無し）へ黙って落ちる。\n"
                "  ⇒ M5Unified は無改変のまま、ヘッダ側の綴りを上流に合わせること。")
        endif()
        if(NOT _mic_src MATCHES "\"${_an_mic}\"")
            message(FATAL_ERROR
                "音声タスク名の不一致: esp_shim_audio_names.h は \"${_an_mic}\" だが、\n"
                "  ${_audio_mic_cpp} にその文字列が無い。\n"
                "  ⇒ 合成構成の音声 worker は TA_FPU 専用プールへ振り分けられず、\n"
                "     blob プール（S3 では TA_NULL＝FPU 無し・notify 無し）へ黙って落ちる。\n"
                "  ⇒ M5Unified は無改変のまま、ヘッダ側の綴りを上流に合わせること。")
        endif()
        message(STATUS "a1: 音声タスク名の突合 OK ('${_an_spk}' / '${_an_mic}' が M5Unified に実在)")
    endif()
endif()

#  AC-B5（bt_shim S3 割込みマトリクス修正の検証・2026-07-25）用の opt-in フラグ。
#   非公開作業記録/20260724-camera-fullframe/AC-btshim.md。既定 OFF＝golden 5 構成に
#   1 バイトも影響しない（下記マクロは ble_hs_smoke.c / bt_shim.c の #ifdef 内のみ）。
#   実測で確認: OFF のとき seam-s3-ble は golden 7607b72a… のままバイト不変。
#   有効化: -DA1_BT_INTMTX_AC=ON （ble_hs_smoke が BT 初期化前後で INTMTX を読む）
#          -DA1_BT_INTMTX_AC_BUG=ON（negative control。削除した PRI_REG 書込みを
#                                    一時的に再挿入し、修正前の値を実機で再現する）
option(A1_BT_INTMTX_AC     "AC-B5: dump S3 intr-matrix regs around BT init" OFF)
option(A1_BT_INTMTX_AC_BUG "AC-B5 negative control: re-insert the removed PRI_REG write" OFF)

#  A1_M5_FAST_BOOT（2026-07-25・opt-in・既定 OFF）: m5_gfx_run() の段階1 AC(iii)
#   60 秒 liveness ループを 5 秒へ短縮する（-DM5_FAST_BOOT）。
#   カメラ表示（[CAMDRAW]）の窓は起動から約 95 秒後で、**そのうち 60 秒が本ループ**
#   だった（実測 p11b の HB 通番）。目視のたびに 60 秒待つのを避けるための開発用。
#   このビルドは**段階1 AC(iii) の合格を主張できない**（時間の長さを捨てるため）。
#     非退行の基準（[S6A] 60s 完走）を採るときは既定ビルドを使うこと。
#   既定 OFF なので golden 5 構成にも既定 m5 ビルドにも影響しない。
option(A1_M5_FAST_BOOT "dev: shorten the 60s stage-1 liveness loop to 5s" OFF)
if(A1_M5_FAST_BOOT)
    if(NOT A1_VARIANT STREQUAL "m5")
        message(FATAL_ERROR "A1_M5_FAST_BOOT は A1_VARIANT=m5 のみ（指定=${A1_VARIANT}）")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_FAST_BOOT)
endif()

#  A1_M5_CAM_PHASE_US（2026-07-25・opt-in・既定 0）: [CAMDRAW] の直前に**意味のない
#   遅延**を挟む。これは機能ではなく **positive control 専用の計装**である。
#   【なぜ要るか】`cam_capture_frame_ex()` の VSYNC 待ちは **2 回目以降の呼出しでは
#   機能しない**（CAM 停止中は lc_dma_int_raw.cam_vsync がラッチされないので spin 上限
#   まで空回りする。同関数のコメントに実測つきで既述・**あえて直していない**）。
#   ⇒ 捕捉の開始位相は「固定 spin 時間 mod VSYNC 周期」で決まる＝**無関係な
#   コードのタイミング変化で短い捕捉の位置が動く**。この仮説を実演するための knob。
#   **VSYNC 周期は実測 49.93 ms（20 fps）**。根拠は p12d（張り直し前）で
#     200 フレーム分のチャンクが **2.500 ms 間隔で連続到着**し 9,985 ms を要したこと。
#     これを **99.94 ms（＝張り直し後の「完了フレーム間隔」）と混同しないこと**。
#     後者は「VSYNC を 1 個おきに取りこぼしている」結果であって周期ではない
#     （実際に混同した例が 2026-07-25 に出ている）。
#   実測: 25000（≒半周期）で**②の 107520 が消えて 4 枚とも完全長になった**（p22）。
#     ただしこれは「タイミング依存」の証明であって、**「位相 mod 周期」か
#     「整定時間が増えただけ」かは区別できない**。区別するには **1 周期ぶん(49925)**
#     を入れる: 位相説なら baseline に戻り、整定説なら直ったまま。
#   既定 0 では `#if` で**コードが 1 命令も増えない**（sha 不変で確認する）。
set(A1_M5_CAM_PHASE_US "0" CACHE STRING
    "positive control only: insert N us of meaningless delay before [CAMDRAW]")
if(NOT A1_M5_CAM_PHASE_US STREQUAL "0")
    if(NOT A1_VARIANT STREQUAL "m5")
        message(FATAL_ERROR "A1_M5_CAM_PHASE_US は A1_VARIANT=m5 のみ（指定=${A1_VARIANT}）")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_CAM_PHASE_US=${A1_M5_CAM_PHASE_US})
endif()

#  A1_M5_CAM_SELFCHECK（2026-07-25・既定 ON）: 判定の自己検査 camgate_selfcheck。
#   OFF にできるようにしてあるのは**判定中立性の A/B のため**である。
#   実機 p25 で `camdraw` が PARTIAL→PASS へ変わり、**自己検査の 6 捕捉（0x25=0x0F の
#   書込みと実時間の消費）が原因かどうかが未確定**になった。ON/OFF の対比でしか切り分けられない。
#   既定 OFF にはしない（毎 run 走らせることが原則 4 の目的）。golden 中立（m5 のみ）。
#  A1_M5_NC_STREAM / A1_M5_NC_STRIDE（2026-07-25・opt-in・既定 OFF・golden 中立）:
#   AC-V3 / AC-V4 の **negative control 専用**。新 GATE 2 件が「壊れたら実際に落ちる」ことを
#   実演するために、既知の壊れ方を注入する（原則 1 の PC）。
#   既定 OFF なので通常ビルドには 1 命令も入らない（sha で確認する）。
#   実演の範囲は限定的である（合成入力なので実機の壊れ方は再現しない）。過大に書かないこと。
#  A1_M5_AUDIO_PROBE（2026-07-25・opt-in・既定 OFF）: 音声 API を実際に呼んで
#   **リンク要求集合を測る**ための計装。機能ではない。
#   【なぜ】M5U_WITH_AUDIO=ON でもリンクは通るが、それは音声 API を誰も呼んでいないため
#   （--gc-sections が i2s を触る経路を落とす。実測: Speaker/Mic 22 シンボル・i2s 0）。
#   ⇒ 「リンクが通る」は「音声が動く」ではない。呼び出しを作って初めて要求が見える。
option(A1_M5_AUDIO_PROBE "measure the audio link requirement set (not a feature)" OFF)
#  A1_M5_SD_PROBE（2026-07-26・opt-in・既定 OFF）: microSD の第一歩。
#   【なぜ opt-in か】GPIO35 は **LCD の D/C と SD の MISO を兼ねる**ので、
#   調停に失敗すると**表示が壊れる**（表示は非退行チェックの一部）。
#   ⇒ **明示的に有効化しない限りビルドに入らない**。
option(A1_M5_SD_PROBE "probe microSD (CMD0 only; arbitrates GPIO35 D/C vs MISO)" OFF)

#  A1_M5_WITH_CAM（2026-07-26・既定 ON）: カメラを積むか。
#   OFF にすると `m5_cam_capture.c` の代わりに `m5_cam_stub.c` をリンクし、
#   `frame_buf`(153,600)＋`cam_dma_buf`(15,360) ＝ **168,960 バイト**の DRAM が空く。
#   DRAM だけで無線と同居させたい場合に要る。2026-08-01 訂正: 「PSRAM は efuse で
#   非搭載」は誤りで、同記録が同日中に撤回済み（CoreS3 は 8MB PSRAM 搭載・
#   `非公開作業記録/20260726-cores3-wireless-psram/README.md`）。`A1_M5_CAM_FB_PSRAM=ON`
#   で `frame_buf` を PSRAM へ出せば、カメラ＋音声＋無線を DRAM を削らず同居できる
#   （実測 `非公開作業記録/20260801-audio-composite/RESULT.md`）。
#   呼び出し側（`m5_sensors.cpp` に 63 箇所）は**一切触らない**——
#     スタブが同じシグネチャを提供する。足りなければ**リンクエラー**＝fail-closed。
option(A1_M5_WITH_CAM "link the camera driver (OFF replaces it with stubs)" ON)

#  A1_M5_PSRAM（2026-07-26・opt-in・既定 OFF）: PSRAM(8MB quad)を有効化する。
#   既定 OFF の理由: PSRAM の仮想窓 0x3C000000-0x3E000000 の**中に**我々の DROM がある。
#     マッピングを誤ると**rodata が壊れて即死する**。明示的に有効化しない限り入らない。
#   事前に esp/boot/build_psram_lib_espidf_esp32s3.sh を実行して libpsram.a を作ること。
option(A1_M5_PSRAM "enable 8MB quad PSRAM (needs libpsram.a; DANGEROUS: shares DBUS window with DROM)" OFF)

#  A1_M5_SDSPI（2026-07-26・opt-in・既定 OFF）: microSD を **ESP-IDF の SPI/SD** で使う。
#   なぜ: M5GFX の `lgfx::v1::spi::readBytes` は **64 バイトで黙って切り詰め**、
#     **連続呼び出しの境界で化ける**（実測）。表示用 API はバルク転送に使えない。
#   事前に esp/boot/build_sdspi_lib_espidf_esp32s3.sh を実行して libsdspi.a を作ること。
#   既定 OFF: SPI2 は LCD が使っている。**表示を壊す可能性がある**。
#
#   2026-08-01（実測で踏んだ罠）: `-DA1_M5_SDSPI=ON` **単体だけ**（`M5U_WITH_AUDIO`も
#   `A1_M5_SD_NOLCD`も無し）で建てると、`libsdspi.a` が要求する
#   `gpio_config`/`gpio_intr_enable`/`gdma_new_ahb_channel`/`esp_clk_tree_*` 等が
#   **未定義参照でリンク失敗する**。下の `_need_i2s`（2459 行付近のコメント）が
#   説明するとおり、これらの実体は **`libi2s.a` に同梱**されており、
#   `M5U_WITH_AUDIO=ON` か `A1_M5_SD_NOLCD=ON` のどちらかを立てないと
#   `libi2s.a` がリンクへ入らない。**SD 単体で建てるときも
#   `-DM5U_WITH_AUDIO=ON` を必ず付けること**（音声を使わない run でも要る——
#   名前に反して「音声機能」ではなく「gpio/gdma/clk_tree の供給源」として要る）。
#   この罠を深掘りした記録: `非公開作業記録/20260801-sd-sdspi-link-trap/README.md`。
option(A1_M5_SDSPI "use ESP-IDF SPI master + sdmmc for microSD (needs libsdspi.a; ALSO needs -DM5U_WITH_AUDIO=ON or -DA1_M5_SD_NOLCD=ON to supply gpio/gdma/clk_tree via libi2s.a)" OFF)
if(A1_M5_SDSPI)
    list(APPEND A1_EXTRA_DEFS M5_SDSPI)
endif()

#  A1_M5_FATFS（2026-07-31・opt-in・既定 OFF）: microSD に **FAT（読み出し専用）** を載せる。
#   設計 `非公開作業記録/20260731-cores3-sd-fat/DESIGN.md`。
#   ・供給元は **esp-idf submodule の FatFs**（`components/fatfs/src/ff.c`・R0.15）。
#     第三者コードを repo に持ち込まない。
#   ・`ffconf.h` は **force-include で先回りする**（`m5/drivers/m5_ffconf.h`）。
#     `ff.h` の `#include "ffconf.h"` は引用符なので IDF 版が必ず先に見つかり、`-I` では
#     上書きできない。同じ include guard を先に定義して**あちらを空にする**。
#   ・**書き込みはリンクしない**（`FF_FS_READONLY=1`）。`disk_write` も定義しない
#     ⇒ 将来 write が混ざれば**リンクエラー**になる（沈黙しない）。
option(A1_M5_FATFS "mount FAT (read-only) on the microSD via FatFs (needs A1_M5_SDSPI)" OFF)
if(A1_M5_FATFS)
    if(NOT A1_VARIANT STREQUAL "m5")
        message(FATAL_ERROR "A1_M5_FATFS は A1_VARIANT=m5 のみ（指定=${A1_VARIANT}）")
    endif()
    if(NOT A1_M5_SDSPI)
        message(FATAL_ERROR
            "A1_M5_FATFS は A1_M5_SDSPI=ON が前提（sdmmc_card_t とセクタ読みを共有する）")
    endif()
    if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/esp-idf/components/fatfs/src/ff.c")
        message(FATAL_ERROR
            "FatFs が見つからない: esp-idf/components/fatfs/src/ff.c"
            "（git submodule update --init --recursive を忘れていないか）")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_FATFS)
endif()

#  A1_M5_FAT_WRITE（2026-07-31・opt-in・既定 OFF）: FAT へ**書き込む**。
#   AC `非公開作業記録/20260731-cores3-sd-fat/AC-write.md`。カードの中身を変える唯一の経路。
#   二段構え: (1) FF_FS_READONLY=0（FatFs の API が生える）
#              (2) `disk_write` は既定で RES_WRPRT。`m5_fat_write_arm(1)` の間だけ通す。
#   A1_M5_FAT_KEEP=ON なら試験ファイルを消さずに残す（ホストの vfat で独立検証するため）。
option(A1_M5_FAT_WRITE "allow writing to the SD via FatFs (DANGEROUS: changes the card)" OFF)
option(A1_M5_FAT_KEEP "keep the FAT write-test files (for host-side verification)" OFF)
if(A1_M5_FAT_WRITE)
    if(NOT A1_M5_FATFS)
        message(FATAL_ERROR "A1_M5_FAT_WRITE は A1_M5_FATFS=ON が前提")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_FAT_WRITE)
    if(A1_M5_FAT_KEEP)
        list(APPEND A1_EXTRA_DEFS M5_FAT_KEEP)
    endif()
elseif(A1_M5_FAT_KEEP)
    message(FATAL_ERROR "A1_M5_FAT_KEEP は A1_M5_FAT_WRITE=ON のときだけ意味を持つ")
endif()

#  A1_M5_SD_LOG（2026-07-31・opt-in・既定 OFF）: センサログを SD へ **CSV 追記**する。
#   AC `非公開作業記録/20260731-cores3-sd-fat/AC-log.md`。「アプリから使える形」の最小の 1 本。
#   書く先は /FMP3LOG.CSV の 1 本だけ。FA_OPEN_APPEND（CREATE_ALWAYS は使わない）。
option(A1_M5_SD_LOG "append a sensor CSV log to the SD (needs A1_M5_FAT_WRITE)" OFF)
if(A1_M5_SD_LOG)
    if(NOT A1_M5_FAT_WRITE)
        message(FATAL_ERROR "A1_M5_SD_LOG は A1_M5_FAT_WRITE=ON が前提（追記に書き込みが要る）")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_SD_LOG)
endif()

#  A1_M5_CAM_SAVE（2026-07-31・opt-in・既定 OFF）: カメラのフレームを SD へ 1 枚保存する。
#   AC `非公開作業記録/20260731-cores3-sd-fat/AC-camsave.md`。BMP 16bpp BI_BITFIELDS(565)。
#   変換しない（フレームのバイト列をそのまま本体に置く）＝「保存が壊れた」のか
#     「変換が壊れた」のかを分けられるようにするため。
option(A1_M5_CAM_SAVE "save one camera frame to the SD as /CAM.BMP (needs FAT_WRITE and WITH_CAM)" OFF)
if(A1_M5_CAM_SAVE)
    if(NOT A1_M5_FAT_WRITE)
        message(FATAL_ERROR "A1_M5_CAM_SAVE は A1_M5_FAT_WRITE=ON が前提")
    endif()
    if(NOT A1_M5_WITH_CAM)
        message(FATAL_ERROR "A1_M5_CAM_SAVE は A1_M5_WITH_CAM=ON が前提（フレームが無い）")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_CAM_SAVE)
endif()

#  A1_M5_CAM_REGDUMP（2026-08-01・opt-in・既定 OFF）: GC0308 のレジスタ 0x00-0xFA を
#   read-only で 251 本ダンプする。AC `非公開作業記録/20260801-stageY-regdump/AC.md`。
#   段Y の個体差（A/B）をセンサレジスタの既定値で切り分けるための一時的な診断。
#   既定 OFF ＝ golden 7 構成の値を動かさない。
option(A1_M5_CAM_REGDUMP "dump GC0308 registers 0x00-0xFA read-only (needs WITH_CAM)" OFF)
if(A1_M5_CAM_REGDUMP)
    if(NOT A1_M5_WITH_CAM)
        message(FATAL_ERROR "A1_M5_CAM_REGDUMP は A1_M5_WITH_CAM=ON が前提（センサが無い）")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_CAM_REGDUMP)
endif()

#  A1_M5_CAM_FRAMEDUMP（2026-08-04・opt-in・既定 OFF）: フレーム全体（153,600 B）を
#   USJ コンソールへ 16 進で持ち出す。AC `非公開作業記録/20260804-t4-stageY-position/AC.md`。
#   段Y の化けが「カラム固定(mod 640)」か「オフセット固定(mod 3840=GDMA 記述子)」かは
#   **行の位相**でしか判別できず、既存の計装は行 0/1/2 しか見ていない。
#   合成フレーム 1 枚（positive control）＋ colorbar 3 枚 ＋ 実景 2 枚を出す。
#   既定 OFF ＝ golden 10 構成の値を動かさない。
option(A1_M5_CAM_FRAMEDUMP "dump whole camera frames as hex over the console (needs WITH_CAM)" OFF)
if(A1_M5_CAM_FRAMEDUMP)
    if(NOT A1_M5_WITH_CAM)
        message(FATAL_ERROR "A1_M5_CAM_FRAMEDUMP は A1_M5_WITH_CAM=ON が前提（フレームが無い）")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_CAM_FRAMEDUMP)
endif()

#  A1_M5_SD_NOLCD（2026-07-27・opt-in・既定 OFF・README §26）: microSD の**原因確定**変種。
#   我々のアプリで「M5GFX/LCD パネル init を skip」しつつ SD だけ叩く。
#   ・stock ESP-IDF は同一基板・同一カードで SD を読めた（§25）＝原因は我々のポート側。
#     第一容疑＝LCD(M5GFX/LGFX) 共存（GPIO35 = LCD D/C と SD MISO の兼用）。
#   ・ON のとき `M5_SD_NOLCD` を定義し、アプリ入口（m5_cores3_eval.c）で
#     `m5_display_smoke_run()`/`m5_gfx_run()`/`m5_unified_run()`（＝実 M5GFX/M5.begin＝
#     パネル init＝GPIO35 を D/C 駆動する唯一の経路）を**丸ごと skip**し、
#     代わりに `m5_sd_nolcd_run()`（`m5/drivers/m5_sdcard_idf.c`）が **自前で SPI2 バスを張って**
#     SD だけ叩く（M5GFX を一切呼ばない＝GPIO35 を D/C として構成/駆動しない）。
#   ・AXP へ独自 write は足さない。ALDO4=3.3V はバッテリ保持前提（§26・§25 と同じ作法）。
#   ・A1_M5_SDSPI=ON が前提（自前バス→sdspi/sdmmc・計装 --wrap を共有するため）。
#   ・m5 分岐・本フラグ内に閉じる＝golden 5 構成・m5-quiet を汚さない。
option(A1_M5_SD_NOLCD "SD root-cause variant: skip M5GFX/LCD panel init, drive SD on our own SPI2 bus (needs A1_M5_SDSPI)" OFF)
if(A1_M5_SD_NOLCD)
    if(NOT A1_VARIANT STREQUAL "m5")
        message(FATAL_ERROR "A1_M5_SD_NOLCD は A1_VARIANT=m5 のみ（指定=${A1_VARIANT}）")
    endif()
    if(NOT A1_M5_SDSPI)
        message(FATAL_ERROR "A1_M5_SD_NOLCD は A1_M5_SDSPI=ON が前提（自前バス→sdspi/sdmmc・計装を共有する）")
    endif()
    #  最終レビュー Important 2（2026-08-02）: 本変種は構造的に S3 専用である。
    #  ハードコードされたGPIO（mosi=37/miso=35/sclk=36、m5_sd_nolcd_run()参照）は
    #  classic ESP32(LX6)では入力専用ピン等で成立せず、そもそも動作しえない。
    #  それだけでなく、LX6は Task 3c以降 m5_sd_idf_probe() 自身が
    #  `#if defined(TOPPERS_ESP32_LX6)` 節で無条件に spi_bus_initialize() を
    #  呼ぶため、m5_sd_nolcd_run() が自前で張ったバスへ二重初期化となり
    #  ESP_ERR_INVALID_STATE で確実に失敗する（sdbusinit=FAIL）。到達可能な
    #  組み合わせとして残すと踏み抜くだけの地雷なので、ここで塞ぐ。
    if(NOT A1_CHIP STREQUAL "esp32s3")
        message(FATAL_ERROR "A1_M5_SD_NOLCD は A1_CHIP=esp32s3 のみ（LX6ではGPIO36/37が使えず、"
            "かつm5_sd_idf_probe()の二重spi_bus_initialize()でESP_ERR_INVALID_STATEになる。指定=${A1_CHIP}）")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_SD_NOLCD)
endif()

#  A1_M5_SD_CBUS（2026-07-27・opt-in・既定 OFF・README §28）: microSD の **(a)/(b) 切り分け**変種。
#   §27 で「M5GFX/LGFX 共存が根本原因」は確定したが、(a) パネル init が GPIO35 を D/C 駆動する /
#   (b) LGFX のバス設定（pin_dc=35・spi_3wire）が不適合、の2因子が未分離。
#   本変種は NOLCD の **clean 自前バス**に、LGFX の pin_dc=GPIO_NUM_35（M5GFX.cpp:1483＝MISO と
#   D/C を GPIO35 で共有）**だけ**を静的に再現する＝GPIO35 を driven output にしてから SD を叩く。
#   パネル init（m5_gfx_run/m5_unified_run）は NOLCD 同様に一切通さない（＝(a) の動的駆動を排除）。
#   ・SD が読めなくなれば pin_dc=35 の静的バス設定単独で SD 不能＝**(b) バス設定が主因**。
#   ・SD が読めたままなら静的設定は無害＝原因は panel init の動的駆動＝**(a) パネル init**。
#   ⇒ 1回の実機 run で (a)/(b) のどちらかを反証できる（README §28 の判定表）。
#   ・A1_M5_SD_NOLCD=ON が前提（clean 自前バス＋計装を共有し、パネル init を skip 済みにする）。
#   ・A1_M5_SD_CBUS_LEVEL（0/1・既定 0=Low）: GPIO35 の駆動レベル。§12 の response=0x00 は Low と整合。
option(A1_M5_SD_CBUS "SD (a)/(b) split variant: on the NOLCD clean bus, statically emulate LGFX pin_dc=35 by driving GPIO35 as output (needs A1_M5_SD_NOLCD)" OFF)
set(A1_M5_SD_CBUS_LEVEL 0 CACHE STRING "C-bus: GPIO35 driven output level (0=Low matches sec.12 response=0x00, 1=High)")
if(A1_M5_SD_CBUS)
    if(NOT A1_M5_SD_NOLCD)
        message(FATAL_ERROR "A1_M5_SD_CBUS は A1_M5_SD_NOLCD=ON が前提（clean 自前バス＋計装を共有・パネル init skip 済み）")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_SD_CBUS M5_SD_CBUS_LEVEL=${A1_M5_SD_CBUS_LEVEL})
endif()

#  A1_M5_SD_CTRLFIX（2026-07-27・opt-in・既定 OFF・README §35）: microSD の**修正実験**。
#   [SDREGS] 2状態 diff で SD トランザクションを跨いで持続する差が SPI_CTRL に確定
#   （full-LCD=0x00000000 / NOLCD=0x00340000=Q_POL|HOLD_POL|WP_POL）。ゼロの出所は LGFX の
#   生レジスタ書き（M5GFX common.cpp:704 `writereg(SPI_CTRL_REG,0)`）。SD probe 前に
#   NOLCD 実測値 0x340000 を書き戻す 1 因子実験。full-LCD 構成（NOLCD 無し）で使う。
option(A1_M5_SD_CTRLFIX "SD fix experiment: restore SPI_CTRL(=0x340000, Q_POL=1) before SD probe (README sec.35)" OFF)
if(A1_M5_SD_CTRLFIX)
    if(NOT A1_VARIANT STREQUAL "m5")
        message(FATAL_ERROR "A1_M5_SD_CTRLFIX は A1_VARIANT=m5 のみ（指定=${A1_VARIANT}）")
    endif()
    if(NOT A1_M5_SDSPI)
        message(FATAL_ERROR "A1_M5_SD_CTRLFIX は A1_M5_SDSPI=ON が前提")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_SD_CTRLFIX)
endif()

#  A1_M5_SD_2DEV / A1_M5_SD_HDDEV / A1_M5_SD_BUSPARAMS（2026-07-27・opt-in・既定 OFF・README §32）:
#   §31 で「§29 の GPIO35 出力駆動説は実失敗ケース(out_en=0)に当てはまらない」と判明。真の差は
#   **バスの初期化主体と設定**（LGFX 所有 spi_3wire バス＋SD 2台目 vs 自前 clean 全二重バス単独）。
#   NOLCD の clean ベース（§27 で読める）に LGFX の差分を **1因子ずつ**足して壊れる因子を特定する。
#     ・A1_M5_SD_2DEV     : clean バスにダミー device #1（全二重無害）を足し SD を2台目に。因子＝「SD が2台目」。
#     ・A1_M5_SD_HDDEV    : ダミー #1 を LGFX と同一（3WIRE|HALFDUPLEX）に。因子（対 2DEV）＝「同居 device が half-duplex/3線」。
#     ・A1_M5_SD_BUSPARAMS: clean バス init を LGFX 値へ（max_transfer_sz=1 / flags=MASTER / dma_chan=1）。因子＝「bus init パラメタ」。
#   ・いずれも A1_M5_SD_NOLCD=ON が前提（clean 自前バス＋計装＋パネル init skip を共有）。
#   ・1変種で1因子。{CBUS,2DEV,HDDEV,BUSPARAMS} は相互排他（同時指定は FATAL）＝混ぜると切り分け不能。
option(A1_M5_SD_2DEV "SD topology variant: add a benign full-duplex dummy device #1 so SD becomes the 2nd device (needs A1_M5_SD_NOLCD)" OFF)
option(A1_M5_SD_HDDEV "SD topology variant: dummy device #1 = SPI_DEVICE_3WIRE|HALFDUPLEX (LGFX LCD device) + SD 2nd (needs A1_M5_SD_NOLCD)" OFF)
option(A1_M5_SD_BUSPARAMS "SD bus-param variant: clean bus init uses LGFX values (max_transfer_sz=1/flags=MASTER/dma_chan=1) (needs A1_M5_SD_NOLCD)" OFF)
if(A1_M5_SD_2DEV OR A1_M5_SD_HDDEV OR A1_M5_SD_BUSPARAMS)
    if(NOT A1_M5_SD_NOLCD)
        message(FATAL_ERROR "A1_M5_SD_2DEV/HDDEV/BUSPARAMS は A1_M5_SD_NOLCD=ON が前提（clean 自前バス＋計装を共有）")
    endif()
    #  相互排他（CBUS 含め、SD 変種は1回の run で1因子だけ）
    set(_sd_variant_count 0)
    foreach(_v A1_M5_SD_CBUS A1_M5_SD_2DEV A1_M5_SD_HDDEV A1_M5_SD_BUSPARAMS)
        if(${_v})
            math(EXPR _sd_variant_count "${_sd_variant_count}+1")
        endif()
    endforeach()
    if(_sd_variant_count GREATER 1)
        message(FATAL_ERROR "SD 変種 {CBUS,2DEV,HDDEV,BUSPARAMS} は相互排他（1変種で1因子）。指定数=${_sd_variant_count}")
    endif()
endif()
if(A1_M5_SD_2DEV)
    list(APPEND A1_EXTRA_DEFS M5_SD_2DEV)
endif()
if(A1_M5_SD_HDDEV)
    list(APPEND A1_EXTRA_DEFS M5_SD_HDDEV)
endif()
if(A1_M5_SD_BUSPARAMS)
    list(APPEND A1_EXTRA_DEFS M5_SD_BUSPARAMS)
endif()
if(A1_M5_PSRAM)
    #  arch-1 ガード（2026-07-27）: variant 不適合なら即 FATAL。
    #   【なぜ】A1_EXTRA_DEFS は FMP3_COMPILE_DEFS（libfmp3/cfg）と消費側 seam_common の
    #   **両方**へ流れる＝全 .o に -D が入る。m5 以外で ON にすると golden 5 構成が黙って
    #   別物になる。しかも CMake キャッシュ変数なので、一度指定した build dir は
    #   **以後 引数なしで再 configure しても ON のまま残る**（＝後日の golden 照合が静かに壊れる）。
    if(NOT A1_VARIANT STREQUAL "m5")
        message(FATAL_ERROR
            "A1_M5_PSRAM は A1_VARIANT=m5 のみ（指定=${A1_VARIANT}）。"
            "M5_PSRAM を参照する TU は m5/shim/m5_psram.c と "
            "m5/app/m5_cores3_eval/m5_sensors.cpp だけで、どちらも m5 バリアントでしかリンクしない。"
            "他 variant で ON にすると全 .o へ -D が入って golden が汚れ、キャッシュに残留する。")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_PSRAM)
endif()

#  A1_M5_PSE_NC（2026-07-28・part5j・opt-in・既定 OFF）: `psearly` の **negative control**。
#   【なぜ要るか】`psearly`（`.diag_noinit` の記録が boot 内で不可侵だったか）の判定が
#   **always-pass でない**ことを、実機で 1 回の焼きで実演するため。ON にすると
#   `m5_psram_early_init()` が END を刻んだ**後**に `seq` を 1 だけ進める
#   （1 因子。段もマジックも他の VERDICT も変えない）。
#   ⇒ 判定が生きていれば `psearly=FAIL_SEQ_MISMATCH` になる。PASS のままなら判定器が壊れている。
#   既定 OFF ＝ golden 6 構成にも通常の PSRAM ビルドにも 1 バイトも届かない。
#   `A1_M5_PSRAM=ON` が前提（計装本体が `M5_PSRAM` ガードの内側にあるため）。
option(A1_M5_PSE_NC "part5j negative control: bump the .diag_noinit seq after END so psearly must FAIL (needs A1_M5_PSRAM)" OFF)
if(A1_M5_PSE_NC)
    if(NOT A1_M5_PSRAM)
        message(FATAL_ERROR
            "A1_M5_PSE_NC は A1_M5_PSRAM=ON が前提（計装本体が M5_PSRAM ガードの内側にある）。"
            "NC 単独では 1 行も入らないので、指定した意図（判定の反証）が達成できない。")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_PSE_NC)
endif()

#  A1_M5_CAM_FB_PSRAM（2026-07-28・段Y・opt-in・既定 OFF）: `frame_buf`(153,600) を
#   **PSRAM へ置く**。`cam_dma_buf` は内蔵 DRAM に残す（未知2＝GDMA ext-mem を持ち込まない）。
#   【なぜ要るか — リンカ実測】合成構成でカメラを ON にすると
#     region `DRAM' overflowed by 124232 bytes
#   `frame_buf` だけ PSRAM へ出せば **29,368 B の余裕**で収まる（153,600 − 124,232）。
#   `A1_M5_PSRAM=ON`（窓が要る）と `A1_M5_WITH_CAM=ON`（frame_buf が在る）が前提。
#   判定表: 非公開作業記録/20260728-cores3-wireless/AC-stage2.md §10
option(A1_M5_CAM_FB_PSRAM "stage Y: place frame_buf in PSRAM (needs A1_M5_PSRAM + A1_M5_WITH_CAM)" OFF)
#  A1_M5_CAM_FB_NOWB（negative control・既定 OFF）: getter の writeback を**わざと外す**。
#   `psfbwb` が FAIL に転びること＝判定が always-pass でないことの実演。
#   診断専用。**板に残してはならない**（残すと表示が常に壊れる）。別 build dir で作ること。
option(A1_M5_CAM_FB_NOWB "NC: drop the writeback in m5_cam_frame_buf (psfbwb must FAIL)" OFF)
if(A1_M5_CAM_FB_NOWB)
    if(NOT A1_M5_CAM_FB_PSRAM)
        message(FATAL_ERROR "A1_M5_CAM_FB_NOWB は A1_M5_CAM_FB_PSRAM=ON が前提（外す対象が無い）")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_CAM_FB_NOWB)
    message(STATUS "A1: NC — frame_buf の writeback を外した（psfbwb は FAIL するはず）")
endif()
if(A1_M5_CAM_FB_PSRAM)
    if(NOT A1_M5_PSRAM)
        message(FATAL_ERROR "A1_M5_CAM_FB_PSRAM は A1_M5_PSRAM=ON が前提（PSRAM の窓が要る）")
    endif()
    if(NOT A1_M5_WITH_CAM)
        message(FATAL_ERROR
            "A1_M5_CAM_FB_PSRAM は A1_M5_WITH_CAM=ON が前提。"
            "カメラ無しでは frame_buf がそもそもリンクされない（stub 差し替え）ので効果が無い。")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_CAM_FB_PSRAM)
    message(STATUS "A1: 段Y frame_buf を PSRAM へ（cam_dma_buf は内蔵 DRAM のまま）")
endif()

if(A1_M5_WITH_CAM)
    set(A1_M5_CAM_SRC ${CMAKE_CURRENT_LIST_DIR}/m5/drivers/m5_cam_capture.c)
else()
    set(A1_M5_CAM_SRC ${CMAKE_CURRENT_LIST_DIR}/m5/drivers/m5_cam_stub.c)
    #  M5_CAM_STUB（2026-07-27）: 呼び出し側（m5_sensors.cpp）がカメラ段を丸ごと skip する
    #   ための判別子。【なぜ要るか】スタブの m5_cam_frame_buf() は NULL を返すが、
    #   m5_cam_draw_frames() は buf[0..3] を無ガードで読む＝実機で LoadProhibited
    #   （EXCCAUSE=0x1c、m5_sensors.cpp:1692）。ON 側はこの define が付かない
    #   ＝プリプロセス出力が不変＝app バイナリはバイト不変（実測で確認済み）。
    list(APPEND A1_EXTRA_DEFS M5_CAM_STUB)
    message(STATUS "A1: カメラ非搭載構成（m5_cam_stub.c）。frame_buf/cam_dma_buf の 168,960 B が空く")
endif()

#  A1_SHIM_HEAP_SIZE（2026-07-26）: Wi-Fi/BLE 側シムのヒープ `heap_area` の大きさ。
#   【なぜ要るか】CoreS3 で無線を動かすには DRAM が **252,839 バイト足りない**
#   （`非公開作業記録/20260726-cores3-wireless-psram/README.md`）。`heap_area` は
#   126,976 バイトで**削り代の 1 つ**である。
#   2026-08-01 訂正: 直前の版は「PSRAM は非搭載と efuse で確定した」と書いていたが、
#   これは**同じ記録が同日中（2026-07-26）に撤回した誤り**——公式仕様どおり
#   **CoreS3 は 8MB PSRAM（Quad モード）を搭載している**
#   （`非公開作業記録/20260726-cores3-wireless-psram/README.md` 末尾の訂正節）。
#   PSRAM 経由（`A1_M5_PSRAM`＋`A1_M5_CAM_FB_PSRAM` 等）も選べる。本 heap 削減は
#   PSRAM を使わない場合の道であり、「削る以外に道が無い」わけではない。
#   既定は空（＝`esp_shim_cfg.h` の 124KB のまま）＝**golden 5 構成をバイト単位で変えない**。
#  A1_SHIM_HEAP_STATS（2026-07-28・段階1(a)・opt-in・既定 OFF）:
#   `heap_area` の高水位を**外から読める**ようにする（esp/shim/esp_shim.c の
#   esp_shim_heap_total() / esp_shim_heap_peak_used()）。
#   【なぜ要るか】記録（非公開作業記録/20260726-cores3-wireless-psram §8 限界 2）は
#     「読み出し口を -DESP_SHIM_HEAP_STATS で足した（既定 OFF）」としていたが、
#     **CMake 側の配線が無く、指定する手段が無かった**（実測）。しかも
#     **その 2 関数を呼ぶ場所がどこにも無かった**＝値は誰にも見えなかった。
#     ⇒ ここで配線し、合成構成（段階1(a)）が Wi-Fi 起動後に 1 回だけ出す。
#   これが段階1(a) の**主目的**である（80KiB で足りるかを初めて測る）。
#   既定 OFF なので golden 6 構成には 1 バイトも届かない。
option(A1_SHIM_HEAP_STATS "expose esp_shim heap high-water (needed by stage-1 AC A-7)" OFF)
if(A1_SHIM_HEAP_STATS)
    if(NOT (A1_VARIANT STREQUAL "wifi" OR A1_VARIANT STREQUAL "ble" OR A1_M5_WIFI))
        message(FATAL_ERROR
            "A1_SHIM_HEAP_STATS は A1_VARIANT=wifi/ble か A1_M5_APP=wifi のみ（指定=${A1_VARIANT}）。"
            "ESP_SHIM_HEAP_STATS を読むのは esp/shim/esp_shim.c だけで、"
            "他構成では効果が無いまま全 .o へ -D が入って golden が汚れ、キャッシュに残留する。")
    endif()
    list(APPEND A1_EXTRA_DEFS ESP_SHIM_HEAP_STATS)
endif()

#  BL-E-1（2026-08-07・opt-in・既定 OFF）: シムヒープ高水位を**アプリから印字する**。
#    A1_SHIM_HEAP_STATS は「読み出し口を持つ」だけで、印字はしない。
#    この 2 つを分けている理由は実測にある——`seam-s3-m5-wifi` と `seam-lx6-m5-wifi` は
#      既に `A1_SHIM_HEAP_STATS=ON` を持っており（CMakePresets）、印字を
#      `ESP_SHIM_HEAP_STATS` だけで囲むと**この 2 構成の golden が動く**
#      （実測: 変更前後で app_xip.bin が 80 バイト増えた）。
#    ⇒ 印字は別ゲートにして、既存 preset には 1 バイトも届かないようにする。
option(A1_APP_HEAP_REPORT "BL-E-1: print shim heap high-water from the app" OFF)
if(A1_APP_HEAP_REPORT)
    if(NOT A1_SHIM_HEAP_STATS)
        message(FATAL_ERROR
            "A1_APP_HEAP_REPORT は A1_SHIM_HEAP_STATS=ON と併用すること。"
            "読み出し口（esp_shim_heap_peak_used）が無ければ印字する値が無い。")
    endif()
    list(APPEND A1_EXTRA_DEFS TOPPERS_APP_HEAP_REPORT)
endif()

set(A1_SHIM_HEAP_SIZE "" CACHE STRING "override ESP_SHIM_HEAP_SIZE (bytes); empty = keep 124KB")
if(NOT A1_SHIM_HEAP_SIZE STREQUAL "")
    #  arch-1 ガード（2026-07-27。2026-07-29 C-3 でコメントを実測に合わせて訂正）:
    #   ESP_SHIM_HEAP_SIZE を読むのは esp/shim/esp_shim.c と esp/shim/esp_shim_cfg.h だけ。
    #   esp_shim.c をリンクするのは **wifi / ble / m5+A1_M5_APP=wifi（合成）の 4 構成**
    #   （実測 2026-07-29: build.ninja に esp/shim/esp_shim.c が現れるのは
    #    s3-wifi / s3-ble / lx6-wifi / s3-m5+A1_M5_APP=wifi。素の m5・smp では 0 件）。
    #   旧コメントは合成構成が生まれる前の「wifi/ble のみ・3 構成」のままだった
    #   （ガードの条件式には A1_M5_WIFI が既に入っており、誤っていたのはコメントだけ）。
    #   smp/素の m5 で指定しても効果は無いのに全 .o へ -D が入り golden を汚す（キャッシュ残留つき）。
    if(NOT (A1_VARIANT STREQUAL "wifi" OR A1_VARIANT STREQUAL "ble" OR A1_M5_WIFI))
        message(FATAL_ERROR
            "A1_SHIM_HEAP_SIZE は A1_VARIANT=wifi/ble か A1_M5_APP=wifi のみ（指定=${A1_VARIANT}, 値=${A1_SHIM_HEAP_SIZE}）。"
            "ESP_SHIM_HEAP_SIZE を参照する esp/shim/esp_shim.c は wifi/ble と合成構成でしかリンクされない。"
            "他 variant で指定すると効果が無いまま全 .o へ -D が入り golden が汚れ、キャッシュに残留する。"
            "解除するには -UA1_SHIM_HEAP_SIZE か -DA1_SHIM_HEAP_SIZE= を指定すること。")
    endif()
    list(APPEND A1_EXTRA_DEFS ESP_SHIM_HEAP_SIZE=${A1_SHIM_HEAP_SIZE})
    message(STATUS "A1: ESP_SHIM_HEAP_SIZE=${A1_SHIM_HEAP_SIZE} を指定（golden とは別物になる）")
endif()
if(A1_M5_SD_PROBE)
    #  arch-1 ガード（2026-07-27）: M5_SD_PROBE を読むのは m5/drivers/m5_sdcard.cpp と
    #   m5/app/m5_cores3_eval/m5_sensors.cpp だけ（どちらも m5 バリアント限定・実測）。
    if(NOT A1_VARIANT STREQUAL "m5")
        message(FATAL_ERROR
            "A1_M5_SD_PROBE は A1_VARIANT=m5 のみ（指定=${A1_VARIANT}）。"
            "他 variant で ON にすると効果が無いまま全 .o へ -D が入って golden が汚れ、"
            "CMake キャッシュに残留して以後の golden 照合を黙って壊す。")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_SD_PROBE)
endif()
if(A1_M5_AUDIO_PROBE)
    #  arch-1 ガード（2026-07-27）: M5_AUDIO_PROBE を読むのは
    #   m5/app/m5_cores3_eval/m5_sensors.cpp だけ（m5 バリアント限定・実測）。
    if(NOT A1_VARIANT STREQUAL "m5")
        message(FATAL_ERROR
            "A1_M5_AUDIO_PROBE は A1_VARIANT=m5 のみ（指定=${A1_VARIANT}）。"
            "他 variant で ON にすると効果が無いまま全 .o へ -D が入って golden が汚れ、"
            "CMake キャッシュに残留して以後の golden 照合を黙って壊す。")
    endif()
    #  C-2（2026-07-29 統合レビュー・2026-08-01 解除・台帳5）:
    #   合成構成（A1_M5_APP=wifi）との同時指定を塞いでいた FATAL_ERROR。
    #
    #  【何が起きていたか】合成構成では `M5_USE_ESP_SHIM` が立ち、`esp_shim_task_create()` の
    #   実体が m5 のミニシム（`m5/shim/m5_kernel_shim.c:404-478`）から
    #   `esp/shim/esp_shim.c` へ**入れ替わる**。従来の `esp_shim.c` 側実装は BT/WiFi blob
    #   専用に設計されており、`name` 引数を一切見ずに全生成タスクを blob と同じ
    #   `SHIM_TSK1..8`（`SHIM_TA_FPU` ＝ **S3 では TA_NULL**・`ESP_SHIM_WIFI_TASK_PRI`）へ
    #   落としていた。音声 worker がそこへ紛れ込むと **FPU 無し・blob 同格優先度**で
    #   生成される——音声は浮動小数点を使うので**コンテキストスイッチで FPU 状態が
    #   壊れる経路**だった。
    #
    #  【対処（2026-08-01）】`esp_shim_task_create()` に**名前ベースの分岐**を追加した
    #   （`非公開作業記録/20260801-audio-composite/DESIGN.md`）。`"spk_task"`/`"mic_task"` は
    #   専用プール `SHIM_AUDIO_TSK1/2`（`esp_shim.cfg`・`TA_FPU` 固定・優先度 9＝
    #   `MAIN_PRIORITY-1` と値を一致・スタック 4096＝素の m5 側と同じ）へ振り分け、
    #   blob プールへは一切触れさせない。枯渇時はフォールバックせず fail-closed で
    #   失敗を返す（素の m5 側 `m5_kernel_shim.c` と同じ方針）。
    #   新設コードはすべて `#ifdef M5_USE_ESP_SHIM` で囲んであり、wifi/ble/lx6-wifi の
    #   3 構成では**このマクロが定義されず構造的に 1 バイトも変わらない**
    #   （golden 実測で確認済み）。
    #
    #  **このコミットの範囲外**（次段）: `ulTaskNotifyTake`/`xTaskNotifyGive`
    #   （`esp_shim.c` の `ESP_SHIM_TASK_NOTIFY` は golden 汚染のため既定 OFF のまま・
    #   別の既知の課題）。実機での音出し確認も別増分。
    list(APPEND A1_EXTRA_DEFS M5_AUDIO_PROBE)
endif()

#  Arduino T1（2026-08-13・opt-in・既定 OFF・非 golden）:
#    「顔は Arduino 純正・胴体は既存資産」のファサード第 1 段
#    （Serial TX / delay / millis / micros。段階表と配置決定は
#     非公開作業記録/20260805-arduino-p4-scope/DECISION.md、合格条件は
#     非公開作業記録/20260813-arduino-t1/AC.md）。
#    m5 バリアントに同居させる理由: enable_language(CXX) と C++ ランタイム
#    （cxx_runtime.cpp の init_array 走査）は m5 系にしか無い。preset は増やさない。
#    ソースの追加は後方（_m5uni_cpp の組み立て）で行うが、**-D はここで供給する**
#    ——A1_EXTRA_DEFS は下方で消費されるため、後方で APPEND しても届かない
#    （「実装した ＝ 届いている」ではない。本ファイル 3381 行付近の注記と同じ罠）。
option(A1_ARDUINO_T1 "Arduino T1 ファサード（Serial TX/delay/millis/micros）を含める（非 golden）" OFF)
option(A1_ARDUINO_T1_PROBE "Arduino T1 probe（実機 VERDICT。eval アプリに挿す）" OFF)
if(A1_ARDUINO_T1_PROBE AND NOT A1_ARDUINO_T1)
    message(FATAL_ERROR
        "A1_ARDUINO_T1_PROBE は A1_ARDUINO_T1=ON と併用すること"
        "（probe はファサードそのものを測る。対象なしで判定だけ出すと always-pass になる）。")
endif()
if(A1_ARDUINO_T1_PROBE)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_T1_PROBE)
endif()
#  Arduino T1.5（A-5・2026-08-14）: Serial RX。読み口は **FMP3 のシリアル
#  ドライバの受信バッファ**（USJ/UART の FIFO 直読みではない——FIFO は
#  コンソールの受信割込みが所有しており、直読みすると取り合いになる。
#  選定の根拠は 非公開作業記録/20260814-arduino-t15-serial-rx/AC.md §1）。
#  T1 の Serial（顔）に生やすので A1_ARDUINO_T1 必須。cfg 変更なし。
option(A1_ARDUINO_T15 "Arduino T1.5 ファサード（Serial RX: available/read/readBytes）（非 golden）" OFF)
option(A1_ARDUINO_T15_PROBE "Arduino T1.5 probe（実機 VERDICT。ホストからの注入が要る）" OFF)
if(A1_ARDUINO_T15 AND NOT A1_ARDUINO_T1)
    message(FATAL_ERROR "A1_ARDUINO_T15 は A1_ARDUINO_T1=ON と併用すること（Serial の顔に生やす）。")
endif()
if(A1_ARDUINO_T15_PROBE AND NOT A1_ARDUINO_T15)
    message(FATAL_ERROR
        "A1_ARDUINO_T15_PROBE は A1_ARDUINO_T15=ON と併用すること（対象なしの判定は always-pass）。")
endif()
if(A1_ARDUINO_T15)
    #  ARDUINO_T15_SERIAL_RX: HardwareSerial の available/read を実体へ繋ぐ。
    #  未定義なら T1 の「常に空」スタブのまま（T1 単独ビルドのバイト列不変）。
    list(APPEND A1_EXTRA_DEFS ARDUINO_T15_SERIAL_RX)
endif()
if(A1_ARDUINO_T15_PROBE)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_T15_PROBE)
endif()
#  Arduino T2（GPIO）。T1 と同じ規約: 既定 OFF・-D はここ（消費点より前）で供給。
#  T2 は T1 に依存する（Arduino.h/delay を使う）ので単独指定は FATAL。
option(A1_ARDUINO_T2 "Arduino T2 ファサード（pinMode/digitalWrite/digitalRead）を含める（非 golden）" OFF)
option(A1_ARDUINO_T2_PROBE "Arduino T2 probe（実機 VERDICT）" OFF)
if(A1_ARDUINO_T2 AND NOT A1_ARDUINO_T1)
    message(FATAL_ERROR "A1_ARDUINO_T2 は A1_ARDUINO_T1=ON と併用すること（Arduino.h/delay に依存）。")
endif()
if(A1_ARDUINO_T2_PROBE AND NOT A1_ARDUINO_T2)
    message(FATAL_ERROR
        "A1_ARDUINO_T2_PROBE は A1_ARDUINO_T2=ON と併用すること（対象なしの判定は always-pass）。")
endif()
if(A1_ARDUINO_T2_PROBE)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_T2_PROBE)
endif()
#  Arduino T3（attachInterrupt）。2026-08-14 に LX6 対応を追加した。
#  CPU 線はチップで違う（S3=18 / LX6=17。どちらも EXTERN_LEVEL・レベル1 で、
#  「相手のチップがコンソールに使っている方」が空いている）。選定表の正本は
#  非公開作業記録/20260814-arduino-t3-lx6/AC.md §1。
#  cfg 側の宣言は M5_ARDUINO_T3 ガード内にあり、それを持つのは
#    m5_cores3_eval.cfg（A1_M5_APP=eval・S3 のみ）と
#    m5_wifi_smoke.cfg （A1_M5_APP=wifi・S3/LX6 両方）
#  の 2 つだけなので、それ以外の app では FATAL で弾く（無いまま ON にすると
#  acre_isr が E_OBJ を返す＝実行時まで分からない）。
option(A1_ARDUINO_T3 "Arduino T3 ファサード（attachInterrupt/detachInterrupt）を含める（非 golden）" OFF)
option(A1_ARDUINO_T3_PROBE "Arduino T3 probe（実機 VERDICT）" OFF)
if(A1_ARDUINO_T3 AND NOT A1_ARDUINO_T2)
    message(FATAL_ERROR "A1_ARDUINO_T3 は A1_ARDUINO_T2=ON と併用すること（pinMode/digitalWrite に依存）。")
endif()
if(A1_ARDUINO_T3 AND NOT (A1_CHIP STREQUAL "esp32s3" OR A1_CHIP STREQUAL "esp32"))
    message(FATAL_ERROR
        "A1_ARDUINO_T3 は A1_CHIP=esp32s3 か esp32（LX6）のみ（指定=${A1_CHIP}）。"
        "CPU 線の選定が要る＝非公開作業記録/20260814-arduino-t3-lx6/AC.md §1。")
endif()
#  cfg の M5_ARDUINO_T3 ブロックを持つ app に限る（無いまま ON にすると
#  ビルドは通り、実行時に acre_isr が E_OBJ を返す＝失敗が遅い）。
#  LX6 の eval app は cfg の割込み節が丸ごと #ifndef TOPPERS_ESP32_LX6 の
#  内側にあり T3 ブロックが生えないので、LX6 は wifi app のみ。
if(A1_ARDUINO_T3 AND A1_CHIP STREQUAL "esp32s3"
        AND NOT (A1_M5_APP STREQUAL "eval" OR A1_M5_APP STREQUAL "wifi"))
    message(FATAL_ERROR
        "A1_ARDUINO_T3 は A1_M5_APP=eval か wifi のみ（指定=${A1_M5_APP}）。"
        "他の app の cfg には M5_ARDUINO_T3 の CFG_INT/ENA_DYNISR/AID_ISR が無い。")
endif()
if(A1_ARDUINO_T3 AND A1_CHIP STREQUAL "esp32" AND NOT A1_M5_APP STREQUAL "wifi")
    message(FATAL_ERROR
        "A1_ARDUINO_T3 は LX6 では A1_M5_APP=wifi のみ（指定=${A1_M5_APP}）。"
        "m5_cores3_eval.cfg の割込み節は #ifndef TOPPERS_ESP32_LX6 の内側にある。")
endif()
if(A1_ARDUINO_T3_PROBE AND NOT A1_ARDUINO_T3)
    message(FATAL_ERROR
        "A1_ARDUINO_T3_PROBE は A1_ARDUINO_T3=ON と併用すること（対象なしの判定は always-pass）。")
endif()
if(A1_ARDUINO_T3)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_T3)
endif()
if(A1_ARDUINO_T3_PROBE)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_T3_PROBE)
endif()
#  Arduino T4（Wire/SPI）。cfg 変更なし（割込み不使用）・T1〜T3 と独立。
#  胴体は m5::I2C_Class と lgfx spi 名前空間（非公開作業記録/20260813-arduino-t4/AC.md）。
option(A1_ARDUINO_T4 "Arduino T4 ファサード（Wire/SPI）を含める（非 golden）" OFF)
option(A1_ARDUINO_T4_PROBE "Arduino T4 probe（実機 VERDICT）" OFF)
if(A1_ARDUINO_T4_PROBE AND NOT A1_ARDUINO_T4)
    message(FATAL_ERROR
        "A1_ARDUINO_T4_PROBE は A1_ARDUINO_T4=ON と併用すること（対象なしの判定は always-pass）。")
endif()
if(A1_ARDUINO_T4)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_T4)
endif()
if(A1_ARDUINO_T4_PROBE)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_T4_PROBE)
endif()
option(A1_ARDUINO_T4_DIAG "Arduino T4 SPI 切り分け計装（probe 内・要 T4_PROBE）" OFF)
if(A1_ARDUINO_T4_DIAG AND NOT A1_ARDUINO_T4_PROBE)
    message(FATAL_ERROR "A1_ARDUINO_T4_DIAG は A1_ARDUINO_T4_PROBE=ON と併用すること。")
endif()
if(A1_ARDUINO_T4_DIAG)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_T4_DIAG)
endif()
#  Arduino LX6 実機実測の切り分け計装（2026-08-13・opt-in・既定 OFF・非 golden）。
#  正本 非公開作業記録/20260813-arduino-lx6/AC.md §6 と §7。
#  中身は 2 つ: (a) T2 probe のプル掃引（IO_MUX 読み戻しつき。B-3 FAIL の
#  「設定できていない」か「外部が保持している」かの判別）、(b) T4 probe の
#  I2C 段階トレース（micros() 差分。どの呼出しで時間を食い、どこで止まるか）。
#  どちらも T1（micros/delay）と T2（pinMode/digitalRead）の顔を使うので
#  T1/T2/T4 の probe 3 つが揃っていることを要求する（対象なしの計装は無意味）。
option(A1_ARDUINO_LX6_DIAG "Arduino LX6 実測の切り分け計装（probe 内・要 T1/T2/T4 PROBE）" OFF)
if(A1_ARDUINO_LX6_DIAG AND NOT (A1_ARDUINO_T1_PROBE AND A1_ARDUINO_T2_PROBE AND A1_ARDUINO_T4_PROBE))
    message(FATAL_ERROR
        "A1_ARDUINO_LX6_DIAG は A1_ARDUINO_T1_PROBE/T2_PROBE/T4_PROBE をすべて ON にすること。")
endif()
if(A1_ARDUINO_LX6_DIAG)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_LX6_DIAG)
endif()
#  LX6 の ROM データ域（0x3FFE0000〜）と .bss の重なりを観測する計装
#  （2026-08-13・opt-in・既定 OFF・非 golden。正本 非公開作業記録/20260813-lx6-i2c-hang/）。
#  周期ハンドラ（1s）が ROM の g_ticks_per_us_pro（0x3ffe01e0）を読み出す。
#  FIXUP は positive control（毎秒 160 へ戻す）で、修正ではなく実験装置である
#  （本物の修正は fmp3/target/esp32_devkitc_gcc/target_kernel_impl.c の
#   ets_delay_us 自前実装＝ROM のこの語に依存するのをやめたこと。FIXUP は
#   「語の値だけが原因である」ことを実演するために残してある）。
#  LX6: U0TXD 複製（Port C）が別レジスタを撃っていることを観測する計装
#  （2026-08-14・opt-in・既定 OFF・非 golden。正本 非公開作業記録/20260814-m5route-lx6-fix/AC.md §3）。
#  main_task の 2 点（P1=m5_route_u0txd_portc 直後／P2=表示 init 後）で
#  LX6 の**本当の**番地の GPIO_ENABLE・FUNC17/18/26/27_OUT_SEL・IO_MUX(GPIO16/4) を読む。
#  修正の前後で同じ計装を走らせて対照する（AC の negative control）。
option(A1_LX6_U0TXD_DIAG "LX6: U0TXD 複製の誤爆先レジスタを P1/P2 で読み出す" OFF)
if(A1_LX6_U0TXD_DIAG AND NOT A1_CHIP STREQUAL "esp32")
    message(FATAL_ERROR "A1_LX6_U0TXD_DIAG は A1_CHIP=esp32（LX6）のみ（指定=${A1_CHIP}）。")
endif()
if(A1_LX6_U0TXD_DIAG)
    list(APPEND A1_EXTRA_DEFS M5_LX6_U0TXD_DIAG)
endif()
option(A1_LX6_ROMDATA_DIAG "LX6: ROM データ域 g_ticks_per_us_pro の観測（1s 周期）" OFF)
option(A1_LX6_ROMDATA_FIXUP "LX6: 上記を毎秒 160 へ戻す positive control（要 DIAG）" OFF)
if(A1_LX6_ROMDATA_FIXUP AND NOT A1_LX6_ROMDATA_DIAG)
    message(FATAL_ERROR "A1_LX6_ROMDATA_FIXUP は A1_LX6_ROMDATA_DIAG=ON と併用すること。")
endif()
if(A1_LX6_ROMDATA_DIAG)
    list(APPEND A1_EXTRA_DEFS M5_LX6_ROMDATA_DIAG)
endif()
if(A1_LX6_ROMDATA_FIXUP)
    list(APPEND A1_EXTRA_DEFS M5_LX6_ROMDATA_FIXUP)
endif()
#  Arduino T5（WiFi/WiFiClient）。BL-H-5 段5＝最終段
#  （合格条件 非公開作業記録/20260813-arduino-t5/AC.md）。
#  **m5+wifi 合成（A1_M5_WIFI）限定**——顔（C++ クラス）は C++ ランタイムを要し、
#  胴体（esp_wifi/lwip）は wifi 側の include を要する。この 2 つが同居するのは
#  合成構成だけ。純 wifi 構成（seam-s3-wifi）には C++ が無いので FATAL にする。
#  ソースは 2 か所へ分かれて足される（AC.md §1 の 2 層構成）:
#    C 胴体（arduino_wifi.c / arduino_net.c）-> _seam_wifi_srcs（esp include 側）
#    C++ の顔（WiFi.cpp / WiFiClient.cpp / probe）-> _m5uni_cpp（esp include 無し）
#  -D はここ（A1_EXTRA_DEFS の消費点より前）で供給する（T1〜T4 と同じ規約）。
option(A1_ARDUINO_T5 "Arduino T5 ファサード（WiFi/WiFiClient）を含める（非 golden・m5+wifi 限定）" OFF)
option(A1_ARDUINO_T5_PROBE "Arduino T5 probe（実機 VERDICT）" OFF)
if(A1_ARDUINO_T5 AND NOT A1_M5_WIFI)
    message(FATAL_ERROR
        "A1_ARDUINO_T5 は m5＋Wi-Fi 合成構成のみ（A1_VARIANT=m5 かつ A1_M5_APP=wifi/factory）。"
        "顔は C++ ランタイム（m5 系のみ）、胴体は esp_wifi/lwip の include（wifi 側のみ）を要する。")
endif()
if(A1_ARDUINO_T5_PROBE AND NOT A1_ARDUINO_T5)
    message(FATAL_ERROR
        "A1_ARDUINO_T5_PROBE は A1_ARDUINO_T5=ON と併用すること（対象なしの判定は always-pass）。")
endif()
if(A1_ARDUINO_T5)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_T5)
endif()
if(A1_ARDUINO_T5_PROBE)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_T5_PROBE)
endif()
#  A-4（2026-08-14）: WiFi の自動再接続ポリシーの probe。
#  ポリシー本体は A1_ARDUINO_T5 の胴体（arduino_wifi.c）に入っているので
#  新しい option は要らない——**判定だけ**が opt-in。
#  probe は delay/millis（T1）と WiFi の顔（T5）の両方を使うので両方必須。
#  正本 非公開作業記録/20260814-arduino-a4-reconnect/AC.md。
option(A1_ARDUINO_A4_PROBE "Arduino A-4 probe（WiFi 自動再接続の実機 VERDICT）" OFF)
if(A1_ARDUINO_A4_PROBE AND NOT (A1_ARDUINO_T5_PROBE AND A1_ARDUINO_T1))
    message(FATAL_ERROR
        "A1_ARDUINO_A4_PROBE は A1_ARDUINO_T5_PROBE=ON かつ A1_ARDUINO_T1=ON と併用すること"
        "（接続の確立は T5 probe が行い、待ちは T1 の delay/millis を使う）。")
endif()
if(A1_ARDUINO_A4_PROBE)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_A4_PROBE)
endif()
#  A-4 の切り分け計装（2026-08-14・run1 の R-1 ハングを局在させるため。既定 OFF）。
#  「再接続の発行前」マーカーと probe 側の 2 秒毎の「待機中」で、
#  esp_wifi_connect() から返っていないのかどうかを判別する。
option(A1_ARDUINO_A4_DIAG "Arduino A-4 切り分け計装（probe 内・要 A4_PROBE）" OFF)
if(A1_ARDUINO_A4_DIAG AND NOT A1_ARDUINO_A4_PROBE)
    message(FATAL_ERROR "A1_ARDUINO_A4_DIAG は A1_ARDUINO_A4_PROBE=ON と併用すること。")
endif()
if(A1_ARDUINO_A4_DIAG)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_A4_DIAG)
endif()
#  BL-H-8（2026-08-14・既定 OFF）: 再接続の**周回試験**。判定表 §4 とは別物で、
#  「切断→自動再接続→DHCP bound」を n 回繰り返しても資源が積み上がらないことを見る。
#  根本原因（ping_init の再入で RAW pcb / sys_timeout が恒久的に増える）は
#  回数を重ねて初めて出るので、1 回の R-1/R-2b では非退行を主張できない。
set(A1_ARDUINO_A4_CYCLES "" CACHE STRING
    "A-4 周回試験の回数（空=OFF・要 A1_ARDUINO_A4_PROBE=ON）")
if(NOT A1_ARDUINO_A4_CYCLES STREQUAL "")
    if(NOT A1_ARDUINO_A4_PROBE)
        message(FATAL_ERROR "A1_ARDUINO_A4_CYCLES は A1_ARDUINO_A4_PROBE=ON と併用すること。")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_A4_CYCLES=${A1_ARDUINO_A4_CYCLES})
endif()
#  A-4 の補足実験 R-1'（2026-08-14・既定 OFF）。§4 の判定表の代替ではない。
#  `esp_wifi_disconnect()` を一度も呼ばずに自動再接続を positive に示す
#  （存在しない SSID -> 撃ち続ける -> 接続先を差し替える -> 復帰）。
#  ON にすると eval アプリは T5 probe / A-4 probe の**代わりに**これを呼ぶ。
option(A1_ARDUINO_A4_ALT "Arduino A-4 補足実験 R-1'（要 A4_PROBE・T5 probe の代わりに走る）" OFF)
if(A1_ARDUINO_A4_ALT AND NOT A1_ARDUINO_A4_PROBE)
    message(FATAL_ERROR "A1_ARDUINO_A4_ALT は A1_ARDUINO_A4_PROBE=ON と併用すること。")
endif()
if(A1_ARDUINO_A4_ALT)
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_A4_ALT)
endif()
#  2026-08-14: `esp_wifi_disconnect()` を撃つと全タスクが止まる現行バグの
#  切り分け計装（既定 OFF・golden 構成には 1 バイトも届かない）。
#  中身は 3 つ: (i) 周期ハンドラ（割込み文脈）から毎秒 `get_tid()` を出す
#  ＝「誰が走っているか」、(ii) `handle_link_down()`（tcpip_thread 文脈）の
#  各段の同期マーカー、(iii) DISCONNECTED ハンドラと `esp_wifi_disconnect()`
#  の前後。syslog は logtask 経由で止まった後は読めないため全て m5_log_now。
#  記録 非公開作業記録/20260814-wifi-disconnect-hang/。
option(A1_A4_HANGDIAG "esp_wifi_disconnect ハング切り分け計装（同期出力・既定 OFF）" OFF)
if(A1_A4_HANGDIAG)
    list(APPEND A1_EXTRA_DEFS M5_A4_HANGDIAG)
endif()
#  Arduino A-8（2026-08-14・opt-in・既定 OFF・非 golden）: スケッチランナー。
#  利用者が `void setup(void)` / `void loop(void)` を書いた **1 本の .cpp** を
#  そのまま搭載して走らせる枠（probe は判定専用であって利用者の置き場ではない）。
#  正本 非公開作業記録/20260814-arduino-sketch-runner/AC.md。
#
#  依存は**自動 ON にせず FATAL** で要求する（既存の A1_ARDUINO_T* と同じ作法）。
#  自動 ON は (a) 利用者のコマンド行に現れないまま A1_EXTRA_DEFS が増える
#  ＝golden 汚染 assert の「実値」が黙って動く、(b) キャッシュへ FORCE で
#  書けば以後その build dir に残留する、の 2 点で本リポジトリの規律に反する。
#  スケッチが T2/T4/T5 を使うかはスケッチ次第なので、そこは要求しない
#  ——足りなければ**リンクエラー**で落ちる（実行時まで持ち越さない）。
option(A1_ARDUINO_SKETCH "Arduino スケッチランナー（setup()/loop() を直接置く枠）（非 golden）" OFF)
set(A1_ARDUINO_SKETCH_FILE "" CACHE STRING
    "搭載するスケッチ .cpp のパス（空＝arduino/sketch/sketch.cpp）")
if(A1_ARDUINO_SKETCH)
    if(NOT A1_ARDUINO_T1)
        message(FATAL_ERROR
            "A1_ARDUINO_SKETCH は A1_ARDUINO_T1=ON と併用すること"
            "（Serial/delay/millis はスケッチの最小前提であり、ランナー自身も Arduino.h を使う）。")
    endif()
    if(A1_ARDUINO_T5_PROBE OR A1_ARDUINO_A4_PROBE OR A1_ARDUINO_A4_ALT)
        message(FATAL_ERROR
            "A1_ARDUINO_SKETCH と T5/A-4 の probe は**同じ呼出し枠**を奪い合う"
            "（m5+wifi 合成では wifi_sta_run() の代替位置が 1 つしかない）。"
            "どちらか一方にすること（先着順で黙って片方が消えるのを防ぐため configure で止める）。")
    endif()
    set(_a1_sketch_default "${CMAKE_SOURCE_DIR}/arduino/sketch/sketch.cpp")
    if(A1_ARDUINO_SKETCH_FILE STREQUAL "")
        set(_a1_sketch_src "${_a1_sketch_default}")
    else()
        get_filename_component(_a1_sketch_src "${A1_ARDUINO_SKETCH_FILE}" ABSOLUTE)
    endif()
    if(NOT EXISTS "${_a1_sketch_src}")
        message(FATAL_ERROR
            "A1_ARDUINO_SKETCH_FILE が指すスケッチが無い: ${_a1_sketch_src}\n"
            "（存在しないパスを黙って受けると、リンク時に setup/loop 未定義という"
            "遠い場所の失敗になる。configure で止める。）")
    endif()
    #  既定スケッチは pinMode（T2）と Wire（T4）を実際に使うので、
    #  リンクエラーより先に理由を出す。差し替えたときは各スケッチの責任。
    if(_a1_sketch_src STREQUAL _a1_sketch_default
            AND NOT (A1_ARDUINO_T2 AND A1_ARDUINO_T4))
        message(FATAL_ERROR
            "既定スケッチ arduino/sketch/sketch.cpp は GPIO(T2) と I2C(T4) を使う。"
            "-DA1_ARDUINO_T2=ON -DA1_ARDUINO_T4=ON を足すか、"
            "-DA1_ARDUINO_SKETCH_FILE=<自分の .cpp> で差し替えること。")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_ARDUINO_SKETCH)
endif()

option(A1_M5_NC_STREAM "AC-V3 negative control: drop one chunk in the scene stream" OFF)
option(A1_M5_NC_STRIDE "AC-V4 negative control: feed a known-wrong (320B) stride" OFF)
foreach(_nc A1_M5_NC_STREAM A1_M5_NC_STRIDE)
    if(${_nc})
        if(NOT A1_VARIANT STREQUAL "m5")
            message(FATAL_ERROR "${_nc} は A1_VARIANT=m5 のみ（指定=${A1_VARIANT}）")
        endif()
    endif()
endforeach()
if(A1_M5_NC_STREAM)
    list(APPEND A1_EXTRA_DEFS M5_NC_STREAM)
endif()
if(A1_M5_NC_STRIDE)
    list(APPEND A1_EXTRA_DEFS M5_NC_STRIDE)
endif()

#  A1_M5_CAM_VSYNC_GPIO（2026-07-25・既定 ON）: 捕捉開始の VSYNC 待ちを
#   LCD_CAM の割込みラッチ監視ではなく **GPIO46 の立下りエッジ**で行う。
#   【なぜ】CAM 停止中はラッチされないので、2 回目以降の呼出しでは待ちが機能せず
#   spin 上限（約 2.5 秒）まで空回りし、捕捉開始位相が運任せになっていた。
#   ⇒ 位置 2 の短い捕捉 33%・意味のない 25ms の遅延で判定が振れる、の主因。
#   OFF は**旧挙動の対照**（A/B）用。既定を OFF にはしない。golden 中立（m5 のみ）。
option(A1_M5_CAM_VSYNC_GPIO "wait for VSYNC on GPIO (OFF = old latch-based wait)" ON)
if(NOT A1_M5_CAM_VSYNC_GPIO)
    if(NOT A1_VARIANT STREQUAL "m5")
        message(FATAL_ERROR "A1_M5_CAM_VSYNC_GPIO は A1_VARIANT=m5 のみ（指定=${A1_VARIANT}）")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_CAM_VSYNC_GPIO_OFF)
endif()

option(A1_M5_CAM_SELFCHECK "run camgate_selfcheck (OFF only for the neutrality A/B)" ON)
if(NOT A1_M5_CAM_SELFCHECK)
    if(NOT A1_VARIANT STREQUAL "m5")
        message(FATAL_ERROR "A1_M5_CAM_SELFCHECK は A1_VARIANT=m5 のみ（指定=${A1_VARIANT}）")
    endif()
    list(APPEND A1_EXTRA_DEFS M5_CAM_SELFCHECK_OFF)
endif()

#  arch-1 ガード（2026-07-27）: AC-B5 の 2 フラグは ble 専用。
#   TOPPERS_BT_AC_INTMTX_DUMP / BLE_SMOKE_OBS_SEC / TOPPERS_BT_AC_REINSERT_BUG を参照する TU は
#   esp/app/ble_hs_smoke.c と esp/bt/bt_shim.c だけで、どちらも A1_VARIANT=ble でしかリンク
#   されない（実測: build.ninja に両ファイルが現れるのは s3-ble 構成のみ）。
#   他 variant で ON にすると効果が無いまま A1_EXTRA_DEFS 経由で全 .o に -D が入り、
#   golden 5 構成が黙って別物になる。しかも CMake キャッシュに残留する。
#
#  A1_WIFI_STATIC_IP（2026-07-29 追加・opt-in・既定 OFF・golden 中立）
#
#  **DHCP を完全にバイパスして固定 IP を設定する**（`esp/wifi/net/netif_esp32s3.c:186-196`
#  の `WIFI_STATIC_IP`＝「実験M」）。**恒久機能ではない。**
#
#  何のために要るのか: LX6（M5Stack Basic #5c64）で
#  **アソシエーションは成功するのに DHCP だけが通らない**という観測が出た
#  （`非公開作業記録/20260729-lx6-hrt-nonregression/RESULT.md`）。
#  この 1 因子で **探索空間が半分になる**:
#    ping が通る   → 問題は **DHCP に固有**（パケットは流れている）
#    ping も通らない → **IP 経路そのもの**が動いていない（DHCP 失敗は症状）
#
#  **アドレスはソース側の固定値**（192.168.1.199 / mask 24 / gw 192.168.1.1）。
#  **空いている保証は無い**——衝突したら ping が通らず、
#  **誤って「IP 経路が壊れている」と読む危険がある**（判定表で先に扱うこと）。
#
#  variant ガード: `wifi` 以外で ON にすると全 .o へ -D が入って golden が汚れ、
#  CMake キャッシュに残留して以後の golden 照合を黙って壊す（下の BT フラグと同じ理由）。
#
#
#  A1_CPU_FREQ_MHZ（2026-07-29 追加・opt-in・既定は空＝ソースの既定 160 を使う）
#
#  **LX6(esp32) の CPU クロックをビルド時に選ぶ**（`TOPPERS_ESP32_CPU_FREQ_MHZ`。
#  正本は `fmp3/target/esp32_devkitc_gcc/target_timer.h`、`target_kernel_impl.h:48-49` にも
#  `#ifndef` の既定 160 がある）。`TCYC_PER_HRT` と `sil_dly_nse` がこの 1 マクロから導出される。
#
#  何のために要るのか: LX6 で **silicon revision と Wi-Fi の可否が完全に一致した**
#  （`非公開作業記録/20260729-lx6-dhcp/RESULT.md` §10。v3.1 は 3/3 合格・v3.0 は 2/2・v1.0 は 1/1 不合格）。
#  **2026-07-16 には v1.0 でも通っていた**が、当時は **CPU 既定が 240MHz** だった
#  （160MHz へ変えたのは 2026-07-17）。⇒ **クロック変更が rev 依存で壊している**かを 1 因子で試す。
#  これは**仮説の検証用**であり、**既定を変えるものではない。**
#
#  値は `target_kernel_impl.h:51-60` が分岐を持つ 240/160/80/40 のみ。
#  esp32(LX6) 専用: S3 は `TOPPERS_S3_CPU_FREQ_MHZ` という別マクロなので、ここで弾く。
#
set(A1_CPU_FREQ_MHZ "" CACHE STRING "LX6 only: TOPPERS_ESP32_CPU_FREQ_MHZ (240/160/80/40). empty=source default 160")
if(NOT A1_CPU_FREQ_MHZ STREQUAL "")
    if(NOT A1_CHIP STREQUAL "esp32")
        message(FATAL_ERROR
            "A1_CPU_FREQ_MHZ は A1_CHIP=esp32(LX6) のみ（指定=${A1_CHIP}）。"
            "S3 は TOPPERS_S3_CPU_FREQ_MHZ という別マクロである。")
    endif()
    if(NOT A1_CPU_FREQ_MHZ MATCHES "^(240|160|80|40)$")
        message(FATAL_ERROR
            "A1_CPU_FREQ_MHZ は 240/160/80/40 のいずれか（指定=${A1_CPU_FREQ_MHZ}）。"
            "他の値を渡すと target_kernel_impl.h:51-60 の #if が最後の else へ落ち、"
            "sil_dly の値が黙って 40MHz 用になる。")
    endif()
    list(APPEND A1_EXTRA_DEFS TOPPERS_ESP32_CPU_FREQ_MHZ=${A1_CPU_FREQ_MHZ})
    message(STATUS "A1: LX6 CPU クロックを ${A1_CPU_FREQ_MHZ}MHz にする（既定 160 からの変更＝golden 非互換）")
endif()

option(A1_WIFI_STATIC_IP "experiment: bypass DHCP and set a fixed IP (wifi variant only)" OFF)
if(A1_WIFI_STATIC_IP AND NOT A1_VARIANT STREQUAL "wifi")
    message(FATAL_ERROR
        "A1_WIFI_STATIC_IP は A1_VARIANT=wifi のみ（指定=${A1_VARIANT}）。"
        "参照 TU は esp/wifi/net/netif_esp32s3.c で wifi 構成にしか入らない。")
endif()
if(A1_WIFI_STATIC_IP)
    list(APPEND A1_EXTRA_DEFS WIFI_STATIC_IP)
    message(STATUS "A1: 実験M — DHCP をバイパスし固定 IP 192.168.1.199 を使う（恒久機能ではない）")
endif()

#  A1_WIFI_BSSID（2026-07-29 追加・opt-in・既定は空＝OFF・golden 中立）
#
#  **接続先 AP を BSSID で 1 台に固定する**（`wifi_config_t.sta.bssid_set=1` ＋ `sta.bssid`）。
#
#  何のために要るのか（これが無いと以後の run が解釈不能になる）:
#  統合レビューがコミット済みログの横断解析から
#  **テスト SSID は少なくとも 3 つの BSSID で運用されている**ことを見つけた
#  （A=グローバル MAC・beacon interval 100TU／B・C=ローカル管理 MAC・104/106TU。
#   `非公開作業記録/20260729-main-review-97commits/README.md` Part D の F4）。
#  そして **合格側の「揺れ」（ping OK 48〜169 本）は BSSID とほぼ完全に相関していた**
#  （A=167/169/168 ／ B=146/48。`非公開作業記録/20260729-lx6-dhcp/RESULT.md` §15）。
#  ⇒ **BSSID を固定していない run は「どの AP に繋がったか」が交絡しており、
#     不合格側 n=5 の 0/5 も 1/5 も読めない。**固定を先に作る理由はこれである。
#
#  値の与え方（実値はコミットしない）:
#    -DA1_WIFI_BSSID=creds             … `esp/boot/wifi_credentials.sh` の
#                                        `WIFI_STA_BSSID="aa:bb:cc:dd:ee:ff"` を読む（本番）
#    -DA1_WIFI_BSSID=aa:bb:cc:dd:ee:ff … 直接指定（negative control 用＝存在しない BSSID）
#    （空＝既定）                       … マクロが 1 個も出ない＝**golden 中立**
#
#  fail-closed: `creds` を指定したのにファイルや行が無ければ **FATAL**。
#  「固定したつもりで固定されていない」run を作らない（＝解釈不能な run を積まない）。
#
#  variant ガード: 参照 TU は `esp/app/wifi_sta.c` で wifi 構成にしか入らない。
#   他 variant で指定すると効果ゼロのまま全 .o へ -D が入り golden が汚れ、
#   CMake キャッシュに残留して以後の golden 照合を黙って壊す（arch-1 と同じ理由）。
#
#  IDF 側の但し書き（`esp_wifi_types_generic.h:563-564`）: `btm_enabled`/`mbo_enabled`
#   が 1 のときは **IDF が bssid を勝手に消す**。本 app は `memset(&wc, 0, sizeof(wc))`
#   の後に設定するので両者とも 0 ＝この経路には掛からない。依存しているので明記しておく。
set(A1_WIFI_BSSID "" CACHE STRING
    "experiment: lock STA to one BSSID. 'creds'=read WIFI_STA_BSSID from wifi_credentials.sh, or aa:bb:cc:dd:ee:ff. empty=off")
if(NOT A1_WIFI_BSSID STREQUAL "")
    if(NOT A1_VARIANT STREQUAL "wifi")
        message(FATAL_ERROR
            "A1_WIFI_BSSID は A1_VARIANT=wifi のみ（指定=${A1_VARIANT}）。"
            "参照 TU は esp/app/wifi_sta.c で wifi 構成にしか入らない。"
            "解除するには -UA1_WIFI_BSSID か -DA1_WIFI_BSSID= を指定すること。")
    endif()
    set(_a1_bssid "${A1_WIFI_BSSID}")
    if(_a1_bssid STREQUAL "creds")
        if(NOT EXISTS ${CMAKE_SOURCE_DIR}/esp/boot/wifi_credentials.sh)
            message(FATAL_ERROR
                "A1_WIFI_BSSID=creds だが esp/boot/wifi_credentials.sh が無い。"
                "BSSID を固定しないまま黙って建てることはしない（fail-closed）。")
        endif()
        file(STRINGS ${CMAKE_SOURCE_DIR}/esp/boot/wifi_credentials.sh _cred_bssid
             REGEX "^WIFI_STA_BSSID=")
        if("${_cred_bssid}" STREQUAL "")
            message(FATAL_ERROR
                "A1_WIFI_BSSID=creds だが esp/boot/wifi_credentials.sh に "
                "WIFI_STA_BSSID=\"aa:bb:cc:dd:ee:ff\" の行が無い（fail-closed）。")
        endif()
        list(GET _cred_bssid 0 _cred_bssid)
        string(REGEX REPLACE "^WIFI_STA_BSSID=\"?([^\"]*)\"?.*$" "\\1" _a1_bssid "${_cred_bssid}")
    endif()
    string(TOLOWER "${_a1_bssid}" _a1_bssid)
    #  CMake の正規表現に `{n}` 反復は**無い**（実測: `([0-9a-f][0-9a-f]:){5}` は
    #   1 文字もマッチせず、正しい BSSID まで FATAL になった＝always-fail の検査だった）。
    #   ⇒ 6 オクテットを展開して書く。positive control（正しい値が通ること）を
    #   撃たなければ「NC が全部 FATAL＝合格」と読み違える型である。
    set(_a1_hh "[0-9a-f][0-9a-f]")
    if(NOT _a1_bssid MATCHES "^${_a1_hh}:${_a1_hh}:${_a1_hh}:${_a1_hh}:${_a1_hh}:${_a1_hh}$")
        #  実値は出さない（ビルドログがコミットされ得るため）。長さだけ示す。
        string(LENGTH "${_a1_bssid}" _a1_bssid_len)
        message(FATAL_ERROR
            "A1_WIFI_BSSID の書式が aa:bb:cc:dd:ee:ff ではない（長さ ${_a1_bssid_len}）。"
            "値そのものはここには出さない。")
    endif()
    string(REPLACE ":" ";" _a1_bssid_octets "${_a1_bssid}")
    set(_a1_bssid_i 0)
    foreach(_o IN LISTS _a1_bssid_octets)
        list(APPEND A1_EXTRA_DEFS WIFI_STA_BSSID_B${_a1_bssid_i}=0x${_o})
        math(EXPR _a1_bssid_i "${_a1_bssid_i}+1")
    endforeach()
    list(APPEND A1_EXTRA_DEFS WIFI_STA_BSSID_SET=1)
    #  ログには末尾 2 オクテットだけ（伏字規約。`非公開作業記録` の新規ログと同じ扱い）。
    string(REGEX REPLACE "^..:..:..:..:(..):(..)$" "\\1:\\2" _a1_bssid_tail "${_a1_bssid}")
    message(STATUS "A1: BSSID 固定 ON（末尾 ${_a1_bssid_tail}）— golden とは別物のバイナリになる")
    unset(_a1_bssid)
    unset(_a1_bssid_octets)
    unset(_a1_bssid_i)
    unset(_a1_bssid_tail)
    unset(_a1_hh)
endif()

foreach(_btac A1_BT_INTMTX_AC A1_BT_INTMTX_AC_BUG)
    if(${_btac} AND NOT A1_VARIANT STREQUAL "ble")
        message(FATAL_ERROR
            "${_btac} は A1_VARIANT=ble のみ（指定=${A1_VARIANT}）。"
            "参照 TU は esp/app/ble_hs_smoke.c と esp/bt/bt_shim.c で ble 構成にしか入らない。"
            "他 variant で ON にすると全 .o へ -D が入って golden が汚れ、"
            "CMake キャッシュに残留して以後の golden 照合を黙って壊す。")
    endif()
endforeach()
if(A1_BT_INTMTX_AC)
    list(APPEND A1_EXTRA_DEFS TOPPERS_BT_AC_INTMTX_DUMP)
    #  B2-6（接続維持 180 秒）用に ble_hs_smoke の観測ループ＋毎秒 PLL 再アサートを
    #   200 秒へ延長（既定 90 では接続窓を採り切れない）。golden 中立（フラグ内のみ）。
    list(APPEND A1_EXTRA_DEFS BLE_SMOKE_OBS_SEC=200)
endif()
if(A1_BT_INTMTX_AC_BUG)
    list(APPEND A1_EXTRA_DEFS TOPPERS_BT_AC_REINSERT_BUG)
endif()

#  A1_ESP2_PLLTRACK_PROBE（2026-07-28・opt-in・既定 OFF・検証専用／本番に残さない）
#   レビュー esp-2（Wi-Fi 構成の esp_timer no-op）の **positive control**。
#   esp/wifi/hal_src/phy_common.c の phy_track_pll_timer_callback() が
#   実際に発火したことを syslog（"[PLLTRACK] fired n=…"）で示す。
#   【なぜ必要か】「ビルドが通った」「map で新しい .o に解決された」は静的な事実で
#   あって、タイマが発火している証拠ではない（設計 §6-4）。
#   【なぜ wifi 限定か】ESP2_PLLTRACK_PROBE を読む TU は phy_common.c だけで、
#   その計装コードは `#if !CONFIG_ESP_PHY_DISABLE_PLL_TRACK` の内側にある。
#   ble 構成は -DCONFIG_ESP_PHY_DISABLE_PLL_TRACK=1（esp/boot/build_ble_incflags_*.txt）で
#   ブロックごと消えるため、ble で ON にしても**効果ゼロのまま全 .o へ -D が入り
#   golden が汚れる**（arch-1 ガードと同じ理由）。smp/m5 は phy_common.c を持たない。
#   s3-wifi / lx6-wifi は golden 5 構成なので、下の golden 汚染 assert が意図的に
#   発火する。実行には -DA1_ALLOW_NONGOLDEN=ON を明示すること（＝「golden とは
#   別物のバイナリ」であることが必ずコマンド行に現れる）。
#   手順・判定表: 非公開作業記録/20260727-fable-fixes-batch1/part1-6-esp2-ac.md
option(A1_ESP2_PLLTRACK_PROBE
    "esp-2 positive control: log each phy_track_pll timer firing (VERIFICATION ONLY)" OFF)
if(A1_ESP2_PLLTRACK_PROBE)
    if(NOT A1_VARIANT STREQUAL "wifi")
        message(FATAL_ERROR
            "A1_ESP2_PLLTRACK_PROBE は A1_VARIANT=wifi のみ（指定=${A1_VARIANT}）。"
            "ESP2_PLLTRACK_PROBE を読むのは esp/wifi/hal_src/phy_common.c の "
            "`#if !CONFIG_ESP_PHY_DISABLE_PLL_TRACK` ブロックだけで、ble 構成では "
            "-DCONFIG_ESP_PHY_DISABLE_PLL_TRACK=1 により消える（smp/m5 は当該 .c を持たない）。"
            "他 variant で ON にすると効果が無いまま全 .o へ -D が入って golden が汚れ、"
            "CMake キャッシュに残留して以後の golden 照合を黙って壊す。")
    endif()
    list(APPEND A1_EXTRA_DEFS ESP2_PLLTRACK_PROBE)
    message(STATUS "A1: ESP2_PLLTRACK_PROBE=ON（検証専用ビルド。golden とは別物）")
endif()

#  A1_ETMR_LATE_PROBE（2026-07-28・opt-in・既定 OFF・検証専用／本番に残さない）
#   未解決の「phy_track_pll の初回発火が期限より 533ms 遅い」
#   （非公開作業記録/20260727-fable-fixes-batch1/part1-7-result.md §6）の切り分け計装。
#   esp/shim/esp_timer_shim.c に
#     (a) twai_sem の「要求 tmo」対「実際に眠った時間」  → late
#     (b) 起床から cb() 到達まで                        → gap
#     (c) 期限から cb() 到達まで                        → over（= late + gap）
#   を仕込む。
#   【なぜ wifi/ble 限定か】ESP_TIMER_LATE_PROBE を読む TU は
#   esp/shim/esp_timer_shim.c だけで、wifi/ble 構成にしかリンクされない
#   （実測: _seam_srcs の esp_timer_shim.c は ble/wifi のみ）。
#   smp/m5 で ON にすると効果ゼロのまま A1_EXTRA_DEFS 経由で全 .o へ -D が入り
#   golden が汚れ、しかも CMake キャッシュに残留する（arch-1 と同じ理由）。
#   s3-wifi / s3-ble / lx6-wifi は golden 5 構成なので、下の golden 汚染 assert が
#   意図的に発火する。実行には -DA1_ALLOW_NONGOLDEN=ON を明示すること。
#   手順・判定表: 非公開作業記録/20260727-fable-fixes-batch1/part1-8-ac.md
#   実測結果:     非公開作業記録/20260727-fable-fixes-batch1/part1-8-result.md
option(A1_ETMR_LATE_PROBE
    "esp_timer dispatch lateness probe (over/late/gap) (VERIFICATION ONLY)" OFF)
if(A1_ETMR_LATE_PROBE)
    if(NOT (A1_VARIANT STREQUAL "wifi" OR A1_VARIANT STREQUAL "ble"))
        message(FATAL_ERROR
            "A1_ETMR_LATE_PROBE は A1_VARIANT=wifi|ble のみ（指定=${A1_VARIANT}）。"
            "ESP_TIMER_LATE_PROBE を読むのは esp/shim/esp_timer_shim.c だけで、"
            "smp/m5 構成には入らない。"
            "他 variant で ON にすると効果が無いまま全 .o へ -D が入って golden が汚れ、"
            "CMake キャッシュに残留して以後の golden 照合を黙って壊す。")
    endif()
    list(APPEND A1_EXTRA_DEFS ESP_TIMER_LATE_PROBE)
    message(STATUS "A1: ESP_TIMER_LATE_PROBE=ON（検証専用ビルド。golden とは別物）")
endif()

#  A1_ETMR_WITNESS（2026-07-28・opt-in・既定 OFF・検証専用／本番に残さない）
#   esp_shim.cfg に「目撃者」周期通知（CRE_CYC・100ms）を足す。目撃者は
#   twai_sem のタイムアウトと**同じ signal_time() ループ**で呼ばれるので
#   （fmp3_core/kernel/cyclic.c:315 ← time_event.c:709）、
#   「カーネルのタイムイベント配送が遅れた」のか「タスクが走れなかった」のかを
#   優先度を変えずに分離できる……**はずだった**。
#   2026-07-28 実測（part1-8-result.md §5・§7）で判明した 2 点:
#     (1) 初版は閾値超のときだけ出力しており、**生存証明が無かった**。
#         「0 行」が「定刻」とも「一度も走っていない」とも読め、判定に使えなかった。
#         ⇒ 先頭 3 回＋100 回ごとの生存拍を出すよう修正済み。
#     (2) Run D/E で esp_wifi_init_internal() が **26.9 秒**かかった
#         （run C は 0.22 秒未満）。D/E 2 本が 2.5 ms 以内で一致＝**決定論的**で、
#         バイナリ側の差分は本計装しかない。**この 100ms 周期通知が第一容疑者**
#         （因果は未確定＝推測）。だから A1_ETMR_LATE_PROBE から**分離**した——
#         束ねたままでは犯人を切り分けられない。
#   ⇒ **使う前に、同じ probe 構成で本フラグ ON/OFF の 2 本を採り、
#        esp_wifi_init の所要時間を比べること。**
#   【なぜ wifi/ble 限定か】ESP_TIMER_WITNESS を読むのは esp/shim/esp_shim.cfg
#   （＋esp_shim_cfg.h・esp_timer_shim.c）で、esp_shim.cfg を INCLUDE するのは
#   esp/app/wifi_sta.cfg と esp/app/ble_hs_smoke.cfg だけ。
option(A1_ETMR_WITNESS
    "cyclic witness for kernel time-event delivery lateness (VERIFICATION ONLY)" OFF)
if(A1_ETMR_WITNESS)
    if(NOT (A1_VARIANT STREQUAL "wifi" OR A1_VARIANT STREQUAL "ble"))
        message(FATAL_ERROR
            "A1_ETMR_WITNESS は A1_VARIANT=wifi|ble のみ（指定=${A1_VARIANT}）。"
            "ESP_TIMER_WITNESS を読む esp/shim/esp_shim.cfg を INCLUDE するのは "
            "esp/app/wifi_sta.cfg と esp/app/ble_hs_smoke.cfg だけである。")
    endif()
    list(APPEND A1_EXTRA_DEFS ESP_TIMER_WITNESS)
    message(STATUS "A1: ESP_TIMER_WITNESS=ON（検証専用。esp_wifi_init 遅延の容疑あり）")
endif()

#  A1_ETMR_TASK_PRI（2026-07-28・opt-in・既定 unset＝esp_shim_cfg.h の 5）
#   上記 probe の**対照実験用**：ESP_TIMER_TSK の優先度を上書きする。
#   TOPPERS は数が小さいほど高優先度。既定 5 の上には blob タスク(3)・
#   SHIM_TIMER_TSK(2)・LOGTASK(3)・NET_TSK(4) が居る。1 を指定すると
#   ESP_TIMER_TSK が全タスク中で最高優先度になる。
#   これは観測が対象を変える（blob より上に出るので Wi-Fi 接続シーケンス
#     自体が変わりうる）実験である。既定 5 のままで判定できる設計
#     （目撃者 CRE_CYC）を先に打ち、それでも決まらないときの**確認**に使う。
#   空文字（既定）なら -D を一切足さない＝golden はバイト不変。
set(A1_ETMR_TASK_PRI "" CACHE STRING
    "ESP_TIMER_TSK の優先度を上書き（空=既定 5。検証専用）")
if(NOT A1_ETMR_TASK_PRI STREQUAL "")
    if(NOT (A1_VARIANT STREQUAL "wifi" OR A1_VARIANT STREQUAL "ble"))
        message(FATAL_ERROR
            "A1_ETMR_TASK_PRI は A1_VARIANT=wifi|ble のみ（指定=${A1_VARIANT}）。"
            "ESP_TIMER_TASK_PRI を読むのは esp/shim/esp_shim.cfg だけで、"
            "smp/m5 構成はこれを INCLUDE しない。")
    endif()
    if(NOT A1_ETMR_TASK_PRI MATCHES "^[0-9]+$")
        message(FATAL_ERROR
            "A1_ETMR_TASK_PRI は 10 進整数で指定すること（指定=${A1_ETMR_TASK_PRI}）。")
    endif()
    list(APPEND A1_EXTRA_DEFS ESP_TIMER_TASK_PRI=${A1_ETMR_TASK_PRI})
    message(STATUS "A1: ESP_TIMER_TASK_PRI=${A1_ETMR_TASK_PRI}（検証専用ビルド。golden とは別物）")
endif()

#
#  ============================================================================
#  golden 汚染 assert（arch-1 / 2026-07-27）
#  ----------------------------------------------------------------------------
#  【なぜ要るか】上の opt-in フラグは1つ1つに variant ガードを入れたが、それは
#  「今ある net」であって「これから足すフラグ」を守らない。A1_EXTRA_DEFS は
#  FMP3_COMPILE_DEFS（libfmp3/cfg）と消費側 seam_common の**両方**へ流れる＝
#  golden 5 構成の**全 .o** に届くので、ガードを付け忘れた 1 行が golden を静かに壊す。
#  さらに opt-in フラグは全て CMake **キャッシュ**変数なので、実験で一度 ON にした
#  build dir は**引数なしで再 configure しても ON のまま**である（残留）。
#  ⇒ golden 5 構成（chip×variant の 5 組）に限り、A1_EXTRA_DEFS が期待集合と
#     **完全一致**することをここで検査する。これは「フラグ単位」ではなく
#     「最終的に注入される -D 集合」を見るので、将来のフラグにも自動で効く。
#
#  【期待集合の根拠】既定 configure の実測値（cmake --trace-expand で採取、
#   `非公開作業記録/20260727-fable-fixes-batch1/part0-2.md` §2）:
#     esp32s3 × {smp,wifi,ble} → 空
#     esp32   × {smp,wifi}     → TOPPERS_LX6_PROCEED_TO_KERNEL
#
#  【上乗せは一切許さない・ただし明示の抜け道を 1 つだけ置く】
#   golden 構成に対しても**正当な** opt-in は存在する（`-DA1_CONSOLE_USJ=ON`（golden 照合の
#   NC として実際に使ってきた。非公開作業記録/20260721-m5-stage2/S6b-plan.md NC-6 ほか）、
#   ble の `-DA1_BT_INTMTX_AC=ON`、wifi/ble の `-DA1_SHIM_HEAP_SIZE=…`）。
#   しかし **「意図した opt-in」と「キャッシュ残留」は CMake 側から区別できない**——
#   どちらも同じキャッシュ変数として見える。これが arch-1 の本質である。
#   ⇒ 既定は**例外なし FATAL**とし、非 golden ビルドを作るときだけ
#      `-DA1_ALLOW_NONGOLDEN=ON` を**その run で明示**させる。こうすると
#      「golden とは別物のバイナリを作っている」ことが必ずコマンド行に現れる。
#  ============================================================================
option(A1_ALLOW_NONGOLDEN
    "golden 5 構成で A1_EXTRA_DEFS への上乗せを明示的に許可する（=golden とは別物のバイナリになる）" OFF)
#  BL-H-6（2026-08-13）: 動的 ISR の 3 段を**既定 ON** にしたので、
#  期待集合にも入れる。**ここは「golden とは何か」の定義そのもの**であり、
#  既定を変えたらここも変える（片方だけ変えると全 golden 構成が configure で
#  落ちるので、忘れることはできない構造になっている）。
#    段1 ESP_SHIM_DYNISR_L3   … 線 23/27（S3 の BT L3）
#    段3 ESP_SHIM_DYNISR_WIFI … 線 0-3（Wi-Fi 系 L1）
#    段2 ESP_SHIM_DYNISR_LX6  … 線 5/7/8（LX6 のみ。S3 では付かない）
#  順序は `list(APPEND)` した順（CMakeLists 内の option 定義順）と一致させること
#  ——文字列比較なので順序が違うだけで FATAL になる。
set(_a1_is_golden OFF)
if(A1_CHIP STREQUAL "esp32s3" AND (A1_VARIANT STREQUAL "smp" OR A1_VARIANT STREQUAL "wifi"
                                   OR A1_VARIANT STREQUAL "ble"))
    set(_a1_is_golden ON)
    set(_a1_expect_defs ESP_SHIM_DYNISR_L3 ESP_SHIM_DYNISR_WIFI)
elseif(A1_CHIP STREQUAL "esp32" AND (A1_VARIANT STREQUAL "smp" OR A1_VARIANT STREQUAL "wifi"))
    set(_a1_is_golden ON)
    set(_a1_expect_defs TOPPERS_LX6_PROCEED_TO_KERNEL
                        ESP_SHIM_DYNISR_WIFI ESP_SHIM_DYNISR_LX6)
endif()
#
#  Cardputer ADV sample1 展示デモ（2026-11-17）: sample1 と logtask をシリアルポート 2
#  （仮想コンソール esp/console）へ向ける。cfg にも届かせるので A1_EXTRA_DEFS 経由。
#  自己テスト用の値は preset で "" に固定する（展示用ビルドへ残さないため）。
#
set(A1_M5_DEMO_SELFTEST_KEYS "" CACHE STRING "Cardputer demo self-test: keys pushed into port 2 after boot")
set(A1_M5_DEMO_NC_STALL_AFTER_MS "" CACHE STRING "Cardputer demo test: stop feeding the watchdog after N ms")
set(A1_M5_DEMO_NC_INIT_FAIL "" CACHE STRING "Cardputer demo test: pretend the display init failed")
set(A1_M5_DEMO_KEYPROBE "" CACHE STRING "Cardputer demo: print raw keyboard event codes (key map survey)")
set(A1_M5_DEMO_NC_KBD_RESET "" CACHE STRING "Cardputer demo test: clear the TCA8418 keypad config ~5 s after boot")
if(A1_VARIANT STREQUAL "m5" AND A1_M5_APP STREQUAL "cardputer")
    list(APPEND A1_EXTRA_DEFS A1_TNUM_PORT_OVERRIDE=2 TASK_PORTID=2 LOGTASK_PORTID=2)
    #  PC なしの展示で USB 出力に足を取られないよう，ホスト不在のラッチを有効にする
    #  （fmp3/arch/xtensa_gcc/esp32s3/chip_serial.c。他の構成には定義しない）。
    list(APPEND A1_EXTRA_DEFS TOPPERS_S3_USJ_HOST_LATCH)
    if(NOT "${A1_M5_DEMO_SELFTEST_KEYS}" STREQUAL "")
        list(APPEND A1_EXTRA_DEFS DEMO_SELFTEST_KEYS="${A1_M5_DEMO_SELFTEST_KEYS}")
    endif()
    if(NOT "${A1_M5_DEMO_NC_STALL_AFTER_MS}" STREQUAL "")
        list(APPEND A1_EXTRA_DEFS DEMO_NC_STALL_AFTER_MS=${A1_M5_DEMO_NC_STALL_AFTER_MS})
    endif()
    if(NOT "${A1_M5_DEMO_NC_INIT_FAIL}" STREQUAL "")
        list(APPEND A1_EXTRA_DEFS DEMO_NC_INIT_FAIL=1)
    endif()
    if(NOT "${A1_M5_DEMO_KEYPROBE}" STREQUAL "")
        list(APPEND A1_EXTRA_DEFS CP_KEYPROBE=1)
    endif()
    if(NOT "${A1_M5_DEMO_NC_KBD_RESET}" STREQUAL "")
        list(APPEND A1_EXTRA_DEFS DEMO_NC_KBD_RESET=1)
    endif()
endif()
if(_a1_is_golden AND NOT "${A1_EXTRA_DEFS}" STREQUAL "${_a1_expect_defs}")
    if(A1_ALLOW_NONGOLDEN)
        message(WARNING
            "A1_ALLOW_NONGOLDEN=ON: golden 構成 ${A1_CHIP}/${A1_VARIANT} に -D を上乗せしている。"
            "このビルドの app_xip.bin は golden とは**別物**であり、golden 照合には使えない。\n"
            "  実値  : [${A1_EXTRA_DEFS}]\n"
            "  golden: [${_a1_expect_defs}]")
    else()
        message(FATAL_ERROR
            "golden 汚染 assert: A1_CHIP=${A1_CHIP} A1_VARIANT=${A1_VARIANT} は golden 5 構成の 1 つだが、"
            "A1_EXTRA_DEFS が期待集合と一致しない。\n"
            "  実値  : [${A1_EXTRA_DEFS}]\n"
            "  期待値: [${_a1_expect_defs}]\n"
            "A1_EXTRA_DEFS は libfmp3/cfg（FMP3_COMPILE_DEFS）と消費側 seam_common の全 .o へ "
            "-D として届くので、余分な 1 個で app_xip.bin が golden と別物になる。\n"
            "原因の典型:\n"
            "  (1) この build dir に過去の実験フラグが CMake キャッシュとして残留している。\n"
            "      → -U<FLAG> で消すか、build dir を作り直すこと。\n"
            "  (2) 新しい opt-in フラグに variant ガードを付け忘れた。→ ガードを付けること。\n"
            "  (3) 意図して非 golden の実験ビルドを作っている。"
            "→ その run で -DA1_ALLOW_NONGOLDEN=ON を明示すること（警告付きで通る）。")
    endif()
endif()
unset(_a1_is_golden)
unset(_a1_expect_defs)

set(R ${CMAKE_SOURCE_DIR})

#  blob を持つバリアント（esp/ble）か
#  A1_M5_WIFI（m5＋Wi-Fi 合成・段階1(a)）も blob を持つ。
#  btclassic（LM-D-4後半）も blob（BT Classicコントローラ・phy・coex）を持つ。
set(A1_HAS_BLOB OFF)
if(A1_VARIANT STREQUAL "wifi" OR A1_VARIANT STREQUAL "ble" OR A1_VARIANT STREQUAL "btclassic" OR A1_M5_WIFI)
    set(A1_HAS_BLOB ON)
endif()

#
#  ============================================================================
#  blob バリアント（esp/ble）: classic の OFLAGS（esp/boot/build_*incflags_...txt ＋
#  追加 -D／-I）を読み込み、-I（include）と -D／-W／-include（option）に振り分ける。
#  kernel/arch/target(libfmp3.a) はこれらの esp-idf include/wifi -D の有無で
#    バイトが変わらない（task.o 実測確認）。ただし cfg（wifi_sta.cfg / ble_hs_smoke.cfg）が
#    esp_shim.cfg/net.cfg/bt.cfg とそのヘッダ（esp-idf 依存）を #include するため、
#    cfg 解決のために include 群は libfmp3.a 側にも渡す必要がある。
#  ============================================================================
#
if(A1_HAS_BLOB)
    set(A1_ESPIDF ${R}/esp-idf)

    #  incflags ファイルを variant/chip で選ぶ。
    if(A1_VARIANT STREQUAL "ble")
        set(_incflags_file ${R}/esp/boot/build_ble_incflags_esp32s3_espidf.txt)
    elseif(A1_VARIANT STREQUAL "btclassic")
        #  probe_bluedroid_classic_espidf_esp32.sh の BASE_INC と同じ土台
        #  （esp/bt/stub/include を含む。Bluedroid固有の追加includeは下の
        #  WIFI_INC prependで足す）。
        set(_incflags_file ${R}/esp/boot/build_bt_incflags_esp32_espidf.txt)
    elseif(A1_CHIP STREQUAL "esp32")
        set(_incflags_file ${R}/esp/boot/build_incflags_esp32_espidf.txt)
    else()
        set(_incflags_file ${R}/esp/boot/build_incflags_esp32s3_espidf.txt)
    endif()
    file(READ ${_incflags_file} _incflags_raw)
    string(REPLACE "@REPO@"   "${R}"         _incflags_raw "${_incflags_raw}")
    string(REPLACE "@ESPIDF@" "${A1_ESPIDF}" _incflags_raw "${_incflags_raw}")
    string(STRIP "${_incflags_raw}" _incflags_raw)
    separate_arguments(_incflags_list UNIX_COMMAND "${_incflags_raw}")

    #  incflags を -I（include）と それ以外（-D/-W/-include = option）に振り分け。
    #  '-include <file>' はペアで option 側へ（順序保持）。'-include' は '-I' で
    #    始まるため -I 判定より前に捕まえること（BLE incflags が使用）。
    #  '-include <file>' は「SHELL:-include <file>」という 1 要素にまとめる。
    #    素朴に 2 トークンで積むと CMake が重複する '-include' フラグを de-dup し、
    #    2 個目以降の <file> が '-include' を失って裸の入力ファイルに化ける
    #    （BLE incflags は -include を 3 回使う → cfg1_out.o のコンパイルが
    #    「-o と -c を複数入力で」エラーになる）。SHELL: はグループを保ち de-dup も防ぐ。
    set(WIFI_INC "")     # include ディレクトリ（順序保持）
    set(WIFI_COPT "")    # -D/-W/-include 等（compile option としてそのまま）
    set(_take_next OFF)
    foreach(tok ${_incflags_list})
        if(_take_next)
            list(APPEND WIFI_COPT "SHELL:-include ${tok}")
            set(_take_next OFF)
        elseif(tok STREQUAL "-include")
            set(_take_next ON)
        elseif(tok MATCHES "^-I(.+)$")
            list(APPEND WIFI_INC "${CMAKE_MATCH_1}")
        else()
            list(APPEND WIFI_COPT "${tok}")
        endif()
    endforeach()

#
#  ============================================================================
#  資格情報ヘッダの生成（2026-08-07 にマクロへ括り出し、2026-08-16 に別ファイルへ）
#  ============================================================================
#  段7c（P4 の C6 Wi-Fi）でも同じものが要るようになった。**CMakeLists.txt の
#  P4 分岐は先頭（:88-91）で return する**ので、この位置に置いたままでは
#  P4 から呼べない。かといって**秘密を扱うコードを 2 箇所に複製したくない**
#  （0700 -> 0600 -> 書き込みの順序は初回 configure の窓を塞ぐためのもので、
#   写すと必ず片方が古くなる——それがこのマクロが作られた理由そのものである）。
#  ⇒ 中身は **1 バイトも変えずに** `cmake/a1_creds.cmake` へ移し、両方から
#     include する。Xtensa 側の意味は不変（golden 13 構成で実測する）。
#
include(${CMAKE_CURRENT_LIST_DIR}/cmake/a1_creds.cmake)

#
#  LM-D-4（2026-08-08）: S3 Wi-Fi の HW 暗号アクセラレータ検証構成を CMake preset 化。
#
#  classic 全廃（2026-07-20）で孤児化していた
#  `esp/boot/build_{wpa_libs,mbedtls_tls}_espidf_esp32s3_hwcrypto.sh` と
#  `esp/wifi/hal_src/esp_sha_hwcrypto_glue.c`（統合レビュー B-2/P-2、方針
#  決定待ちのまま残っていた）を、実際に preset から選べるようにする。
#  ソース側は無改変（ヘッダの「孤児/CMake未対応」注記は本段の対応で解消済み
#  として別途更新する）。
#
#  既定 OFF＝`esp/lib/wpa_esp32s3_espidf`（ソフト暗号、golden と同一）。
#  ON なら並行出力の `esp/lib/wpa_esp32s3_espidf_hwcrypto`（HW SHA有効、
#  AES/MPIは既定OFFのまま——ビルドスクリプト側のHWCRYPTO_AES/MPI環境変数で
#  個別に有効化できるが、AESはコンパイル成功のみ確認・実機未検証、MPIは
#  未検証。詳細は当該.shの冒頭コメント）を使う。golden 10 構成はすべて
#  既定OFFのままなので**バイト不変**。S3 Wi-Fi 以外（LX6・BLE・m5）では
#  意味を持たない（無視される）。
option(A1_WPA_HWCRYPTO "S3 Wi-Fi: HW暗号アクセラレータ版wpa/mbedtlsライブラリを使う（要 build_{wpa_libs,mbedtls_tls}_espidf_esp32s3_hwcrypto.sh の事前実行）" OFF)

    if(A1_VARIANT STREQUAL "ble")
        #  classic build_seam_s3_ble_espidf_esp32s3.sh の OFLAGS 追加分:
        #    -DTOPPERS_BOOT_SEAM -DTOPPERS_ESPIDF_SUPPLY -DTOPPERS_ESPIDF_WIFI_BLOB
        #    -Dshared_periph_module_t=periph_module_t
        #  （wifi_nan・認証情報・別途 stub -I は無し。stub -I は ble incflags に内蔵）
        list(APPEND WIFI_COPT
            -DTOPPERS_BOOT_SEAM -DTOPPERS_ESPIDF_SUPPLY -DTOPPERS_ESPIDF_WIFI_BLOB
            -Dshared_periph_module_t=periph_module_t)
        #  合成（A1_BLE_WIFI）: coex ゲートを開け、Wi-Fi 立ち上げを呼ばせる。
        #  2 マクロとも要る（片方だけだと bt.c が COEX_SCHM_CALLBACK_TYPE_BT
        #    undeclared で落ちる。bt.c:48 が CONFIG_ESP_COEX_ENABLED で
        #    private/esp_coexist_internal.h の取り込みを決めているため）。
        if(A1_BT_L3LAT_DIAG)
            list(APPEND WIFI_COPT -DTOPPERS_S3_BT_L3LAT_DIAG)
        endif()
        if(A1_BT_VHCI_DIAG)
            list(APPEND WIFI_COPT -DTOPPERS_S3_BT_VHCI_DIAG)
        endif()
        if(A1_RNG_RATELIMIT)
            list(APPEND WIFI_COPT -DESP_SHIM_RNG_RATELIMIT)
        endif()
        if(A1_BLE_EXT_SUPTO)
            list(APPEND WIFI_COPT -DBLE_SMOKE_EXTEND_SUPERVISION_TIMEOUT)
        endif()
        if(A1_BLE_DTM_STOCK)
            list(APPEND WIFI_COPT -DBLE_SMOKE_DTM_STOCK)
        endif()
        if(A1_BLE_NO_PLL_AFTER_ENABLE)
            list(APPEND WIFI_COPT -DBLE_SMOKE_NO_PLL_AFTER_ENABLE)
        endif()
        if(NOT A1_BLE_OBS_SEC STREQUAL "")
            list(APPEND WIFI_COPT -DBLE_SMOKE_OBS_SEC=${A1_BLE_OBS_SEC})
        endif()
        if(A1_BLE_WIFI)
            list(APPEND WIFI_COPT
                -DCONFIG_ESP_COEX_SW_COEXIST_ENABLE=1
                -DCONFIG_ESP_COEX_ENABLED=1
                -DTOPPERS_BLE_WIFI_COEX
                #  wifi_init.c:720 が使う型名の読み替え。wifi 分岐が同じものを
                #  持っている（この repo が供給する esp_wifi_types に
                #  wifi_nan_sync_config_t が無いため）。
                -Dwifi_nan_sync_config_t=wifi_nan_config_t)
            if(A1_BLE_WIFI_NO_ADV)
                list(APPEND WIFI_COPT -DBLE_WIFI_AB_NO_ADV)
            endif()
            #  SSID/PASS はここでも要る（wifi_coex_bringup.c が使う）。
            #  秘密を扱うコードは複製しない——非 ble 側と同じマクロを呼ぶ。
            a1_creds_header_into_copt()
        endif()
        #  configure.rb -a のディレクトリ（cfg include ＆ compiler -I の第2群）。
        set(_nimble ${A1_ESPIDF}/components/bt/host/nimble/nimble)
        set(WIFI_ADIRS
            ${R}/fmp3/test_ovr ${R}/esp/app ${R}/esp/shim ${R}/esp/wifi/hal_src
            ${R}/esp/boot ${R}/esp/bt
            ${_nimble}/porting/nimble/src
            ${_nimble}/porting/npl/freertos/src
            ${A1_ESPIDF}/components/bt/porting/mem
            ${A1_ESPIDF}/components/bt/host/nimble/esp-hci/src
            ${_nimble}/nimble/transport/esp_ipc_legacy/src
            ${_nimble}/nimble/transport/src
            ${_nimble}/nimble/host/util/src
            ${_nimble}/nimble/host/services/gap/src
            ${_nimble}/nimble/host/services/gatt/src
            ${_nimble}/nimble/host/src
            ${_nimble}/nimble/host/store/config/src
            ${_nimble}/ext/tinycrypt/src)
    elseif(A1_VARIANT STREQUAL "btclassic")
        #  LM-D-4（後半・2026-08-08）: BT Classic SPP(W3、LX6専用、Bluedroidホスト)。
        #  probe_bluedroid_classic_espidf_esp32.sh で確認済みの CFLAGS 構成を
        #  CMake へ写す。probe は
        #    $LIBC_OVERRIDE_INC $CLASSIC_OVERRIDE_INC $FMP3_INC $BLUEDROID_INC $BASE_INC
        #  の順で -I を渡していた（libc/classic override が最優先＝sys/errno.h の
        #  TLS版シャドー対策・BR/EDRパッチ選択のため）。ここでは WIFI_INC の**先頭**へ
        #  prepend する（WIFI_INC は上のパースループで BASE_INC 相当を既に持っている）。
        list(PREPEND WIFI_INC
            "${R}/esp/bt/classic/libc_override"
            "${R}/esp/bt/classic/sdkconfig_override")
        #  BlueDroidホストの include（BTROOT=esp-idf/components/bt/host/bluedroid 配下）。
        set(_btroot ${A1_ESPIDF}/components/bt/host/bluedroid)
        list(APPEND WIFI_INC
            ${_btroot}/bta/include ${_btroot}/bta/ar/include ${_btroot}/bta/dm/include
            ${_btroot}/bta/gatt/include ${_btroot}/bta/jv/include ${_btroot}/bta/sdp/include
            ${_btroot}/bta/sys/include ${_btroot}/device/include ${_btroot}/hci/include
            ${_btroot}/btc/profile/esp/include ${_btroot}/btc/profile/std/include ${_btroot}/btc/include
            ${_btroot}/stack/btm/include ${_btroot}/stack/gap/include ${_btroot}/stack/gatt/include
            ${_btroot}/stack/l2cap/include ${_btroot}/stack/sdp/include ${_btroot}/stack/smp/include
            ${_btroot}/stack/rfcomm/include ${_btroot}/stack/obex/include ${_btroot}/stack/goep/include
            ${_btroot}/stack/include ${_btroot}/common/include ${_btroot}/config/include ${_btroot}/api/include
            ${_btroot}/api/include/api
            ${A1_ESPIDF}/components/bt/common/osi/include
            ${A1_ESPIDF}/components/bt/common/btc/include
            ${A1_ESPIDF}/components/bt/common/btc/profile/esp/include
            ${A1_ESPIDF}/components/bt/common/btc/profile/esp/blufi/include
            ${A1_ESPIDF}/components/bt/common/api/include/api
            ${A1_ESPIDF}/components/bt/common/hci_log/include
            ${A1_ESPIDF}/components/esp_common/include)
        #  OFLAGS（archive build_seam_s3_bt_classic_spp_espidf_esp32.sh・
        #  probe_bluedroid_classic_espidf_esp32.sh の DEFS を統合）:
        list(APPEND WIFI_COPT
            -DTOPPERS_BOOT_SEAM -DTOPPERS_ESPIDF_SUPPLY -DTOPPERS_LX6_PROCEED_TO_KERNEL
            -Dshared_periph_module_t=periph_module_t
            -DCONFIG_ESP_COEX_ENABLED -DCONFIG_BT_ENABLED -DCONFIG_BT_BLUEDROID_ENABLED=1
            -DNVS_NS_NAME_MAX_SIZE=16
            #  esp/shim/esp_shim.c・esp_shim_cfg.h が既に持つ
            #  `#if defined(TOPPERS_BT_HOST_NIMBLE) || defined(TOPPERS_ESP32_BT_BLUEDROID_CLASSIC)`
            #  分岐を有効化する（W3向けに以前のセッションで先回りして仕込まれていた）。
            -DTOPPERS_ESP32_BT_BLUEDROID_CLASSIC
            #  実 ESP-IDF では esp_common/include/esp_bit_defs.h（BIT() 等）は CMake の
            #  コンポーネント公開 include として全コンポーネントへ暗黙に見える。本ポートは
            #  gcc を直接叩くため -include で再現する（btc_main.c が無 #include で BIT() を使う。
            #  probe_bluedroid_classic_espidf_esp32.sh と同じ対処）。
            "SHELL:-include ${A1_ESPIDF}/components/esp_common/include/esp_bit_defs.h")
        #  configure.rb -a のディレクトリ（cfg include ＆ compiler -I の第2群）。
        set(WIFI_ADIRS
            ${R}/fmp3/test_ovr ${R}/esp/app ${R}/esp/shim ${R}/esp/wifi/hal_src
            ${R}/esp/boot ${R}/esp/bt ${R}/esp/bt/classic)
    else()
        #  wifi: スクリプトが incflags の後に足す追加分（S3/LX6 共通）:
        #    -I$REPO/esp/bt/stub/include
        #    -DTOPPERS_BOOT_SEAM -DTOPPERS_ESPIDF_SUPPLY -DTOPPERS_ESPIDF_WIFI_BLOB
        #    -Dshared_periph_module_t=periph_module_t -Dwifi_nan_sync_config_t=wifi_nan_config_t
        #    ＋（LX6 のみ）-DTOPPERS_LX6_PROCEED_TO_KERNEL
        #    ＋ 認証情報（wifi_credentials.sh）
        list(APPEND WIFI_INC "${R}/esp/bt/stub/include")
        list(APPEND WIFI_COPT
            -DTOPPERS_BOOT_SEAM -DTOPPERS_ESPIDF_SUPPLY -DTOPPERS_ESPIDF_WIFI_BLOB
            -Dshared_periph_module_t=periph_module_t
            -Dwifi_nan_sync_config_t=wifi_nan_config_t)
        if(A1_CHIP STREQUAL "esp32")
            list(APPEND WIFI_COPT -DTOPPERS_LX6_PROCEED_TO_KERNEL)
        endif()
        #  LM-D-4（2026-08-08）: A1_WPA_HWCRYPTO=ON のとき、HWエンジンが実際に
        #  経由されたことを実機で確かめる自己完結ベンチ（esp/app/hwcrypto_sha_bench.c、
        #  ネットワーク不要・mbedtls_sha256/aes をローカルバッファへ適用するだけ）を
        #  有効化する。既定 OFF（A1_WPA_HWCRYPTO も既定OFF）なので golden へは届かない。
        if(A1_WPA_HWCRYPTO)
            list(APPEND WIFI_COPT -DHWCRYPTO_SHA_BENCH)
        endif()

        #  認証情報（存在すれば classic 同様に注入。無ければ既定 CHANGE_ME_* のまま）。
        #
        #  2026-07-30（#54 の対処）: **コマンドラインに値を置かない。**
        #   【何が問題だったか（実測）】`-DWIFI_STA_SSID="…" -DWIFI_STA_PASS="…"` を
        #    WIFI_COPT に入れていたため、**`build.ninja` に SSID と PASS が 66 件ずつ**
        #    現れていた（`compile_commands.json`・`ninja -v` の出力・ビルドログにも同様に出る）。
        #    コミット済みファイルへの PASS 露出は 0 件だったが、**貼り付け 1 回で漏れる形**である。
        #   【対処】configure 時に **build ディレクトリ配下へヘッダを生成**し、
        #    `-include` で強制インクルードする。コマンドラインに出るのは**パスだけ**になる。
        #   【射程（正直に書く）】
        #    - **バイナリからは消えない。**SSID/PASS は `.rodata` に入る（原理的にそう）。
        #    - 生成ヘッダ自体には値が入る。`build/` は gitignore 済みで、
        #      **ファイルの mode を 0600 にする**（同一 PC の他ユーザから隠す）。
        #    - **66 箇所 → 1 箇所**に減らすのが本対処の内容である。
        #   【golden】マクロの値は同じなのでバイナリは変わらないはず。**実測で確かめる**
        #    （wifi 3 構成の sha が対処の前後で不変であること）。
        a1_creds_header_into_copt()

        #  configure.rb -a のディレクトリ（cfg include ＆ compiler -I の第2群）。
        set(WIFI_ADIRS
            ${R}/fmp3/test_ovr ${R}/esp/app ${R}/esp/shim ${R}/esp/wifi/hal_src
            ${R}/esp/boot ${R}/esp/wifi/net ${R}/esp/wifi/net/port)
    endif()
endif()

#
#  fmp3_core へ渡す設定は add_subdirectory(fmp3/fmp3_core) より前に置く（子スコープが
#    親の値を継承 → target.cmake/chip.cmake/arch.cmake が list(APPEND) する）。
#
if(A1_HAS_BLOB)
    #  libfmp3.a も classic 同様 OFLAGS を積む（kernel/arch/target のバイトは
    #  不変だが、cfg が blob variant の .cfg/ヘッダを解決するため include 群が必要）。
    #  target.cmake が TOPPERS_OMIT_TECS を、chip.cmake が OMIT_DATA_INIT を、
    #  fmp3_core が TNUM_PRCID=1 を後で APPEND する。LX6 は TOPPERS_LX6_PROCEED_TO_KERNEL
    #  も全 .o に効くので A1_EXTRA_DEFS で libfmp3.a 側へも注入する。
    set(FMP3_COMPILE_DEFS TOPPERS_BOOT_SEAM ${A1_EXTRA_DEFS})
    set(FMP3_COMPILE_OPTIONS ${WIFI_COPT})
    set(FMP3_INCLUDE_DIRS ${WIFI_INC} ${WIFI_ADIRS})
else()
    #  classic seam の -o は全 .o に効く。三点セットは TOPPERS_BOOT_SEAM を積まないので
    #  ここで FMP3_COMPILE_DEFS の初期値として注入する（LX6 は -DTOPPERS_LX6_PROCEED_TO_KERNEL
    #  も全 .o＝libfmp3.a のカーネル/arch にも効くのでここで注入する）。
    set(FMP3_COMPILE_DEFS TOPPERS_BOOT_SEAM ${A1_EXTRA_DEFS})
    #  cfg パス1が INCLUDE("test_common1.cfg") を解決できるよう test_ovr を
    #  include 探索路の先頭に置く（classic の -a "$REPO/test_ovr $APPDIR" 相当）。
    set(FMP3_INCLUDE_DIRS ${CMAKE_SOURCE_DIR}/fmp3/test_ovr)
    if(A1_VARIANT STREQUAL "m5")
        #  m5_cores3_eval.h 等が "m5_diag_core.h" を quoted include するため
        #  （2026-08-01 に旧 m5_diag.c から分離、実体は m5/shim/）。
        list(APPEND FMP3_INCLUDE_DIRS ${CMAKE_SOURCE_DIR}/m5/shim)
        #  2026-08-03（T-2）: m5 の各 .cfg が "esp_shim_intr_lines.h"
        #  （CPU 割込み線の単一真実源）を quoted include するため。
        #  合成構成（A1_HAS_BLOB 側）では WIFI_ADIRS に既に含まれている。
        list(APPEND FMP3_INCLUDE_DIRS ${CMAKE_SOURCE_DIR}/esp/shim)
        if(A1_M5_APP STREQUAL "cardputer")
            #  cfg が INCLUDE("sample1.cfg") と sample1.h を引く
            list(APPEND FMP3_INCLUDE_DIRS ${CMAKE_SOURCE_DIR}/fmp3/fmp3_core/sample
                                          ${CMAKE_SOURCE_DIR}/esp/console
                                          ${CMAKE_SOURCE_DIR}/esp/demo_cardputer)
        endif()
    endif()
    #  2026-08-05（段12）: shim probe（smp variant）は INCLUDE("esp_shim.cfg")
    #    を解決する必要がある。opt-in の実験ビルド専用で、既定では効かない。
    if(A1_SHIM_PROBE)
        list(APPEND FMP3_INCLUDE_DIRS ${CMAKE_SOURCE_DIR}/esp/shim)
    endif()
endif()

project(a1_seam_consumer C ASM)

#
#  ============================================================================
#  ソースパス非依存化（golden をリポジトリの絶対パスの綴りから切り離す）
#  ----------------------------------------------------------------------------
#  【問題】app_xip.bin が「リポジトリがどの綴りの絶対パスに在るか」で変わっていた。
#   このPCではリポジトリの綴りが 2 通りある（実体 ~/TOPPERS/ESP32/esp32_s3 と
#   symlink ~/TOPPERS/esp32_s3）。`cmake -S` と `cmake --preset` で
#   CMAKE_SOURCE_DIR の綴りが変わり、golden 5 構成が全滅して「回帰」と誤読する事故が
#   実際に起きた（非公開作業記録/20260721-m5-stage2/S7-verification.md §1-2）。
#
#  【機序（実測）】CMake は全ソースを絶対パスでコンパイラへ渡すので `__FILE__` が
#   絶対パスに展開され、assert()／TEST_PROGRAM バナー等を通じて **.rodata に文字列が
#   焼かれる**。綴りが変わると文字列長が変わり、以降のアドレスがずれて .text まで差分に
#   なる。cfg 生成物 cfg1_out.c の `#line "…/xxx.cfg"` も同じ経路（#line が __FILE__ の
#   展開値を差し替える）。つまり原因は cfg 固有ではなく **全コンパイル単位の __FILE__** で
#   あり、cfg_py 側だけを直しても足りない。
#
#  【対処】`-fmacro-prefix-map` で __FILE__ をリポジトリ相対に畳む。
#   - `-ffile-prefix-map` ではなく `-fmacro-prefix-map` を選ぶ。前者は DWARF の
#     パス（-fdebug-prefix-map 相当）まで書き換えるので **gdb/OpenOCD のソース解決が
#     壊れる**。app_xip.bin は objcopy -O binary で DWARF を含まないから、
#     バイト再現性には __FILE__ の畳み込みだけで十分である。
#   - `#line` で注入されたファイル名にも効くことは実測済み（gcc 14.2.0）。
#     ⇒ cfg_py／cfg テンプレート側は無改変でよい。
#   - BINARY_DIR を**後**に書くこと。build/ が SOURCE_DIR の下に在る既定運用
#     （build/<preset>/）では、SOURCE_DIR マップが勝つと生成物の __FILE__ が
#     `build/<preset>/generated/…` になり、今度は **build dir 名**に依存してしまう。
#     gcc の優先順位は「コマンドラインで**後**に現れたマップが勝つ」である
#       （実測 gcc 14.2.0。内部でリストの先頭へ push されるため。
#        `-fmacro-prefix-map=OUTER/=X -fmacro-prefix-map=OUTER/inner/=Y` →
#        OUTER/inner/f.c は Y になり、逆順にすると X になる）。
#       「先に書いた方が勝つ」と誤解して逆順に書くとこの保護が効かない。
#
#  【効果の判定基準】「記録済み golden と一致すること」ではない（__FILE__ の値が
#   変わるので golden 値は必ず変わる）。正しい基準は **異なる綴りのソースパスから
#   建てた app_xip.bin の sha256 が一致すること**。
#  ============================================================================
#  2026-07-30 追加（レビュー A-2・恒久案 (a)）: **実体綴り（REALPATH）のマップも渡す。**
#   【なぜ要るか（実測）】`fmp3/target/*/target.cmake` と `fmp3/arch/xtensa_gcc/common/arch.cmake`
#    は `CMAKE_CURRENT_LIST_DIR` を **REALPATH で正規化**してからソースを並べる（下の :1255 の
#    経緯を参照）。symlink 綴りで起動すると、CMAKE_SOURCE_DIR マップは symlink 綴り・
#    arch/target のソースは実体綴りで渡され、**textual match しないので畳まれない。**
#    実測（2026-07-30・symlink 起動）: core_kernel_impl.o の中は絶対パス 3 本だけで
#    畳まれた相対形が無い（一方 kernel/task.o には両方ある）。
#    訂正（2026-07-30 後追い・レビュー B-6）: **この検査は無効である**
#     （非公開作業記録/20260730-golden-path-independence/RESULT.md §10-3 で訂正済み）。
#     **修正後も同じ出力になる**——当該 TU は元々 __FILE__ を出していないので、
#     「畳まれた相対形が無い」のは当たり前であり、**「マップが効いていない」と
#     「その TU が __FILE__ を出していない」を区別できない。**
#     穴の根拠として**有効なのは次の 1 点だけ**＝ **コマンドラインの綴り不一致**
#     （prefix-map は CMAKE_SOURCE_DIR 綴り／arch ソースは REALPATH 綴りで渡される）。
#     加えて RESULT.md §10-2 が **一時プローブ（__FILE__ を .rodata へ出す）** で
#     NC/PC を実演している（修正前=絶対・修正後=畳まれた）。結論（穴は実在する）は不変。
#   【現状は無害・将来は穴】当該 TU は __FILE__ を .rodata へ出していないので app_xip.bin は
#    綴りに依らない（残存絶対パス 0 本を実測）。**arch 層に assert() が 1 つ入った瞬間、
#    symlink 起動だけ golden から外れる。**
#   【順序】SOURCE → REALPATH → BINARY。BINARY を最後に置く理由は上と同じ。
#    REALPATH を BINARY より後ろに置いてはならない（実体綴りと symlink 綴りが同一の PC では
#    REALPATH マップが SOURCE マップと同一文字列になり、BINARY の保護を奪う）。
#   【同一なら足さない】綴りが 1 通りしか無い PC では同じフラグの重複になるだけなので足さない
#    （コマンドラインを変えない＝ golden への影響を構造的にゼロにする）。
get_filename_component(_a1_src_realpath "${CMAKE_SOURCE_DIR}" REALPATH)
set(_a1_prefix_maps -fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=)
if(NOT "${_a1_src_realpath}" STREQUAL "${CMAKE_SOURCE_DIR}")
    list(APPEND _a1_prefix_maps -fmacro-prefix-map=${_a1_src_realpath}/=)
    message(STATUS "a1: 実体綴りの prefix-map も渡す（symlink 起動の arch/target 層対策・A-2）")
endif()
list(APPEND _a1_prefix_maps -fmacro-prefix-map=${CMAKE_BINARY_DIR}/=)  # 後ろが勝つ
add_compile_options(${_a1_prefix_maps})

#  fmp3_core（libfmp3.a まで）— 三点セットは repo-root target/arch を使う
set(FMP3_TARGET      ${A1_TARGET_NAME})
set(FMP3_TARGET_DIR  ${R}/fmp3/target/${A1_TARGET_NAME})
set(FMP3_LIBRARY_ONLY ON)

#  段15: 利用者が渡した A1_PRC_NUM を、下の分岐が**上書きする前に**控える。
#  （m5 分岐は `set(A1_PRC_NUM 1)` で変数そのものを潰すので、後から比べても
#    「渡された値」は残っていない。実測でこの取り違えを踏んだ＝判定7 が最初 FAIL した。）
if(DEFINED A1_PRC_NUM)
    set(_a1_prcnum_req ${A1_PRC_NUM})
endif()

#  段16（2026-08-05）: blob variant（ble/wifi）の SMP 実験ビルド opt-in。
#  段13 の m5 と同じ形。`-DA1_SMP_EXPERIMENT=ON` のときだけ 2 コアにする。
#  既定は 1 で不変なので golden 10 構成はバイト不変（判定 8 で実証する）。
#  A1_PRC_NUM を**必ず定義する**——blob 分岐の compile-definitions が
#    `TNUM_PRCID=${A1_PRC_NUM}` を使うようになったので、未定義だと空展開で壊れる
#    （段15 のエージェントが「A1_PRC_NUM は blob variant では未定義」と記録していた）。
#  射程は (i) 共存——blob とシムのタスクは PRC1 固定のまま。(ii) は目標にしない。
if(A1_VARIANT STREQUAL "ble")
    if(A1_SMP_EXPERIMENT)
        set(A1_PRC_NUM    2)
        set(FMP3_PRC_NUM  2)
        message(STATUS "A1: SMP 実験ビルド（ble を TNUM_PRCID=2）。非 golden")
    else()
        set(A1_PRC_NUM    1)
        set(FMP3_PRC_NUM  1)
    endif()
    set(FMP3_APPLDIR  ${R}/esp/app)
    set(FMP3_APPLNAME ble_hs_smoke)
elseif(A1_VARIANT STREQUAL "wifi")
    if(A1_SMP_EXPERIMENT)
        set(A1_PRC_NUM    2)
        set(FMP3_PRC_NUM  2)
        message(STATUS "A1: SMP 実験ビルド（wifi を TNUM_PRCID=2）。非 golden")
    else()
        set(A1_PRC_NUM    1)
        set(FMP3_PRC_NUM  1)
    endif()
    set(FMP3_APPLDIR  ${R}/esp/app)
    set(FMP3_APPLNAME wifi_sta)
elseif(A1_VARIANT STREQUAL "btclassic")
    #  LM-D-4（後半）: btclassic は SMP 実験の対象にしていない（archiveの
    #  classic PRC_NUM=1 のまま。LX6 SMP 合成は別作業）。
    set(A1_PRC_NUM    1)
    set(FMP3_PRC_NUM  1)
    set(FMP3_APPLDIR  ${R}/esp/app)
    set(FMP3_APPLNAME bt_classic_spp_smoke)
elseif(A1_VARIANT STREQUAL "m5")
    #  M5 評価アプリ（旧称：表示スモーク。段階1/1-4）。M5GFX は単一コア固定（SHIM_LOCK 規約）なので PRC1。
    #  C++ アプリだが cfg 側（m5_cores3_eval.cfg）は C の smp 系（syslog/banner/serial/
    #  logtask）。C++ オブジェクト（cxx_runtime.cpp + アプリ .cpp）は下で別 OBJECT lib に
    #  分けて C++ フラグでコンパイルし CONSUMER_OBJS へ足す。
    #  段13（2026-08-05）: SMP 実験ビルドの opt-in。
    #  `-DA1_SMP_EXPERIMENT=ON` のときだけ 2 コアにする。既定は 1 で不変なので
    #  golden 10 構成はバイト不変（判定 6 で実証）。
    #  射程は (i) 共存——M5GFX と表示系は PRC1 固定のまま。(ii) スタックの
    #    SMP 化は目標にしていない（AC 0 節）。
    if(A1_SMP_EXPERIMENT)
        set(A1_PRC_NUM    2)
        set(FMP3_PRC_NUM  2)
        message(STATUS "A1: SMP 実験ビルド（m5 を TNUM_PRCID=2）。非 golden")
    else()
        set(A1_PRC_NUM    1)
        set(FMP3_PRC_NUM  1)
    endif()
    #  2026-07-22: M5 の app を選べるようにした（既定は従来どおり診断・評価アプリ）。
    #    -DA1_M5_APP=demo … m5/app/m5_cores3_demo（**使い方を示すデモ**。
    #      FMP3 の同期オブジェクトを使った 2 タスク構成。診断・AC・NC は入っていない）
    #    -DA1_M5_APP=eval（既定）… m5/app/m5_cores3_eval（**診断・評価アプリ**。
    #      旧称 m5_display_smoke（2026-08-01 改称）。AC 判定・NC・生存記録・
    #      begin 段階トレース等を持つ回帰資産）
    #  2 つを分けている理由: 診断アプリはサンプルとして読めず、サンプルに診断を混ぜると
    #    「サンプルの都合で診断を壊す」圧力がかかるため。共有はしない（多少の重複は許容）。
    #  A1_M5_APP は冒頭で確定・検証済み（A1_HAS_BLOB がそれに依存するため）。
    if(A1_M5_APP STREQUAL "demo")
        set(FMP3_APPLDIR  ${R}/m5/app/m5_cores3_demo)
        set(FMP3_APPLNAME m5_cores3_demo)
    elseif(A1_M5_APP STREQUAL "eval")
        set(FMP3_APPLDIR  ${R}/m5/app/m5_cores3_eval)
        set(FMP3_APPLNAME m5_cores3_eval)
    elseif(A1_M5_APP STREQUAL "wifi")
        #  アプリ .c は m5_cores3_eval.c のまま（main_task はそちらが持ち、
        #    AC 完了後に wifi_sta_run() を呼ぶ）。ここで選ぶのは **cfg だけ**である。
        set(FMP3_APPLDIR  ${R}/m5/app/m5_wifi_smoke)
        set(FMP3_APPLNAME m5_wifi_smoke)
    elseif(A1_M5_APP STREQUAL "factory")
        set(FMP3_APPLDIR  ${R}/m5/app/m5_factory_demo)
        set(FMP3_APPLNAME m5_factory_demo)
    elseif(A1_M5_APP STREQUAL "cardputer")
        #  Cardputer ADV sample1 展示デモ（2026-11-17）。設計
        #  非公開作業記録/20261117-cardputer-sample1-demo/DESIGN.md
        set(FMP3_APPLDIR  ${R}/esp/demo_cardputer/app/cardputer_sample1)
        set(FMP3_APPLNAME cardputer_sample1)
        #  cardputer_m5.h（C と C++ の両方から引く）。以降に作るターゲットだけに効く。
        include_directories(${R}/esp/demo_cardputer ${R}/esp/demo_cardputer/logo ${R}/esp/console ${R}/fmp3/fmp3_core/sample)
    endif()
    message(STATUS "M5 app: ${A1_M5_APP} (${FMP3_APPLNAME})")
else()
    #  smp variant のアプリはパラメタ化（classic build_seam の APP/APPDIR/CFGOPT/PRC_NUM
    #  に相当）。test スイートを CMake seam で任意アプリビルド可能にするため（F4・A3後）。
    #    A1_APP     : アプリ .c の basename（既定 test_int1）
    #    A1_APPDIR  : アプリ .c/.cfg のディレクトリ（既定 fmp3_core/test）
    #    A1_APP_CFG : cfg basename（既定 = A1_APP。test_cpuexc* は共有 test_cpuexc を指定）
    #    A1_PRC_NUM : プロセッサ数（既定 2）
    #  fmp3_core は cfg を ${FMP3_APPLDIR}/${FMP3_APPLNAME}.cfg で引く（fmp3_core
    #    CMakeLists:234）ので、cfg basename(FMP3_APPLNAME) と app .c(下の _seam_srcs)を
    #    分離して cpuexc の「app=test_cpuexc1・cfg=test_cpuexc」を表現する。
    if(NOT DEFINED A1_APP)
        set(A1_APP test_int1)
    endif()
    if(NOT DEFINED A1_APPDIR)
        set(A1_APPDIR ${R}/fmp3/fmp3_core/test)
    endif()
    if(NOT DEFINED A1_APP_CFG)
        set(A1_APP_CFG ${A1_APP})
    endif()
    if(NOT DEFINED A1_PRC_NUM)
        set(A1_PRC_NUM 2)
    endif()
    set(FMP3_PRC_NUM  ${A1_PRC_NUM})
    set(FMP3_APPLDIR  ${A1_APPDIR})
    set(FMP3_APPLNAME ${A1_APP_CFG})
endif()

#
#  ============================================================================
#  段15（2026-08-05）: クロスコア排他の既定を **安全側**にする（opt-in → opt-out）
#  ============================================================================
#  【何が問題だったか】段10（newlib malloc）・段12（esp_shim）・段14（m5_heap）で
#  入れた 3 つの排他は「`TNUM_PRCID >= 2` **かつ** opt-in フラグ」の 2 段ゲートで、
#  **opt-in の既定が OFF** だった。⇒ **2 コアで建てたのに排他が 1 つも効かない構成が
#  普通に作れる。** 壊れ方は段10/12/14 の NC が示したとおり `Guru Meditation` か
#  ハングで、**現場から原因が読めない**。これは fail-open であり、
#  `docs/development-guidelines.md:105`「fail-open になる形のスタブを書かない」に反する。
#
#  【どう直したか】**2 コアなら既定 ON**。明示的に `OFF` を渡せば切れる（＝opt-out）。
#  切る手段を残すのは、段10/12/14 の NC 腕（排他を外して壊れることの実演）に要るため。
#
#  【鍵に FMP3_PRC_NUM を選んだ理由】**全 variant の分岐がこれを設定する**唯一の変数
#  である（`A1_PRC_NUM` は blob variant では未定義のまま。上の分岐を参照）。
#  ⇒ 1 コア構成では必ず OFF になり、**golden 10 構成には構造的に届かない**
#  （10 構成はすべて 1 コア。判定3 で実測する）。
#
if(FMP3_PRC_NUM GREATER_EQUAL 2)
    set(_a1_xcore_default ON)
else()
    set(_a1_xcore_default OFF)
endif()
foreach(_f A1_XCORE_MALLOC_LOCK A1_SHIM_XCORE_LOCK A1_M5_HEAP_XCORE_LOCK)
    if(NOT DEFINED ${_f})
        set(${_f} ${_a1_xcore_default})
    endif()
endforeach()
#  2 コアなのに切っているビルドは**黙って通さない**。NC 腕は撃てるが、
#    「切ったつもりが無い」まま fail-open になることは防ぐ。
if(_a1_xcore_default)
    foreach(_f A1_XCORE_MALLOC_LOCK A1_SHIM_XCORE_LOCK A1_M5_HEAP_XCORE_LOCK)
        if(NOT ${_f})
            message(WARNING
                "段15: TNUM_PRCID>=2 なのに ${_f}=OFF が明示されている。"
                "この構成のクロスコア排他は**効かない**（段10/12/14 の NC と同じ状態）。"
                "NC を撃つ意図でないなら OFF を外すこと。")
        endif()
    endforeach()
endif()

#
#  A1_PRC_NUM の黙殺をやめる（段15）。
#  【何が問題だったか】`ble`/`wifi` は `FMP3_PRC_NUM` に 1 を無条件代入し、`m5` も
#  `A1_SMP_EXPERIMENT` が無ければ `A1_PRC_NUM` を 1 で上書きする。⇒ 利用者が
#  `-DA1_PRC_NUM=2` を渡しても**警告なく 1 コアになる**（「2 コアにしたつもりが 1 コア」）。
#  【エラーにしない理由】既存の呼び出し（preset・台本）を壊さないため。**気付ける**
#  ことが目的なので警告で足りる。
#
if(DEFINED _a1_prcnum_req AND NOT "${_a1_prcnum_req}" STREQUAL "${FMP3_PRC_NUM}")
    message(WARNING
        "段15: -DA1_PRC_NUM=${_a1_prcnum_req} は無視され、この variant (${A1_VARIANT}) は "
        "FMP3_PRC_NUM=${FMP3_PRC_NUM} で建つ。"
        "2 コアにするには -DA1_SMP_EXPERIMENT=ON を使うこと"
        "（段16 で ble/wifi も対応した。対応したのは『2 コアで建つ』ことであって、"
        "実機で検証したのは seam-s3-ble のみ）。")
endif()

add_subdirectory(fmp3/fmp3_core)

#
#  ============================================================================
#  クロスコア排他マクロの配布（フェーズ3 段3-1・2026-08-06）
#  ============================================================================
#
#  【何が問題だったか】段12/段15 はこれらのマクロを
#  `target_compile_definitions(seam_objs PRIVATE ...)` で付けていた。しかし
#  合成構成（A1_M5_WIFI）では、排他を要求するソースの多くが seam_objs では
#  ない別ターゲットでコンパイルされる。2 コアビルドの build.ninja 実測:
#
#      esp/shim/esp_shim.c              -> seam_wifi_objs   （マクロ届かず）
#      esp/shim/esp_shim_bt_crit_wifi.c -> seam_wifi_objs
#      esp/wifi/hal_src/periph_ctrl.c   -> seam_wifi_objs
#      esp/wifi/hal_src/phy_init.c      -> seam_wifi_objs
#      m5/compat/esp_shim_m5_ext.c      -> m5_gfx_objs      （マクロ届かず）
#      m5/shim/m5_kernel_shim.c         -> m5_gfx_objs
#      m5/shim/m5_heap.c                -> seam_objs        （届いていた）
#
#  ⇒ 段15 が「A1_SHIM_PROBE の入れ子から出した」のと同型の穴が、
#    今度は「ターゲットの取り違え」という形で残っていた。実測記録は
#    非公開作業記録/20260806-phase3-1-smp-m5wifi/logs/NC-scan-before.txt。
#
#  【どう直したか】ターゲットを列挙するのをやめ、ディレクトリスコープで配る。
#  列挙は必ず漏れ、漏れても警告が出ない（統合レビュー §10 規則2）。
#  置き場所は add_subdirectory(fmp3/fmp3_core) の直後:
#    - これより前に置くと fmp3_core のカーネルソースにも届き、
#      2 コア golden（seam-s3-smp / seam-lx6-smp）を動かす risk がある。
#    - これより後・消費側ターゲット生成（seam_objs 以降）より前なら、
#      消費側のすべてのターゲットに届く。
#
#  【1 コア golden に届かないこと】A1_SHIM_XCORE_LOCK / A1_M5_HEAP_XCORE_LOCK は
#  FMP3_PRC_NUM >= 2 のときだけ既定 ON（上の既定値算出ブロック）。10 構成の
#  うち 8 構成は 1 コアなので構造的に OFF。残る 2 構成（seam-s3-smp /
#  seam-lx6-smp）は従来 seam_objs にだけ付いていたものが全ターゲットへ広がる
#  ため、バイト不変であることを実測で確かめる（AC の GATE）。
#
#  【この配布が「届いた」ことの検査】マクロを要求するソース側には
#  `#if (TNUM_PRCID >= 2) && !defined(...)` の #error が入っている
#  （フェーズ1 1-1）。配布が漏れれば 2 コアビルドが止まる＝fail-closed。
#  加えて 非公開作業記録/20260806-phase3-1-smp-m5wifi/scan_xcore_defines.py が
#  build.ninja の実体から「どのターゲットに届いたか」を機械的に出す。
#
if(A1_SHIM_XCORE_LOCK)
    add_compile_definitions(ESP_SHIM_XCORE_LOCK=1)
endif()
if(A1_M5_HEAP_XCORE_LOCK)
    add_compile_definitions(M5_HEAP_XCORE_LOCK=1)
endif()

#
#  フェーズ3 段3-3（2026-08-06）: ESP_SHIM_XCORE_NOTLINKED
#
#  「2 コアで安全な実装を持たないが、この構成ではリンクされないので露出しない」
#  と主張している箇所の #error を降ろすためのマクロ。対象と根拠の正本は
#  cmake/a1_xcore_notlinked.conf（記号一覧もそこにしか無い）。
#
#  2026-08-14（A-3）: **現在この論法に頼っている箇所は 0 件**である
#  （M5CRIT=2026-08-08・M5QUE/ATOMIC64=2026-08-14 に、いずれも実装そのものを
#  2 コア安全にしたため。conf は EMPTY 宣言つきで空）。マクロと配線は残す
#  ——将来また「この構成では出ない」と言いたくなったときに、根拠を conf へ
#  書けば機械が毎回確かめる、という仕組みごと残しておくためである。
#  実際に必要だったことの実測: LX6/S3 とも 2 コアの m5+factory 構成では
#  m5_que_*（と S3 では __atomic_fetch_*_8）が**ELF に実在する**ので、
#  旧 conf を当てると本監査は FAIL する（非公開作業記録/20260814-m5que-atomic64-xcore/）。
#
#  ESP_SHIM_ALLOW_XCORE_UNSAFE との違い（混同しないこと）:
#    ESP_SHIM_ALLOW_XCORE_UNSAFE … NC 腕。「危険なまま撃つ」宣言であり、
#                                   検査の裏付けは無い。手で渡す。
#    ESP_SHIM_XCORE_NOTLINKED    … 「リンクされないから安全」の主張。
#                                   リンク時に a1_xcore_notlinked_audit.sh が
#                                   ELF を見て毎回確かめる（外れれば FAIL）。
#  前者は後者を含意しない（独立した 2 つの機構である）。
#
#  2 コアなら既定 ON。1 コアでは対象実装は正しいので不要（監査も SKIP する）。
#  golden 10 構成はすべて 1 コアなので構造的に届かない。
#
if(FMP3_PRC_NUM GREATER_EQUAL 2)
    add_compile_definitions(ESP_SHIM_XCORE_NOTLINKED=1)
endif()

#
#  ここから消費側（最終 ELF を作る側）が自前で持つオブジェクト群。
#  classic の -S "$SOBJS" ＋ library ＋ app ＋ start ＋（S3のみ）flash_cache_init に相当。
#

#  生成物（kernel_cfg.h / offset.h）の置き場所は fmp3_core CMakeLists の
#  CFG_GEN_DIR = ${CMAKE_BINARY_DIR}/generated。
set(GEN_DIR ${CMAKE_BINARY_DIR}/generated)

#  classic の共通コンパイルフラグをそのまま写した INTERFACE ライブラリ。
#  include 順は golden に一致させる。Xtensa の arch/target は repo-root 直参照
#  （2026-07-20 classic 全廃で setup_fmp3_links.sh 廃止＝fmp3_core/arch|target の
#  symlink を撤去。三点セット target.cmake は CMAKE_CURRENT_LIST_DIR の REALPATH で
#  自己解決するので symlink 経由でも実体は同一だった＝パス張替で app_xip.bin は不変）。
add_library(seam_common INTERFACE)
target_compile_options(seam_common INTERFACE -O2 -Wall -g -mlongcalls)

#
#  ============================================================================
#  合成構成（A1_M5_WIFI）の分岐について — 実測で判った落とし穴
#  ============================================================================
#  【何が起きたか】合成構成で `A1_HAS_BLOB=ON` にした結果、`seam_common` が
#  「blob の味」になり、その include が **M5GFX の C++ TU にも流れた**。すると
#      esp/config/esp32/hal_stub_include/stdlib.h
#  （malloc/free 等 10 個だけを宣言する**スタブ**）が newlib の `stdlib.h` を
#  **shadow** し、`<cstdlib>` が `using ::div_t;` で落ちる（実測 200 行超のエラー）。
#  C の Wi-Fi TU には無害だが、**C++ には致命的**である。
#
#  【対処】**合成構成では `seam_common` を「m5 の味」のままにする**。
#  Wi-Fi 側の TU（esp/shim・esp/wifi）は下の `seam_wifi_common` を使い、
#  そちらにだけ WIFI_INC/WIFI_COPT を積む。
#  これは新しい INTERFACE ターゲットの追加であって、golden 5 構成が使う
#    `seam_common` の中身は 1 バイトも変えない。
#  ============================================================================
if(A1_HAS_BLOB AND NOT A1_M5_WIFI)
    #  blob variant: classic consumer 命令列の順に一致させる。
    #    -O2 -Wall -g <WIFI_COPT(=-D/-W/-include, incflags の -I を除く)> -mlongcalls
    #    -DTOPPERS_OMIT_TECS -DOMIT_DATA_INIT -DTNUM_PRCID=1 <A1_EXTRA_DEFS>
    #    <WIFI_INC> <fmp3 base includes> <-a dirs> <GEN> <tecs_kernel>
    #  N-1 修正（2026-07-20 レビュー P-1）: A1_EXTRA_DEFS を消費側 seam_common にも積む。
    #    これを欠くと A1_CONSOLE_USJ=ON（→A1_EXTRA_DEFS に TOPPERS_S3_CONSOLE_USJ）が
    #    libfmp3/cfg（FMP3_COMPILE_DEFS）にだけ効き、消費側 chip_serial.o 等に効かず、
    #    コンソール実体と USART_INTNO が分裂する（wifi/ble variant のみ発症）。非 blob 分岐は
    #    元から A1_EXTRA_DEFS を積んでいた（下記 else）。TOPPERS_BOOT_SEAM は blob 分岐では
    #    WIFI_COPT が既に持つ（重複 -D は無害）。LX6-wifi の A1_EXTRA_DEFS=
    #    TOPPERS_LX6_PROCEED_TO_KERNEL も WIFI_COPT が既に持つため重複だが無害（バイト不変）。
    #  段16（2026-08-05）: `TNUM_PRCID=1` の定数埋め込みをやめた。
    #  これが埋まっている限り、`FMP3_PRC_NUM` を 2 にしても**消費側だけ 1 コアの
    #    まま**という分裂が起きる（libfmp3/cfg は 2 コア、消費側は 1 コア）。
    #    段15 の警告文「ble/wifi の 2 コア化は未対応（TNUM_PRCID=1 が固定で
    #    埋まっている）」はこの行を指していた。
    #  既定では `A1_PRC_NUM` は 1 なので**バイト不変**（判定 8 で実証する）。
    target_compile_options(seam_common INTERFACE ${WIFI_COPT})
    target_compile_definitions(seam_common INTERFACE
        TOPPERS_OMIT_TECS OMIT_DATA_INIT TNUM_PRCID=${A1_PRC_NUM} ${A1_EXTRA_DEFS})
    target_include_directories(seam_common INTERFACE
        ${WIFI_INC}
        ${R}/fmp3/fmp3_core/include
        ${R}/fmp3/target/${A1_TARGET_NAME}
        ${R}/fmp3/arch/xtensa_gcc/${A1_ARCH_CHIP}
        ${R}/fmp3/arch/xtensa_gcc/common
        ${R}/fmp3/fmp3_core/arch/gcc
        ${R}/fmp3/fmp3_core
        ${WIFI_ADIRS}
        ${GEN_DIR}
        ${R}/fmp3/fmp3_core/tecs_kernel)
else()
    target_compile_definitions(seam_common INTERFACE
        TOPPERS_BOOT_SEAM TOPPERS_OMIT_TECS OMIT_DATA_INIT TNUM_PRCID=${A1_PRC_NUM} ${A1_EXTRA_DEFS})
    target_include_directories(seam_common INTERFACE
        ${R}/fmp3/fmp3_core/include
        ${R}/fmp3/target/${A1_TARGET_NAME}
        ${R}/fmp3/arch/xtensa_gcc/${A1_ARCH_CHIP}
        ${R}/fmp3/arch/xtensa_gcc/common
        ${R}/fmp3/fmp3_core/arch/gcc
        ${R}/fmp3/fmp3_core
        ${R}/fmp3/test_ovr
        ${R}/fmp3/fmp3_core/test
        ${GEN_DIR}
        ${R}/fmp3/fmp3_core/tecs_kernel)
    if(A1_VARIANT STREQUAL "m5")
        #  m5_cores3_eval.c / m5_diag_investigate.c が "m5_diag_core.h" を
        #  quoted include するため（2026-08-01 に旧 m5_diag.c から分離、
        #  実体は m5/shim/）。
        target_include_directories(seam_common INTERFACE ${R}/m5/shim)
    endif()
endif()

#
#  合成構成（段階1(a)）の Wi-Fi 側 TU 用フラグ。上の blob 分岐と**同じ内容**だが、
#  **M5GFX の C++ TU へは流れない**（seam_common ではなく本ターゲットを使う）。
#
if(A1_M5_WIFI)
    add_library(seam_wifi_common INTERFACE)
    #  段16（2026-08-05）: 上の blob 分岐と**同じ理由**で定数埋め込みをやめた。
    #  これを直さないと、m5-wifi 合成構成を 2 コアにしたとき
    #    「Wi-Fi 側 TU だけ 1 コアの定義でコンパイルされる」という分裂が残る
    #    （＝いま blob 分岐で直したのと同じ穴が、こちらに残る）。
    #  ただし **m5-wifi の 2 コア化そのものは本段で検証していない**
    #    （本段の被験は `seam-s3-ble`）。既定は 1 なのでバイト不変。
    target_compile_options(seam_wifi_common INTERFACE -O2 -Wall -g -mlongcalls ${WIFI_COPT})
    target_compile_definitions(seam_wifi_common INTERFACE
        TOPPERS_BOOT_SEAM TOPPERS_OMIT_TECS OMIT_DATA_INIT TNUM_PRCID=${A1_PRC_NUM} ${A1_EXTRA_DEFS})
    target_include_directories(seam_wifi_common INTERFACE
        ${WIFI_INC}
        ${R}/fmp3/fmp3_core/include
        ${R}/fmp3/target/${A1_TARGET_NAME}
        ${R}/fmp3/arch/xtensa_gcc/${A1_ARCH_CHIP}
        ${R}/fmp3/arch/xtensa_gcc/common
        ${R}/fmp3/fmp3_core/arch/gcc
        ${R}/fmp3/fmp3_core
        ${WIFI_ADIRS}
        ${GEN_DIR}
        ${R}/fmp3/fmp3_core/tecs_kernel)
endif()

#  --- app + syssvc + library + SOBJS（すべて非 ALLFUNC・同一フラグ） ---
#  chip_serial.c は FMP3_SYSSVC_TARGET_C_FILES（子スコープに閉じるので消費側が自前で持つ）。
if(A1_VARIANT STREQUAL "ble")
    #  classic build_seam_s3_ble_espidf_esp32s3.sh の -S SOBJS ＋ app ＋ syssvc ＋
    #  library ＋ chip_serial(_sio) ＋ NimBLE host 一式（89 個。flash_cache_init/start は別扱い）。
    set(_seam_srcs
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/util/src/addr.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/ext/tinycrypt/src/aes_encrypt.c
        ${R}/fmp3/fmp3_core/syssvc/banner.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_att.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_att_clt.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_att_cmd.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_att_svr.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_eddystone.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_gap.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_gattc.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_gatts.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_gatts_lcl.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_adv.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_atomic.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_cfg.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_conn.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_flow.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_hci.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_hci_cmd.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_hci_evt.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_hci_util.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_id.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_log.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_mbuf.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_misc.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_mqueue.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_periodic_sync.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_pvcy.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_resolv.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_shutdown.c
        ${R}/esp/app/ble_hs_smoke.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_startup.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_hs_stop.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_ibeacon.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_l2cap.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_l2cap_coc.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_l2cap_sig.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_l2cap_sig_cmd.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_sm.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_sm_alg.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_sm_cmd.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_sm_lgcy.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_sm_sc.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_store.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/store/config/src/ble_store_config.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_store_util.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/services/gap/src/ble_svc_gap.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/services/gatt/src/ble_svc_gatt.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/host/src/ble_uuid.c
        ${R}/esp-idf/components/bt/porting/mem/bt_osi_mem.c
        ${R}/esp/bt/bt_shim.c
        ${R}/esp/bt/bt_stubs.c
        ${R}/fmp3/arch/xtensa_gcc/esp32s3/chip_serial.c
        ${R}/fmp3/arch/xtensa_gcc/esp32s3/chip_serial_sio.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/ext/tinycrypt/src/cmac_mode.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/ext/tinycrypt/src/ecc.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/ext/tinycrypt/src/ecc_dh.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/porting/nimble/src/endian.c
        ${R}/esp/shim/esp_coex_adapter.c
        ${R}/esp-idf/components/bt/host/nimble/esp-hci/src/esp_nimble_hci.c
        ${R}/esp/shim/esp_shim.c
        #  段1（2026-08-04）: ミューテックスの実体（動的生成 acre_mtx/del_mtx）。
        #  esp_shim.c から分離した＝`esp_shim.c` をリンクする全構成で必須。
        #  記録: `非公開作業記録/20260804-dcre-stage1-mtx/`
        ${R}/esp/shim/esp_shim_mtx.c
        #  段2（2026-08-04）: セマフォの生成／削除（動的生成 acre_sem/del_sem）。
        #  同上＝`esp_shim.c` をリンクする全構成で必須（take/give は esp_shim.c のまま）。
        #  記録: `非公開作業記録/20260804-dcre-stage2-sem/`
        ${R}/esp/shim/esp_shim_sem.c
        #  段4（2026-08-04）: タスクの生成／起動／回収（動的生成 acre_tsk/mact_tsk/del_tsk）。
        #  同上＝`esp_shim.c` をリンクする全構成で必須（スタックは本 TU が静的に供給する）。
        #  記録: `非公開作業記録/20260804-dcre-stage4-tsk/`
        ${R}/esp/shim/esp_shim_tsk.c
        ${R}/esp/shim/esp_shim_blobglue.c
        #  2026-08-03（統合レビュー A-2）: ISR/CPUロック文脈の「取れなかった」を
        #  「空」に畳まないための3値API＋診断。
        #  2026-08-03 時点は **ble 構成にだけ**足していた。理由は
        #  「呼ぶのは bt.c（libbt_hal.a）と NimBLE の npl_os_freertos.c だけで、
        #   wifi へ足すと（当時 T-1 未決だった）wifi golden が動くから」。
        #  **2026-08-04 に wifi / m5-wifi へも足した**（非公開作業記録/20260804-coex-ectx/）:
        #  `esp/shim/esp_coex_adapter.c` の同型欠陥を同じ 3 値 API へ載せ替えたため、
        #  coex をリンクする構成すべてで本 TU が要る（未定義参照になる）。
        #  T-1 の基準線は `非公開作業記録/20260804-golden-matrix-baseline/matrix-10cfg.txt`
        #  として 10 構成分が刻印つきで確定済み＝保留の理由は消えた。
        ${R}/esp/shim/esp_shim_isr_ctx.c
        #  2026-08-04: BT 系統のキュー実体（ISR から受信できるリング）。
        #  `esp/bt/stub/include/freertos/queue.h` の写像先＝`libbt_hal.a` と
        #  `npl_os_freertos.c` の両方がこれを参照する（無条件写像・分岐なし）。
        #  記録: `非公開作業記録/20260804-bthal-ring/`
        #  ble 構成にだけ足す（wifi 系統のキューは従来どおり DTQ 実体のまま＝
        #   T-1 未解決の wifi golden に 1 バイトも届かせない）。
        ${R}/esp/shim/esp_shim_ring.c
        ${R}/esp/shim/esp_shim_libc.c
        ${R}/esp/shim/esp_timer_shim.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/transport/esp_ipc_legacy/src/hci_esp_ipc_legacy.c
        ${R}/fmp3/fmp3_core/library/log_output.c
        ${R}/fmp3/fmp3_core/syssvc/logtask.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/porting/nimble/src/mem.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/porting/nimble/src/nimble_port.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/porting/npl/freertos/src/nimble_port_freertos.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/porting/npl/freertos/src/npl_os_freertos.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/porting/nimble/src/os_mbuf.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/porting/nimble/src/os_mempool.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/porting/nimble/src/os_msys_init.c
        ${R}/esp/wifi/hal_src/periph_ctrl.c
        ${R}/esp/wifi/hal_src/phy_common.c
        ${R}/esp/wifi/hal_src/phy_init.c
        ${R}/esp/wifi/hal_src/phy_init_data.c
        ${R}/esp/wifi/hal_src/phy_lib_printf.c
        ${R}/esp/boot/seam_s3_appdesc.c
        ${R}/fmp3/fmp3_core/syssvc/serial.c
        ${R}/fmp3/fmp3_core/syssvc/serial_cfg.c
        ${R}/fmp3/fmp3_core/library/strerror.c
        ${R}/fmp3/fmp3_core/syssvc/syslog.c
        ${R}/fmp3/fmp3_core/library/t_perror.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/nimble/transport/src/transport.c
        ${R}/esp-idf/components/bt/host/nimble/nimble/ext/tinycrypt/src/utils.c
        ${R}/fmp3/fmp3_core/library/vasyslog.c
        ${R}/esp/shim/wifi_stubs.c)
    #  LM-D-3 の HCI 観測（--wrap の受け皿）。診断ビルドにだけ足す。
    if(A1_BT_VHCI_DIAG)
        list(APPEND _seam_srcs ${R}/esp/bt/bt_hci_wrap_diag.c)
    endif()
    #  合成（A1_BLE_WIFI・2026-08-07）: BLE 稼働中に Wi-Fi STA を起こすために、
    #  ble 構成には入っていない Wi-Fi 側のシム／HAL を足す。
    #  lwIP/DHCP は足さない（測るのは coex の調停であって IP 疎通ではない）。
    if(A1_BLE_WIFI)
        list(APPEND _seam_srcs
            ${R}/esp/app/wifi_coex_bringup.c
            ${R}/esp/shim/esp_wifi_adapter.c
            ${R}/esp/shim/esp_event_shim.c
            ${R}/esp/wifi/hal_src/wifi_init.c
            ${R}/esp/wifi/hal_src/esp_wifi_regulatory.c
            ${R}/esp/wifi/hal_src/wifi_lib_printf.c)
    endif()
elseif(A1_VARIANT STREQUAL "btclassic")
    #  LM-D-4（後半・2026-08-08）: BT Classic SPP(W3、LX6専用)。
    #  archive build_seam_s3_bt_classic_spp_espidf_esp32.sh の SOBJS
    #    （syslog/banner/serial/serial_cfg/logtask/chip_serial_sio/esp_shim/
    #     esp_shim_libc/esp_shim_blobglue/wifi_stubs/esp_coex_adapter/
    #     periph_ctrl/phy_{common,init,init_data,lib_printf}/flash_cache_init/
    #     bt_shim/bt_stubs/bt_stubs_esp32）に、esp_shim.c が現在必須とする
    #    動的生成分割（esp_shim_{mtx,sem,dtq,tsk}.c）・isr_ctx 3値API・
    #    BTキューのリング写像（esp_shim_ring.c、ble 構成と同じ理由＝
    #    libbt_hal.a と esp_shim 双方が esp_shim_ring_recv を参照する）を
    #    LX6-wifi 構成と同様に追加したもの。
    set(_seam_srcs
        ${R}/esp/app/bt_classic_spp_smoke.c
        ${R}/fmp3/fmp3_core/syssvc/syslog.c
        ${R}/fmp3/fmp3_core/syssvc/banner.c
        ${R}/fmp3/fmp3_core/syssvc/serial.c
        ${R}/fmp3/fmp3_core/syssvc/serial_cfg.c
        ${R}/fmp3/fmp3_core/syssvc/logtask.c
        ${R}/fmp3/fmp3_core/library/log_output.c
        ${R}/fmp3/fmp3_core/library/vasyslog.c
        ${R}/fmp3/fmp3_core/library/t_perror.c
        ${R}/fmp3/fmp3_core/library/strerror.c
        ${R}/fmp3/arch/xtensa_gcc/esp32/chip_serial.c
        ${R}/fmp3/arch/xtensa_gcc/esp32/chip_serial_sio.c
        ${R}/esp/shim/esp_shim.c
        ${R}/esp/shim/esp_shim_mtx.c
        ${R}/esp/shim/esp_shim_sem.c
        ${R}/esp/shim/esp_shim_tsk.c
        ${R}/esp/shim/esp_shim_ring.c
        ${R}/esp/shim/esp_shim_libc.c
        ${R}/esp/shim/esp_shim_blobglue.c
        ${R}/esp/shim/esp_shim_isr_ctx.c
        #  archiveのSOBJSリストには無かった（当時esp_timer_shim.cはまだ存在しない
        #  esp-2以前の時代のもの）が、Bluedroidの osi/alarm.c（→ osi_alarm_wrap.c）が
        #  esp_timer_create/stop/delete/is_active を要求する（実測: 未定義参照）。
        #  ble/wifiと同じ供給元を使う。
        ${R}/esp/shim/esp_timer_shim.c
        ${R}/esp/shim/wifi_stubs.c
        ${R}/esp/shim/esp_coex_adapter.c
        ${R}/esp/bt/bt_shim.c
        ${R}/esp/bt/bt_stubs.c
        ${R}/esp/bt/bt_stubs_esp32.c
        ${R}/esp/wifi/hal_src/periph_ctrl.c
        ${R}/esp/wifi/hal_src/phy_common.c
        ${R}/esp/wifi/hal_src/phy_init.c
        ${R}/esp/wifi/hal_src/phy_init_data.c
        ${R}/esp/wifi/hal_src/phy_lib_printf.c
        ${R}/esp/bt/classic/bluedroid_glue.c
        ${R}/esp/bt/classic/ringbuf_shim.c
        ${R}/esp/boot/flash_cache_init.c)
    if(A1_BTCLASSIC_INIT_DIAG)
        list(APPEND _seam_srcs ${R}/esp/bt/classic/btc_init_wrap_diag.c)
    endif()
    #  Bluedroidホスト107ファイル。静的検証済みリスト
    #    （esp/boot/bluedroid_srcs_classic.txt、probe_bluedroid_classic_espidf_esp32.sh と
    #     同じ単一の真実源）をそのまま読む——CMakeのソース列挙とprobeの検証対象が
    #    乖離しない設計。
    #  ENCODING UTF-8 は必須: 無指定だと file(STRINGS) が strings(1) 的な
    #  「印字可能バイト列」検出に落ち、日本語ヘッダコメントの UTF-8 バイト列を
    #  区切りと誤認して行が壊れる（実測: 3 行のヘッダが 119 要素に分裂した）。
    file(STRINGS ${R}/esp/boot/bluedroid_srcs_classic.txt _a1_bt_relpaths ENCODING UTF-8)
    #  A1_BT_BLUEDROID_SRCS は下（seam_objs 生成後）で picolibc/include の
    #  scope を絞るために再利用する（esp_shim_libc.c 等、同じ seam_objs 内の
    #  非Bluedroidファイルは picolibc/include を見ると壊れる。実測済み——後述）。
    #  basename衝突対策（実測・全数確認済み）: fmp3_core/kernel/{alarm,mutex,semaphore}.c
    #  （TOPPERS機能、libfmp3.aに常時含まれる）と、Bluedroidの
    #  common/osi/{alarm,mutex,semaphore}.cがbasenameで衝突する
    #  （a1_xip_build.cmakeのフラットstaging＝全.oを1ディレクトリへ集約する方式で
    #  fail-closedに検出された）。libfmp3.aの実オブジェクト一覧（xtensa-esp32-elf-ar t）
    #  と本リストを全数突合し、この3件のみであることを確認済み
    #  （非公開作業記録/20260808-lm-d4-btclassic-cmake/README.md）。vendored
    #  （esp-idf submodule）を改名せず、薄いラッパ（esp/bt/classic/osi_*_wrap.c、
    #  中身は#includeのみ）で別basenameを与える。
    set(A1_BT_BASENAME_COLLISIONS "common/osi/alarm.c" "common/osi/mutex.c" "common/osi/semaphore.c")
    set(A1_BT_BLUEDROID_SRCS "")
    foreach(_rp ${_a1_bt_relpaths})
        if(NOT _rp STREQUAL "" AND NOT _rp MATCHES "^#")
            list(FIND A1_BT_BASENAME_COLLISIONS "${_rp}" _a1_bt_collision_idx)
            if(NOT _a1_bt_collision_idx EQUAL -1)
                get_filename_component(_a1_bt_base ${_rp} NAME_WE)
                list(APPEND _seam_srcs ${R}/esp/bt/classic/osi_${_a1_bt_base}_wrap.c)
                list(APPEND A1_BT_BLUEDROID_SRCS ${R}/esp/bt/classic/osi_${_a1_bt_base}_wrap.c)
            else()
                list(APPEND _seam_srcs ${R}/esp-idf/components/bt/${_rp})
                list(APPEND A1_BT_BLUEDROID_SRCS ${R}/esp-idf/components/bt/${_rp})
            endif()
        endif()
    endforeach()
    list(APPEND A1_BT_BLUEDROID_SRCS
        ${R}/esp/bt/classic/bluedroid_glue.c
        ${R}/esp/bt/classic/ringbuf_shim.c)
    unset(_a1_bt_relpaths)
elseif(A1_VARIANT STREQUAL "wifi")
    #  classic build_seam_s3_wifi_espidf*.sh の -S SOBJS ＋ app ＋ syssvc ＋
    #  library ＋ chip_serial(_sio)。chip 依存の arch パスに注意。
    #  S3 は seam_s3_appdesc あり／LX6 は無し。LX6 は flash_cache_init を
    #    consumer で持つ（単パス）。S3 は flash_cache_init をドライバが 2パスで作る。
    set(_seam_srcs
        ${R}/esp/app/wifi_sta.c                                       # app
        #  LM-D-4（2026-08-08）: HWクリプト性能ベンチ。中身は
        #  `#if defined(HWCRYPTO_SHA_BENCH)` で丸ごと囲ってあるので、無条件に
        #  足しても golden へは届かない（A1_WPA_HWCRYPTO 既定OFFのため未定義）。
        ${R}/esp/app/hwcrypto_sha_bench.c
        ${R}/fmp3/fmp3_core/syssvc/syslog.c
        ${R}/fmp3/fmp3_core/syssvc/banner.c
        ${R}/fmp3/fmp3_core/syssvc/serial.c
        ${R}/fmp3/fmp3_core/syssvc/serial_cfg.c
        ${R}/fmp3/fmp3_core/syssvc/logtask.c
        ${R}/fmp3/fmp3_core/library/log_output.c
        ${R}/fmp3/fmp3_core/library/vasyslog.c
        ${R}/fmp3/fmp3_core/library/t_perror.c
        ${R}/fmp3/fmp3_core/library/strerror.c
        ${R}/fmp3/arch/xtensa_gcc/${A1_ARCH_CHIP}/chip_serial.c
        ${R}/fmp3/arch/xtensa_gcc/${A1_ARCH_CHIP}/chip_serial_sio.c
        #  esp/shim
        ${R}/esp/shim/esp_shim_bt_crit_wifi.c
        ${R}/esp/shim/esp_shim.c
        #  段1（2026-08-04）: ミューテックスの実体（動的生成 acre_mtx/del_mtx）。
        #  esp_shim.c から分離した＝`esp_shim.c` をリンクする全構成で必須。
        #  記録: `非公開作業記録/20260804-dcre-stage1-mtx/`
        ${R}/esp/shim/esp_shim_mtx.c
        #  段2（2026-08-04）: セマフォの生成／削除（動的生成 acre_sem/del_sem）。
        #  同上＝`esp_shim.c` をリンクする全構成で必須（take/give は esp_shim.c のまま）。
        #  記録: `非公開作業記録/20260804-dcre-stage2-sem/`
        ${R}/esp/shim/esp_shim_sem.c
        #  段4（2026-08-04）: タスクの生成／起動／回収（acre_tsk/mact_tsk/del_tsk）。
        #  記録: `非公開作業記録/20260804-dcre-stage4-tsk/`
        ${R}/esp/shim/esp_shim_tsk.c
        ${R}/esp/shim/esp_wifi_adapter.c
        ${R}/esp/shim/esp_shim_libc.c
        ${R}/esp/shim/esp_shim_blobglue.c
        ${R}/esp/shim/esp_event_shim.c
        ${R}/esp/shim/esp_timer_shim.c
        ${R}/esp/shim/wifi_stubs.c
        ${R}/esp/shim/esp_coex_adapter.c
        #  2026-08-04: esp_coex_adapter.c が 3 値 API（ISR/CPUロック文脈の診断）を
        #  呼ぶようになったので本 TU が必須（非公開作業記録/20260804-coex-ectx/）。
        ${R}/esp/shim/esp_shim_isr_ctx.c
        #  BL-G-3 段1（2026-08-14）: Wi-Fi 系統のキュー実体。
        #  `esp/shim/esp_wifi_adapter.c` の写像先が `esp_shim_queue_*`（DTQ 実体）
        #  から `esp_shim_ring_*`（シム所有リング）へ移ったので本 TU が必須。
        #  ble 構成が 2026-08-04 から同じものを使っている（同じ実体・分岐なし）。
        #  記録: `非公開作業記録/20260814-ring-unification/`
        ${R}/esp/shim/esp_shim_ring.c
        #  esp/wifi/hal_src
        ${R}/esp/wifi/hal_src/periph_ctrl.c
        ${R}/esp/wifi/hal_src/phy_common.c
        ${R}/esp/wifi/hal_src/phy_init.c
        ${R}/esp/wifi/hal_src/phy_init_data.c
        ${R}/esp/wifi/hal_src/esp_wifi_regulatory.c
        ${R}/esp/wifi/hal_src/wifi_init.c
        ${R}/esp/wifi/hal_src/wifi_lib_printf.c
        ${R}/esp/wifi/hal_src/phy_lib_printf.c
        #  esp/wifi/net
        ${R}/esp/wifi/net/netif_esp32s3.c
        ${R}/esp/wifi/net/port/sys_arch.c)
    #  seam_s3_appdesc.o は S3 だけ（LX6 は app_desc チェックが無い）
    if(A1_HAS_APPDESC)
        list(APPEND _seam_srcs ${R}/esp/boot/seam_s3_appdesc.c)
    endif()
    #  LX6-wifi は flash_cache_init.o を SOBJS の一部として consumer が持つ（単パス。
    #  start.o が plain で flash_xip_map を呼ばず --gc-sections で除去されるが、
    #  classic のリンク対象集合に一致させるため含める）。S3-wifi はドライバが 2パスで作る。
    if(NOT A1_TWO_PASS)
        list(APPEND _seam_srcs ${R}/esp/boot/flash_cache_init.c)
    endif()
elseif(A1_VARIANT STREQUAL "m5")
    #  M5 評価アプリ（旧称：表示スモーク。段階1/1-4）。C 側 = アプリ + 実 serial syssvc（banner/logtask）+
    #  USJ/UART チップシリアル + appdesc。C++ 側は下の seam_cxx（別 OBJECT lib）。
    #  S3 専用（m5 は CoreS3 のみ）なので arch パスは esp32s3 直書き。
    set(_seam_srcs
        #  A1_M5_APP に応じて C エントリを切替（demo か factory か eval か）。
        $<$<STREQUAL:${A1_M5_APP},demo>:${R}/m5/app/m5_cores3_demo/m5_cores3_demo.c>
        $<$<STREQUAL:${A1_M5_APP},factory>:${R}/m5/app/m5_factory_demo/m5_factory_demo.c>
        $<$<STREQUAL:${A1_M5_APP},cardputer>:${R}/esp/demo_cardputer/app/cardputer_sample1/cardputer_sample1.c>
        $<$<STREQUAL:${A1_M5_APP},cardputer>:${R}/fmp3/fmp3_core/sample/sample1.c>
        $<$<STREQUAL:${A1_M5_APP},cardputer>:${R}/esp/console/console_sio.c>
        $<$<STREQUAL:${A1_M5_APP},cardputer>:${R}/esp/console/sio_mux.c>
        $<$<STREQUAL:${A1_M5_APP},cardputer>:${R}/esp/console/term_model.c>
        $<$<STREQUAL:${A1_M5_APP},cardputer>:${R}/esp/demo_cardputer/logo/logo_cp_rgb565.c>
        $<$<STREQUAL:${A1_M5_APP},cardputer>:${R}/esp/demo_cardputer/tca8418.c>
        $<$<STREQUAL:${A1_M5_APP},cardputer>:${R}/esp/demo_cardputer/cardputer_keymap.c>
        $<$<STREQUAL:${A1_M5_APP},cardputer>:${R}/esp/demo_cardputer/demo_restart_s3.c>
        #  wifi（合成構成）は eval と**同じ** m5_cores3_eval.c を使う
        #    （main_task はそちらが持ち、AC 完了後に wifi_sta_run() を呼ぶ）。
        $<$<AND:$<NOT:$<STREQUAL:${A1_M5_APP},demo>>,$<NOT:$<STREQUAL:${A1_M5_APP},factory>>,$<NOT:$<STREQUAL:${A1_M5_APP},cardputer>>>:${R}/m5/app/m5_cores3_eval/m5_cores3_eval.c>
        ${R}/m5/shim/m5_diag_core.c                             # 観測基盤（shimホットパスから無条件参照）
        ${R}/m5/app/m5_cores3_eval/m5_diag_investigate.c       # 投機的診断計装（QEMU と共有）
        #  段3-2b: esp_shim_bt_crit_wifi.c の相互排除プローブ。中身は
        #  `#if (TNUM_PRCID >= 2) && defined(M5_XCP_PROBE)` で丸ごと囲って
        #  あるので、無条件に足しても golden へは届かない（下の A1_M5_XCP_PROBE
        #  が既定 OFF なので M5_XCP_PROBE は定義されない）。
        ${R}/m5/app/m5_cores3_eval/m5_xcore_crit_probe.c
        #  BL-E-3（2026-08-08）: del_tsk 回収窓プローブ。中身は
        #  `#if (TNUM_PRCID >= 2) && defined(M5_DELTSK_PROBE)` で丸ごと囲って
        #  あるので無条件に足しても golden へは届かない。m5_xcore_crit_probe.c
        #  と同じく `esp_shim_task_create_pinned` 等は M5_USE_ESP_SHIM 合成
        #  構成（A1_M5_WIFI=ON）でしかリンクされないため、A1_M5_DELTSK_PROBE は
        #  A1_M5_WIFI と併用すること（cfg側の強制チェックは無い。既存の
        #  A1_M5_XCP_PROBE と同じ運用）。
        ${R}/m5/app/m5_cores3_eval/m5_tsk_reap_probe.c
        #  BL-E-2（2026-08-14）: del_tsk 受動計装の報告器 + positive control。
        #  中身は `#ifdef M5_DELTSK_COUNT` で丸ごと囲ってあるので、無条件に
        #  足しても golden へは届かない（A1_DELTSK_COUNT が既定 OFF）。
        ${R}/m5/app/m5_cores3_eval/m5_deltsk_count.c
        ${R}/m5/shim/m5_heap.c   # 自己完結ヒープ+abort
        ${R}/fmp3/fmp3_core/syssvc/syslog.c
        ${R}/fmp3/fmp3_core/syssvc/banner.c
        ${R}/fmp3/fmp3_core/syssvc/serial.c
        ${R}/fmp3/fmp3_core/syssvc/serial_cfg.c
        ${R}/fmp3/fmp3_core/syssvc/logtask.c
        ${R}/fmp3/fmp3_core/library/log_output.c
        ${R}/fmp3/fmp3_core/library/vasyslog.c
        ${R}/fmp3/fmp3_core/library/t_perror.c
        ${R}/fmp3/fmp3_core/library/strerror.c
        ${R}/fmp3/arch/xtensa_gcc/esp32s3/chip_serial.c
        ${R}/fmp3/arch/xtensa_gcc/esp32s3/chip_serial_sio.c
        ${R}/esp/boot/seam_s3_appdesc.c)
    if(A1_M5_WIFI)
        #  合成構成（段階1(a)）: Wi-Fi 側の app（wifi_sta.c＝M5_WITH_WIFI により
        #    wifi_sta_run へ改名される）と esp/shim・esp/wifi 一式。
        #    syssvc/library/chip_serial は上で既に入っているので重複させない。
        #    **seam_objs ではなく別の OBJECT lib（seam_wifi_objs）へ入れる**——
        #      Wi-Fi の include（hal_stub_include の stdlib.h）を M5GFX の C++ TU へ
        #      流さないため（上の seam_wifi_common のコメント参照）。
        set(_seam_wifi_srcs
            ${R}/esp/app/wifi_sta.c
            ${R}/esp/app/wifi_scan_run.c
            #  段3-4c（Q1(i-b) 本題・opt-in・既定 OFF＝M5_PRC2_WIFI_SCAN）。
            #  esp_wifi.h を要するため、esp-idf の include 一式を持つ
            #  seam_wifi_common 側（このリスト）へ置く。seam_objs 側では
            #  esp_wifi/include が届かない（段3-2b で M5_XCP_PROBE を
            #  target_compile_definitions(seam_objs ...) に置いて踏んだのと
            #  同型のターゲット取り違えを、今度は include path で踏みかけた
            #  ので先にここへ置いた）。中身は
            #  `#if (TNUM_PRCID >= 2) && defined(M5_PRC2_WIFI_SCAN)` で
            #  丸ごと囲ってあるので、無条件に足しても golden へは届かない。
            ${R}/m5/app/m5_cores3_eval/m5_prc2_wifi_scan.c
            ${R}/esp/shim/esp_shim_bt_crit_wifi.c
            ${R}/esp/shim/esp_shim.c
            #  段1（2026-08-04）: ミューテックスの実体（動的生成 acre_mtx/del_mtx）。
            ${R}/esp/shim/esp_shim_mtx.c
            #  段2（2026-08-04）: セマフォの生成／削除（acre_sem/del_sem）。
            ${R}/esp/shim/esp_shim_sem.c
            #  段4（2026-08-04）: タスクの生成／起動／回収（acre_tsk/mact_tsk/del_tsk）。
            ${R}/esp/shim/esp_shim_tsk.c
            ${R}/esp/shim/esp_wifi_adapter.c
            ${R}/esp/shim/esp_shim_libc.c
            ${R}/esp/shim/esp_shim_blobglue.c
            ${R}/esp/shim/esp_event_shim.c
            ${R}/esp/shim/esp_timer_shim.c
            ${R}/esp/shim/wifi_stubs.c
            ${R}/esp/shim/esp_coex_adapter.c
            #  2026-08-04: 上と同じ理由（3 値 API の実体。非公開作業記録/20260804-coex-ectx/）
            ${R}/esp/shim/esp_shim_isr_ctx.c
            #  BL-G-3 段1（2026-08-14）: Wi-Fi 系統のキュー実体（上の wifi variant
            #  と同じ理由。`非公開作業記録/20260814-ring-unification/`）。
            ${R}/esp/shim/esp_shim_ring.c
            ${R}/esp/wifi/hal_src/periph_ctrl.c
            ${R}/esp/wifi/hal_src/phy_common.c
            ${R}/esp/wifi/hal_src/phy_init.c
            ${R}/esp/wifi/hal_src/phy_init_data.c
            ${R}/esp/wifi/hal_src/esp_wifi_regulatory.c
            ${R}/esp/wifi/hal_src/wifi_init.c
            ${R}/esp/wifi/hal_src/wifi_lib_printf.c
            ${R}/esp/wifi/hal_src/phy_lib_printf.c
            ${R}/esp/wifi/net/netif_esp32s3.c
            ${R}/esp/wifi/net/port/sys_arch.c)
        #  Arduino T5 の **C 胴体**（opt-in・既定 OFF）。esp_wifi.h / lwip の
        #  include が要るのでこちら側（seam_wifi_common）へ置く。C++ の顔は
        #  _m5uni_cpp 側（AC.md §1 の 2 層構成。境界を跨がせない）。
        if(A1_ARDUINO_T5)
            list(APPEND _seam_wifi_srcs
                ${R}/arduino/core/arduino_wifi.c
                ${R}/arduino/core/arduino_net.c)
        endif()
    endif()
else()
    set(_seam_srcs
        ${A1_APPDIR}/${A1_APP}.c                # app（A1_APP でパラメタ化）
        ${R}/fmp3/fmp3_core/syssvc/syslog.c
        ${R}/fmp3/fmp3_core/syssvc/banner.c
        ${R}/fmp3/fmp3_core/syssvc/test_svc.c
        ${R}/fmp3/arch/xtensa_gcc/${A1_ARCH_CHIP}/chip_serial.c
        ${R}/fmp3/fmp3_core/library/log_output.c
        ${R}/fmp3/fmp3_core/library/vasyslog.c
        ${R}/fmp3/fmp3_core/library/t_perror.c
        ${R}/fmp3/fmp3_core/library/strerror.c
        ${R}/fmp3/test_ovr/sio_cbr_stub.c
        ${R}/fmp3/test_ovr/rand_stub.c)
    #  seam_s3_appdesc.o は S3 だけ（LX6 は app_desc チェックが無い）
    if(A1_HAS_APPDESC)
        list(APPEND _seam_srcs ${R}/esp/boot/seam_s3_appdesc.c)
    endif()
    #
    #  2026-08-05（段12）: shim probe を実機で走らせるための opt-in。
    #    smp variant（2 コア）に **本物の esp/shim/esp_shim.c** を足す。
    #    既定 OFF＝10 構成は 1 バイトも変わらない（判定8 で実測）。
    #    ESP_SHIM_HEAP_SIZE を縮めるのは seam の DRAM に収めるため。
    #
    if(A1_SHIM_PROBE)
        list(APPEND _seam_srcs
            ${R}/esp/shim/esp_shim.c
            ${R}/esp/shim/esp_shim_tsk.c
            ${R}/esp/shim/esp_shim_sem.c)
    endif()
endif()
add_library(seam_objs OBJECT ${_seam_srcs})
if(A1_VARIANT STREQUAL "m5" AND A1_M5_APP STREQUAL "cardputer")
    #  Cardputer デモ: チップ SIO（ポート 1・USJ）の 6 関数を chip_sio_* へ付け替え，
    #  esp/console/sio_mux.c が siopid/SIOPCB で振り分ける（ソースは無改変）。
    set_source_files_properties(${R}/fmp3/arch/xtensa_gcc/esp32s3/chip_serial_sio.c
        PROPERTIES COMPILE_DEFINITIONS
        "sio_opn_por=chip_sio_opn_por;sio_cls_por=chip_sio_cls_por;sio_snd_chr=chip_sio_snd_chr;sio_rcv_chr=chip_sio_rcv_chr;sio_ena_cbr=chip_sio_ena_cbr;sio_dis_cbr=chip_sio_dis_cbr")
endif()
target_link_libraries(seam_objs PRIVATE seam_common)
if(A1_VARIANT STREQUAL "btclassic")
    #  probe_bluedroid_classic_espidf_esp32.sh の実測で判明: picolibc/include を
    #  明示 -I しないと Bluedroidホストの <fcntl.h> がツールチェーンの既定
    #  システムsysroot（xtensa-esp-elf/include、picolibcとは別物）へ解決され、
    #  esp_shim側の sys/types.h（time_t 等の独自 typedef）と衝突する
    #  （実測: btc_spp.c で time_t/dev_t/ino_t 等の再定義エラー）。
    #  scope は Bluedroidホスト自身（A1_BT_BLUEDROID_SRCS）**だけ**に絞る。
    #  target_include_directories(seam_objs PRIVATE …) で seam_objs 全体へ
    #  広げると、同じ target 内の esp_shim_libc.c（fopen/fread等の独自実装）が
    #  picolibc 自身の宣言（struct __FILE* 版・_lock_t 等）と衝突して壊れる
    #  （実測）。set_source_files_properties でファイル単位に絞る。
    #
    #  順序が重要（実測でリンク失敗を踏んだ）: CMake はソース単位の
    #  INCLUDE_DIRECTORIES を**ターゲット単位の -I より前**に置く。WIFI_INC の
    #  先頭へ prepend した esp/bt/classic/{libc_override,sdkconfig_override}
    #  （<sys/errno.h>を非TLS宣言で上書きする、btc_spp.c対策）は target 単位のため、
    #  ここで picolibc/include だけを source property に足すと **picolibc の方が
    #  先に検索され、libc_override が負ける**（実測: btc_spp.o が errno を
    #  TLS参照のまま持ち、esp_shim_libc.o の非TLS定義とリンク時衝突
    #  「TLS reference ... mismatches non-TLS definition」）。
    #  libc_override/sdkconfig_override も同じ source property の中へ picolibc より
    #  **前**に積み、source property 内部の優先順位を probe スクリプトの
    #  CFLAGS順（LIBC_OVERRIDE→CLASSIC_OVERRIDE→…→BLUEDROID_INC内のpicolibc）と揃える。
    find_program(_a1_bt_cc_path xtensa-esp32-elf-gcc)
    if(NOT _a1_bt_cc_path)
        message(FATAL_ERROR "btclassic: xtensa-esp32-elf-gcc が PATH に無い（toolchain 未設定?）")
    endif()
    get_filename_component(_a1_bt_toolbin ${_a1_bt_cc_path} DIRECTORY)
    get_filename_component(_a1_bt_tooldir ${_a1_bt_toolbin} DIRECTORY)
    set_source_files_properties(${A1_BT_BLUEDROID_SRCS} PROPERTIES
        INCLUDE_DIRECTORIES "${R}/esp/bt/classic/libc_override;${R}/esp/bt/classic/sdkconfig_override;${_a1_bt_tooldir}/picolibc/include")
    #  picolibc/ctype.h実測: -O2（本プロジェクトの既定、-Osではない）では
    #  __OPTIMIZE_SIZE__が立たず、picolibcのctype.hが「テーブル参照」実装
    #  （extern const char _ctype_b[]; を要求するマクロ版）を選ぶ。このテーブルの
    #  実体は picolibc 自身のランタイムにしかなく、本プロジェクトが最終リンクで
    #  使う -lc には無い（実測: btc_config.c で undefined reference to '_ctype_b'）。
    #  _PICOLIBC_CTYPE_SMALL=1 を明示し、テーブル参照ではなく関数呼び出し版
    #  （isspace()等、_ctype_bを一切参照しない）を強制する。
    set_property(SOURCE ${A1_BT_BLUEDROID_SRCS} APPEND PROPERTY
        COMPILE_DEFINITIONS "_PICOLIBC_CTYPE_SMALL=1")
    unset(_a1_bt_cc_path CACHE)
    if(A1_BTCLASSIC_INIT_DIAG)
        #  __assert_func() に「syslogしてからUART送出を待って停止する」猶予を
        #  与える診断専用フラグ（esp/shim/esp_shim_libc.c）。golden 5構成には
        #  波及しない（esp_shim_libc.c 自体は全 variant 共通ファイルのため
        #  set_source_files_properties でこのファイル**だけ**に絞る）。
        set_property(SOURCE ${R}/esp/shim/esp_shim_libc.c APPEND PROPERTY
            COMPILE_DEFINITIONS "ESP_SHIM_ASSERT_DRAIN_DELAY=1")
    endif()
endif()
if(A1_SHIM_PROBE)
    target_include_directories(seam_objs PRIVATE
        ${R}/esp/shim ${R}/esp/config/${A1_CHIP} ${R}/esp/bt/stub/include)
    target_compile_definitions(seam_objs PRIVATE
        M5_USE_ESP_SHIM=1 ESP_SHIM_HEAP_SIZE=16384)
endif()
#
#  段15（2026-08-05）: `ESP_SHIM_XCORE_LOCK` を `A1_SHIM_PROBE` の入れ子から**出した**。
#  【何が問題だったか】段12 はこの定義を `if(A1_SHIM_PROBE)` の中に置いていたが、
#  `esp/shim/esp_shim.c` は `_seam_srcs`（上の blob 分岐）にも在り、
#  **wifi / ble / m5-wifi の実構成でも `seam_objs` としてコンパイルされる**
#  （実測: `build.ninja` に `esp/shim/esp_shim.c` が 5 回・`ESP_SHIM_XCORE_LOCK` が 0 回。
#   `非公開作業記録/20260805-dcre-stage15-safe-default/logs/j1-flagmap-before.txt`）。
#  ⇒ **段12 のロックは probe 経路にしか届いておらず、実構成には一度も入っていなかった。**
#  【現状は無害・将来は穴】実構成は現在すべて 1 コア（TNUM_PRCID=1）なので
#  排他が無くても壊れない。**ble/wifi を 2 コアにした瞬間に穴になる。**
#  なお blob 分岐の compile-definitions は `TNUM_PRCID=1` を**直に埋めている**ので、
#    ble/wifi の 2 コア化にはそこの手当ても要る（本段の射程外・RESULT に記録）。
#
#  段3-1（2026-08-06）: ここに在った `target_compile_definitions(seam_objs
#  PRIVATE ESP_SHIM_XCORE_LOCK=1)` は削除した。合成構成では esp_shim.c が
#  seam_wifi_objs 側でコンパイルされるため seam_objs だけでは届かない。
#  配布は add_subdirectory(fmp3/fmp3_core) 直後の add_compile_definitions()
#  へ移した（同所のコメントに実測と理由）。二重に持つと片方だけ直す事故が
#  起きるので、機構は 1 つに保つ。

#
#  段17（2026-08-05）: blob 2 コアハングの停止位置を割る計装（opt-in・既定 OFF）
#
#    A1_BLE_SMP_TRACE … `ble_hs_smoke.c` の main_task に到達マーカーを入れる。
#      出力は `target_fput_log()` 直（**logtask を経由しない**）。理由は
#      同ファイルの smp17_mark() のコメント——段16 の停止位置が logtask 起動の
#      直後なので、syslog で打つと「main_task が止まった」のか
#      「logtask が掃けない」のかが分離できない。
#    既定 OFF ＝ golden 10 構成は 1 バイトも変わらない（判定 5 で実測）。
#
if(A1_BLE_SMP_TRACE)
    target_compile_definitions(seam_objs PRIVATE BLE_SMP_TRACE=1)
endif()

#
#  段14（2026-08-05）: H6 = `m5/shim/m5_heap.c` のコア間排他（opt-in・既定 OFF）
#
#    A1_M5_HEAP_XCORE_LOCK … `m5_heap.c` に CAS スピンロックを入れる。
#                            実際に効くのは `TNUM_PRCID >= 2` のときだけ（2 段ゲート）。
#    A1_M5_HEAP_DENSITY    … 競合密度の計器（`m5_heap_counts`）と [DENS] 出力。
#    A1_M5_H6_NC           … 段14 の NC/FIX 腕。コア1 の触り先を newlib malloc から
#                            `esp_shim_malloc`（＝m5_heap）へ切り替え、コア0 側にも
#                            確保源を置く（腕 B）。既定 OFF＝段13 の再現性は不変。
#    A1_CORE1_ROUNDS       … コア1/コア0 の周回数（既定 2000）。段12 の前例
#                            （実機 200 周で完走・3000 周で破壊）に合わせて上げられる。
#  いずれも既定 OFF なので golden 10 構成はバイト不変（判定 7 で実証する）。
#
#  段3-1（2026-08-06）: `M5_HEAP_XCORE_LOCK` の配布も上と同じ理由で
#  add_compile_definitions() へ移した（m5_heap.c 自体は seam_objs に居るので
#  従来も届いてはいたが、機構を 2 つ持たない）。
if(A1_M5_HEAP_DENSITY)
    target_compile_definitions(seam_objs PRIVATE M5_HEAP_DENSITY_PROBE=1)
endif()
if(A1_M5_H6_NC)
    target_compile_definitions(seam_objs PRIVATE M5_H6_NC=1)
endif()
if(DEFINED A1_CORE1_ROUNDS)
    target_compile_definitions(seam_objs PRIVATE CORE1_ROUNDS=${A1_CORE1_ROUNDS}U)
endif()
add_dependencies(seam_objs generate_cfg_gen_files)

#  合成構成（段階1(a)）の Wi-Fi 側 TU。フラグは seam_wifi_common（≠ seam_common）。
if(A1_M5_WIFI)
    add_library(seam_wifi_objs OBJECT ${_seam_wifi_srcs})
    target_link_libraries(seam_wifi_objs PRIVATE seam_wifi_common)
    add_dependencies(seam_wifi_objs generate_cfg_gen_files)
endif()

#  --- start.S（ALLFUNC + -I kernel。S3 のみ -DTOPPERS_FLASH_XIP） ---
add_library(seam_start OBJECT
    ${R}/fmp3/arch/xtensa_gcc/common/start.S)
target_link_libraries(seam_start PRIVATE seam_common)
target_compile_definitions(seam_start PRIVATE ALLFUNC)
if(A1_START_XIP)
    target_compile_definitions(seam_start PRIVATE TOPPERS_FLASH_XIP)
endif()
target_include_directories(seam_start PRIVATE ${R}/fmp3/fmp3_core/kernel)
add_dependencies(seam_start generate_cfg_gen_files)

#
#  --- 2026-08-05（段10）: newlib malloc のクロスコア排他（opt-in・既定 OFF）---
#
#  `-DA1_XCORE_MALLOC_LOCK=ON` で
#  `fmp3/arch/xtensa_gcc/common/xtensa_newlib_locks.c` を消費側へ足し、
#  リンクに `--wrap` を張る。層は `-DA1_XCORE_MALLOC_LOCK_LAYER=1|2`
#  （1=`__malloc_lock`（既定・採用）／2=`__retarget_lock_*_recursive`）。
#
#  **既定 OFF にしてある理由**（AC 1 節は「TNUM_PRCID>=2 で有効」と書いたが、
#    そこから 1 段外した。逸脱として RESULT.md に記録した）:
#    現在 `TNUM_PRCID>=2` の構成は `seam-s3-smp`/`seam-lx6-smp` の 2 本だけで、
#    **この 2 本は malloc を 1 バイトもリンクしない**（`nm` 実測）。
#    そこへ無条件に足すと **機能上の利得ゼロで golden が 2 本動く**。
#    ⇒ 「2 コア かつ malloc を使う構成」が現れた時点で ON にするのが正しい。
#  ファイル自身も `#if TNUM_PRCID >= 2` で囲ってあるので、
#    誤って 1 コア構成で ON にしても**空の翻訳単位**になる（二重の安全）。
#
if(A1_XCORE_MALLOC_LOCK)
    if(NOT DEFINED A1_XCORE_MALLOC_LOCK_LAYER)
        set(A1_XCORE_MALLOC_LOCK_LAYER 1)
    endif()
    target_sources(seam_objs PRIVATE
        ${R}/fmp3/arch/xtensa_gcc/common/xtensa_newlib_locks.c)
    target_compile_definitions(seam_objs PRIVATE
        XNL_WRAP_LAYER=${A1_XCORE_MALLOC_LOCK_LAYER} XMLK_LOCK=1)
    target_include_directories(seam_objs PRIVATE ${R}/fmp3/fmp3_core/kernel)
    if(A1_XCORE_MALLOC_LOCK_LAYER EQUAL 1)
        set(A1_XNL_WRAP "-Wl,--wrap=__malloc_lock@@-Wl,--wrap=__malloc_unlock")
    else()
        set(A1_XNL_WRAP "-Wl,--wrap=__retarget_lock_acquire_recursive@@-Wl,--wrap=__retarget_lock_release_recursive")
    endif()
    #  リンクフラグの合流は A1_LINK_ARGS が組み上がった**後**で行う
    #    （下の「xcore malloc lock: リンクフラグ合流」ブロック）。
    #    ここで A1_LINK_UFLAGS を触っても、wifi/ble 分岐が後から上書きするため効かない。
    message(STATUS "A1: xcore malloc lock ON (wrap layer ${A1_XCORE_MALLOC_LOCK_LAYER})")
endif()

#  --- 消費側オブジェクト集合（chip 共通は seam_objs + seam_start）---
set(A1_CONSUMER_OBJS_GENEX "$<TARGET_OBJECTS:seam_objs>;$<TARGET_OBJECTS:seam_start>")
if(A1_M5_WIFI)
    set(A1_CONSUMER_OBJS_GENEX "${A1_CONSUMER_OBJS_GENEX};$<TARGET_OBJECTS:seam_wifi_objs>")
endif()
set(A1_CONSUMER_DEPS seam_objs seam_start)

#  --- M5（1-4）: C++ ランタイム最小セット + M5 アプリ C++ を別 OBJECT lib で
#      C++ フラグ（-fno-exceptions -fno-rtti -fno-threadsafe-statics -std=gnu++17）で
#      コンパイルし、CONSUMER_OBJS へ足す。enable_language(CXX) は m5 のみで呼び
#      （golden 5 構成の configure を不変に保つ）、CMake は CMAKE_C_COMPILER=gcc から
#      xtensa-esp32s3-elf-g++ を自動導出する（1-3 の test/CMakeLists と同機構）。 ---
if(A1_VARIANT STREQUAL "m5")
    enable_language(CXX)

    #  ------------------------------------------------------------------------
    #  S6（2026-07-21）観測系の修復スイッチ。**どちらも既定 OFF**。
    #  ------------------------------------------------------------------------
    #  根拠は 非公開作業記録/20260721-m5-stage2/S5-analysis.md §7・§9（S5 実機ログ
    #  231,968B の実測内訳）。段階1 の診断出力がログの大半を占め、混線と
    #  メッセージ喪失を起こしていた。**ソースは消さずビルド時に OFF** にする
    #  （段階1 の未解決課題へ戻るときは -D 一つで完全復活する）。
    #
    #  M5_DIAG_VERBOSE : [WT](44.5%) [HB](35.3%) [CON] [I2C] [PS] [SPIN]
    #                    ＝ S5 ログの 79.8% / 185KB。OFF でも [HB] は 10 秒に
    #                    1 行だけ通番を出す（生存確認）＋観測チャネル自己修復は継続。
    #  M5_DIAG_STAGE1  : [DIAG-*] [RECAP] [PC-*] [LIVE]（m5_log/m5_log_u32 経由の
    #                    全出力）。OFF でこの経路が丸ごと黙る。同時に
    #                    m5_log/m5_log_u32 は syslog(logtask) ではなく m5_log_now
    #                    （target_fput_log 直）へ委譲するよう変更済み＝ON にしても
    #                    2 経路混線（§7-3）と `messages are lost`（§7-2）は起きない。
    option(M5_DIAG_VERBOSE "段階1 の周期ダンプ（[WT]/[HB]/[CON]/[I2C]/[PS]/[SPIN]）を出す" OFF)
    option(M5_DIAG_STAGE1  "段階1 の調査用診断（[DIAG-*]/[RECAP]/[PC-*]）を出す" OFF)
    #  S6-a：M5.begin() の後に M5.Display で描画し 60 秒生存する（目視 AC）。
    #    既定 ON。OFF にすると S5 と同じ「描かない」構成へ戻る。
    option(M5U_S6A_DRAW    "S6-a: M5.begin() 後に描画＋60 秒生存（目視 positive control）" ON)
    #  S6-b：タッチ実操作（触らない窓＝NC ／ 触る窓＝PC を run 内に併置）。
    #    既定 OFF。S6-b の run は -DM5U_S6A_DRAW=OFF -DM5U_S6B_TOUCH=ON でビルドする
    #    （S6-a の 60 秒ループを重ねない＝run を短く保つ。S6-b は自前で描画する）。
    option(M5U_S6B_TOUCH   "S6-b: タッチ実操作（NC/PC 窓）" OFF)
    #  S6-b の negative control（合成タッチ注入）。**実機へ焼くビルドでは必ず OFF**。
    #    採取スクリプトは ELF にマーカ [S6B] NC-FAKE-BUILD が在れば書込みを中止する。
    option(M5U_S6B_NC_FAKE "S6-b NC: 合成タッチを注入（HW 無しで判定ロジックを実演）" OFF)
    set(M5_DIAG_DEFS "")
    if(M5_DIAG_VERBOSE)
        list(APPEND M5_DIAG_DEFS M5_DIAG_VERBOSE)
    endif()
    if(M5_DIAG_STAGE1)
        list(APPEND M5_DIAG_DEFS M5_DIAG_STAGE1)
    endif()
    #  「-D がビルド系に黙って無視される」罠（CONTINUATION.md §7）を避けるため、
    #    実際に付いた定義を configure ログへ必ず出す。採取スクリプトはこれを見ない
    #    （ELF を直接見る）が、人が configure ログで確認できるようにしておく。
    message(STATUS "M5 diag defs: [${M5_DIAG_DEFS}]  S6A_DRAW=${M5U_S6A_DRAW}  S6B_TOUCH=${M5U_S6B_TOUCH}")

    #  S6：m5_cores3_eval.c（m5_log/m5_log_u32 の定義）と m5_diag_core.c（[WT]/[HB]/
    #    [CON]/[I2C]/[PS]/[SPIN] の出力）は seam_objs に居る。診断スイッチはここに効く。
    if(M5_DIAG_DEFS)
        target_compile_definitions(seam_objs PRIVATE ${M5_DIAG_DEFS})
    endif()

    add_library(seam_cxx OBJECT
        ${R}/m5/compat/cxx_runtime.cpp
        ${R}/m5/app/m5_cores3_eval/m5_display_smoke_app.cpp)
    #  seam_common で include/定義（TNUM_PRCID 等）と共通フラグ（-O2 -Wall -g -mlongcalls）
    #  を継承し、C++ 専用フラグを追加する。
    target_link_libraries(seam_cxx PRIVATE seam_common)
    #  非 blob seam_common には esp/shim・m5/compat が無いので追加
    #  （cxx_runtime.cpp が esp_shim_public.h / cxx_runtime.h を引く）。
    target_include_directories(seam_cxx PRIVATE
        ${R}/esp/shim ${R}/m5/compat)
    target_compile_options(seam_cxx PRIVATE
        -fno-exceptions -fno-rtti -fno-threadsafe-statics -std=gnu++17)
    add_dependencies(seam_cxx generate_cfg_gen_files)
    set(A1_CONSUMER_OBJS_GENEX "${A1_CONSUMER_OBJS_GENEX};$<TARGET_OBJECTS:seam_cxx>")
    list(APPEND A1_CONSUMER_DEPS seam_cxx)

    #  ------------------------------------------------------------------------
    #  M5（1-5）: 実 M5GFX（M5GFX.cpp + lgfx 一式）＋ design.md §4/§6 ミニスタブを
    #  別 OBJECT lib で ESP-IDF ヘッダ集合＋force-include prelude でコンパイルし，
    #  CONSUMER_OBJS へ足す。M5 専用ターゲット＝golden 5 構成のソース列挙には
    #  一切含まれない（golden 保護）。
    #  ------------------------------------------------------------------------
    #  M5 用 ESP-IDF include/define 集合を build_incflags_<chip>_espidf.txt から
    #  導出（wifi/ble と同じヘッダ集合。2026-08-01: LX6版M5対応でchip別に分岐）。
    #  hal_stub_include は libc スタブが C++ 標準ライブラリを壊すため除外し
    #  （1-5 実測），代わりに M5 最小 nuttx/config.h を供給する idf_compat を足す。
    #  -D は残し（ESP_PLATFORM 等）-W/-include は捨てる。
    if(A1_CHIP STREQUAL "esp32")
        set(_m5inc_file ${R}/esp/boot/build_incflags_esp32_espidf.txt)
    else()
        set(_m5inc_file ${R}/esp/boot/build_incflags_esp32s3_espidf.txt)
    endif()
    file(READ ${_m5inc_file} _m5inc_raw)
    string(REPLACE "@REPO@"   "${R}"        _m5inc_raw "${_m5inc_raw}")
    string(REPLACE "@ESPIDF@" "${R}/esp-idf" _m5inc_raw "${_m5inc_raw}")
    string(STRIP "${_m5inc_raw}" _m5inc_raw)
    separate_arguments(_m5inc_list UNIX_COMMAND "${_m5inc_raw}")
    set(M5_IDF_INC "")
    set(M5_IDF_DEFS "")
    set(_m5_skipnext OFF)
    foreach(tok ${_m5inc_list})
        if(_m5_skipnext)
            set(_m5_skipnext OFF)         # -include <file> の <file> を捨てる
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
    #  M5GFX が要する driver コンポーネント include（wifi ビルドは不要だった分）＋
    #  M5 最小 nuttx（idf_compat）＋ M5GFX ソースルート。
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

    #  M5GFX ソース（M5GFX 自身の CMakeLists と同じ GLOB。ただし esp_lcd を要する
    #  e-paper（Bus_EPD/Panel_EPD）は CoreS3 経路で未参照＝除外。1-5 link probe で
    #  C++ シンボル集合が閉じることを実測確認済み）。
    #  platforms/ は **S3 で有効になる TU だけ**に限定する（2026-07-21）。
    #    理由：全 .o を 1 ディレクトリへ basename で集める方式（cmake/a1_xip_build.cmake）
    #    のため、同名 TU が複数 platforms/ に実在すると衝突する。実在する衝突は
    #      Bus_Parallel8.cpp  … esp32 / esp32c3 / esp32s2 / esp32s3 の 4 箇所
    #      Bus_Parallel16.cpp … esp32s2 / esp32s3 の 2 箇所
    #    で、従来は glob 順の偶然（esp32s3 が最後）で s3 版が生き残っていただけ。
    #    a1_xip_build.cmake を fail-closed 化したので、ここで衝突源を断つ。
    #    採った手段＝「glob を S3 対象へ限定」（明示列挙ではなく）。根拠：
    #      * 各 platforms/<chip>/*.cpp は先頭で `#if defined(CONFIG_IDF_TARGET_<CHIP>)`
    #        で丸ごと囲まれており（esp32p4 の Panel_DSI/Panel_LT8912B は
    #        SOC_MIPI_DSI_SUPPORTED）、S3 ビルド（sdkconfig.h が CONFIG_IDF_TARGET
    #        ="esp32s3" / CONFIG_IDF_TARGET_ESP32S3=1 を定義）では c3/s2/p4 は
    #        **空の TU**＝リンク対象集合に寄与しない。除いても生成物は変わらない。
    #      * 明示列挙にすると M5GFX 追従（submodule 更新）でファイル追加を取りこぼす。
    #        ディレクトリ単位の限定なら追従性は glob のまま保てる。
    #    esp32/ は S3 でも有効な共通実装（common.cpp / Bus_SPI.cpp / Bus_I2C.cpp /
    #    Light_PWM.cpp / Panel_CVBS.cpp）を含むので残し、S3 版と同名になる
    #    Bus_Parallel8.cpp（S3 では #if で無効）だけを個別に除く。
    file(GLOB _m5gfx_cpp
        ${R}/m5/M5GFX/src/*.cpp
        ${R}/m5/M5GFX/src/lgfx/v1/*.cpp
        ${R}/m5/M5GFX/src/lgfx/v1/misc/*.cpp
        ${R}/m5/M5GFX/src/lgfx/v1/panel/*.cpp
        ${R}/m5/M5GFX/src/lgfx/v1/platforms/esp32/*.cpp
        ${R}/m5/M5GFX/src/lgfx/v1/platforms/esp32s3/*.cpp
        ${R}/m5/M5GFX/src/lgfx/v1/touch/*.cpp)
    #  esp_lcd を要する e-paper（Bus_EPD/Panel_EPD）は CoreS3 経路で未参照＝除外。
    #  Bus_Parallel8 は esp32s3/ 版を採る（上記コメント参照）。
    list(FILTER _m5gfx_cpp EXCLUDE REGEX
         "platforms/esp32/(Bus_EPD|Panel_EPD|Bus_Parallel8)\\.cpp$")
    #  2026-08-01（Phase H M0C・LX6のみ）：Panel_CVBS（複合映像出力）はM5Stack
    #  Core Basicにも当プロジェクトの他ボードにも該当ハードウェアが無く、
    #  m5/compat/freertosが供給しないxTaskNotify系APIを要求する（S3側は
    #  device.hppのCONFIG_IDF_TARGET_ESP32S3分岐でこのヘッダ自体を辿らない
    #  ため実害が無かった）。S3のgoldenファイル列挙は一切変更しない
    #  （golden保護構成に触れないよう chip 条件で絞る）。
    if(A1_CHIP STREQUAL "esp32")
        list(FILTER _m5gfx_cpp EXCLUDE REGEX "platforms/esp32/Panel_CVBS\\.cpp$")
    endif()
    file(GLOB _m5gfx_c
        ${R}/m5/M5GFX/src/lgfx/Fonts/efont/*.c
        ${R}/m5/M5GFX/src/lgfx/Fonts/IPA/*.c
        ${R}/m5/M5GFX/src/lgfx/utility/*.c)

    add_library(m5_gfx_objs OBJECT
        ${_m5gfx_cpp}
        ${_m5gfx_c}
        #  design.md §4/§6 ミニスタブ（m5/shim・新規）。SPIバス確保はS3(GPSPI2/GDMA)と
        #  classic ESP32(VSPI/旧SPI-DMA無し)でレジスタ体系が異なるため別ファイル
        #  （2026-08-01 Phase H M2C・m5_spi_bus_stub_esp32.c冒頭コメント参照）。
        $<$<STREQUAL:${A1_CHIP},esp32>:${R}/m5/shim/m5_spi_bus_stub_esp32.c>
        $<$<NOT:$<STREQUAL:${A1_CHIP},esp32>>:${R}/m5/shim/m5_spi_bus_stub.c>
        ${R}/m5/shim/m5_gpio_stub.c
        ${R}/m5/shim/m5_idf_stubs.c
        #  2026-08-01（Phase H M3C・実機クラッシュの修正）: classic ESP32 ROMの
        #  syscall_table_ptr初期化（m5_rom_libc_esp32.c冒頭コメント参照）。
        $<$<STREQUAL:${A1_CHIP},esp32>:${R}/m5/shim/m5_rom_libc_esp32.c>
        ${R}/m5/shim/m5_kernel_shim.c
        #  libc の free() と M5 アリーナの橋渡し（2026-07-26・番地の範囲で振り分け）
        ${R}/m5/shim/m5_libc_alloc_bridge.c
        #  i2s_channel_write の計装（--wrap。libi2s も M5Unified も書き換えない）
        ${R}/m5/shim/trace/m5_i2s_write_probe.c
        #  G-1（2026-07-22）: ESP-IDF 割込み確保 API のシム。GDMA を使うための
        #  唯一の欠けピース（カメラ LCD_CAM・audio I2S はどちらも GDMA 必須）。
        #  cfg の CFG_INT/CRE_ISR スロット（m5_cores3_eval.cfg）と対で動く。
        #  設計: 非公開作業記録/20260722-gdma-design/README.md
        #
        #  2026-08-08: LX6でも要る（SD-over-SPIが同じ確保API経路
        #  （m5_kernel_shim.cのesp_intr_alloc()経由）を使うため、S3限定には
        #  できない。GDMAが要らないLX6は割込み線1本だけを使う設計にした
        #  （esp_shim_intr_lines.hのNSLOTがチップ単位で変わる。詳細は同ヘッダ、
        #  経緯は非公開作業記録/20260807-p22-lx6-smp-research/RESULT.md、
        #  非公開作業記録/20260808-lx6-smp-intr-redesign/RESULT.md）。
        ${R}/esp/shim/esp_shim_intr.c
        #  S2：スタブ踏破トレース（「黙る no-op を作らない」ための共通土台）。
        #  M5_STUB_HIT() を通ったスタブは初回呼び出しで即時 1 行出す。
        ${R}/m5/shim/m5_stub_trace.c
        #  libstdc++ pthread no-op グルー ＋ newlib syscall スタブ
        #  （_sbrk/_write/_read/_close/_fstat/_lseek。arch の chip_rom_libc.c は
        #   カーネル内部＝per-task _reent に密結合のため流用せず自前 bare-metal 版）。
        ${R}/m5/shim/m5_libcxx_glue.c
        #  実 M5GFX を叩くアプリ経路（SPI positive control ＋ begin autodetect）。
        #  2026-08-01（Phase H M2C）：m5_cores3_demo.c/m5_cores3_demo_m5.cppから
        #  実際に呼ばれることは無い（grep実測で0件）、かつS3固有のSPI2/S3
        #  レジスタ診断コードを持つ（soc/system_reg.h等）ため、demoではリンク対象
        #  から外す（eval/wifiでは従来どおり無条件リンク＝golden保護構成は不変）。
        $<$<AND:$<NOT:$<STREQUAL:${A1_M5_APP},demo>>,$<NOT:$<STREQUAL:${A1_M5_APP},factory>>,$<NOT:$<STREQUAL:${A1_M5_APP},cardputer>>>:${R}/m5/app/m5_cores3_eval/m5_cores3_eval_gfx.cpp>
        #  esp_shim_log_emerg / esp_shim_get_core_id（cxx_runtime.cpp が参照。1-5 で
        #  esp_shim.c 直追加が golden を壊した教訓から分離された M5 専用ファイル）
        ${R}/m5/compat/esp_shim_m5_ext.c
        #  soc データ表（register 直アクセス用）:
        #    i2c_periph.c   … i2c_periph_signal（I2C SDA/SCL 信号 index）
        #    gpio_periph.c  … GPIO_PIN_MUX_REG 等（gpio_ll/iomux が参照）
        #  2026-08-01（Phase H M2C）: chip別に分岐（S3固定だとLX6ビルドで
        #  IO_MUX_GPIO28_REG等（S3専用GPIO40-48拡張）が未宣言エラーになる）。
        $<$<STREQUAL:${A1_CHIP},esp32>:${R}/esp-idf/components/soc/esp32/i2c_periph.c>
        $<$<STREQUAL:${A1_CHIP},esp32>:${R}/esp-idf/components/soc/esp32/gpio_periph.c>
        $<$<NOT:$<STREQUAL:${A1_CHIP},esp32>>:${R}/esp-idf/components/soc/esp32s3/i2c_periph.c>
        $<$<NOT:$<STREQUAL:${A1_CHIP},esp32>>:${R}/esp-idf/components/soc/esp32s3/gpio_periph.c>)
    #  seam_common: kernel/target/arch include ＋ 共通フラグ（-O2 -Wall -g -mlongcalls）
    #  ＋ TNUM_PRCID=1 等。M5 の ESP-IDF include/define と compat をこの上に重ねる。
    target_link_libraries(m5_gfx_objs PRIVATE seam_common)
    target_include_directories(m5_gfx_objs PRIVATE
        ${R}/m5/compat/freertos ${R}/m5/compat ${R}/esp/shim
        ${R}/fmp3/fmp3_core/kernel        # chip_rom_libc.c が kernel_impl.h を引く
        #  2026-08-01（Phase H M0C）: M5GFXのplatforms/device.hppはS3では
        #  CONFIG_IDF_TARGET_ESP32S3分岐でBus_Parallel8.hppを含めないが、
        #  LX6（無印esp32、genericな#else分岐）では含める。同ヘッダは
        #  __has_include(<driver/i2s_types.h>)を試すため、LX6ビルドにのみ
        #  この-Iを足す（S3には影響しない＝golden保護構成は不変）。
        $<$<STREQUAL:${A1_CHIP},esp32>:${R}/esp-idf/components/esp_driver_i2s/include>
        #  同じくM5GFXのesp32/Bus_SPI.hppがHSPI_HOST/VSPI_HOST（chip別 header
        #  hal/esp32/include/hal/spi_types.h が定義するレガシー別名）を使う。
        #  M5_IDF_INC内の`-I .../hal/include`（chip非依存の汎用版・HSPI/VSPI無し）
        #  より前に置き、同名ヘッダの解決を chip 版で勝たせる（ESP-IDF本来のビルドは
        #  target別incディレクトリのみを渡すため本来この重複自体が無い。手組み
        #  incflagsゆえの順序依存であり、リストの前方に置くことで対処する）。
        $<$<STREQUAL:${A1_CHIP},esp32>:${R}/esp-idf/components/hal/esp32/include>
        #  2026-08-01（Phase H M2C）: m5_idf_stubs.c（本ターゲット内）のLX6専用
        #  touch_pad_*スタブが<driver/touch_sensor_legacy.h>を要る（M5Unified.cpp
        #  側と同じ理由。target_include_directories(m5_unified_objs ...)の
        #  同名追加とは別ターゲットなので個別に要る）。
        $<$<STREQUAL:${A1_CHIP},esp32>:${R}/esp-idf/components/driver/touch_sensor/include>
        $<$<STREQUAL:${A1_CHIP},esp32>:${R}/esp-idf/components/driver/touch_sensor/esp32/include>
        ${M5_IDF_INC})
    target_compile_definitions(m5_gfx_objs PRIVATE ${M5_IDF_DEFS} ${M5U_AUDIO_DEFS})
    #  Cardputer ADV（2026-11-17）: M5GFX が SPI3 を使うので m5 シムの SPI3 の枝を有効にする
    #  （m5/shim/m5_spi_bus_stub.c の #ifdef M5_SPI3。他の m5 構成には定義しない）。
    #  A1_M5_NC_NO_SPI3=ON は試験用（SPI3 の枝が無いと描画で止まることの実演）。
    if(A1_M5_APP STREQUAL "cardputer" AND NOT A1_M5_NC_NO_SPI3)
        target_compile_definitions(m5_gfx_objs PRIVATE M5_SPI3)
    endif()
    #  S6-c #3（2026-07-22）：診断スイッチを m5_gfx_objs にも届ける。
    #    m5_cores3_eval_gfx.cpp は seam_objs ではなく本ターゲットに居るため、
    #    従来 M5_DIAG_STAGE1 が**一度も届いていなかった**（上の seam_objs への適用は
    #    m5_cores3_eval.c / m5_diag_core.c にしか効かない）。同ファイルの [PC-INT] を
    #    ゲートするにあたり、-D で再実演できるよう伝播も直す。QEMU 側
    #    （m5/app/m5_cores3_eval/qemu/CMakeLists.txt）と**同じ意味**にすること。
    #    既定は空リストなので既定ビルドの出力は不変。M5GFX submodule はこれらの
    #    マクロ名を使わない（実測 0 件）。
    if(M5_DIAG_DEFS)
        target_compile_definitions(m5_gfx_objs PRIVATE ${M5_DIAG_DEFS})
    endif()
    target_compile_options(m5_gfx_objs PRIVATE
        #  section 単位 GC 有効化：M5GFX は CJK ビルトインフォント（efont cn/ja/kr/tw ＋
        #    IPA japan で計 ~40MB の .rodata）を同梱する。DROM は 4MB しか無いため，
        #    未参照フォント/パネル/コードを --gc-sections（xip リンク既定 ON）で落とせる
        #    よう -ffunction-sections -fdata-sections で分割する。到達可能な begin() 経路の
        #    シンボルのみ残る（CoreS3 英字スモークに CJK フォントは不要）。
        -ffunction-sections -fdata-sections
        #  ambient ESP-IDF ヘッダ供給（ESP_IDF_VERSION/heap_caps/esp_rom_*）。
        #  C++ TU 限定。C の font/utility（lgfx_qrcode.c 等）に付けると prelude 経由の
        #    <stdbool.h> が qrcode.h の `typedef unsigned char bool` と衝突する（1-5 実測）。
        #    C の stub/font は prelude 不要。
        "SHELL:$<$<COMPILE_LANGUAGE:CXX>:-include ${R}/m5/idf_compat/m5_idf_prelude.h>"
        #  C++ TU だけ M5GFX 用フラグ（C の font/stub には付けない）。
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>
        $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>)
    add_dependencies(m5_gfx_objs generate_cfg_gen_files)
    set(A1_CONSUMER_OBJS_GENEX "${A1_CONSUMER_OBJS_GENEX};$<TARGET_OBJECTS:m5_gfx_objs>")
    list(APPEND A1_CONSUMER_DEPS m5_gfx_objs)

    #  ------------------------------------------------------------------------
    #  M5（段階2 / S1）: 実 M5Unified（M5Unified.cpp + utility 一式）。
    #  M5GFX と同様に **golden 5 構成には一切載らない**（この if(A1_VARIANT m5)
    #    ブロック内でのみ定義され、golden の CONSUMER_OBJS には現れない）。
    #  Speaker_Class.cpp / Mic_Class.cpp は **除外**する。
    #    理由（段階2 事前調査の予測。S1 で実測検証する）: この 2 ファイルだけが
    #    FreeRTOS のタスク API（xTaskCreate/vTaskDelete/ulTaskNotifyTake/
    #    xTaskNotifyGive）を使い、うち notify 系は m5/compat/freertos の
    #    compat ヘッダに宣言すら無いためリンクではなく **コンパイル**で落ちる。
    #  basename 衝突（cmake/a1_xip_build.cmake の fail-closed 検査）は無いことを
    #    確認済み（M5Unified 内・M5GFX 対とも重複 basename ゼロ、2026-07-21 実測）。
    #  ------------------------------------------------------------------------
    file(GLOB _m5uni_cpp
        ${R}/m5/M5Unified/src/*.cpp
        ${R}/m5/M5Unified/src/utility/*.cpp
        ${R}/m5/M5Unified/src/utility/imu/*.cpp
        ${R}/m5/M5Unified/src/utility/led/*.cpp
        ${R}/m5/M5Unified/src/utility/power/*.cpp
        ${R}/m5/M5Unified/src/utility/rtc/*.cpp)
    #  Speaker/Mic を敢えて含める positive control 用スイッチ（既定 OFF）。
    #  ON にすると ulTaskNotifyTake/xTaskNotifyGive 未宣言で **コンパイル**が落ちる
    #  ことを S1 で実証済み（非公開作業記録/20260721-m5-stage2/S1-link-boundary.md §3）。
    #  2026-08-04: `option(M5U_WITH_AUDIO ...)` の宣言は**上（A1_VARIANT=m5 ブロックの
    #    冒頭）へ移した**。理由: 合成構成の音声プール（`SHIM_AUDIO_TSK1/2`）を
    #    `M5_SHIM_AUDIO` で切り分けるのに、`A1_EXTRA_DEFS` が消費される :1289 より
    #    **前**でこのスイッチの値が要るため。ここで宣言していると間に合わない。
    #    （宣言位置を変えただけで既定 OFF・意味は同じ。使う側は以下そのまま。）
    if(NOT M5U_WITH_AUDIO)
        list(FILTER _m5uni_cpp EXCLUDE REGEX
             "utility/(Speaker|Mic)_Class\\.cpp$")
    else()
        #  2026-08-01: M5.Speaker を実際に呼ぶ側（m5_cores3_demo / m5_factory_demo）へ
        #  「使ってよい」の印を渡す。
        #  M5U_WITH_AUDIO 自体はソースリストを選ぶ CMake 側のスイッチで、コードからは見えない。
        #
        #  2026-08-03 修正（T-2 の実機 boot2 で実測）: ここは元々
        #    `list(APPEND A1_EXTRA_DEFS M5_AUDIO)` だったが、**1 度も効いていなかった**。
        #    `A1_EXTRA_DEFS` は本行より**前**（:1505/:1519/:1547 の
        #    `target_compile_definitions(seam_common ...)` と :1289/:1296 の
        #    `FMP3_COMPILE_DEFS`）で既に消費済みで、ここで append しても
        #    どのコンパイル行にも現れない（実測: `build.ninja` に `-DM5_AUDIO` が 0 件）。
        #    ⇒ 実機で `[SPK] SKIP: M5_AUDIO 未定義` が出た（`M5U_WITH_AUDIO=ON` なのに）。
        #    これは「ビルド系が -D を黙って無視する」罠（S6-a で 1 度踏んだ型）の再発である。
        #    m5 のターゲットへ**直接**付ける形に直す。
        set(M5U_AUDIO_DEFS M5_AUDIO)
    endif()
    if(NOT DEFINED M5U_AUDIO_DEFS)
        set(M5U_AUDIO_DEFS "")
    endif()

    #  S2（2026-07-21）: `M5.begin()` を実際に呼ぶアンカー TU。
    #  S1 実測により、これが無いと `--gc-sections` が M5Unified を丸ごと捨てて
    #  「リンクが通る＝境界が閉じた」という**誤った結論**になる
    #  （非公開作業記録/20260721-m5-stage2/S1-link-boundary.md §0-2）。
    #  既定 ON。OFF にすると段階1（1-5）の構成＝M5GFX 直叩きのみへ戻る。
    option(M5U_BEGIN "M5Unified の M5.begin() を実際に呼ぶ（S2 のリンク境界アンカー）" ON)
    if(M5U_BEGIN)
        #  2026-08-01（Phase H M2C）：m5_unified_smoke.cpp/m5_sensors.cppは
        #  m5_cores3_demo.c/m5_cores3_demo_m5.cppから呼ばれることが無い
        #  （grep実測で0件。m5_cores3_eval.cのmain_task経由でのみ使われる）、かつ
        #  S3固有のカメラ/GDMAレジスタ診断コードを大量に持つため、demoでは
        #  リンク対象から外す（eval/wifiでは従来どおり無条件リンク＝golden
        #  保護構成は不変）。
        if(NOT A1_M5_APP STREQUAL "demo" AND NOT A1_M5_APP STREQUAL "factory" AND NOT A1_M5_APP STREQUAL "cardputer")
            list(APPEND _m5uni_cpp ${R}/m5/app/m5_cores3_eval/m5_unified_smoke.cpp
            #  2026-07-22 分離: センサ読み出し（IMU/RTC/AW9523/LTR）。
            #  由来も目的も違うものが 1,352 行に同居していたため。
            ${R}/m5/app/m5_cores3_eval/m5_sensors.cpp)
        endif()
        #  Arduino T1 ファサード（opt-in。option 定義と -D の供給は前方の
        #  A1_ARDUINO_T1 ブロック＝A1_EXTRA_DEFS の消費点より前に在る）。
        #  arduino_time は C の TU（kernel.h を C++ から含めない規約のため）だが、
        #  この list は .c も受ける（m5_psram.c 等の前例どおり言語はファイル単位）。
        if(A1_ARDUINO_T1)
            list(APPEND _m5uni_cpp
                ${R}/arduino/core/Print.cpp
                ${R}/arduino/core/HardwareSerial.cpp
                ${R}/arduino/core/arduino_time.c)
            if(A1_ARDUINO_T1_PROBE)
                list(APPEND _m5uni_cpp ${R}/arduino/probe/arduino_t1_probe.cpp)
            endif()
            #  T1.5（A-5）: Serial RX の胴体（C の TU。kernel.h と
            #  syssvc/serial.h を C++ 側へ持ち込まないため）。
            if(A1_ARDUINO_T15)
                list(APPEND _m5uni_cpp ${R}/arduino/core/arduino_serial.c)
                if(A1_ARDUINO_T15_PROBE)
                    list(APPEND _m5uni_cpp ${R}/arduino/probe/arduino_t15_probe.cpp)
                endif()
            endif()
        endif()
        if(A1_ARDUINO_T2)
            list(APPEND _m5uni_cpp ${R}/arduino/core/arduino_gpio.c)
            if(A1_ARDUINO_T2_PROBE)
                list(APPEND _m5uni_cpp ${R}/arduino/probe/arduino_t2_probe.cpp)
            endif()
        endif()
        if(A1_ARDUINO_T3)
            list(APPEND _m5uni_cpp ${R}/arduino/core/arduino_interrupt.c)
            if(A1_ARDUINO_T3_PROBE)
                list(APPEND _m5uni_cpp ${R}/arduino/probe/arduino_t3_probe.cpp)
            endif()
        endif()
        if(A1_ARDUINO_T4)
            list(APPEND _m5uni_cpp ${R}/arduino/core/Wire.cpp ${R}/arduino/core/SPI.cpp)
            if(A1_ARDUINO_T4_PROBE)
                list(APPEND _m5uni_cpp ${R}/arduino/probe/arduino_t4_probe.cpp)
            endif()
        endif()
        #  T5 は **C++ の顔だけ**をこちらへ（胴体 arduino_wifi.c/arduino_net.c は
        #  _seam_wifi_srcs 側。esp/lwip の include をここへ流さないため）。
        if(A1_ARDUINO_T5)
            list(APPEND _m5uni_cpp
                ${R}/arduino/core/WiFi.cpp
                ${R}/arduino/core/WiFiClient.cpp)
            if(A1_ARDUINO_T5_PROBE)
                list(APPEND _m5uni_cpp ${R}/arduino/probe/arduino_t5_probe.cpp)
            endif()
            #  A-4: 自動再接続の probe（T5 probe の後に走る）
            if(A1_ARDUINO_A4_PROBE)
                list(APPEND _m5uni_cpp ${R}/arduino/probe/arduino_a4_probe.cpp)
            endif()
        endif()
        #  A-8: スケッチランナー＋利用者スケッチ（_a1_sketch_src は前方の
        #  A1_ARDUINO_SKETCH ブロックで解決済み＝存在確認も済んでいる）。
        #  スケッチは C++ の TU（setup/loop は C++ リンケージ）なのでこちら側。
        if(A1_ARDUINO_SKETCH)
            list(APPEND _m5uni_cpp
                ${R}/arduino/core/arduino_sketch_runner.cpp
                ${_a1_sketch_src})
        endif()
        list(APPEND _m5uni_cpp
        ${R}/m5/drivers/m5_aw9523.cpp		# AW9523B ドライバ（目標の律速項目）
        ${R}/m5/drivers/m5_sdcard.cpp		# microSD（GPIO35 の二役を調停・opt-in）
        ${R}/m5/shim/m5_psram.c			# PSRAM(8MB quad)・opt-in
        ${R}/m5/drivers/m5_sdcard_idf.c		# microSD(ESP-IDF SPI/SD)・opt-in
        #  カメラ/GDMA-M2M診断とSDが取り合う GDMA ch0 の一時退避/復元（2026-08-01に
        #  m5_gdma_m2m.c から分離。m5_cam_capture.c の m5_cam_capture_try() からも
        #  呼ばれるため driver 層に置く。中身は #if defined(M5_SDSPI) ガードで
        #  A1_M5_SDSPI=OFF なら空 TU）。
        ${R}/m5/drivers/m5_gdma_guard.c
        #  2026-08-01（Phase H・m5_axp_tdie_log疎結合化）: m5_cam_capture.cが
        #  呼ぶAXP2101 die温度ログを、旧・eval専用TU(m5_sensors.cpp、demoでは
        #  リンク対象外)から共有ドライバ層へ分離。demo構成でm5_cam_captureを
        #  リンクすると本関数が未定義になっていた潜在バグの修正
        #  （LX6横展開作業中に発見。S3+demo+カメラONでも同様に壊れていたはず）。
        ${R}/m5/drivers/m5_axp_tdie.cpp
        #  A1_M5_FATFS（2026-07-31）: FatFs 本体（submodule のまま）＋ 自前 diskio。
        $<$<BOOL:${A1_M5_FATFS}>:${R}/esp-idf/components/fatfs/src/ff.c>
        $<$<BOOL:${A1_M5_FATFS}>:${R}/m5/drivers/m5_fatfs.c>
        $<$<BOOL:${A1_M5_SD_LOG}>:${R}/m5/util/m5_sd_log.c>
        ${R}/m5/shim/trace/m5_spi_trace.c		# SPI 初期化の進行トレース・opt-in
        #  G-1（2026-07-22）: GDMA memory-to-memory ブリングアップ。
        #  esp/shim/esp_shim_intr.c（割込み確保シム）を実際に動かす乗り物。
        #  2026-08-08: S3限定のまま維持する。classic ESP32(LX6)にはGDMA自体が
        #  無い（esp_shim_intr.c冒頭コメント参照）ため、本ファイルの試験内容
        #  そのものがLX6に適用できない（esp_shim_intr.c自体はSD-over-SPIの
        #  ためLX6でもリンクされるようになったが、GDMA固有のこのブリングアップ
        #  コードは引き続きS3限定）。
        $<$<STREQUAL:${A1_CHIP},esp32s3>:${R}/m5/app/m5_cores3_eval/m5_gdma_m2m.c>
        #  G-3c（2026-07-22）: LCD_CAM+GDMA で画素を運ぶ。
        ${A1_M5_CAM_SRC}
        #  sample の C++ 側（M5 に触れる層）。M5Unified.hpp を include するので
        #  M5GFX/M5Unified の include 集合を持つ本ターゲットに置く。
        $<$<STREQUAL:${A1_M5_APP},demo>:${R}/m5/app/m5_cores3_demo/m5_cores3_demo_m5.cpp>
        $<$<STREQUAL:${A1_M5_APP},factory>:${R}/m5/app/m5_factory_demo/m5_factory_demo_m5.cpp>
        $<$<STREQUAL:${A1_M5_APP},cardputer>:${R}/esp/demo_cardputer/cardputer_m5.cpp>)
        #  m5_cores3_eval.c（seam_objs）から m5_unified_run() を呼ぶ。
        target_compile_definitions(seam_objs PRIVATE TOPPERS_M5_UNIFIED)
    endif()
    #  S6-a：描画＋60 秒生存を m5_unified_smoke.cpp に足す（下の m5_unified_objs へ）。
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
    #  「-D がビルド系に黙って無視される」罠（S6-a で実際に 1 度踏んだ）を塞ぐため、
    #    実際に m5_unified_objs へ付いた定義を configure ログへ必ず吐く。
    #    採取スクリプトはこれではなく **ELF のマーカ実在**で検査する（より強い）。
    message(STATUS "M5 draw defs: [${M5U_DRAW_DEFS}]")

    #  ------------------------------------------------------------------
    #  submodule（M5GFX / M5Unified）のソースだけ -Wsign-compare を外す
    #  ------------------------------------------------------------------
    #  2026-08-03。**我々のコードには一切適用しない**（ファイル単位で指定する）。
    #  【なぜ外すか】残っていた 10 件の -Wsign-compare は全て M5GFX/M5Unified
    #    （vendored な submodule）由来で、我々は直せない（直すと upstream と
    #    乖離し、更新のたびに当て直しになる）。**直せない警告を出し続けると、
    #    それがノイズ床になって「新しく出た本物の警告」が見えなくなる**——
    #    本プロジェクトが別件で得た教訓（既知の失敗をノイズ床にした瞬間、
    #    そこは検出器として死ぬ）と同じ型である。
    #  **広げないこと。** 対象は `_m5gfx_cpp`/`_m5gfx_c`/`_m5uni_cpp`＝
    #    submodule から glob したファイルのみ。我々の m5/shim・m5/drivers・
    #    esp/shim は同じターゲットに同居しているが、**含めていない**。
    #  コード生成には影響しない（警告の有無だけ）。golden がバイト不変で
    #    あることを実測で確かめること。
    set_source_files_properties(
        ${_m5gfx_cpp} ${_m5gfx_c} ${_m5uni_cpp}
        PROPERTIES COMPILE_OPTIONS "-Wno-sign-compare")

    add_library(m5_unified_objs OBJECT ${_m5uni_cpp}
        #  S2：M5.begin() 経路で**実際に**未定義になった 18 本のスタブ
        #  ＋ esp_restart の実装（no-op ではなく本物の SW_SYS_RST）。
        #  未実在シンボルは意図的に未定義のまま＝fail-closed（ファイル冒頭コメント）。
        #  LTR-553ALS 最小ドライバ（2026-07-22）。M5Unified のヘッダを使うので
        #  m5_unified_objs 側に置く（m5_gfx_objs では include 集合が違う）。
        ${R}/m5/drivers/m5_ltr553.cpp
        #  Unit DLight（BH1750FVI・外部 Port A）最小ドライバ（2026-07-22）。
        #  同じく M5Unified のヘッダ（M5.Ex_I2C）を使うので m5_unified_objs 側。
        ${R}/m5/drivers/m5_dlight.cpp
        #  2026-08-01（Phase H M3C）: Unit ENV III（SHT30温湿度のみ。QMP6988気圧は
        #  補正式が複雑なため範囲外・ユーザー判断）。
        ${R}/m5/drivers/m5_env3.cpp
        #  カメラ土台（2026-07-22）: GC0308 の SCCB アクセス層（read-only）。
        #  設定 API は esp32-camera の調達方法が決まってから（m5_gc0308.cpp 冒頭）。
        ${R}/m5/drivers/m5_gc0308.cpp
        ${R}/m5/shim/m5_unified_stubs.c
        #  S3（2026-07-21）：M5.begin() 段階到達トレース。リンカ --wrap で
        #  begin() が呼ぶ非 inline メンバ関数を横取りし、入口/出口を即時 1 行出す
        #  （target_fput_log 直）。--wrap 名の実在は __real_* が未定義になることで
        #  保証される＝fail-closed（詳細は m5/shim/trace/m5_begin_trace.c 冒頭）。
        #  QEMU ハーネス（m5/app/m5_cores3_eval/qemu/）と**同じファイル・同じ
        #  wrap 集合**を使う。S5/S6 の実機 run で QEMU の地図と直接比較するため。
        ${R}/m5/shim/trace/m5_begin_trace.c)
    target_link_libraries(m5_unified_objs PRIVATE seam_common)
    target_include_directories(m5_unified_objs PRIVATE
        ${R}/m5/compat/freertos ${R}/m5/compat ${R}/esp/shim
        #  m5/shim/trace/{m5_begin_trace,m5_spi_trace}.c が同ディレクトリ在住を
        #    前提に "m5_stub_trace.h" を quoted include するため（m5/shim/trace/
        #    へ 2026-08-01 移動、ヘッダ本体は共通土台として m5/shim/ に残置）。
        ${R}/m5/shim
        #  m5_sensors.cpp が "m5_sd_log.h" を quoted include するため
        #    （m5_sd_log.{c,h} は 2026-08-01 に m5/shim/ から m5/util/ へ移動）。
        ${R}/m5/util
        ${R}/fmp3/fmp3_core/kernel
        #  m5_gdma_m2m.c（別ディレクトリ m5/app/m5_cores3_eval/ 在住）が
        #    "m5_gdma_guard.h" を quoted include するため（2026-08-01 に
        #    m5_cam_capture.c と同じ m5/drivers/ へ分離）。
        ${R}/m5/drivers
        #  G-3d: GC0308 レジスタ表（vendored 無改変）。m5_gc0308.cpp が
        #    "gc0308_settings.h" を include し、settings.h 内の相対 include も
        #    この 1 パスで解決する（vendor/gc0308/README.md）。
        ${R}/m5/drivers/vendor/gc0308
        ${R}/m5/M5Unified/src
        #  S1 実測（2026-07-21）: M5Unified.hpp は Speaker_Class.hpp / Mic_Class.hpp を
        #    **無条件に** include するので、.cpp を除外しても i2s ヘッダは必要になる。
        #    （事前調査の「2ファイルをビルドから外せば済む」という予測は誤り。）
        ${R}/esp-idf/components/esp_driver_i2s/include
        #  2026-08-01（Phase H M2C・LX6のみ）: M5Unified.cppの
        #  `#if defined(CONFIG_IDF_TARGET_ESP32) && SOC_TOUCH_SENSOR_SUPPORTED`
        #  ブロック（esp/config/esp32/sdkconfig.hがCONFIG_IDF_TARGET_ESP32を
        #  無条件定義するため常に活性）が`driver/touch_pad.h`（classic ESP32の
        #  静電容量タッチAPI）を要求する。Core Basicは物理タッチパネルを
        #  持たない機種だが、コンパイル自体は通す必要があるため実ヘッダを足す
        #  （実行時にこの経路を辿るかは別問題。S3には無関係＝chip条件で絞る）。
        $<$<STREQUAL:${A1_CHIP},esp32>:${R}/esp-idf/components/driver/touch_sensor/include>
        #  driver/touch_sensor.h（M5Unified.cppが__has_includeで探す方）はchip別
        #  サブディレクトリ（.../touch_sensor/esp32/include/driver/touch_sensor.h）
        #  に居るため、上の共通includeとは別にこちらも要る。
        $<$<STREQUAL:${A1_CHIP},esp32>:${R}/esp-idf/components/driver/touch_sensor/esp32/include>
        #  LED_Strip_Class.hpp → driver/rmt_types.h（新 RMT ドライバのヘッダのみ）
        ${R}/esp-idf/components/esp_driver_rmt/include
        #  Power_Class.cpp → driver/adc.h（legacy）/ esp_adc_cal.h（deprecated）
        ${R}/esp-idf/components/driver/deprecated
        ${R}/esp-idf/components/esp_adc/include
        ${R}/esp-idf/components/esp_adc/deprecated/include
        ${R}/esp-idf/components/esp_adc/interface
        ${R}/esp-idf/components/esp_adc/esp32s3/include
        #  A1_M5_SDSPI（2026-07-26）: `m5_sdcard_idf.c` が microSD を**実際に読む**ために
        #    `driver/sdspi_host.h`（sdspi_host_init_device / SDSPI_*_DEFAULT）と
        #    `sdmmc_cmd.h`（sdmmc_card_init / sdmmc_read_sectors）を include する。
        #    構造体（sdmmc_card_t / sdmmc_host_t）はレイアウトが一致していないと壊れるので
        #    **手書き宣言はしない**——本物のヘッダを引く。
        $<$<BOOL:${A1_M5_SDSPI}>:${R}/esp-idf/components/esp_driver_sdspi/include>
        $<$<BOOL:${A1_M5_SDSPI}>:${R}/esp-idf/components/sdmmc/include>
        #  A1_M5_FATFS: ff.h / diskio.h（FatFs 素の方。IDF の diskio 登録層は使わない）
        $<$<BOOL:${A1_M5_FATFS}>:${R}/esp-idf/components/fatfs/src>
        $<$<BOOL:${A1_M5_SD_LOG}>:${R}/m5/shim>
        #  A-8: スケッチ（利用者の .cpp・置き場所は任意）から
        #  `#include "Arduino.h"` が Arduino 純正どおりに書けるようにする。
        #  probe（arduino/probe/）は `../core/Arduino.h` と相対で書いており
        #  この経路には依存しない＝既存 TU のバイト列は動かない。
        $<$<BOOL:${A1_ARDUINO_SKETCH}>:${R}/arduino/core>
        ${M5_IDF_INC})
    target_compile_definitions(m5_unified_objs PRIVATE ${M5_IDF_DEFS} ${M5U_DRAW_DEFS} ${M5U_AUDIO_DEFS})
    target_compile_options(m5_unified_objs PRIVATE
        -ffunction-sections -fdata-sections
        #  A1_M5_FATFS（2026-07-31）: FatFs の設定を**先回りして**読ませる。
        #  C の TU（ff.c / m5_fatfs.c）に掛ける必要があるので言語で分けない。
        #  これが効かないと IDF 版 ffconf.h（FF_FS_READONLY 0・FF_FS_REENTRANT 1）が
        #    読まれ、FreeRTOS の ff_mutex_* を要求されてリンクが落ちる＝**沈黙しない**。
        $<$<BOOL:${A1_M5_FATFS}>:SHELL:-include ${R}/m5/drivers/m5_ffconf.h>
        "SHELL:$<$<COMPILE_LANGUAGE:CXX>:-include ${R}/m5/idf_compat/m5_idf_prelude.h>"
        #  S1 実測: Power_Class.cpp は esp_restart() を呼ぶが <esp_system.h> を
        #    include していない（M5Unified 側の暗黙依存）。submodule 無改変で通すため
        #    m5_unified_objs 限定で force-include する（prelude を汚さない＝M5GFX 側の
        #    生成物に影響させない）。
        "SHELL:$<$<COMPILE_LANGUAGE:CXX>:-include esp_system.h>"
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>
        $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>)
    #  G-3d: gc0308_settings.h は書式別 dvp 8 本を include するが、使うのは
    #    320×240 RGB565 の 1 配列だけ。残り 7 本の static const 配列は未使用で
    #    --gc-sections が落とすが、コンパイル時に -Wunused-const-variable が出る。
    #    vendored（無改変）ヘッダ由来なので m5_gc0308.cpp に限って抑制する。
    set_source_files_properties(${R}/m5/drivers/m5_gc0308.cpp PROPERTIES
        COMPILE_OPTIONS "-Wno-unused-const-variable")
    add_dependencies(m5_unified_objs generate_cfg_gen_files)
    set(A1_CONSUMER_OBJS_GENEX "${A1_CONSUMER_OBJS_GENEX};$<TARGET_OBJECTS:m5_unified_objs>")
    list(APPEND A1_CONSUMER_DEPS m5_unified_objs)
    #  M5GFX 側 TU も M5Unified ヘッダを見られるように（M5Unified.hpp が M5GFX を
    #  include する逆方向のみなので現状は不要だが、アプリ TU が両方を引くため）
    target_include_directories(m5_gfx_objs PRIVATE ${R}/m5/M5Unified/src)
    target_include_directories(seam_cxx PRIVATE ${R}/m5/M5Unified/src)
endif()

#
#  ============================================================================
#  XIP リンク → app_xip.bin
#    S3 : 2パス PADDR 自己整合（flash_cache_init.o をパスごとにコンパイル）
#    LX6: 単パス（esp32_xip*.ld が IROM/DROM を固定・flash_cache_init.o は consumer 側）
#    esp/ble: 上記 ＋ blob group リンク（driver へ A1_LINK_* を渡す）
#  ============================================================================
#

#  esptool は idf5.5 python（idf6.1 非依存）
file(GLOB _idf55_pys $ENV{HOME}/tools/espressif/python_env/idf5.5_py3.*_env/bin/python)
if(NOT _idf55_pys)
    message(FATAL_ERROR "idf5.5 python (esptool) が見つからない")
endif()
list(SORT _idf55_pys)
list(GET _idf55_pys -1 A1_ESPTOOL_PY)

set(A1_XIP_DIR    ${CMAKE_BINARY_DIR}/xip)
set(A1_XIP_BIN    ${A1_XIP_DIR}/app_xip.bin)
set(A1_XIP_DRIVER ${R}/cmake/a1_xip_build.cmake)

file(MAKE_DIRECTORY ${A1_XIP_DIR})

#  ---- positive/negative control 転送（レビュー指摘・2026-07-20 F2）----
#  configure 時に -DA1_POISON_PADDR=<offset> を渡すと driver の poison が有効になり、
#  (a) positive control: app_xip.bin の sha が変わる、(b) negative control: [F-2] が
#  必ず FATAL する、の両方を通常のビルド経路で再現できる。未指定なら本番と同一。
set(A1_POISON_ARG "")
if(DEFINED A1_POISON_PADDR)
    set(A1_POISON_ARG -DA1_POISON_PADDR=${A1_POISON_PADDR})
endif()

#  ---- driver へ渡す追加リンク引数（blob group・-u・ld 上書き・追加 -T） ----
#  区切りは '@@'（';' を使うと cmake -P の -Dvar=... 展開でリスト分割され、
#    別々の引数に化けて driver に届かない）。driver 側で '@@'→';' へ戻す。
set(A1_LINK_ARGS "")

#  ---- app_xip.bin の Ninja 依存に載せるファイル群（レビュー指摘・2026-07-20 F1）----
#  driver(a1_xip_build.cmake)は cmake -P スクリプトモードで走るため独自の依存グラフを
#  持たない。app_xip.bin の add_custom_command の DEPENDS が唯一の再ビルド判定なので、
#  driver が実際に読む「ソース／リンカスクリプト／依存.a」をここで明示する。
#  これを怠ると flash_cache_init.c・xip.ld・rom.ld・blob.a を変更しても stale な
#  app_xip.bin が残る（＝現行バグ。golden はフルビルドなのでバイト同一性には無影響）。
set(A1_XIP_DEPS "")

if(A1_VARIANT STREQUAL "wifi")
    if(A1_CHIP STREQUAL "esp32s3")
        set(_wifi_blob ${R}/esp-idf/components/esp_wifi/lib/esp32s3)
        set(_coex_blob ${R}/esp-idf/components/esp_coex/lib/esp32s3)
        set(_phy_blob  ${R}/esp-idf/components/esp_phy/lib/esp32s3)
        if(A1_WPA_HWCRYPTO)
            set(_wpa_dir ${R}/esp/lib/wpa_esp32s3_espidf_hwcrypto)
            set(_wpa_builder_hint "esp/boot/build_{wpa_libs,mbedtls_tls}_espidf_esp32s3_hwcrypto.sh")
        else()
            set(_wpa_dir ${R}/esp/lib/wpa_esp32s3_espidf)
            set(_wpa_builder_hint "esp/boot/build_{wpa_libs,mbedtls_tls}_espidf_esp32s3.sh")
        endif()
        set(_lwip_dir  ${R}/esp/lib/lwip_esp32s3_espidf)
        foreach(_f libnet80211.a libpp.a libcore.a libmesh.a)
            if(NOT EXISTS ${_wifi_blob}/${_f})
                message(FATAL_ERROR "wifi blob 欠落: ${_wifi_blob}/${_f}（submodule 未 init?）")
            endif()
        endforeach()
        foreach(_f ${_coex_blob}/libcoexist.a ${_phy_blob}/libphy.a
                   ${_wpa_dir}/libsupplicant.a ${_wpa_dir}/libmbedtls.a
                   ${_wpa_dir}/libmbedcrypto.a ${_lwip_dir}/liblwip.a)
            if(NOT EXISTS ${_f})
                message(FATAL_ERROR "wifi 依存ライブラリ欠落: ${_f}\n"
                    "  先に esp/boot/build_{lwip_lib}_espidf_esp32s3.sh と ${_wpa_builder_hint} を実行すること")
            endif()
        endforeach()
        #  -u 群（rom ld の後）
        set(A1_LINK_UFLAGS "-Wl,-u,mbedtls_psa_crypto_init_include_impl@@-Wl,-u,psa_crypto_init")
        #  blob group（$OBJS2 の後）。classic の順を厳守。
        set(A1_LINK_LIBGROUP
            "-L${_wifi_blob}@@-L${_coex_blob}@@-L${_phy_blob}@@-L${_wpa_dir}@@-L${_lwip_dir}@@-Wl,--start-group@@-lnet80211@@-lpp@@-lcore@@-lcoexist@@-lmesh@@-lphy@@-lsupplicant@@-lmbedtls@@-lmbedcrypto@@-llwip@@-Wl,--end-group")
        set(A1_LINK_ARGS -DA1_LINK_UFLAGS=${A1_LINK_UFLAGS} -DA1_LINK_LIBGROUP=${A1_LINK_LIBGROUP})
        #  LM-D-4（2026-08-08）: hwcrypto層（esp-idf esp_security/src/esp_crypto_periph_clk.c
        #  等、無改変）はレジスタブロック名（SYSTEM 等）を直接参照する。プレーンな
        #  wifi variant はこれまで esp32s3.peripherals.ld を足す必要が無かった
        #  （BLE/m5構成は既に足している——本ファイル該当箇所参照）が、hwcrypto層を
        #  足すと `undefined reference to 'SYSTEM'` でリンクが落ちる（実測）。
        #  A1_WPA_HWCRYPTO=OFF（既定）では 1 バイトも届かない。
        if(A1_WPA_HWCRYPTO)
            list(APPEND A1_LINK_ARGS
                "-DA1_EXTRA_TSCRIPTS=${R}/esp-idf/components/soc/esp32s3/ld/esp32s3.peripherals.ld")
        endif()
        list(APPEND A1_XIP_DEPS
            ${_wifi_blob}/libnet80211.a ${_wifi_blob}/libpp.a ${_wifi_blob}/libcore.a
            ${_wifi_blob}/libmesh.a ${_coex_blob}/libcoexist.a ${_phy_blob}/libphy.a
            ${_wpa_dir}/libsupplicant.a ${_wpa_dir}/libmbedtls.a
            ${_wpa_dir}/libmbedcrypto.a ${_lwip_dir}/liblwip.a)
    else()
        #  ---- LX6-wifi（単パス・esp32_xip_wifi.ld・rom ld 末尾 .blexip.ld・-lrtc・-u 無し）----
        set(_wifi_blob ${R}/esp-idf/components/esp_wifi/lib/esp32)
        set(_coex_blob ${R}/esp-idf/components/esp_coex/lib/esp32)
        set(_phy_blob  ${R}/esp-idf/components/esp_phy/lib/esp32)
        set(_wpa_dir   ${R}/esp/lib/wpa_esp32_espidf)
        set(_lwip_dir  ${R}/esp/lib/lwip_esp32_espidf)
        foreach(_f libnet80211.a libpp.a libcore.a libmesh.a)
            if(NOT EXISTS ${_wifi_blob}/${_f})
                message(FATAL_ERROR "wifi blob 欠落: ${_wifi_blob}/${_f}（submodule 未 init?）")
            endif()
        endforeach()
        foreach(_f ${_coex_blob}/libcoexist.a ${_phy_blob}/libphy.a ${_phy_blob}/librtc.a
                   ${_wpa_dir}/libsupplicant.a ${_wpa_dir}/libmbedtls.a
                   ${_wpa_dir}/libmbedcrypto.a ${_lwip_dir}/liblwip.a)
            if(NOT EXISTS ${_f})
                message(FATAL_ERROR "LX6-wifi 依存ライブラリ欠落: ${_f}\n"
                    "  先に esp/boot/build_{wpa_libs,mbedtls_tls,lwip_lib}_espidf_esp32.sh を実行すること")
            endif()
        endforeach()
        #  classic の -L 順（espidf 供給を先、legacy $HAL 供給を後方フォールバック）と
        #  group（-lrtc あり）を厳守。-u 群は無し。
        set(A1_LINK_LIBGROUP
            "-L${_wpa_dir}@@-L${_lwip_dir}@@-L${_wifi_blob}@@-L${_coex_blob}@@-L${_phy_blob}@@-L${R}/esp/lib/wpa@@-L${R}/esp/lib/lwip@@-Wl,--start-group@@-lnet80211@@-lpp@@-lcore@@-lcoexist@@-lmesh@@-lphy@@-lrtc@@-lsupplicant@@-lmbedtls@@-lmbedcrypto@@-llwip@@-Wl,--end-group")
        set(A1_LINK_ARGS
            -DA1_LINK_LIBGROUP=${A1_LINK_LIBGROUP}
            -DA1_XIP_LD_OVERRIDE=${R}/fmp3/target/esp32_devkitc_gcc/esp32_xip_wifi.ld
            "-DA1_ROMLDS_OVERRIDE=esp32.rom.ld@@esp32.rom.api.ld@@esp32.rom.libc-funcs.ld@@esp32.rom.libgcc.ld@@esp32.rom.newlib-data.ld@@esp32.rom.newlib-nano.blexip.ld")
        list(APPEND A1_XIP_DEPS
            ${_wifi_blob}/libnet80211.a ${_wifi_blob}/libpp.a ${_wifi_blob}/libcore.a
            ${_wifi_blob}/libmesh.a ${_coex_blob}/libcoexist.a ${_phy_blob}/libphy.a
            ${_phy_blob}/librtc.a ${_wpa_dir}/libsupplicant.a ${_wpa_dir}/libmbedtls.a
            ${_wpa_dir}/libmbedcrypto.a ${_lwip_dir}/liblwip.a)
    endif()
elseif(A1_VARIANT STREQUAL "btclassic")
    #  ---- LX6-BT Classic（単パス・esp32_xip_btc.ld・BT blob group・-lrtc あり・-u 無し）----
    #  archive build_seam_s3_bt_classic_spp_espidf_esp32.sh のリンク行
    #    (-lbt_hal -lbtdm_app -lphy -lrtc -lcoexist) をそのまま写す。
    #  esp32_xip_btc.ld（fmp3/target/esp32_devkitc_gcc/、静的検証段で確認済み・
    #  BTコントローラEM領域とDRAMの物理衝突を避けるチューニング済み）を使う点が
    #  LX6-wifi（esp32_xip_wifi.ld）との唯一のld上の差。ROMLDS集合は同一chip・
    #  同一単パスなので LX6-wifi と同じ。
    set(_bt_blob   ${R}/esp-idf/components/bt/controller/lib_esp32/esp32)
    set(_phy_blob  ${R}/esp-idf/components/esp_phy/lib/esp32)
    set(_coex_blob ${R}/esp-idf/components/esp_coex/lib/esp32)
    set(_bthal_dir ${R}/esp/lib/bt_esp32_classic_espidf)
    foreach(_f ${_bt_blob}/libbtdm_app.a ${_phy_blob}/libphy.a ${_phy_blob}/librtc.a
               ${_coex_blob}/libcoexist.a ${_bthal_dir}/libbt_hal.a)
        if(NOT EXISTS ${_f})
            message(FATAL_ERROR "BT Classic 依存ライブラリ欠落: ${_f}\n"
                "  先に esp/boot/build_bt_hal_lib_classic_espidf_esp32.sh を実行すること")
        endif()
    endforeach()
    set(A1_LINK_LIBGROUP
        "-L${_phy_blob}@@-L${_coex_blob}@@-L${_bt_blob}@@-L${_bthal_dir}@@-Wl,--start-group@@-lbt_hal@@-lbtdm_app@@-lphy@@-lrtc@@-lcoexist@@-Wl,--end-group")
    set(A1_LINK_ARGS
        -DA1_LINK_LIBGROUP=${A1_LINK_LIBGROUP}
        -DA1_XIP_LD_OVERRIDE=${R}/fmp3/target/esp32_devkitc_gcc/esp32_xip_btc.ld
        "-DA1_ROMLDS_OVERRIDE=esp32.rom.ld@@esp32.rom.api.ld@@esp32.rom.libc-funcs.ld@@esp32.rom.libgcc.ld@@esp32.rom.newlib-data.ld@@esp32.rom.newlib-nano.blexip.ld")
    if(A1_BTCLASSIC_INIT_DIAG)
        #  list_begin(NULL) の呼び出し元を特定する（LM-D-4後半・診断専用、第2版）。
        #  vendored（esp-idf）を改変しない方針なのでリンク時 --wrap を使う
        #  （esp/bt/bt_hci_wrap_diag.c と同じ手法、前例あり）。
        list(APPEND A1_LINK_ARGS
            "-DA1_LINK_UFLAGS=-Wl,--wrap=list_begin@@-Wl,--wrap=osi_thread_create")
    endif()
    list(APPEND A1_XIP_DEPS
        ${_bt_blob}/libbtdm_app.a ${_phy_blob}/libphy.a ${_phy_blob}/librtc.a
        ${_coex_blob}/libcoexist.a ${_bthal_dir}/libbt_hal.a)
elseif(A1_VARIANT STREQUAL "ble")
    #  ---- S3-BLE（2パス・bt_funcs.ld＋peripherals.ld・bt blob group・-u 無し）----
    set(_bt_blob   ${R}/esp-idf/components/bt/controller/lib_esp32c3_family/esp32s3)
    set(_phy_blob  ${R}/esp-idf/components/esp_phy/lib/esp32s3)
    set(_coex_blob ${R}/esp-idf/components/esp_coex/lib/esp32s3)
    set(_bthal_dir ${R}/esp/lib/bt_esp32s3_espidf)
    foreach(_f ${_bt_blob}/libbtdm_app.a ${_phy_blob}/libbtbb.a
               ${_coex_blob}/libcoexist.a ${_bthal_dir}/libbt_hal.a)
        if(NOT EXISTS ${_f})
            message(FATAL_ERROR "BLE 依存ライブラリ欠落: ${_f}\n"
                "  先に esp/boot/build_bt_hal_lib_espidf_esp32s3.sh を実行すること")
        endif()
    endforeach()
    #  blob group（$OBJS2 の後）。classic の順を厳守。-u 群は無し。
    if(A1_BLE_WIFI)
        #  合成（2026-08-07）: Wi-Fi blob 群を **同じ --start-group** へ入れる。
        #  別の group に分けると、BT 側 → Wi-Fi 側の後方参照が解決できない
        #    （A1_M5_WIFI が同じ理由で 1 group にまとめている）。
        set(_wifi_blob ${R}/esp-idf/components/esp_wifi/lib/esp32s3)
        set(_wpa_dir   ${R}/esp/lib/wpa_esp32s3_espidf)
        set(_lwip_dir  ${R}/esp/lib/lwip_esp32s3_espidf)
        foreach(_f ${_wifi_blob}/libnet80211.a ${_wifi_blob}/libpp.a
                   ${_wifi_blob}/libcore.a ${_wifi_blob}/libmesh.a
                   ${_wpa_dir}/libsupplicant.a ${_wpa_dir}/libmbedtls.a
                   ${_wpa_dir}/libmbedcrypto.a ${_lwip_dir}/liblwip.a)
            if(NOT EXISTS ${_f})
                message(FATAL_ERROR "BLE＋Wi-Fi 合成の依存が欠落: ${_f}\n"
                    "  先に esp/boot/build_{wpa_libs,mbedtls_tls,lwip_lib}_espidf_esp32s3.sh を実行すること")
            endif()
        endforeach()
        set(A1_LINK_LIBGROUP
            "-L${_phy_blob}@@-L${_coex_blob}@@-L${_bt_blob}@@-L${_bthal_dir}@@-L${_wifi_blob}@@-L${_wpa_dir}@@-L${_lwip_dir}@@-Wl,--start-group@@-lbt_hal@@-lbtdm_app@@-lphy@@-lbtbb@@-lcoexist@@-lnet80211@@-lpp@@-lcore@@-lmesh@@-lsupplicant@@-lmbedtls@@-lmbedcrypto@@-llwip@@-Wl,--end-group")
        list(APPEND A1_XIP_DEPS
            ${_wifi_blob}/libnet80211.a ${_wifi_blob}/libpp.a ${_wifi_blob}/libcore.a
            ${_wifi_blob}/libmesh.a ${_wpa_dir}/libsupplicant.a ${_wpa_dir}/libmbedtls.a
            ${_wpa_dir}/libmbedcrypto.a ${_lwip_dir}/liblwip.a)
    else()
    set(A1_LINK_LIBGROUP
        "-L${_phy_blob}@@-L${_coex_blob}@@-L${_bt_blob}@@-L${_bthal_dir}@@-Wl,--start-group@@-lbt_hal@@-lbtdm_app@@-lphy@@-lbtbb@@-lcoexist@@-Wl,--end-group")
    endif()
    #  追加 -T: bt_funcs.ld（esp/ld で解決）＋ peripherals.ld（$ESPIDF フルパス）。
    set(A1_LINK_ARGS
        -DA1_LINK_LIBGROUP=${A1_LINK_LIBGROUP}
        "-DA1_EXTRA_TSCRIPTS=esp32s3.rom.bt_funcs.ld@@${R}/esp-idf/components/soc/esp32s3/ld/esp32s3.peripherals.ld")
    if(A1_BT_VHCI_DIAG)
        #  コントローラへ渡る HCI コマンドを観測する（LM-D-3・2026-08-07）。
        #  vendored（esp_nimble_hci.c）を改変しない方針なので **リンク時 --wrap** を使う。
        #    M5 の begin トレースが同じ手法を使っており前例がある。
        #  診断ビルドにだけ足す（既定 OFF なので golden は不変）。
        list(APPEND A1_LINK_ARGS "-DA1_LINK_UFLAGS=-Wl,--wrap=esp_vhci_host_send_packet")
    endif()
    list(APPEND A1_XIP_DEPS
        ${_bt_blob}/libbtdm_app.a ${_phy_blob}/libbtbb.a
        ${_coex_blob}/libcoexist.a ${_bthal_dir}/libbt_hal.a
        ${R}/esp-idf/components/soc/esp32s3/ld/esp32s3.peripherals.ld)
elseif(A1_VARIANT STREQUAL "m5")
    #  ---- M5（段階1/1-5・S3 2パス・blob 無し）----
    #  XIP リンカは .ctors 集約版（esp32s3_xip_m5.ld）。1-5 で実 M5GFX をリンクする
    #  ため追加で：
    #    (a) esp32s3.peripherals.ld … GPIO/I2C0/I2C1/SYSTEM/SPI2 等の register-block
    #        シンボル（M5GFX register 直アクセスが参照。BLE variant と同機構）。
    #    (b) -lstdc++ … std::list(_List_node_base)・std::__throw_length_error 等
    #        （lgfx が使う。operator new/delete は cxx_runtime.cpp が strong 定義する
    #         ので libstdc++ 版は引かれない）。$OBJS2 の後・-lgcc の前に置く。
    #  rom ld / 2パス PADDR は S3-smp と同一（driver 既定）。
    #  S3（2026-07-21）：M5.begin() 段階到達トレースの --wrap 群。
    #  m5/shim/trace/m5_begin_trace.c のラッパへ差し替える。QEMU ハーネスと同一集合であること。
    #
    #  A-4 是正（2026-07-22 ブランチレビュー）：以前ここには
    #  「mangled 名が実在しなければ __real_* が未定義のまま残り**リンクが落ちる**
    #   （fail-closed。NC=5 で実演済み）」と書いてあったが、**この一般化は誤り**。
    #  NC=5 の実演が成立するのは **QEMU ハーネス構成**（m5/app/m5_cores3_eval/qemu、
    #  -ffunction-sections 無し）に限られる。
    #  seam（本構成）では m5_unified_objs が -ffunction-sections + --gc-sections で
    #    ビルドされるため、M5Unified 更新で mangled 名が変わると
    #    **該当 wrap は黙って gc され、リンクは通ってしまう**（＝計装が静かに死ぬ）。
    #  したがって seam 側の防衛線は **採取スクリプトの nm 検査だけ**である：
    #    esp/boot/flash_and_capture_m5_cores3_s6{a,b,c}.sh の
    #      `nm | grep -c " T __wrap__Z"` == 13
    #  が唯一「wrap が実在する」ことを保証する。焼く前検査を外すとここは無防備になる。
    #  この集合を増減させたら、上記スクリプトの期待値 13 も必ず同時に更新すること。
    set(_m5_begin_wraps
        "-Wl,--wrap=_ZN5m5gfx5M5GFX9init_implEbb"
        "-Wl,--wrap=_ZN2m59M5Unified16_check_boardtypeEN4lgfx6boards7board_tE"
        "-Wl,--wrap=_ZN2m59M5Unified13_setup_pinmapEN4lgfx6boards7board_tE"
        "-Wl,--wrap=_ZN2m59M5Unified10_setup_i2cEN4lgfx6boards7board_tE"
        "-Wl,--wrap=_ZN2m59M5Unified10_setup_ledEN4lgfx6boards7board_tE"
        "-Wl,--wrap=_ZN2m59M5Unified6_beginERKNS0_8config_tE"
        "-Wl,--wrap=_ZN2m511Power_Class5beginEv"
        "-Wl,--wrap=_ZN2m59M5Unified12_begin_audioERNS0_8config_tE"
        "-Wl,--wrap=_ZN2m59M5Unified6updateEv"
        "-Wl,--wrap=_ZN2m59M5Unified14_begin_rtc_imuERKNS0_8config_tE"
        "-Wl,--wrap=_ZN2m59RTC_Class5beginEPNS_9I2C_ClassEN4lgfx6boards7board_tE"
        "-Wl,--wrap=_ZN2m59IMU_Class5beginEPNS_9I2C_ClassEN4lgfx6boards7board_tE"
        "-Wl,--wrap=_ZN4lgfx2v112Touch_FT5x064initEv")
    #  段 S-4: i2s_channel_write の計装（libi2s も M5Unified も書き換えずに
    #    「ドライバへ入る時点でデータが 0 か」を境界で測る）。音声構成のときだけ。
    if(M5U_WITH_AUDIO)
        list(APPEND _m5_begin_wraps "-Wl,--wrap=i2s_channel_write")
    endif()
    #  段 SD: `spi_bus_initialize()` が**どこまで進んだか**を追う（p75/p76 で本命を 2 つ外した）。
    #    IDF のソースは書き換えず --wrap で入口/出口を UART へ直書きする。
    if(A1_M5_SDSPI)
        list(APPEND _m5_begin_wraps
            "-Wl,--wrap=spi_bus_initialize"
            "-Wl,--wrap=spicommon_periph_claim"
            "-Wl,--wrap=spicommon_dma_chan_alloc"
            "-Wl,--wrap=spi_bus_init_lock"
            "-Wl,--wrap=esp_intr_alloc"
            )
        #  gdma_new_ahb_channel はGDMA専用（S3=SOC_GDMA_SUPPORTED）。classic ESP32
        #  (esp32/LX6)はGDMAを持たず`__real_gdma_new_ahb_channel`が未解決参照になる
        #  ため、S3のときだけ追加する（2026-08-02・段0・LX6移植 Task 3b）。
        if(A1_CHIP STREQUAL "esp32s3")
            list(APPEND _m5_begin_wraps
                "-Wl,--wrap=gdma_new_ahb_channel")
        endif()
        list(APPEND _m5_begin_wraps
            #  p77 の次段（2026-07-26）: `spi_bus_initialize` は ESP_OK で返っていた。
            #    ⇒ ハングは**その後**。common.cpp を読んで次に呼ばれる順に包む。
            #    最有力は `spi_device_acquire_bus(handle, portMAX_DELAY)`＝**無限待ち**。
            "-Wl,--wrap=spi_bus_add_device"
            "-Wl,--wrap=spi_bus_lock_register_dev"
            "-Wl,--wrap=spi_device_acquire_bus"
            "-Wl,--wrap=spi_bus_lock_acquire_start"
            #  LovyanGFX 側（これが出れば spi::init は返っている）。
            #    名前修飾は ELF から実測した値（推測ではない）。
            "-Wl,--wrap=_ZN4lgfx2v13spi16beginTransactionEi"
            "-Wl,--wrap=_ZN4lgfx2v13spi10writeBytesEiPKhj"
            "-Wl,--wrap=_ZN4lgfx2v13spi9readBytesEiPhj"
            #  p78 実測: 止まる区間は「autodetect の 13 回目の I2C」と
            #    「LGFX の spi_bus_initialize」の**間**（既知良好 run との突合で確定）。
            #    ⇒ その区間を 2 つに割る。Bus_SPI::init / Panel_Device::initBus は
            #    **vtable 経由なので --wrap では捕まらない**。ここは修飾付き直接呼び出し。
            "-Wl,--wrap=_ZN4lgfx2v111LGFX_Device9init_implEbb"
            #  p79 実測: `spi_bus_add_device` に入って戻らない。最後に出たのは
            #    `esp_intr_alloc source=0x15 ret=0`。しかも [HB] が 0 行＝**系全体が死ぬ**。
            #    ⇒ spi_master.c:338-349 の窓を、捕まえられる 4 本で挟んで二分する。
            #    `spi_ll_enable_clock` は static inline でシンボルが無い＝包めない。
            #      `spi_hal_init` が出なければそれが犯人。
            "-Wl,--wrap=spi_hal_init"
            "-Wl,--wrap=spi_bus_lock_get_by_id"
            "-Wl,--wrap=spi_bus_lock_set_bg_control"
            "-Wl,--wrap=spi_bus_register_destroy_func"
            #  p86: SD コマンドの**応答ワードそのもの**を見る。IDF の DEBUG ログは
            #    `esp_log_level.h:84` の実行時ゲート（esp_log_get_level_master）で
            #    落とされるので**使えない**（実測: LOG_LOCAL_LEVEL=4 でも 1 行も出ない）。
            "-Wl,--wrap=sdspi_host_do_transaction"
            #  [SDRESP]（2026-07-27・README §11）: 応答**窓の生バイト**を見る。
            #    生バッファ hw_cmd は do_transaction のスタックローカルで復帰後は消える
            #    （sdspi_transaction.c:100）。start_command はそれを**ポインタで**受け取る
            #    （sdspi_host.c:481・非 static）ので、その復帰直後に *cmd を read-only dump する。
            #    このシンボルは C（非 mangled）なので s6* スクリプトの `T __wrap__Z==13` 検査に影響しない。
            "-Wl,--wrap=sdspi_host_start_command"
            #  [SDXFER]（2026-08-02・Task 4b・診断専用）: CMD58 後に沈黙する地点の特定。
            #    `start_command_read_blocks` はコマンド本体を `spi_device_polling_transmit`
            #    （実績あり）、データブロック本体を `spi_device_transmit`（キュー＋割込み
            #    完了待ち・portMAX_DELAY＝ソフトタイムアウト無し）で送る。後者がこのバスで
            #    呼ばれるのは CID/CSD 読み出しが初めて。入口だけ出て出口が出なければ確定。
            "-Wl,--wrap=spi_device_transmit"
            #  H4 第2段（2026-08-03・AC=非公開作業記録/20260803-lx6-sd-h4/AC.md）:
            #    第1段の実測で `xQueueReceiveFromISR` の呼出しが **0 回**だった
            #    ＝ISR は起動し spi_intr も呼ばれているのに、次の転送を取り出す行
            #    （spi_master.c:1066,1070）へ到達していない。そこへ至る道は
            #    spi_bus_lock の状態機械だけなので、**どの分岐で折り返したか**を数える。
            "-Wl,--wrap=spi_bus_lock_bg_entry"
            "-Wl,--wrap=spi_bus_lock_bg_exit"
            "-Wl,--wrap=spi_bus_lock_bg_check_dev_acq"
            "-Wl,--wrap=spi_bus_lock_bg_check_dev_req"
            "-Wl,--wrap=spi_bus_lock_bg_request")
    endif()
    #  段 PSRAM（part5c・2026-07-28）: `esp_psram_init()` の**内部**を段に割る。
    #    part5b で「犯人は esp_psram_init() の 1 関数」までは絞れたが、その**中の
    #    どこか**は分けられていない。IDF のソースは 1 行も変更せず --wrap で包む。
    #    包める（＝ps_psram.o にとって未定義参照である）ことは
    #      `nm -u esp/lib/psram_esp32s3_espidf/obj/ps_psram.o` で実測して選んだ。
    #      s_psram_chip_init / s_psram_mapping は static かつインライン展開済みで包めない。
    #    `syslog_wri_log` は **TOPPERS assert の失敗経路**（t_stddef.h:242 →
    #      t_syslog_3 → syslog_wri_log → その直後に while(1)）を直接捕まえるためのもの。
    #      ラッパは早期窓の外では素通しなので、通常のログ挙動は変わらない。
    #    これらは A1_M5_PSRAM=ON のときだけ付く＝golden 5 構成・m5 既定には届かない。
    if(A1_M5_PSRAM)
        list(APPEND _m5_begin_wraps
            "-Wl,--wrap=esp_psram_impl_enable"
            "-Wl,--wrap=esp_psram_impl_get_physical_size"
            "-Wl,--wrap=esp_psram_impl_get_available_size"
            "-Wl,--wrap=esp_psram_mspi_mb_init"
            "-Wl,--wrap=esp_mmu_map_get_max_consecutive_free_block_size"
            "-Wl,--wrap=esp_mmu_map_reserve_block_with_caps"
            "-Wl,--wrap=mmu_hal_map_region"
            "-Wl,--wrap=__assert_func"
            "-Wl,--wrap=syslog_wri_log")
    endif()
    string(JOIN "@@" _m5_begin_wraps_j ${_m5_begin_wraps})
    #
    #  音声（M5U_WITH_AUDIO=ON）では ESP-IDF の I2S ドライバ libi2s.a を足す。
    #  【なぜ IDF のものを持ってくるか】M5Unified の Speaker/Mic は新 I2S チャネル API
    #  8 個を参照する（実測で確定）。自前実装は「M5 が持っていない物の新規開発」で
    #  ライブラリ利用率を上げる目的に反する。前例 4 本と同じ流儀。
    #  libi2s.a は esp/boot/build_i2s_lib_espidf_<chip>.sh を**事前実行**して作る
    #  （S3 = build_i2s_lib_espidf_esp32s3.sh、LX6 = build_i2s_lib_espidf_esp32.sh）
    #  （本 CMake は生成しない。他の依存ライブラリと同じ約束）。
    #
    #  2026-07-25 の失敗を記録: 最初はこの設定を**別の独立ブロック**に書いたが、
    #  **後段のこの m5 ブロックが `A1_LINK_LIBGROUP` を上書き**して**黙って無効化**された
    #  （`build.ninja` を見て初めて分かった。configure も build も「動いて」しまう）。
    #  ⇒ **置き換えではなく、この 1 か所で組み立てる。**
    #  2026-07-28 list(APPEND) 化（レビュー arch-5）。
    #
    #  【旧実装の穴】各 if が set() で `_m5_libgroup` 文字列**全体**を再構築していた。
    #  そのため後続の if が前段の結果を無条件に**置き換えて**しまう構造上の穴があった。
    #  実例（旧コード）: PSRAM ブロックの else 枝（音声 OFF）が `A1_M5_SD_NOLCD` を見ずに
    #  `-L${_ps_dir}@@--start-group@@-lpsram@@...` へ丸ごと置き換えており、直前の i2s
    #  ブロックが積んだ `-li2s` を消していた。現状これは症状として出ない
    #  （`A1_M5_SD_NOLCD=ON` は `A1_M5_SDSPI=ON` を要求する設計ガードがあり＝300行目
    #  付近の FATAL_ERROR、NOLCD が真なら必ず後段の SDSPI ブロックを通り、SDSPI
    #  ブロックは自分自身で「AUDIO OR NOLCD」を見て `-li2s` を積み直すため結果的に
    #  復元される）が、これは**ガードの組合せに助けられているだけ**でブロック自体は
    #  依然として誤っている、という指摘（構造上の穴）。
    #
    #  【直し方】「i2s が要るか」の判定（`M5U_WITH_AUDIO OR A1_M5_SD_NOLCD`）を
    #  `_need_i2s` の1箇所にまとめ、以後どのブロックもこれだけを参照する
    #  （見落とし・書き写し漏れが構造的に起きなくする）。`-L`/`-l` は
    #  list(APPEND) で蓄積し、最後に1回だけ文字列へ結合する。
    #
    #  【出力の並びを変えない】結合順は (sdspi, i2s, psram) に固定する。
    #  これは旧実装が `A1_M5_SDSPI=ON` のときに実際に生成していた並び（sdspi→i2s→psram、
    #  旧 `_grp` 組立）そのものであり、`A1_M5_SDSPI=OFF` のときは旧実装（i2s→psram の順、
    #  旧 1669/1681/1683 相当）の部分列と一致する。全リンク可能な組合せで新旧が
    #  同一文字列になることを `非公開作業記録/20260727-fable-fixes-batch1/part4.md` の
    #  build.ninja diff で検証済み。
    #
    #  `A1_XIP_DEPS` への追加順は旧実装と同じ順（i2s→psram→sdspi。各ライブラリの
    #  存在検査もこの順で行う）を維持する（依存ファイル一覧側の diff も変えないため）。
    set(_need_i2s FALSE)
    #  A1_M5_SD_NOLCD（§26）: SD を自前バスで叩くと sdspi が libi2s.a 同梱の
    #    gpio/gdma/esp_clk_tree に依存する（baseline は LGFX がこれらを参照して pull
    #    していたが NOLCD は LGFX を落とす）。⇒ 音声 OFF でも libi2s.a を link へ入れる。
    if(M5U_WITH_AUDIO OR A1_M5_SD_NOLCD)
        set(_need_i2s TRUE)
    endif()

    if(_need_i2s)
        #  BL-B-2（2026-08-13）: **チップごとに別の .a を選ぶ**。
        #  従来はここが `i2s_esp32s3_espidf` 決め打ちで、`A1_CHIP=esp32`(LX6) の
        #  m5 ビルドで `M5U_WITH_AUDIO=ON` にすると **S3 用にコンパイルされた
        #  libi2s.a を LX6 の ELF へリンクしにいっていた**（実測のリンクエラー:
        #  `undefined reference to 'GDMA'` / `'SYSTEM'`＝S3 にしか無い SoC 構造体）。
        #  リンクが落ちたので事故にはならなかったが、これは fail-open ではなく
        #  たまたまである——.a の中身は S3 のレジスタ配置で焼かれており、
        #  仮にリンクが通っていたら LX6 実機で無言のうちに誤ったレジスタを叩いた。
        #  LX6 版 .a は esp/boot/build_i2s_lib_espidf_esp32.sh が作る
        #  （GDMA を持たない・TDM 非対応・DAC 経路の rtc_gpio_* を含む点が S3 版と違う）。
        set(_i2s_dir ${R}/esp/lib/i2s_${A1_CHIP}_espidf)
        if(NOT EXISTS ${_i2s_dir}/libi2s.a)
            message(FATAL_ERROR "音声の依存ライブラリ欠落: ${_i2s_dir}/libi2s.a\n"
                "  先に esp/boot/build_i2s_lib_espidf_${A1_CHIP}.sh を実行すること")
        endif()
        #  64bit アトミック（__atomic_fetch_and_8 / _or_8）は **libatomic が無い**ので
        #  m5_kernel_shim.c で自前実装した（実測: `cannot find -latomic`）。
        list(APPEND A1_XIP_DEPS ${_i2s_dir}/libi2s.a)
    endif()
    #  PSRAM（A1_M5_PSRAM=ON）: libpsram.a を足す。i2s と同じ流儀。
    if(A1_M5_PSRAM)
        set(_ps_dir ${R}/esp/lib/psram_esp32s3_espidf)
        if(NOT EXISTS ${_ps_dir}/libpsram.a)
            message(FATAL_ERROR "PSRAM の依存ライブラリ欠落: ${_ps_dir}/libpsram.a\n"
                "  先に esp/boot/build_psram_lib_espidf_esp32s3.sh を実行すること")
        endif()
        list(APPEND A1_XIP_DEPS ${_ps_dir}/libpsram.a)
    endif()
    #  SD（A1_M5_SDSPI=ON）: libsdspi.a を足す。i2s/psram と同じ流儀。
    #  2026-08-02（段0・LX6移植）: 旧実装は esp32s3 決め打ちだった。libsdspi.a は
    #  Task 1/2 で esp32(LX6) 向けにも esp/lib/sdspi_esp32_espidf/ へ生成されているので
    #  ${A1_CHIP} で選ぶ（S3 は従来どおり sdspi_esp32s3_espidf のまま・文字列不変）。
    if(A1_M5_SDSPI)
        set(_sd_dir ${R}/esp/lib/sdspi_${A1_CHIP}_espidf)
        if(NOT EXISTS ${_sd_dir}/libsdspi.a)
            message(FATAL_ERROR "SD の依存ライブラリ欠落: ${_sd_dir}/libsdspi.a\n"
                "  先に esp/boot/build_sdspi_lib_espidf_${A1_CHIP}.sh を実行すること")
        endif()
        list(APPEND A1_XIP_DEPS ${_sd_dir}/libsdspi.a)
    endif()

    #  i2s 用の gdma/gpio、psram 用の clk_tree/cache を再利用するため
    #    3 つを同じ start-group に入れる（相互参照を解く）。並びは (sdspi, i2s, psram) 固定。
    set(_m5_lg_Ldirs "")
    set(_m5_lg_libs "")
    if(A1_M5_SDSPI)
        list(APPEND _m5_lg_Ldirs "-L${_sd_dir}")
        list(APPEND _m5_lg_libs "-lsdspi")
    endif()
    if(_need_i2s)
        list(APPEND _m5_lg_Ldirs "-L${_i2s_dir}")
        list(APPEND _m5_lg_libs "-li2s")
    endif()
    if(A1_M5_PSRAM)
        list(APPEND _m5_lg_Ldirs "-L${_ps_dir}")
        list(APPEND _m5_lg_libs "-lpsram")
    endif()

    #
    #  合成構成（A1_M5_WIFI・段階1(a)）: Wi-Fi の blob 群を同じ start-group へ入れる。
    #  -L / -l の並びは A1_VARIANT=wifi(esp32s3) の golden と**同じ順**にする
    #    （net80211→pp→core→coexist→mesh→phy→supplicant→mbedtls→mbedcrypto→lwip）。
    #  `https_client_run` は `libmbedtls.a` に入っている（実測。`esp/wifi/net/https_client.c`
    #    を mbedtls ライブラリビルダがコンパイルするため）。⇒ 個別にソース列挙しない。
    #
    if(A1_M5_WIFI)
        #  2026-08-01（LX6+M5+wifi合成構成トライ）：以前はesp32s3決め打ちだった
        #  （design.md §10.5で想定していた「A1_CHIP STREQUAL esp32s3決め打ちの
        #  分岐」そのもの）。既存のwifi単体構成（2344-2377行目付近の
        #  A1_VARIANT=wifi分岐）のLX6パターン（-lrtc追加・esp/lib/{wpa,lwip}
        #  legacyフォールバック追加）に倣ってchip分岐する。
        if(A1_CHIP STREQUAL "esp32")
            set(_w_blob ${R}/esp-idf/components/esp_wifi/lib/esp32)
            set(_c_blob ${R}/esp-idf/components/esp_coex/lib/esp32)
            set(_p_blob ${R}/esp-idf/components/esp_phy/lib/esp32)
            set(_w_wpa  ${R}/esp/lib/wpa_esp32_espidf)
            set(_w_lwip ${R}/esp/lib/lwip_esp32_espidf)
            foreach(_f ${_w_blob}/libnet80211.a ${_w_blob}/libpp.a ${_w_blob}/libcore.a
                       ${_w_blob}/libmesh.a ${_c_blob}/libcoexist.a ${_p_blob}/libphy.a
                       ${_p_blob}/librtc.a ${_w_wpa}/libsupplicant.a ${_w_wpa}/libmbedtls.a
                       ${_w_wpa}/libmbedcrypto.a ${_w_lwip}/liblwip.a)
                if(NOT EXISTS ${_f})
                    message(FATAL_ERROR "m5＋Wi-Fi 合成構成の依存ライブラリ欠落: ${_f}\n"
                        "  先に esp/boot/build_{wpa_libs,mbedtls_tls,lwip_lib}_espidf_esp32.sh を実行すること")
                endif()
            endforeach()
            #  LX6-wifi単体構成と同じ-L順（espidf供給を先、legacy $HAL供給を後方
            #  フォールバック）・-lrtc追加。
            list(APPEND _m5_lg_Ldirs "-L${_w_wpa}" "-L${_w_lwip}" "-L${_w_blob}"
                                     "-L${_c_blob}" "-L${_p_blob}"
                                     "-L${R}/esp/lib/wpa" "-L${R}/esp/lib/lwip")
            list(APPEND _m5_lg_libs -lnet80211 -lpp -lcore -lcoexist -lmesh -lphy -lrtc
                                    -lsupplicant -lmbedtls -lmbedcrypto -llwip)
            list(APPEND A1_XIP_DEPS
                ${_w_blob}/libnet80211.a ${_w_blob}/libpp.a ${_w_blob}/libcore.a
                ${_w_blob}/libmesh.a ${_c_blob}/libcoexist.a ${_p_blob}/libphy.a
                ${_p_blob}/librtc.a ${_w_wpa}/libsupplicant.a ${_w_wpa}/libmbedtls.a
                ${_w_wpa}/libmbedcrypto.a ${_w_lwip}/liblwip.a)
        else()
            set(_w_blob ${R}/esp-idf/components/esp_wifi/lib/esp32s3)
            set(_c_blob ${R}/esp-idf/components/esp_coex/lib/esp32s3)
            set(_p_blob ${R}/esp-idf/components/esp_phy/lib/esp32s3)
            set(_w_wpa  ${R}/esp/lib/wpa_esp32s3_espidf)
            set(_w_lwip ${R}/esp/lib/lwip_esp32s3_espidf)
            foreach(_f ${_w_blob}/libnet80211.a ${_w_blob}/libpp.a ${_w_blob}/libcore.a
                       ${_w_blob}/libmesh.a ${_c_blob}/libcoexist.a ${_p_blob}/libphy.a
                       ${_w_wpa}/libsupplicant.a ${_w_wpa}/libmbedtls.a
                       ${_w_wpa}/libmbedcrypto.a ${_w_lwip}/liblwip.a)
                if(NOT EXISTS ${_f})
                    message(FATAL_ERROR "m5＋Wi-Fi 合成構成の依存ライブラリ欠落: ${_f}\n"
                        "  先に esp/boot/build_{wpa_libs,mbedtls_tls,lwip_lib}_espidf_esp32s3.sh を実行すること")
                endif()
            endforeach()
            list(APPEND _m5_lg_Ldirs "-L${_w_blob}" "-L${_c_blob}" "-L${_p_blob}"
                                     "-L${_w_wpa}" "-L${_w_lwip}")
            list(APPEND _m5_lg_libs -lnet80211 -lpp -lcore -lcoexist -lmesh -lphy
                                    -lsupplicant -lmbedtls -lmbedcrypto -llwip)
            list(APPEND A1_XIP_DEPS
                ${_w_blob}/libnet80211.a ${_w_blob}/libpp.a ${_w_blob}/libcore.a
                ${_w_blob}/libmesh.a ${_c_blob}/libcoexist.a ${_p_blob}/libphy.a
                ${_w_wpa}/libsupplicant.a ${_w_wpa}/libmbedtls.a
                ${_w_wpa}/libmbedcrypto.a ${_w_lwip}/liblwip.a)
        endif()
    endif()

    if(_m5_lg_libs)
        string(JOIN "@@" _m5_lg_Ldirs_j ${_m5_lg_Ldirs})
        string(JOIN "@@" _m5_lg_libs_j ${_m5_lg_libs})
        set(_m5_libgroup "${_m5_lg_Ldirs_j}@@-Wl,--start-group@@${_m5_lg_libs_j}@@-lstdc++@@-lm@@-Wl,--end-group")
    else()
        #  i2s/psram/sdspi のいずれも不要（m5-quiet 等の素の既定構成）。
        #    start-group を組む対象が無いので baseline のみ。
        set(_m5_libgroup "-lstdc++@@-lm")
    endif()
    #  合成構成は Wi-Fi と同じ -u 群（PSA crypto の実体を引き込む）も要る。
    set(_m5_uflags "${_m5_begin_wraps_j}")
    if(A1_M5_WIFI)
        if(_m5_uflags STREQUAL "")
            set(_m5_uflags "-Wl,-u,mbedtls_psa_crypto_init_include_impl@@-Wl,-u,psa_crypto_init")
        else()
            set(_m5_uflags "${_m5_uflags}@@-Wl,-u,mbedtls_psa_crypto_init_include_impl@@-Wl,-u,psa_crypto_init")
        endif()
        #  2026-08-01：LX6+M5+wifi合成構成のみ`--relax`を明示追加する（design.md
        #  §10.6実測：`-mlongcalls`でコンパイルしていてもesp_shim_libc.o内の
        #  vsnprintf呼出しがcall8到達範囲外でdangerous relocationになった。
        #  `-ffunction-sections`で関数ごとに.text.*が分かれ、同一TU内でも
        #  リンカが離れた位置に配置し得るため、リンカのXtensa longcall
        #  リラクゼーション(call8→l32r+callx8への自動変換)を明示的に有効化する
        #  必要があった。A1_LINK_UFLAGS経由なのでこの構成にのみ効き、
        #  他のgolden対象構成（S3側やLX6の他variant）には一切影響しない）。
        set(_m5_uflags "${_m5_uflags}@@-Wl,--relax")
    endif()
    #  M5専用XIPリンカ変種・peripherals.ldはchip別（2026-08-01: LX6版M5対応で分岐。
    #  LX6版 esp32_xip_m5.ld は 0C-3 で新設。既存の esp32_xip.ld/esp32_xip_wifi.ld
    #  等golden保護ファイルはこの分岐と無関係＝一切変更しない）。
    if(A1_CHIP STREQUAL "esp32")
        #  2026-08-01：M5+Wi-Fi合成構成はBT EM領域予約が不要な分、DRAMを
        #  56KB多く使える専用変種（esp32_xip_m5_wifi.ld）を使う。BT予約版
        #  （esp32_xip_m5.ld）のままだとDRAM 52,256Bオーバーフローした
        #  （design.md §10.6・実測）。eval/demo（Wi-Fi無し）は従来どおり。
        if(A1_M5_WIFI)
            set(_m5_xip_ld ${R}/fmp3/target/esp32_devkitc_gcc/esp32_xip_m5_wifi.ld)
        else()
            set(_m5_xip_ld ${R}/fmp3/target/esp32_devkitc_gcc/esp32_xip_m5.ld)
        endif()
        set(_m5_periphld ${R}/esp-idf/components/soc/esp32/ld/esp32.peripherals.ld)
    else()
        set(_m5_xip_ld   ${R}/fmp3/target/esp32s3_devkitc_gcc/esp32s3_xip_m5.ld)
        set(_m5_periphld ${R}/esp-idf/components/soc/esp32s3/ld/esp32s3.peripherals.ld)
    endif()
    set(A1_LINK_ARGS
        -DA1_XIP_LD_OVERRIDE=${_m5_xip_ld}
        "-DA1_EXTRA_TSCRIPTS=${_m5_periphld}"
        "-DA1_LINK_UFLAGS=${_m5_uflags}"
        #  -lstdc++（std::list/__throw_*）＋ -lm（lgfx の roundf/sqrt/sinf 等）。
        #  driver は -lgcc -lc しか足さないので libm を明示。$OBJS2 の後・-lgcc の前。
        "-DA1_LINK_LIBGROUP=${_m5_libgroup}")
    #  2026-08-01：LX6+M5+wifi合成構成のみROM ldセットをLX6-wifi単体構成と同じ
    #  ものへ切替える（design.md §10.6実測）。既定のesp32.rom.newlib-nano.ld
    #  は`vsnprintf = 0x40056a68`という**PROVIDEではないハード代入**を行い、
    #  esp_shim_libc.cが自前定義するvsnprintfを黙って無視してROM実体を強制する
    #  （2026-07-17記録済みの`rand = ...`と同型のパターン）。M5GFX一式が加わり
    #  IROM上の呼出し元（esp_log等）とROM側vsnprintf(0x40056a68)の距離が
    #  call8到達範囲(±512KB)をわずかに超え、dangerous relocationになった。
    #  `esp32.rom.newlib-nano.blexip.ld`は同じシンボルをPROVIDE（弱い代入）に
    #  しており、自前vsnprintf（同一ファイル内・近距離）が優先されるため解決する。
    if(A1_CHIP STREQUAL "esp32" AND A1_M5_WIFI)
        list(APPEND A1_LINK_ARGS
            "-DA1_ROMLDS_OVERRIDE=esp32.rom.ld@@esp32.rom.api.ld@@esp32.rom.libc-funcs.ld@@esp32.rom.libgcc.ld@@esp32.rom.newlib-data.ld@@esp32.rom.newlib-nano.blexip.ld")
    endif()
    list(APPEND A1_XIP_DEPS ${_m5_xip_ld} ${_m5_periphld})
endif()

#  ---- ソース／リンカスクリプトの依存（chip 共通で列挙。存在するものだけ載せる）----
#  flash_cache_init.c は S3 2パスのみ driver がコンパイルするが、LX6 でも存在するので
#  一律に載せる（LX6 では未使用＝載せても害はない）。rom ld は esp/ld の実体（symlink）。
list(APPEND A1_XIP_DEPS ${R}/esp/boot/flash_cache_init.c)
file(GLOB _a1_romlds "${R}/esp/ld/*.ld")
list(APPEND A1_XIP_DEPS ${_a1_romlds})
if(A1_CHIP STREQUAL "esp32s3")
    list(APPEND A1_XIP_DEPS ${R}/fmp3/target/esp32s3_devkitc_gcc/esp32s3_xip.ld)
else()
    list(APPEND A1_XIP_DEPS
        ${R}/fmp3/target/esp32_devkitc_gcc/esp32_xip.ld
        ${R}/fmp3/target/esp32_devkitc_gcc/esp32_xip_wifi.ld
        ${R}/fmp3/target/esp32_devkitc_gcc/esp32_xip_btc.ld)
endif()

#
#  xcore malloc lock: リンクフラグ合流（段10）
#
#  ここで合流させる理由: `A1_LINK_ARGS` は上で variant ごとに
#    **組み直される**（wifi 分岐は `A1_LINK_UFLAGS` を丸ごと set し直す）ので、
#    seam_objs の定義位置で足しても消える。**組み上がった後**に足すのが正しい。
#
if(A1_XCORE_MALLOC_LOCK)
    set(_xnl_merged "${A1_XNL_WRAP}")
    #  既存の -u 群があれば '@@' で連結して 1 つの -DA1_LINK_UFLAGS にまとめる
    foreach(_a IN LISTS A1_LINK_ARGS)
        if(_a MATCHES "^-DA1_LINK_UFLAGS=(.*)$")
            set(_xnl_merged "${CMAKE_MATCH_1}@@${A1_XNL_WRAP}")
        endif()
    endforeach()
    list(FILTER A1_LINK_ARGS EXCLUDE REGEX "^-DA1_LINK_UFLAGS=")
    list(APPEND A1_LINK_ARGS "-DA1_LINK_UFLAGS=${_xnl_merged}")
    message(STATUS "A1: xcore malloc lock wrap flags = ${_xnl_merged}")
endif()

add_custom_command(
    OUTPUT ${A1_XIP_BIN}
    COMMENT "A1 XIP リンク → app_xip.bin (chip=${A1_CHIP} variant=${A1_VARIANT})"
    COMMAND ${CMAKE_COMMAND}
        -DA1_CHIP=${A1_CHIP}
        -DGCC=${CMAKE_C_COMPILER}
        -DPY=${A1_ESPTOOL_PY}
        -DREPO=${R}
        -DSTAGE=${A1_XIP_DIR}
        -DLIBFMP3=$<TARGET_FILE:fmp3>
        "-DCONSUMER_OBJS=${A1_CONSUMER_OBJS_GENEX}"
        -DFLASHCACHE_SRC=${R}/esp/boot/flash_cache_init.c
        #  段3-3: リンク後 ELF の「非リンク主張」監査へコア数を渡す。
        #  driver は cmake -P で走るので親スコープの変数は見えない。
        -DA1_AUDIT_PRC_NUM=${FMP3_PRC_NUM}
        #  BL-C-2: mempool 到達性監査の迂回フラグ（同上の理由で明示的に渡す）。
        -DA1_ALLOW_MEMPOOL=${A1_ALLOW_MEMPOOL}
        ${A1_LINK_ARGS}
        ${A1_POISON_ARG}
        -P ${A1_XIP_DRIVER}
    DEPENDS
        fmp3
        ${A1_CONSUMER_OBJS_GENEX}
        ${A1_XIP_DRIVER}
        ${A1_XIP_DEPS}
    VERBATIM)

add_custom_target(app_xip ALL DEPENDS ${A1_XIP_BIN})
