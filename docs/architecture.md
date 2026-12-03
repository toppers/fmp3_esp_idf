# 技術仕様書 / Architecture

> **2026-07-19(2) 陳腐化の注記**: 本書に残る「`../fmp3`（SVN管理、sibling ディレクトリ）」
> という記述は**現実と異なる**。FMP3 カーネル本体は git submodule `fmp3/fmp3_core` から
> 供給される。SVN ツリーは存在せず、`svn commit` 運用も無い。
> **供給元・ディレクトリ構成の正本は `docs/repository-structure.md`**。
> 本書のそれ以外の記述（設計・方針）は有効。
>
> **2026-07-20 追記**: (1) `arch`/`target`/`fmp3_core` を `fmp3/` 配下へ集約
> （`fmp3/arch/xtensa_gcc/…`・`fmp3/target/…`・`fmp3/fmp3_core`）。(2) classic フロー
> （`configure.rb`+Makefile+`.trb`）を全廃し **CMake が唯一のビルド系**（`cmake --preset <NAME>`）に
> なった。seam boot の最終 ELF も CMake 化済み。symlink 連携（`setup_fmp3_links.sh`）は廃止・削除。
> 以下の本文中の `configure.rb`／`setup_fmp3_links.sh`／`run_tests.sh`／`svn commit` を用いた
> ビルド手順の記述は**旧 classic フローの歴史的記録**であり、現行手順は
> `docs/repository-structure.md`・`CLAUDE.md` を正とする。


## ツールチェイン・ビルドシステム

- コンパイラ／ツールチェイン：`xtensa-esp32s3-elf-gcc`（パッケージ名は`xtensa-esp-elf`、esp32/s2/s3共通の統合パッケージ。バージョン`esp-14.2.0_20260121`で導入・確認済み、2026-07-06）。本機のESP-IDFチェックアウトは`~/tools/esp-idf`（**現状は tag `v5.5`（=v5.5.0）の shallow clone**。旧記述の「v5.5.4タグ」は実体と不一致だったため訂正）で、**v5.5系から導入した**（C6のWi-Fiシム資産とのESP-IDFバージョン系列の近さを優先し、Phase4での`osi_funcs` ABI照合をしやすくするため。`product-requirements.md`参照）。**なお v5.5系の最新バグ修正版 `v5.5.4` を採用して `esp-idf`（top-level・版は pin 管理）へ submodule化する移行に着手済み**（boot-seam S3・`非公開作業記録/20260716-esp-idf-submodule/design.md`）：
  ```bash
  export IDF_TOOLS_PATH=~/tools/espressif   # 既存インストール済みツール（riscv32-esp-elf等）と同じ場所
  export IDF_PATH=~/tools/esp-idf
  python3 ~/tools/esp-idf/tools/idf_tools.py install --targets=esp32s3
  ```
  導入されたコンパイラの実体：`~/tools/espressif/tools/xtensa-esp-elf/esp-14.2.0_20260121/xtensa-esp-elf/bin/xtensa-esp32s3-elf-gcc`。
  注意点：`idf_tools.py`は`python`コマンド（`python3`ではなく）を前提とする箇所があるため、本機（`python`コマンド無し）では`python3`を明示して呼び出す。またターゲット指定は`install esp32s3`ではなく`install --targets=esp32s3`（位置引数はツール名/パターン用で、ターゲット名は別オプション）。
- ビルドシステムは **CMake（repo-root `CMakeLists.txt` + `CMakePresets.json`）が唯一の正準**である（2026-07-20：classic の `configure.rb`+Makefile+`.trb` フローは全廃。復元は branch `archive/trb-classic-cfg`）。CMake 側は `cmake/toolchain-xtensa-esp32*.cmake` ＋ `fmp3/target/<board>_gcc/target.cmake` → `fmp3/arch/xtensa_gcc/<chip>/chip.cmake` → `fmp3/arch/xtensa_gcc/common/arch.cmake` の連鎖で `libfmp3.a` を生成し、**seam boot（最終 ELF・2パス PADDR 自己整合）も CMake 化済み**（5 preset：`seam-s3-smp`/`seam-s3-wifi`/`seam-s3-ble`/`seam-lx6-smp`/`seam-lx6-wifi`）。FMP3カーネル本体は**git submodule `fmp3/fmp3_core`**から供給する（以前の「`../fmp3`（SVN管理）」は陳腐化）。
- リポジトリ連携（2026-07-20 改訂）：FMP3本体は **git submodule `fmp3/fmp3_core`** から供給し、本リポジトリは自己完結する。チップ依存部（`fmp3/arch/xtensa_gcc/`）・ターゲット依存部（`fmp3/target/<board>_gcc/`）の実ファイルは本リポジトリ（git管理）に置き、CMake がこれらを repo-root パスで直接参照する（外部 target を教える手本は `asp3_esp_idf` の `ASP3_TARGET_DIR`）。かつて classic フローの `configure.rb` が SRCDIR 配下参照だったため必要だった symlink 連携（`setup_fmp3_links.sh`）は、classic 全廃に伴い**廃止・削除済み**。詳細は`docs/repository-structure.md`。
- **FMP3カーネルのビルドは CMake で行う**（`esp32_p4`実績で言う「Step3」相当以降）。`esp32_p4`の実際のStep1（`step1/hello_p4/`）はFMP3を経由しない**標準ESP-IDFアプリ**（`idf.py build`、`app_main()`エントリ）であり、リンカ・ベクタテーブル・ブート処理はESP-IDFに委譲されていた（advisorレビューで実物を確認し軌道修正、`非公開作業記録/20260706-initial-implementation/design.md`参照）。本プロジェクトの`esp/app/hello_xtensa/`（2026-07-20 に旧 step1/ から集約、2026-08-01 に repo-root `app/` から移動）も同様に標準ESP-IDFアプリとする：
  ```bash
  cd esp/app/hello_xtensa
  idf.py set-target esp32s3
  idf.py build
  ```
  FMP3カーネルを実際にビルドする段階（Phase3以降）でのコマンド例（CMake）：
  ```bash
  # seam boot の最終 ELF/app_xip.bin（5 preset のいずれか）
  cmake --preset seam-s3-smp && cmake --build --preset seam-s3-smp
  # → build/seam-s3-smp/xip/app_xip.bin
  # 任意のテストアプリを seam ビルドする場合（smp variant）
  cmake --preset seam-s3-smp -DA1_APP=<test名> && cmake --build --preset seam-s3-smp
  ```
  （旧 classic 手順 `ruby configure.rb … && make`／`PRC_NUM=N` は 2026-07-20 に廃止。）
- `fmp3/arch`・`fmp3/target` への変更は本リポジトリ側の実体を直接編集し、動作確認後に本リポジトリの git commit で記録する（以前の `svn commit`／単発コミットスクリプト運用は、FMP3本体が git submodule になり classic が全廃されたため不要）。
- Phase4でESP-IDFのWi-Fi/BTバイナリblob・HAL・リンカスクリプトが必要になった場合は、`esp32_p4`の`step3/fmp_loader`パターン（`configure.rb`+`make`でFMP3を通常通りビルドし、オブジェクトのセクション名を`objcopy`でIRAM向けにリネームして`libfmp3.a`としてアーカイブ、ESP-IDFのCMakeビルドから`add_custom_command`でこれを呼び出しプリビルドライブラリとしてリンクする）を参考にする。FMP3（Ruby/Make）とESP-IDF（CMake）という2つのビルド系をシェルアウトで橋渡しする構成であり、統一されたビルドシステムではないことに留意する（**要検討**：S3のPhase4で実際にこの橋渡しが必要かはPhase4設計時に確定する）。
- テスト順序は**QEMU → 実機**（Xtensa向けPOSIXシミュレータは存在しないため、`asp3_core`のようなPOSIX先行検証は行わない）。
- FMP3機能テスト（`fmp3/fmp3_core/test`配下）の一括実行は`scripts/run_tests_cmake.sh`（QEMU、`test_dlynse`除く全件をビルド+実行し`TTSP_RESULT`を集計）、実機は`scripts/run_tests_seam_realhw_cmake_s3_4a58.sh`。classic ランナー `run_tests.sh` は 2026-07-20 に廃止。
- 開発環境の再現性確保のため、Xtensaツールチェイン＋Espressif QEMUフォーク＋Rubyのバージョンを固定したdevcontainer/Dockerfileの整備をPhase1で検討する。

## 開発・デバッグ手法

- **QEMU（Phase1）**：Espressif公式フォーク（`github.com/espressif/qemu`、esp-developブランチ）の`esp32s3`マシンタイプを使用（vanilla QEMUは非対応）。`idf_tools.py install qemu-xtensa`で導入済み（2026-07-06再インストール、IDF v5.5系が固定する`esp_develop_9.2.2_20250817`、`qemu-system-xtensa -machine help`で`esp32s3`を確認済み）。実体：`~/tools/espressif/tools/qemu-xtensa/<版数>/qemu/bin/qemu-system-xtensa`（`scripts/run_qemu.sh`はglobで最新版を自動解決）。esptool用のPython venvは`idf_tools.py install-python-env`で導入する（`~/tools/espressif/python_env/idf5.5_py3.12_env`）。
  ```
  qemu-system-xtensa -nographic -machine esp32s3 \
    -drive file=image.bin,if=mtd,format=raw
  ```
  デバッグは`xtensa-esp32s3-elf-gdb` + QEMUの`-s -S`オプションで接続する。
- **実機書き込み（Phase2以降）**：`esptool.py`でbootloader + partition-table + appのmerge_binを書き込む（P4/C6と同じ運用）。
- **実機デバッグ（Phase2以降）**：ESP32-S3-DevKitC-1はUSB(D+/D-)から内蔵USB-JTAGで直接デバッグ可能（外付けJTAGプローブ不要）。`openocd-esp32` + `xtensa-esp32s3-elf-gdb`を使用する。C6実機デバッグでは`riscv32-esp-elf-gdb` + `openocd-esp32`の該当マシン向け設定ファイル（`esp32c3-builtin.cfg`相当）を使っており、S3では`esp32s3-builtin.cfg`相当を使う想定（**要確認**）。
- **コンソール**：UART、ボーレート等の詳細は`target/<board>_gcc/`実装時に確定する。
- クラッシュ調査手法として、C6のWi-Fi調査で確立した「クラッシュ後リセットせずOpenOCD+GDBをアタッチし`monitor halt`でレジスタ／メモリを直読みする」手法、および`--wrap`によるROM/blob関数の引数・戻り値トレース基盤（リングバッファ＋JTAG生読み）は、S3でのWi-Fi統合時（Phase4）に再利用を検討する有効な調査資産である。

## 技術的制約・要件

- ベアメタル、素のTOPPERS/FMP3（submodule `fmp3/fmp3_core`、ビルドは CMake）。標準ライブラリは`-nostdlib`前提、必要な最小限のlibc代替（malloc/vsnprintf等）はWi-Fiシム層（Phase4、`esp_shim_libc.c`相当）で提供する。
- カーネル本体の実装規約はTOPPERS系カーネル（FMP3/ASP3共通）の一般的な方針に従う：
  - 動的メモリ確保はカーネル内で使用しない（静的確保／固定メモリプール`get_mpf`/`rel_mpf`のみ）。ISO 26262/IEC 61508を意識した方針。
  - カーネル内で再帰を使用しない（スタック使用量の静的保証のため）。
  - エラーは`ER`型の戻り値で返し、例外機構は使わない。
  - FPUはタスクコンテキストでのみ使用可能とし、割込みハンドラ内では使用しない（ISRでのFPU退避コストを避けるため）。
  - MISRA-C:2012のサブセットを意識する（`../fmp3`側の静的解析方針に従う。CI整備は**要検討**）。
- Windowed ABI採用（Call0 ABI不採用）。Wi-Fi/BTバイナリblobとのリンク要件のため（`product-requirements.md`参照）。
- 依存：FMP3カーネル本体は submodule `fmp3/fmp3_core`（以前の「`../fmp3`（SVN管理）」は陳腐化）、Phase4ではWi-Fi/BTバイナリblob（`libnet80211.a`/`libpp.a`/`libcore.a`等、ESP-IDFバージョンに紐づく）とESP-IDFのHAL/SDKヘッダ（`hal/`, `soc/`等。submodule `esp-idf` から供給）が必要になる。
- 命名規則（FMP3既存資産を踏襲）：関数名は小文字+アンダースコア（`act_tsk`, `wai_sem`）、型は大文字始まりtypedef（`ID`, `ER`, `T_CTSK`, `PRI`）、マクロ／定数は大文字+アンダースコア（`TMIN_TPRI`）。arch/chip/target層のファイルはそれぞれ`core_`/`chip_`/`target_`接頭辞を付与する。

## 性能要件

- 現時点で定量的な性能要件（レイテンシ、スループット等）は未設定。Phase1〜3ではarch層の正しさ（コンテキストスイッチ・割込み・SMP動作）を優先し、Phase4でWi-Fiスループット等の実用的な性能評価を行う（**要検討**：具体的な目標値はPhase4着手前に定める）。
- 動作周波数はESP32-S3のCPUクロック既定値に従う（**要調査**：具体的なXTAL/PLL構成、`functional-design.md`のクロック/電源セクション参照）。
