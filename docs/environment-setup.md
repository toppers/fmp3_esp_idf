# 開発環境セットアップ手順（別PC・実機開発向け）

別マシンでこのプロジェクトの開発（QEMU検証・実機ブリングアップ）を再開するための、
ツールチェーン一式の再現手順。本セッション（2026-07-06〜07）で実際に構築・検証した
コマンドをまとめる。パスは `$HOME/tools` 配下を前提とするが、`IDF_TOOLS_PATH` 等の
環境変数で変更可能。

## 前提

- Linux x86_64（本機はUbuntu系）。`git` / `ruby`（3.x）/ `python3`（3.12で確認）が必要。
- `python` コマンド（`python3`ではなく）が無い環境では、`idf_tools.py` を必ず
  `python3` を明示して呼ぶ（`idf_tools.py` は一部で `python` を前提とするため）。

## 1. リポジトリの取得（submodule 込み）

本リポジトリは **git submodule で自己完結**する（`docs/repository-structure.md`）。

```bash
# (a) 本リポジトリ（git）: fmp3/ 一式・docs・scripts・esp・CMake
#     別PCでは各自のクローン先へ。以降 $REPO と記す。
#     例: git clone <本リポジトリ> ~/TOPPERS/esp32_s3

# (b) submodule 取得（fmp3/fmp3_core と esp-idf）。--recursive 必須。
git submodule update --init --recursive
#     fmp3_core は submodule `fmp3/fmp3_core`（github.com/toppers/fmp3_core, main）。
#     2026-07-20 に arch/target/fmp3_core を repo 直下から fmp3/ 配下へ集約し、
#       classic フロー（configure.rb+Makefile+.trb）を全廃した。symlink 連携
#       （setup_fmp3_links.sh）は廃止・削除済み。ビルドは CMake（cmake --preset）が唯一。
#     2026-07-22 訂正：下の注意書きは**二重に陳腐化している**（実測で確認）。
#       (a) パスが `wifi/` だが、2026-07-20 に **`esp/` へ改称**済み（`wifi/` は存在しない）
#       (b) 前提だった「絶対パスのハードコード」は **F-8（2026-07-17）で解消済み**。
#           実測: esp/build_*incflags*.txt すべてで `~` の出現は **0 件**
#       ⇒ **BT/BLE ビルドがこの理由で落ちることは無い。**
#          `scripts/fix_legacy_repo_paths.sh` は現存するが、この用途では不要。
#
#     2026-07-30 訂正：下の「symlink で入ると golden が再現できない」は**解消済み**。
#       `-fmacro-prefix-map` で `__FILE__` をリポジトリ相対に畳んだので、**綴りが変わっても
#       app_xip.bin は同値**（実体綴り／symlink 綴りで全 7 構成一致・`cmake --preset` でも 4 構成で
#       実測一致）。原因も「cfg 生成物の `#line`」ではなく**全コンパイル単位の `__FILE__`**だった
#       （`#line` はその一例）。これに伴い **golden 7 構成の値は一斉に更新**した（退行ではない）。
#       残る依存は 2 つだけ：wifi/ble は `esp/lib/*.a` に焼かれた絶対パス（24 本）、
#       wifi は `esp/boot/wifi_credentials.sh`（PC ローカル・SSID/PASS がバイナリに入る）。
#       詳細 `非公開作業記録/20260730-golden-path-independence/RESULT.md`（§9 が射程限定）。
#
#     〔以下は 2026-07-22 の旧記述。歴史的記録として残す〕
#     ~~ただし「サブディレクトリを切る運用」に**別の**注意点があることが判明した
#       （2026-07-22）。本リポジトリを `~/TOPPERS/ESP32/esp32_s3` に置き
#       `~/TOPPERS/esp32_s3` から symlink で入ると、**golden の app_xip.bin が
#       再現できない**（cfg 生成物の `#line` に絶対パスが埋まり、`cmake --preset` は
#       realpath 側、`cmake -S/-B` は `$PWD` 側で解決するため綴りが 2 通りになる）。
#       詳細と再現手順は `CLAUDE.md`「golden 照合をする前に必ず読むこと」節。~~
#
#     〔以下は旧記述。歴史的記録として残す〕
#     ~~注意：本リポジトリを ~/TOPPERS/esp32_s3 以外の場所（例：
#     ~/TOPPERS/ESP32/esp32_s3 のようにサブディレクトリを切る運用）にクローンした
#     場合、wifi/build_bt_incflags.txt・wifi/build_ble_incflags.txt に
#     ~/TOPPERS/esp32_s3・~/TOPPERS/asp3_esp_idf の絶対パスがハードコードされて
#     いるため、BT/BLEビルドが sdkconfig.h・soc/soc.h 等のinclude失敗で落ちる。
#     bash scripts/fix_legacy_repo_paths.sh で正準パスへのsymlinkを用意すれば解決する~~
```

FMP3 カーネル本体は submodule `$REPO/fmp3/fmp3_core` として CMake が repo-root パスで
直接参照する（classic 全廃で `$FMP3` 環境変数・symlink による解決は不要になった）。
詳細は `docs/repository-structure.md`。

## 2. ESP-IDF（v5.5系）とツールチェーン・QEMU・esptool

C6/P4のWi-Fiシム資産とのESP-IDFバージョン系列を揃えるため **v5.5系** を使う
（Phase4の `osi_funcs` ABI照合のため。`docs/product-requirements.md` 参照）。

### ESP-IDF submodule（`esp-idf`, v5.5.4 固定・全チップ共有）

本リポジトリは ESP-IDF を top-level `esp-idf` に git submodule として保持する（版は pin で管理、
S3・無印含む全チップで共有）。新規 clone 後は初期化する:

```bash
git submodule update --init esp-idf
# Wi-Fi/BT/PHY の prebuilt blob は ESP-IDF 自身の再帰 submodule に入るため、
# blob を使うビルドでは以下も必要（S3+無印分）:
git -C esp-idf submodule update --init --depth 1 \
  components/esp_wifi/lib components/esp_phy/lib components/esp_coex/lib \
  components/bt/controller/lib_esp32c3_family components/bt/controller/lib_esp32
```

build スクリプトは `esp/boot/esp_idf_env.sh` を source して `$ESPIDF`（既定
`$REPO/esp-idf`、env 上書き可）経由で参照する。機外絶対パスは使わない。

#### submodule で `idf.py` を使う（bootloader ビルド等）ための env 整備（2026-07-16）
ヘッダ/blob は上記のとおり submodule から直接使えるが、submodule の `idf.py`（`export.sh`）を
回すには v5.5.4 用のツールを一度導入する必要がある（既存 `~/tools/esp-idf` v5.5 の env とは
要求が異なる）:

```bash
export IDF_PATH="$REPO/esp-idf" IDF_TOOLS_PATH="$HOME/tools/espressif"
# (a) python env: v5.5.4 が要求する tree_sitter/tree_sitter_c 等を既存 idf5.5 env へ追加
python3 "$IDF_PATH/tools/idf_tools.py" install-python-env
# (b) toolchain: v5.5.4 要求版 esp-14.2.0_20260121 を導入（CMake check_expected_tool_version が
#     版一致を厳格要求。既存 _20241119 では拒否される）。--targets=esp32 で xtensa 系のみ。
python3 "$IDF_PATH/tools/idf_tools.py" install --targets=esp32
# 以降 `. "$IDF_PATH/export.sh"` が通り、`idf.py` が使える（ESP-IDF v5.5.4）。
```

注：(b) で esp-14.2.0_20260121 が入り、`build_*.sh` の `esp-14*|tail -1` glob はこの新版を選ぶ
（従来 _20241119 から切替。共に GCC 14.2.0・esp-14 でミッションの「esp-14固定」を満たす。
本節の toolchain 版は本ファイル上部の表と整合）。bootloader ビルドは
`esp/boot/build_seam_s3_bootloader_esp32.sh`。

### ESP-IDF v5.5系 の手動インストール（submodule未使用の場合）

```bash
# ESP-IDF v5.5系 を shallow clone（フル履歴は不要）。v5.5系の最新バグ修正版 v5.5.4 を推奨。
git clone --depth 1 --branch v5.5.4 https://github.com/espressif/esp-idf.git ~/tools/esp-idf

# ツール導入先（既存のriscv32-esp-elf等と同じ場所に集約）
export IDF_TOOLS_PATH=$HOME/tools/espressif
export IDF_PATH=$HOME/tools/esp-idf

# (a) Xtensaツールチェーン（xtensa-esp32s3-elf-gcc, gdb, openocd-esp32 等）
#     位置引数ではなく --targets= でターゲットを指定する
python3 $IDF_PATH/tools/idf_tools.py install --targets=esp32s3

# (b) QEMU（Espressifフォーク, esp32s3マシン対応）
python3 $IDF_PATH/tools/idf_tools.py install qemu-xtensa

# (c) esptool用のPython venv（elf2image / merge_bin / write_flash に使用）
python3 $IDF_PATH/tools/idf_tools.py install-python-env
```

導入される主な実体（バージョン数はglobで解決するスクリプトが多いが参考）：

| ツール | 実体パス（`$IDF_TOOLS_PATH/tools/...`） | 本セッションの版 |
|---|---|---|
| gcc | `xtensa-esp-elf/<ver>/xtensa-esp-elf/bin/xtensa-esp32s3-elf-gcc` | `esp-14.2.0_20260121` |
| gdb | `xtensa-esp-elf-gdb/<ver>/xtensa-esp-elf-gdb/bin/xtensa-esp32s3-elf-gdb` | `16.3_20250913` |
| QEMU | `qemu-xtensa/<ver>/qemu/bin/qemu-system-xtensa` | `esp_develop_9.2.2_20250817` |
| openocd | `openocd-esp32/<ver>/openocd-esp32/bin/openocd` | `v0.12.0-esp32-20260703`（Linux USB-JTAG安定化のため版上げ。`esp/debug/JTAG_DEBUG.md`追記2続報） |
| esptool venv | `$IDF_TOOLS_PATH/python_env/idf5.5_py3.12_env/bin/python` | idf5.5 py3.12 |

導入確認：

```bash
xtensa-esp32s3-elf-gcc --version                       # PATHに通すか実体を直接
qemu-system-xtensa -machine help | grep esp32s3        # esp32s3 が出ればOK
$IDF_TOOLS_PATH/python_env/idf5.5_py3.12_env/bin/python -m esptool version
```

`scripts/run_qemu.sh` / `scripts/run_tests_cmake.sh` はQEMU・esptool venvの実体を
glob（`$HOME/tools/espressif/...`）で自動解決する。導入先を変えた場合はこれらの
スクリプト冒頭のパス（またはPATH）を調整する。

## 3. ROM リンカスクリプトの symlink 配置（初回のみ）

```bash
cd $REPO
bash scripts/setup_wifi_ld_links.sh   # esp/ld へ esp-idf submodule の ROM ld を symlink（冪等）
```

かつての「FMP3ツリーへの arch/target シンボリックリンク配置（`setup_fmp3_links.sh`）」は
2026-07-20 の classic 全廃・symlink 廃止で**不要になった**（CMake が `fmp3/arch`・`fmp3/target` を
直接参照する）。

## 4. ビルド＆QEMU実行（CMake が唯一のビルド系）

```bash
cd $REPO

# seam ビルド（5 preset のいずれか。PATH/SOURCE_DATE_EPOCH は各 preset の environment で固定済み）
cmake --preset seam-s3-smp && cmake --build --preset seam-s3-smp
#  → build/seam-s3-smp/xip/app_xip.bin
#  preset: seam-s3-smp / seam-s3-wifi / seam-s3-ble / seam-lx6-smp / seam-lx6-wifi
#  任意のテストアプリを seam ビルド: -DA1_APP=<test名>（smp variant）

# FMP3機能テスト一括（QEMU、実機専用test_dlynse除く）
./scripts/run_tests_cmake.sh
#  実機（S3, MAC xx:xx:xx:xx:4a:58）: ./scripts/run_tests_seam_realhw_cmake_s3_4a58.sh

# 単発ELFをQEMUで起動しUART採取（デバッグ用）
./scripts/run_qemu.sh <elf> 10
```

wifi/ble preset は依存ライブラリ（wpa/mbedtls/lwip、BLE は加えて libbt_hal）を
`esp/boot/build_{wpa_libs,mbedtls_tls,lwip_lib,bt_hal_lib}_espidf_<chip>.sh` で**先に**生成しておくこと
（CMake はこれらを生成しない）。SMP 構成は依存ライブラリ不要。

## 5. 実機（ESP32-S3-DevKitC-1）ブリングアップ

実機書き込み（`esptool write_flash`）・USB-JTAGデバッグ（`openocd-esp32` +
`xtensa-esp32s3-elf-gdb`）・QEMUとの差分チェックリストは
**`非公開作業記録/20260706-smp/realhw_prep_notes.md`** に準備済み（フラッシュサイズは
実機16MB、`--flash_size 16MB`。QEMUは2MB）。実機ブリングアップの初回チェック順も同ファイル末尾に記載。

現在の実装状況・QEMU検証済み項目は `docs/status.md` を参照。
