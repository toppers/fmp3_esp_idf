# リポジトリ構造定義書 / Repository Structure

> **2026-07-20 改訂（fmp3/ 集約・classic 全廃）**: (1) `fmp3_core`(submodule)・`arch`・`target` を
> リポジトリ直下から **`fmp3/` 配下**へ移動した（`asp3_esp_idf` の `asp3/{asp3_core,arch,target}` と
> 対称にするため）。新パスは `fmp3/fmp3_core`・`fmp3/arch/xtensa_gcc/…`・`fmp3/target/…`。
> (2) classic ビルド系（`configure.rb`+Makefile+`.trb`）を全廃し、**CMake が唯一のビルド系**に
> なった。これに伴い symlink 連携（`scripts/setup_fmp3_links.sh`）は**不要となり削除**した
> （CMake は `fmp3/arch`・`fmp3/target` を直接参照する）。classic 復元は git branch
> `archive/trb-classic-cfg`（push 済）。以下の本文はこの新状態に合わせて更新してある。
>
> **2026-07-19 全面改訂**: 本書は長らく陳腐化していた（「`../fmp3`＝`~/TOPPERS/fmp3`、
> SVN管理、sibling ディレクトリ」と記述していたが、そのツリーは存在しない）。
> 現実（**git submodule**）に合わせて書き直した。

## 供給元の全体像

本リポジトリは**自己完結**している。外部ツリーへの依存は無い（`$HOME/TOPPERS/fmp3_core` 等の
外部パスは**参照しない**）。外部から取り込むものはすべて **git submodule**：

| submodule | パス | 版 | 中身 |
|---|---|---|---|
| `esp-idf` | `esp-idf/` (top-level) | v5.5.4 pin, `shallow = true` | ヘッダ・Wi-Fi/BT/PHY blob・2nd-stage bootloader |
| `fmp3_core` | `fmp3/fmp3_core/` | `main` 追跡・commit pin | FMP3 カーネル本体（`kernel/` `include/` `library/` `syssvc/` `cfg/` `configure.rb`） |
| **`m5/M5GFX`** | `m5/M5GFX/` | 0.2.25、`shallow = true` | **2026-07-22 追記**。M5Stack のグラフィクスライブラリ（lgfx）。**無改変**で使い、吸収は `m5/` 配下のスタブ/compat 側で行う |
| **`m5/M5Unified`** | `m5/M5Unified/` | 0.2.18、`shallow = true` | **2026-07-22 追記**。M5Stack の統合ライブラリ（Power/IMU/RTC/Touch/Button/Log）。**無改変**。Speaker/Mic_Class.cpp は現在ビルドから除外（段階3 の課題） |

**submodule は計 4 本**（`git submodule status` の実測）。上の 2 本は M5 対応（段階1/段階2）で
追加された。`git submodule update --init --recursive` の `--recursive` を忘れると空のまま
進んでしまう点は `esp-idf` と同じ。

（`.gitmodules` の submodule path は `fmp3/fmp3_core`。2026-07-20 に repo 直下から `fmp3/` 配下へ移動した。）

`fmp3_core` は上流 FMP3 3.4.0 pristine + 派生（CMake / Python cfg）を持つ git リポジトリ
（`github.com/toppers/fmp3_core`）。**2026-07-20 時点で本プロジェクトの正準ビルドは
CMake**（repo-root `CMakeLists.txt` + `CMakePresets.json`）**であり、これが唯一のビルド系である**。
classic フロー（`configure.rb` + Makefile + `.trb`）は**全廃**した（復元は git branch
`archive/trb-classic-cfg`。詳細は本書 §「2026-07-20: CMake が唯一のビルド系」および CLAUDE.md §ビルドフロー）。

## ディレクトリ配置（fmp3/ への集約）と symlink 廃止

本リポジトリには **チップ依存部・ターゲット依存部の実ファイル**（`fmp3/arch/xtensa_gcc/`,
`fmp3/target/esp32s3_devkitc_gcc/`, `fmp3/target/esp32_devkitc_gcc/`）を置く。上流 FMP3 に Xtensa は
存在しないので、これらは本リポジトリが唯一の持ち主である。これらと `fmp3/fmp3_core`(submodule) を
**`fmp3/` 配下にまとめて**、`asp3_esp_idf` の `asp3/{asp3_core,arch,target}` と対称な構成にした
（2026-07-20。旧構成では repo 直下に `arch/`・`target/`・`fmp3_core/` が散在していた）。

**かつて必要だった symlink 連携は廃止した。** classic フローの `configure.rb` は
`-T <target>` を SRCDIR（=`$FMP3`）配下で解決する制約があり、`scripts/setup_fmp3_links.sh` が
submodule 作業ツリー内へ `arch`/`target` の symlink を張っていた。**classic 全廃に伴いこの
symlink は不要となり、`setup_fmp3_links.sh` ごと削除**した。CMake フローは `fmp3/arch`・
`fmp3/target` を repo-root パスで直接参照する（外部 target を教える手本は
`ASP3CORE/asp3_esp_idf` の `ASP3_TARGET_DIR`／pico-sdk 型）ため、symlink を必要としない。

### 2026-07-20: CMake が唯一のビルド系（classic は全廃）

当初「CMake 移行はしない」としていた方針は**撤回され、採用**された（ユーザー決定）。
その後 seam boot の最終 ELF（実機成果物）まで CMake 化が完了し、5構成
（S3-SMP/S3-wifi/S3-BLE/LX6-SMP/LX6-wifi）すべてで classic golden の app_xip.bin と
**バイト同一**（sha256 一致）を実測、機能テスト52件も CMake 版（`scripts/run_tests_cmake.sh`）が
かつての classic ランナーと **pass/fail 完全一致**することを確認した（2026-08-01 に
`test_ovr/test_ipmmask` を追加し現在は53件、classicとの比較対象は元の52件のまま）。これを受けて
**CMake を正準に切替え、classic フローは全廃**した（seam ビルダ `build_seam_*.sh`・
テストランナー `run_tests.sh`／`run_tests_seam_realhw_s3_4a58.sh`・`setup_fmp3_links.sh` を削除。
復元は branch `archive/trb-classic-cfg`。`非公開作業記録/20260720-fmp3-core-migration-followup/A1-progress.md`）。

本リポジトリには以下が入っている（2026-07-20 fmp3/ 集約後のパス）：

```
cmake/toolchain-xtensa-esp32s3.cmake          cmake/toolchain-xtensa-esp32.cmake
fmp3/target/esp32s3_devkitc_gcc/target.cmake  fmp3/target/esp32_devkitc_gcc/target.cmake
fmp3/arch/xtensa_gcc/esp32s3/chip.cmake       fmp3/arch/xtensa_gcc/esp32/chip.cmake
fmp3/arch/xtensa_gcc/common/arch.cmake        （arch は両チップで共有）
```

cfg テンプレートは **`.py` 一本化**した（`core_kernel.py` 等。`.trb` は 2026-07-20 に削除済み。
それ以前は `.trb` の隣に同名 `.py` を併置し `cfg_equivalence.sh` で Ruby 版をオラクルに突き合わせていた）。

`libfmp3.a` 単体を CMake で作る場合の例（fmp3/ 集約後のパス）：

```bash
cmake -S "$REPO/fmp3/fmp3_core" -B build-s3 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$REPO/cmake/toolchain-xtensa-esp32s3.cmake" \
  -DFMP3_TARGET=esp32s3_devkitc_gcc \
  -DFMP3_TARGET_DIR="$REPO/fmp3/target/esp32s3_devkitc_gcc" \
  -DFMP3_LIBRARY_ONLY=ON -DFMP3_PRC_NUM=1
cmake --build build-s3                       # -> libfmp3.a
```

**seam boot の最終 ELF 生成も CMake 化済み**（旧記述「まだ CMake へ移していない」は解消）。
repo-root `CMakeLists.txt` が `add_subdirectory(fmp3/fmp3_core)`（`FMP3_LIBRARY_ONLY=ON`）で
`libfmp3.a` を得たうえで、消費側（app/syssvc/library/SOBJS/start/flash_cache_init）を
自前の OBJECT ライブラリで組み、`cmake/a1_xip_build.cmake` が classic と同じ2パス
PADDR 自己整合リンクを再現する。**syssvc 層の親スコープ非伝播**
（`FMP3_SYSSVC_TARGET_C_FILES` が `fmp3_core.cmake:33-44` の仕様どおり
export されない）はこの「消費側が自前で `target_sources()` する」設計で回避しており、
これ自体は不具合ではなく `fmp3_core` 側の想定挙動。

CMake での seam ビルドは `CMakePresets.json` の5 preset を使う（推奨）:

```bash
cmake --preset seam-s3-smp   && cmake --build --preset seam-s3-smp    # S3(LX7) SMP
cmake --preset seam-s3-wifi  && cmake --build --preset seam-s3-wifi   # S3(LX7) Wi-Fi
cmake --preset seam-s3-ble   && cmake --build --preset seam-s3-ble    # S3(LX7) BLE(NimBLE)
cmake --preset seam-lx6-smp  && cmake --build --preset seam-lx6-smp   # 無印ESP32(LX6) SMP
cmake --preset seam-lx6-wifi && cmake --build --preset seam-lx6-wifi  # 無印ESP32(LX6) Wi-Fi
# → build/seam-<name>/xip/app_xip.bin
```

wifi/ble preset は依存ライブラリ（wpa/mbedtls/lwip/libbt_hal）を対応する
`esp/boot/build_{wpa_libs,mbedtls_tls,lwip_lib,bt_hal_lib}_espidf_*.sh` で事前生成しておくこと
（本 CMake はこれらを生成しない）。各 preset の `environment` が
`SOURCE_DATE_EPOCH=1500000000`（バイト再現性）と xtensa-esp-elf esp-14系の PATH
（esp-15系はブートハング既知のため使わない）を固定する。

**`setup_fmp3_links.sh` は廃止・削除済み**（2026-07-20）。CMake フローは repo-root パス
（`fmp3/arch`・`fmp3/target`）でビルドが完結するため symlink 連携そのものが不要になった。

詳細と実測証跡（golden sha256、5構成それぞれの再現手順・差分）は
`非公開作業記録/20260720-fmp3-core-migration-followup/{README.md,A1-progress.md}`、
CMake 移行の背景（三点セット導入の経緯）は `非公開作業記録/20260720-cmake-migration/README.md`。

### （歴史）symlink が submodule の git へ混入しないようにする措置 — 2026-07-20 に無効化

**この節は classic フロー時代の措置であり、2026-07-20 の symlink 廃止で不要になった**
（`setup_fmp3_links.sh` ごと削除済み。以下は経緯の記録）。当時は `fmp3_core/AGENTS.md` §3 の
ブートストラップ手順が `git add -A` を使うため、submodule 作業ツリーへ張った `arch`/`target`
symlink を放置すると「Xtensa は fmp3_core に入らない」という契約を*他者の操作が*破る恐れがあり、
`setup_fmp3_links.sh` が submodule の git dir（`<repo>/.git/modules/fmp3/fmp3_core/info/exclude`）へ
冪等に exclude を登録して防いでいた。現在は arch/target が `fmp3/`（superproject 側）に実体として
置かれ submodule 内へ何も張らないため、この混入経路自体が存在しない。

## clone からビルドまで

```bash
git clone <本リポジトリ> ~/TOPPERS/ESP32/esp32_s3
cd ~/TOPPERS/ESP32/esp32_s3

# 1) submodule 取得（fmp3_core と esp-idf）
#    --recursive は必須。esp-idf 自身が入れ子 submodule を持ち、Wi-Fi blob
#    (components/esp_wifi/lib)・PHY・coex・BT controller blob・lwip/mbedtls/NimBLE
#    ソースがそこに入る。--recursive を忘れると ld ではなく
#    `fatal error: lwip/ip4_addr.h: No such file or directory` のような
#    一見無関係なコンパイルエラーで落ちる（原因を誤認しやすい）。
git submodule update --init --recursive

# 2) ROM リンカスクリプトを esp-idf submodule から esp/ld へ symlink。冪等。
#    esp/.gitignore が ld/ を除外しているため、これを省くと必ず
#      `ld: cannot open linker script file esp32s3.rom.ld` で落ちる。
#    esp/lib/ は populate 不要（すべてビルド生成物か $ESPIDF 直接参照）。
bash scripts/setup_wifi_ld_links.sh

# 3) （任意）正準パス別名（本リポジトリを ~/TOPPERS/esp32_s3 以外へ clone した場合に必要）
bash scripts/fix_legacy_repo_paths.sh

# 4) ビルド（CMake が唯一のビルド系。例: S3 Wi-Fi）
#    wifi/ble preset は依存ライブラリを**先に**生成しておくこと（本 CMake は生成しない）。
#      S3 Wi-Fi:
REPO=$PWD bash esp/boot/build_wpa_libs_espidf_esp32s3.sh
REPO=$PWD bash esp/boot/build_mbedtls_tls_espidf_esp32s3.sh
REPO=$PWD bash esp/boot/build_lwip_lib_espidf_esp32s3.sh
cmake --preset seam-s3-wifi && cmake --build --preset seam-s3-wifi
# → build/seam-s3-wifi/xip/app_xip.bin

#    LX6(無印ESP32) Wi-Fi の場合の依存ライブラリ:
#      REPO=$PWD bash esp/boot/build_{wpa_libs,mbedtls_tls,lwip_lib}_espidf_esp32.sh
#      cmake --preset seam-lx6-wifi && cmake --build --preset seam-lx6-wifi
#    S3 BLE は加えて build_bt_hal_lib_espidf_esp32s3.sh も先に生成:
#      REPO=$PWD bash esp/boot/build_bt_hal_lib_espidf_esp32s3.sh
#      cmake --preset seam-s3-ble && cmake --build --preset seam-s3-ble
#    SMP 構成（依存ライブラリ不要）:
#      cmake --preset seam-s3-smp  && cmake --build --preset seam-s3-smp
#      cmake --preset seam-lx6-smp && cmake --build --preset seam-lx6-smp
```

**手順から `setup_fmp3_links.sh` は消えた**（2026-07-20 に symlink 連携を廃止）。手順1・2・
依存ライブラリ生成はそのまま必要。preset 一覧・詳細は本書
§「2026-07-20: CMake が唯一のビルド系」を参照。任意のテストアプリを seam ビルドするには
`-DA1_APP=<test名>`（smp variant）を渡す。

### 自己完結性の状態（2026-07-20 実測）

fresh clone → 上記手順 → **S3 Wi-Fi / LX6 Wi-Fi / S3 BLE の 3 本ともビルド成功**を実証済み。
外部ツリー（`$HAL` = `asp3_esp_idf/hal`）への依存は**残っていない**。

- `esp/ld`（ROM ld）… `scripts/setup_wifi_ld_links.sh` が esp-idf submodule から symlink。
  例外 `esp32.rom.newlib-nano.blexip.ld` のみ esp-idf に存在しないリポジトリ固有版で、
  **git 追跡下にある**（スクリプトは追跡ファイルを上書きしない）。
- `esp/lib` … **populate 不要**。Wi-Fi/coex/PHY/BT blob は正準スクリプトが
  `$ESPIDF/components/*/lib/<chip>` を直接 `-L` 参照し、`wpa_*`/`lwip_*`/`bt_*` は
  `build_*_espidf_*.sh` が `$ESPIDF` ソースから生成する。

**版差の実測**: 従来 `esp/ld` に置かれていた ld は `$HAL` 由来で、30 本中 8 本が esp-idf 版と
バイト不一致（`rom_gpio_matrix_in` 対 `gpio_matrix_in` 等の ROM シンボル名差、`#ifndef __NuttX__`
ガードの有無）。ただし本プロジェクトは `esp_rom_*` API 名しか参照しておらず、
**3 本とも `app_xip.bin` はバイト同一**（`SOURCE_DATE_EPOCH` 固定・対照実験で確認）。
なお `SOURCE_DATE_EPOCH` を固定しないとバナーの `__TIME__` と esptool が付加する
SHA256 が変わるため、バイナリ同一性を見るときは必ず固定すること。

CMake フローは submodule を `$REPO/fmp3/fmp3_core` として repo-root パスで直接参照する
（`$FMP3` 環境変数や symlink による解決は classic 全廃で不要になった）。

## フォルダ・ファイル構成

```
esp32_s3/                          （本リポジトリ、git管理。2026-07-20 fmp3/ 集約後）
├── CLAUDE.md
├── CMakeLists.txt CMakePresets.json  # 正準ビルド（唯一のビルド系）
├── cmake/                          # toolchain-xtensa-esp32{s3,}.cmake, a1_xip_build.cmake 等
├── docs/                          # 永続ドキュメント（本ワークフロー）
├── 非公開作業記録/                     # 作業単位ドキュメント（本ワークフロー）
├── esp-idf/                       # [submodule] ESP-IDF v5.5.4（ヘッダ/blob/bootloader）
├── fmp3/                          # FMP3 一式（asp3_esp_idf の asp3/ と対称）
│   ├── fmp3_core/                 #   [submodule] FMP3カーネル本体（github.com/toppers/fmp3_core, main）
│   │   └── kernel/ include/ library/ syssvc/ cfg/ configure.rb   # 無改造（本リポジトリは編集しない）
│   ├── arch/
│   │   └── xtensa_gcc/            #   [本プロジェクト新規実装]
│   │       ├── common/            #     core_*（Xtensa共通：Window Overflow/Underflow例外、
│   │       │                      #     ベクタテーブル、コンテキストスイッチ、コプロセッサeager save/restore）+ arch.cmake
│   │       ├── esp32s3/           #     chip_*（ESP32-S3固有：割込みマトリクス、クロック、UART、IPI）+ chip.cmake
│   │       └── esp32/             #     chip_*（無印ESP32/LX6固有）+ chip.cmake
│   ├── target/
│   │   ├── esp32s3_devkitc_gcc/   #   target_*（リンカスクリプト、cfg）+ target.cmake（OSAシムは esp/shim/ へ移動）
│   │   └── esp32_devkitc_gcc/     #   無印ESP32(LX6)向け target 一式 + target.cmake
│   ├── app/                        #   サンプル/診断アプリ（2026-08-01 に repo-root app/ から移動）
│   │   └── smp_sample/ preempt_sample/ ctxsw_sample/ fpu_mix/ l3int/  # チップ非依存のカーネル機能サンプル
│   ├── test_cmake/                 #   CMake テストハーネス（2026-08-01 に repo-root test_cmake/ から移動。
│   │                               #   fmp3_core/test/ 52件＋test_ovr/ 1件をQEMUで実行）
│   └── test_ovr/                   #   テスト用 cfg オーバライド・newlib回避スタブ（rand_stub.c等。
│                                    #   2026-08-01 に repo-root test_ovr/ から移動）
├── esp/                            # ESP-IDF 統合レイヤ（旧 wifi/ を 2026-07-20 改称。実態 Wi-Fi+BT+BLE。将来 I2C/M5 の受け皿 umbrella）
│   ├── shim/                       #   OS抽象化シム（FreeRTOS/OSA→FMP3）＝全コンポーネント共通の土台（旧 adapter/）
│   ├── wifi/                       #   Wi-Fi固有（hal_src=phy/wifi_init, net=lwip）
│   ├── bt/                         #   BT/BLE（NimBLE host・bt_shim 等）
│   ├── config/                     #   vendored ESP-IDF/hal-stub ヘッダ（esp32/ esp32s3/）
│   ├── boot/                       #   bootloader ビルダ・flash_cache_init.c・依存lib生成(build_*_espidf_*.sh)・
│   │                               #   コンパイルフラグテンプレート(build_*incflags*_espidf.txt)・実機utility
│   ├── app/                        #   接続系app（wifi_scan/wifi_sta/bt_*/ble_hs_smoke等）＋ hello_xtensa（標準ESP-IDFアプリ、FMP3非経由・idf.py build。2026-08-01 に repo-root app/ から移動）
│   └── ld/ lib/ debug/             #   ROM ld symlink / 生成lib / デバッグ記録
├── m5/                              # M5Unified/M5GFX 統合レイヤ
│   ├── shim/                       #   OS抽象化シム（M5Unified/M5GFXをFMP3上で動かす土台）
│   │   └── trace/                  #     bring-up診断計装（M5.begin()到達段階・SPI初期化進行・I2S書込み。opt-in）
│   ├── drivers/                    #   周辺IC個別ドライバ（AW9523/DLight/GC0308/LTR553/microSD×2/FatFs glue）
│   │   └── vendor/gc0308/          #     vendored GC0308レジスタ表（無改変）
│   ├── util/                       #   アプリ横断ユーティリティ（m5_sd_log = SDカードへのCSV追記ログ）
│   └── app/                        #   M5アプリ（m5_cores3_demo/ m5_cores3_eval/ m5_wifi_smoke/
│                                    #   m5_btn_led_buzzer/ ← 2026-08-01 に repo-root app/ から移動、Core Basic 固有ボタン/LED/ブザー）
├── scripts/
│   ├── setup_wifi_ld_links.sh      # esp/ld へ esp-idf submodule の ROM ld を symlink（冪等）
│   ├── fix_legacy_repo_paths.sh    # 正準パス($HOME/TOPPERS/esp32_s3等)の別名symlinkを用意
│   ├── run_qemu.sh                 # QEMU起動ヘルパ（m5/app/m5_cores3_eval/qemu, m5/compat/test 等が消費）
│   ├── run_tests_cmake.sh          # QEMU 機能テストランナー（CMake、S3）
│   ├── run_tests_seam_realhw_cmake_s3_4a58.sh   # 実機 機能テストランナー（S3, MAC xx:xx:xx:xx:4a:58）
│   └── run_tests_seam_realhw_cmake_lx6.sh       # 実機 機能テストランナー（LX6）
└── build/                          # ビルド成果物（gitignore対象）
```

かつて本書が記していた「`../fmp3`（SVN管理、siblingディレクトリ）」は**存在しない**。
FMP3 本体は上表のとおり `fmp3/fmp3_core` submodule から供給される。
`arch`/`target` は 2026-07-20 に repo 直下から `fmp3/` 配下へ移動し、symlink 連携は廃止した。

## 各ディレクトリの役割

- `docs/`：基本設計が変わらない限り更新しない永続ドキュメント。
- `非公開作業記録/`：作業単位（機能追加・修正）ごとのrequirements/design/tasklist。履歴として保持し削除しない。
- `fmp3/arch/xtensa_gcc/`：Xtensaアーキテクチャ層の実ファイル。`common/`（Xtensa共通）と`esp32s3/`・`esp32/`（チップ固有）に分離する。symlink 廃止後は CMake が本パスを直接参照する。
- `fmp3/target/esp32s3_devkitc_gcc/`：ボード/SDK統合層。リンカスクリプト、cfg など ESP32-S3ボード固有のグルーコードを置く（無印ESP32は`fmp3/target/esp32_devkitc_gcc/`）。Wi-Fi OSAシムは `esp/shim/` へ移動済み。
- `fmp3/fmp3_core/`：FMP3カーネル本体（submodule、無改造）。
- `fmp3/app/`：チップ非依存のカーネル/arch検証サンプル（2026-08-01 に repo-root `app/` から移動。ESP-IDF・M5Unified・FreeRTOSへの依存が無いことを確認した上で移動）。`smp_sample`・`preempt_sample`・`ctxsw_sample`・`fpu_mix`・`l3int`（Level-3割込み診断テスト）。bring-up 完了・機能テストで回帰カバー済のプローブ（`step1/*_probe`）と `winexc/` は 2026-07-20 に削除（`archive/trb-classic-cfg` で復元可）。
- `fmp3/test_cmake/`：FMP3機能テスト（`fmp3_core/test/test_*.c`）をCMakeでplain fmp ELF（SRAM ld）としてビルドする外部コンシューマ（2026-08-01 に repo-root `test_cmake/` から `test_ovr/` と共に移動。`scripts/run_tests_cmake.sh`が消費）。
- `fmp3/test_ovr/`：FMP3機能テスト専用のcfgオーバライド・newlib回避スタブ（2026-08-01 に repo-root `test_ovr/` から移動）。`test_common1.cfg`・`rand_stub.c`・`sio_cbr_stub.c`。smp/lx6-smp golden presetのデフォルトアプリ（`test_int1`）もこの一部（`test_common1.cfg`）を使う。`test_ipmmask.{c,h,cfg}`：repo-local overrideのテスト本体（IPMマスクの実ハード検証。2026-08-01に`scripts/run_tests_cmake.sh`のCMakeテスト基盤へ統合、以前はclassicランナー限定で2026-07-20の検証後は宙に浮いていた）。
- `esp/`：ESP-IDF 統合レイヤ（2026-07-20 に旧 `wifi/` から改称。実態は Wi-Fi＋BT Classic＋BLE/NimBLE の接続系一式で、将来 I2C 等の ESP-IDF ドライバや M5 も足せる umbrella）。層を分離：`shim/`（OS抽象化シム＝旧 adapter/。全コンポーネント共通の土台。I2C/M5 もこれに乗る）・`wifi/{hal_src,net}`（Wi-Fi固有）・`bt/`（BT/BLE）・`config/{esp32,esp32s3}`（vendored ヘッダ）・`boot/`（依存ライブラリ生成 `build_*_espidf_*.sh`・コンパイルフラグテンプレート`build_*incflags*_espidf.txt`（2026-08-01 に `esp/` 直下から移動。`@IDF@`/`@REPO@` トークンを実行時に置換、消費元は同ディレクトリの `build_{wpa_libs,lwip_lib,mbedtls_tls,sdspi_lib,i2s_lib,psram_lib,bt_hal_lib}_espidf_*.sh` と `CMakeLists.txt` 自身）・bootloader ビルダ `build_seam_s3_bootloader_*.sh`・`seam_s3_appdesc.c`（S3実ESP-IDFブートローダのefuse検証を通す`esp_app_desc_t`スタブ、2026-08-01 に `test_ovr/` から移動。全seamビルド必須でテスト専用ではない）・実機utility）・`ld/`（ROM ld symlink）・`lib/`（生成物）・`app/`（接続系app＋`hello_xtensa`：唯一の標準ESP-IDFアプリ＝FMP3非経由・idf.py build、2026-08-01 に repo-root `app/` から移動。ESP-IDF統合の検証という esp/ の性格と一致するのはこれだけなので他5サンプルとは別に置く）・`debug/`。
- `m5/shim/`：OS抽象化シム本体（M5Unified/M5GFXが期待するESP-IDF API・FreeRTOS APIをFMP3上で満たす）。`m5_kernel_shim.c`・`m5_idf_stubs.c`・`m5_unified_stubs.c`・`m5_gpio_stub.c`・`m5_spi_bus_stub.c`・`m5_libc_alloc_bridge.c`・`m5_libcxx_glue.c`・`m5_psram.c`・`m5_stub_trace.c/.h`（「黙るno-opを作らない」ためのスタブ踏破トレース共通土台。他ファイルから広く quoted include されるため本ディレクトリに残置）。
- `m5/shim/trace/`：bring-up診断計装（2026-08-01 に `m5/shim/` 直下・`esp/shim/` から集約）。`m5_begin_trace.c`（M5.begin()到達段階トレース）・`m5_spi_trace.c`（SPI初期化進行トレース・opt-in）・`m5_i2s_write_probe.c`（i2s_channel_write計装、旧 `esp/shim/`）。いずれも特定の実機調査（段階1/S3/S-4）向けの`--wrap`計装で、OS抽象化そのものではない。
- `m5/drivers/`：周辺IC個別ドライバ（2026-08-01 に `m5/shim/` から分離。OS抽象化ではなく個別センサ/ペリフェラルの実装）。`m5_aw9523.cpp`（IOエキスパンダ）・`m5_dlight.cpp`（BH1750FVI照度センサ）・`m5_gc0308.cpp`（内蔵カメラSCCB、`vendor/gc0308/`のvendoredレジスタ表を使用）・`m5_ltr553.cpp`（光/近接センサ）・`m5_sdcard.cpp`（手書きmicroSD SPI）・`m5_sdcard_idf.c`（ESP-IDF sdmmc経由microSD）・`m5_fatfs.c`（FatFs diskio glue）・`m5_ffconf.h`（FatFs force-include設定）・`m5_cam_capture.c`/`m5_cam_stub.c`（LCD_CAM+GDMAカメラ実装/スタブ、`A1_M5_WITH_CAM`で選択。2026-08-01に`m5/app/m5_cores3_eval/`から分離。`m5_cores3_demo`からも直接呼ばれる共有ドライバのため）・`m5_gdma_guard.c/.h`（カメラ/SDが取り合うGDMA ch0の一時退避/復元。2026-08-01に`m5_gdma_m2m.c`から分離）。
- `m5/util/`：アプリ横断ユーティリティ（2026-08-01 に `m5/shim/` から分離。OS抽象化でも周辺ドライバでもなくアプリ機能寄り）。`m5_sd_log.c/.h`（microSDへのCSV追記ログ、`m5/app/m5_cores3_eval/m5_sensors.cpp`が利用）。
- `m5/app/`：M5Unified/M5GFX を使う実機サンプル。`m5_cores3_demo`（使い方デモ）・`m5_cores3_eval`（診断・評価アプリ。旧称`m5_display_smoke`、2026-08-01に改称）・`m5_wifi_smoke`・`m5_btn_led_buzzer`（2026-08-01 に repo-root `app/` から移動。M5 Core Basic 固有のGPIO直叩きボタン/LED/ブザーサンプルで、ライブラリ依存は無いがボード固有のためここに置く）。
- `scripts/`：ld symlink 配置（`setup_wifi_ld_links.sh`）、正準パス別名（`fix_legacy_repo_paths.sh`）、QEMU起動ヘルパ（`run_qemu.sh`）、QEMU/実機テストランナー（`run_tests_cmake.sh`／`run_tests_seam_realhw_cmake_s3_4a58.sh`／`run_tests_seam_realhw_cmake_lx6.sh`）。classic 時代の `setup_fmp3_links.sh`・`run_tests.sh` は 2026-07-20 に削除済み。
- `build/`：ビルド成果物。gitignore対象。

## ファイル配置ルール

- 新しいサンプル/診断アプリを追加する場合は`<app_name>.c/.h/.cfg`を配置する（CMake seam では `-DA1_APP=<app_name> -DA1_APPDIR=<path>` で選択できる）。配置先は性格で決める：チップ非依存のカーネル/arch検証は`fmp3/app/<app_name>/`、ESP-IDF統合の検証（Wi-Fi/BT/標準ESP-IDFアプリ等）は`esp/app/<app_name>/`、M5Unified/M5GFXを使う実機サンプルは`m5/app/<app_name>/`。
- チップ非依存の共有コード（Wi-Fi OSAシムの静的プール実装等、C3/C6の設計パターンを流用できる部分）は`esp/shim/`に置き、チップ固有の差し替え箇所（割込みルーティング、RNGレジスタ、eFuse MACレジスタ等）はコメントで明示し分離する。
- M5関連の新規ファイルは性格で配置先を決める：ESP-IDF/FreeRTOS APIをFMP3上で満たすOS抽象化は`m5/shim/`、特定の実機調査向け`--wrap`計装は`m5/shim/trace/`、個別センサ/周辺ICのドライバ実装は`m5/drivers/`、複数アプリから使われうる機能ユーティリティ（ログ等）は`m5/util/`、単一アプリ専用のロジックは`m5/app/<app_name>/`。
- arch層のうちXtensaアーキテクチャ共通のコード（レジスタウィンドウ処理等、将来的に他のXtensaチップへ展開されうるコード）は`fmp3/arch/xtensa_gcc/common/`に置き、チップ固有のコードのみ`fmp3/arch/xtensa_gcc/esp32s3/`・`fmp3/arch/xtensa_gcc/esp32/`に置く（FMP3のarch/chip分離規約に従う）。
- **`fmp3/fmp3_core` submodule 側のファイルを直接編集しない。** 必ず本リポジトリ側（`fmp3/arch`・`fmp3/target` の実体）を編集する。Xtensa は `fmp3_core` に入らない（引き継ぎ資料 §2）。
- `fmp3_core` の版を上げるときは submodule 内で `git fetch && git checkout <commit>` し、**superproject 側で `git add fmp3/fmp3_core` して pin を明示的にコミットする**（`git submodule update --remote` で暗黙に動かさない）。
- ビルド成果物は`build/`以下に出力し、リポジトリにコミットしない。

## ESP32-C6（RISC-V・M5NanoC6）関連ディレクトリ（2026-09-15 追記）

本書の本体（上記）は Xtensa（S3/LX6）中心の記述のまま残しており、ESP32-C6（RISC-V
RV32IMAC・単一コア、`非公開作業記録/20260913-c6-stage0/` から `非公開作業記録/20260913-c6-stage5/`
で移植）の配置はここに追記する形にした。既存の記述・ツリー図は変更していない。

| パス | 役割 |
|---|---|
| `fmp3/arch/riscv_gcc/esp32c6/` | C6 固有の arch 層（`chip_kernel_impl.c`・`chip_support.S`・`esp32c6.h`・`esp32c6_uart.c`・`esp32c6_usbjtag.c` 等）。RISC-V 共通部は `fmp3/fmp3_core/arch/riscv_gcc/common/` 側（submodule、P4 と共有） |
| `fmp3/target/m5nanoc6_gcc/` | M5NanoC6 ボード依存部（`target_timer.h/.c`・`target_hrt64.c`・`esp32c6.ld`・`esp32c6_xip.ld`・`esp32c6_usbjtag_hal.c`・`diag_recorder.c` 等）+ `target.cmake` |
| `esp/boot/seam_c6/` | seam 用 ESP-IDF bootloader/partition-table プロジェクト（`main/stub_main.c`、`partitions.csv`。S3/LX6 の同種プロジェクトと同じ役割） |
| `esp/boot/seam_c6_entry.S` | FMP3 自前エントリへの直行コード（C6 seam の飛び先） |
| `esp/boot/seam_c6_appdesc.c` | 実 ESP-IDF bootloader の efuse 検証を通す `esp_app_desc_t` スタブ（C6 版。S3 の `seam_s3_appdesc.c` に相当） |
| `esp/boot/seam_c6_clk.{c,h}` | C6 の CPU クロック設定（`A1_C6_CPU_FREQ_MHZ`＝80/160 の切替。段4 Task 1） |
| `esp/boot/build_seam_c6_bootloader_esp32c6.sh` | 実機書込み用 bootloader/partition-table のビルド台本 |
| `esp/boot/flash_and_capture_c6_usj.sh` | C6 実機の書込み・採取（USB Serial/JTAG 経由）。`COLD=`/`NOFLASH=`/`CAPTURE_SEC=` 等の環境変数を持つ |
| `esp/boot/build_wpa_libs_espidf_esp32c6.sh`、`build_mbedtls_tls_espidf_esp32c6.sh`、`build_lwip_lib_espidf_esp32c6.sh` | C6 Wi-Fi 構成（`seam-c6-wifi`）の依存ライブラリ事前生成台本（出力は `esp/lib/{wpa,lwip}_esp32c6_espidf/`。無いと configure が fail-closed で止まる） |
| `esp/boot/build_incflags_esp32c6_espidf.txt` | C6 用コンパイルフラグテンプレート |
| `cmake/a1_c6_stage1.cmake` | C6 分岐の実体（`CMakeLists.txt` が `A1_CHIP=esp32c6` のとき include して return する）。seam・依存ライブラリ検査・DWARF prefix-map（ソースツリー綴り非依存化、段5 Task 1）をここに持つ |
| `cmake/a1_c6_seam_image.sh` | C6 の `app_xip.bin` が bootloader の課す条件（C-1 から C-8: セグメント整合・RAM内容一致・factory 長以内 等）を満たすかをビルド後に検査する台本 |
| `cmake/toolchain-riscv-esp32c6.cmake` | C6 用ツールチェーン定義（riscv32-esp-elf **esp-14.2.0_20260121** を fail-closed で固定。P4 の esp-14.2.0_20241119 とは別版） |
| `esp/config/esp32c6/` | vendored ESP-IDF/hal-stub ヘッダ（C6 版。`hal_stub_include/`・`sdkconfig.h`） |
| `esp/shim/esp_shim_intr_intmtx.{c,h,cfg}`、`esp_shim_intr_intmtx_lines.h` | C6 の割込みマトリクス（INTPRI）経由の割込み確保シム。段4 完了節に残課題あり（帳簿がスロットごとに最後の source しか持たない、BLE 前提で未対応） |
| `esp/shim/IMPORT_PROVENANCE_c6.md` | C6 版シムの出自・vendored 範囲の記録（`fmp3/arch/riscv_gcc/esp32c6/IMPORT_PROVENANCE.md`・`fmp3/target/m5nanoc6_gcc/IMPORT_PROVENANCE.md` と対を成す） |
| `scripts/run_tests_c6_seam_realhw.sh` | C6 実機での機能テストランナー（`scripts/test_list.sh` の対象を C6 の seam で実行、判定ロジックは他チップ用ランナーと同型） |

preset は `seam-c6-min`（`fmp_app`、80 MHz、Wi-Fi 無し）・`seam-c6-wifi`（`esp/app/wifi_sta`、
160 MHz、ダミー creds 既定）の 2 本（`CMakePresets.json`、golden sha256 は description が
正本）。詳細・実測は `非公開作業記録/20260913-c6-stage5/README.md`。

## ESP32-C5（RISC-V・M5Stamp-C5）関連ディレクトリ（2026-09-16 追記）

ESP32-C5（RISC-V RV32IMAC 単一コア + LP core、割込みコントローラは CLIC。計画 3、
`非公開作業記録/20260915-c5-plan/stage0/` から `stage5/`）の配置。上の C6 節と同じく追記のみで、既存の
記述・ツリー図は変更していない。chip 層は P4 の CLIC 層を単一コア化し、target 層と USB Serial/JTAG は
C6 から写した（各ディレクトリの `IMPORT_PROVENANCE*.md` が出典と差分を持つ）。

| パス | 役割 |
|---|---|
| `fmp3/arch/riscv_gcc/esp32c5/` | C5 固有の arch 層（`chip_kernel_impl.{c,h}`・`chip_support.S`・`chip_start.S`（FPU 無しガード）・`esp32c5.h`（PCR/systimer/`SIL_DLY_TIM` 80=40/32・240=13/10）・`esp32c5_clic_kernel_impl.h`（閾値 CSR `mintthresh` / `TOPPERS_ESP32C5_CLIC_THRESH_MMIO` 分岐の chip 側複製。fmp3_core は無改変）・`esp32c5_uart.*`・`esp32c5_usbjtag.h`・`chip_serial.*`）。CLIC 共通部は `fmp3/fmp3_core/arch/riscv_gcc/common/clic_kernel_impl.*`（submodule、P4 と共有） |
| `fmp3/target/m5stampc5_gcc/` | M5Stamp-C5 ボード依存部（`target_timer.*`・`esp32c5_xip.ld`（seam、RAM 上限 320,928 B）・`esp32c5_usbjtag_hal.c`（C6 の 3 修正込み）・`diag_recorder.*`・`target_kernel.h`（PRC 数 1 固定）等）+ `target.cmake`。`app/fmp_app`（hello）、`app/usj_probe`（USJ 計測） |
| `esp/boot/seam_c5/` | seam 用 ESP-IDF bootloader/partition-table プロジェクト（`main/stub_main.c`、`partitions.csv`、`sdkconfig.defaults`。**bootloader は 0x2000**） |
| `esp/boot/seam_c5_entry.S` | FMP3 自前エントリへの直行コード（`seam_c5_entry`。240 MHz 像は `seam_c5_entry_boost` = 昇圧 -> 'S' マーク -> `toppers_start`） |
| `esp/boot/seam_c5_appdesc.c` | 実 ESP-IDF bootloader の検証を通す `esp_app_desc_t` スタブ（C5 版） |
| `esp/boot/seam_c5_clk.{c,h,cfg}` | 240 MHz 昇圧（PCR `CPU_DIV_NUM` 2->0 + `bus_clk_update`。ソース切替なし。段4 Task 1）。`A1_C5_CPU_FREQ_MHZ=240` のときだけリンクされる |
| `esp/boot/build_seam_c5_bootloader_esp32c5.sh` | 実機書込み用 bootloader/partition-table のビルド台本（`assert(rom_index == 2)` の生死と sdkconfig 値を末尾に表示） |
| `esp/boot/flash_and_capture_c5_usj.sh` | C5 実機の書込み・採取（USB Serial/JTAG）。MAC/チップ/flash サイズの指紋ゲート、FORBIDDEN、**毎回 `erase-region 0x0 0x2000`**（Direct Boot magic の消去、読み戻し検査）、`COLD=`/`NOFLASH=`/`CAPTURE_SEC=`/`DIRECTBOOT_ERASE=`、相手局 MAC/EUI-64/IPv4 のマスク層（`C5_MASK_SELFTEST=1`）、`C5_SELFTEST=1` |
| `esp/boot/build_wpa_libs_espidf_esp32c5.sh`、`build_mbedtls_tls_espidf_esp32c5.sh`、`build_lwip_lib_espidf_esp32c5.sh` | C5 Wi-Fi 構成（`seam-c5-wifi`）の依存ライブラリ事前生成台本（出力は `esp/lib/{wpa,lwip}_esp32c5_espidf/`。無いと configure が fail-closed で止まり台本名を出す） |
| `esp/boot/build_incflags_esp32c5_espidf.txt` | C5 用コンパイルフラグテンプレート |
| `cmake/a1_c5_stage1.cmake` | C5 分岐の実体（`CMakeLists.txt` が `A1_CHIP=esp32c5` のとき include して return する）。`A1_C5_SEAM`/`A1_C5_WIFI`/`A1_C5_CPU_FREQ_MHZ`（auto/80/240）/`A1_C5_CLIC_THRESH_MMIO`/`A1_C5_APM_UNBLOCK`（+`_FUNC_CTRL`/`_TEE`）/`A1_C5_WIFI_SCAN`/`A1_C5_WIFI_DIAG`/`A1_C5_USJ_PROBE`/`A1_C5_SIL_DLY_TIM1_{OVER,HALF}`/`A1_C5_DEBUG_PREFIX_MAP_TO`（DWARF prefix-map、空で positive control）、依存ライブラリ検査 |
| `cmake/a1_c5_seam_image.sh` | C5 の `app_xip.bin` が bootloader の課す条件（C-1 から C-9: セグメント整合・RAM 内容一致・factory 長以内・chip_id/rev 等）を満たすかをビルド後に検査する台本 |
| `cmake/toolchain-riscv-esp32c5.cmake` | C5 用ツールチェーン定義（riscv32-esp-elf esp-14.2.0_20260121 を fail-closed で固定。C6 と同版） |
| `esp/config/esp32c5/sdkconfig.h` | C5 用 sdkconfig スタブ（asp3 の手書き + 出典。C6 の `hal_stub_include` は積まない） |
| `esp/shim/esp_shim_intr_c5.{c,h,cfg}`、`esp_shim_intr_c5_lines.h` | C5 の CLIC 経由の割込み確保シム（P4 の `esp_shim_intr_clic.*` を写した新規ファイル。blob の `intr_num` を線 `24 + intr_num` へ） |
| `esp/shim/esp_wifi_adapter_c5.inc`、`esp_shim_blobglue_c5.inc` | 共通 shim（`esp_wifi_adapter.c`、`esp_shim_blobglue.c`）への C5 分岐の本体（APM/TEE 解除、MODEM_SYSCON/RNG/eFuse/`rtc_clk_xtal_freq_get` 48 MHz 等）。共通ファイル側は既存の空行 1 本を `#include` に置換しただけ（他チップの golden を動かさないため。`非公開作業記録/20260915-c5-plan/stage4/README.md` 0-3 節） |
| `esp/app/wifi_sta_c5.inc` | `esp/app/wifi_sta.c` の C5 分岐（W1 scan の AP 数/帯域集計、`[C5-W2]` の時系列・`assoc_ch`/`assoc_rssi`） |
| `esp/shim/IMPORT_PROVENANCE_c5.md` | C5 版シムの出自・vendored 範囲の記録 |
| `scripts/run_tests_c5_seam_realhw.sh` | C5 実機での機能テストランナー（`scripts/test_list.sh` の対象を C5 の seam で実行。判定ロジックは C6 版と同型） |

preset は `seam-c5-min`（`fmp_app`、80 MHz、Wi-Fi 無し）・`seam-c5-wifi`（`esp/app/wifi_sta`、
240 MHz、ダミー creds 既定）の 2 本（`CMakePresets.json`、golden sha256 は description が正本）。
詳細・実測は `非公開作業記録/20260915-c5-plan/stage5/README.md`。
