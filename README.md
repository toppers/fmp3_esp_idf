# fmp3_esp_idf — TOPPERS/FMP3 Core ＋ Espressif ESP-IDF 統合（Xtensa・RISC-V）

[TOPPERS/FMP3 Core](https://github.com/toppers/fmp3_core)（μITRON 系の
**マルチプロセッサ対応** RTOS）を Espressif の ESP32 系 6 チップで動かし、
Espressif の Wi-Fi／Bluetooth スタックと協調動作させるリポジトリ。
Xtensa（ESP32-S3・無印 ESP32）と RISC-V（ESP32-P4・C6・C5・C3）の両方を扱う。

## 対応チップ

| チップ | CPU | 確かめた板 | 主な到達点 | preset（例） |
|---|---|---|---|---|
| **ESP32-S3** | Xtensa LX7 ×2 | DevKitC-1・M5Stamp-S3A・M5Stack CoreS3・Cardputer ADV ほか | SMP・Wi-Fi・BLE・M5Stack 対応 | `seam-s3-smp`・`seam-s3-wifi`・`seam-s3-ble`・`seam-s3-m5` |
| **ESP32**（無印） | Xtensa LX6 ×2 | DevKitC・M5Stack Core Basic | SMP・Wi-Fi・BT Classic SPP・M5Stack 対応 | `seam-lx6-smp`・`seam-lx6-wifi`・`seam-lx6-btclassic-spp` |
| **ESP32-P4** | RISC-V ×2（CLIC） | M5Stack Tab5・Unit PoE-P4 | SMP・hosted Wi-Fi（SDIO 経由で C6）・Ethernet・Tab5 の表示とタッチ | `seam-p4-smp`・`seam-p4-hosted-wifi`・`seam-p4-tab5-gfx` |
| **ESP32-C6** | RISC-V ×1 | M5NanoC6 | Wi-Fi STA | `seam-c6-min`・`seam-c6-wifi` |
| **ESP32-C5** | RISC-V ×1（CLIC） | M5Stamp-C5 | Wi-Fi STA（2.4 GHz で接続） | `seam-c5-min`・`seam-c5-wifi` |
| **ESP32-C3** | RISC-V ×1（RV32IMC、A 拡張なし） | M5Stamp-C3 | カーネル（実機・QEMU）。Wi-Fi は未着手 | `seam-c3-min` |

preset の一覧は `CMakePresets.json` が正本である（`python3 scripts/golden_from_presets.py --names`
で golden を持つ preset 名を出せる）。チップごとの到達点と測り方は `docs/status.md`、
RISC-V 4 チップの OS 側の違いは `docs/riscv-chip-differences.md` にまとめてある。

姉妹プロジェクト `asp3_esp_idf` は、同じ考え方でシングルプロセッサ RTOS の
TOPPERS/ASP3 を ESP32-C3/C5/C6 に載せたものである。Arduino から使うための配布形は
別リポジトリ `fmp3_esp_idf_arduino` にある。

## 他の SDK 統合と異なる点

ESP-IDF は FreeRTOS 前提の OS フレームワークで、ドライバ層（`esp_driver_*`）自体が
FreeRTOS API を呼ぶため「SDK ドライバをそのまま使う」協調はできない。したがって
**下層（hal/soc・PHY・Wi-Fi/BT のバイナリ blob）だけを使い、OS アダプタの shim を
FMP3 プリミティブで実装して載せる**。**ESP-IDF のスタートアップと FreeRTOS はリンクしない。**
shim（`esp/shim/`）はアーキテクチャに依存せず、Xtensa と RISC-V で共通に使う。

- ブートは全チップとも **seam 方式**：実 ESP-IDF 2nd-stage bootloader → FMP3 自前エントリへ直接ジャンプ
- コンソールは **UART0** または **USB Serial/JTAG**（UART ブリッジを持たない M5 系のため）
- **Xtensa は windowed ABI**（Wi-Fi/BT blob がこれでビルドされているため必須）。
  Window Overflow/Underflow 例外ハンドラを自前で持つ
- **RISC-V の chip 層**は、P4 が TOPPERS/FMP3 本家のものを複製、C6/C3 が ASP3 の chip 層を
  FMP3 化したもの、C5 は P4 の CLIC 層と C6 の周辺部を合成したもの

## いまどこまで動くか

主張には**射程**を付けてある。「動く」とだけ書かない。詳細と日付は `docs/status.md`。

| | 状態 | 射程（どこまで確かめたか） |
|---|---|---|
| カーネル（コンテキストスイッチ・割込み・tick・CPU 例外） | 動く | 全 6 チップ。S3 と C3 は QEMU と実機、LX6・P4・C6・C5 は実機。テスト件数は `bash scripts/test_list.sh \| wc -l` で出す（文書に数を書かない） |
| **SMP**（IPI・per-core tick・ジャイアントロック・タスクマイグレーション） | 動く | 2 コアのチップ（S3・LX6・P4）。カーネル層 |
| FPU（eager 方式・`TA_FPU`） | 動く | Xtensa（S3/LX6）。QEMU と実機 |
| Wi-Fi STA（DHCP・ping・scan・TCP/UDP/HTTP） | 実機動作 | S3・LX6・C6・C5 は内蔵無線。P4 は無線を持たないので、SDIO でつないだ C6 を esp_hosted で操作する。TCP/UDP/HTTP まで確かめたのは S3/LX6。他のチップで確かめた範囲は `docs/status.md` の各チップの節 |
| BLE（advertising・接続・GATT notify・SMP ペアリング） | 実機動作 | S3（DevKitC-1・M5Stamp-S3A・CoreS3） |
| BT Classic SPP | 実機動作 | LX6。preset `seam-lx6-btclassic-spp`（golden は記録していない） |
| Ethernet | 実機動作 | P4（Unit PoE-P4、内蔵 EMAC + RMII） |
| M5Stack 対応（M5GFX/M5Unified・LCD・タッチ・SD/FAT・音声） | 実機動作 | S3（CoreS3 ほか）・LX6（Core Basic）。P4 の Tab5 は表示・タッチ・M5Unified の一部 |
| M5Stack カメラ | **未決** | 実害判定が `INSUFFICIENT_POWER` で中断し、**棄却も昇格もされていない**（`docs/status.md` の項目 `LM-C-5`） |
| sample1 の展示デモ | 実機動作 | Tab5（`seam-p4-tab5-demo`／`-smp`）と Cardputer ADV（`seam-s3-cardputer-demo`）。PC なしで画面とキーボードから操作できる |

### SMP について（過大に読まないための但し書き）

Xtensa（S3/LX6）の Wi-Fi/BT については、**「SMP 化した」とは書かない。** 到達点は次の 1 点である:

- **Wi-Fi/BT スタックは 1 コア目に pin したまま**、**アプリタスクを 2 コア目**に
  置いて、そこから Wi-Fi API を安全に呼べる。実機でスキャン成功まで確認した。
- **スタック自体は 1 コアのままである。**「スタックを 2 コアで走らせる」ことは
  **非目標として明示的に落とした**（本家 ESP-IDF も Kconfig で pin しており
  先行事例が無い）。⇒ **スタック自身のスループットは上がらない。**
- S3/LX6 の Wi-Fi/BT/M5 の preset は **1 コア**（`TNUM_PRCID=1`）で建つ。2 コア化は
  `-DA1_SMP_EXPERIMENT=ON` の opt-in である（例外は `seam-s3-cardputer-demo`）。

コア数の既定はチップで違う。S3/LX6 は `seam-*-smp` だけが 2 コア、P4 は 2 コアが既定
（`-DA1_P4_PRC_NUM=1` で 1 コア）、C6/C5/C3 は単一コアのチップである。

### 既知の制限

- BLE の暗号化再接続が **iOS/iPadOS でのみ**失敗する（Android・BlueZ では成功）。
  詳細は `docs/status.md`。
- **Xtensa は GCC 15 でビルドすると実機がブートハングする**（原因未特定）。
  ツールチェーンは **xtensa-esp-elf 14.2.0 系に固定**している。
- **C3 の QEMU では FROM_CPU ソフトウェア割込みが配送されない**ため、割込みを
  ソフトウェアで上げる機能テストが QEMU でだけ落ちる（実機では通る）。
- **バイト同一性（golden）**: golden を持つ preset は、どの PC でも同じバイト列が
  再現できる。Wi-Fi/BLE の構成は、既定では**コミット済みのダミー資格情報**
  （`esp/boot/wifi_credentials.golden.sh`、実 AP には繋がらない値）でビルドされるため、
  手元の資格情報に左右されない。実機で本物の AP へ疎通確認したいときだけ
  `-DA1_LIVE_CREDS=ON` を明示する（このときバイナリは golden ではなくなる）。
  P4/C6/C5/C3 の golden はデバッグ情報（行番号）にも敏感で、コメントの行を
  増減しただけでも変わる。
- 本文中の `非公開作業記録/…` は、**公開していない作業記録への参照**である
  （リンクではない）。詳しい経緯が要るときは維持者に問い合わせること。
- 未解決・未測定の一覧は `docs/status.md` の「開発項目の台帳」節にある。

## 必要なもの

- Linux（開発・実測は Ubuntu 系）
- ツールチェーン（ESP-IDF の `idf_tools.py install` で入る配置
  `~/tools/espressif/tools/<名前>/<版>` を前提にしている。PATH は各 preset が通す）:

  | チップ | ツールチェーン |
  |---|---|
  | S3・LX6 | **xtensa-esp-elf esp-14.2.0 系** |
  | P4 | riscv32-esp-elf **esp-14.2.0_20241119** |
  | C6・C5・C3 | riscv32-esp-elf **esp-14.2.0_20260121** |

- CMake 3.23 以上・Ninja・Python 3
- QEMU で試すだけなら実機は不要。S3 は **Espressif 公式フォーク**の
  `qemu-system-xtensa`（vanilla QEMU は `esp32s3` マシンタイプ非対応）、
  C3 は同じく Espressif の `qemu-riscv32`（`esp32c3` マシン）。P4/C6/C5 は Espressif の QEMU が対応していない

## ビルド（fresh clone から）

```bash
git submodule update --init --recursive   # --recursive 必須
git config core.hooksPath .githooks       # 秘密の混入を止めるフック（任意・下記）
bash scripts/setup_wifi_ld_links.sh       # ROM リンカスクリプトを esp-idf から symlink

# 依存ライブラリの要らない構成
cmake --preset seam-s3-smp && cmake --build --preset seam-s3-smp   # S3（2 コア）
cmake --preset seam-p4-smp && cmake --build --preset seam-p4-smp   # P4（2 コア）
cmake --preset seam-c6-min && cmake --build --preset seam-c6-min   # C6
# → build/<preset>/xip/app_xip.bin
```

`--recursive` を忘れると、Wi-Fi blob・lwip・mbedtls・NimBLE が空のまま
**一見無関係なコンパイルエラー**で落ちる（`setup_wifi_ld_links.sh` が事前検査して報告する）。

**`core.hooksPath` の行は任意である。** これを設定すると commit 時に
`scripts/check_no_secrets.sh` が走るが、この検査は **`esp/boot/wifi_credentials.sh`
が無い機械では検査不能として fail-closed で落ちる**（黙って通さないため）。
資格情報を置かない機械でこのフックを有効にすると、**commit が通らなくなる**。
そのときは設定しないか、`git commit --no-verify` を使うこと。
フックは「自分の資格情報を誤って commit しない」ための道具であり、
資格情報を持たない利用者には要らない。

Wi-Fi/BLE 構成は依存ライブラリをチップごとに先に生成する:

```bash
# S3（LX6 は esp32、C6/C5 は esp32c6／esp32c5 に読み替える）
bash esp/boot/build_{wpa_libs,mbedtls_tls,lwip_lib}_espidf_esp32s3.sh   # wifi
bash esp/boot/build_bt_hal_lib_espidf_esp32s3.sh                        # ble 追加
cmake --preset seam-s3-wifi && cmake --build --preset seam-s3-wifi
```

上記コマンドは資格情報ファイル無しでビルドできる（既定でコミット済みの
ダミー値を使うため、golden と一致する）。**実機で本物の AP へ疎通確認したい
場合のみ**、`esp/boot/wifi_credentials.sh.example` を `wifi_credentials.sh`
へ写して自分の値を入れ（このファイルは git 管理外）、
`-DA1_LIVE_CREDS=ON` を付けてビルドする——このときバイナリは golden ではなくなる。

実機へ焼くときは、bootloader と partition-table を `esp/boot/build_seam_*_bootloader_*.sh`
で先に建てる。bootloader の書込み位置はチップで違う（S3/C6/C3 は 0x0、LX6 は 0x1000、
P4/C5 は 0x2000）ので、チップ別の書込み台本（`esp/boot/flash_and_capture_*.sh` など）を使うこと。
チップ固有の注意は `docs/status.md` の各チップの節にある。

書込み台本は、誤った板へ書き込まないよう MAC を照合する。照合に使う実機の MAC は
`esp/boot/dut_macs.local`（git 管理外）に置く。`esp/boot/dut_macs.local.example`
を写して手元の板の MAC を書くこと。台本は板を MAC の末尾 4 桁で引き
（文書では `xx:xx:xx:xx:4a:58` のように表記する）、台帳に該当する板が
無ければ何もせずに止まる。

## テスト

```bash
scripts/run_tests_cmake.sh        # S3 の QEMU で FMP3 機能テスト（実機不要）
scripts/run_tests_c3_qemu.sh      # C3 の QEMU で同じテスト一式
```

実機ランナーはチップごとにある（`scripts/run_tests_*realhw*.sh`）。

## リポジトリの構成

```
fmp3_esp_idf/
├── fmp3/                  … FMP3 カーネルポート
│   ├── fmp3_core/         … 純カーネル（submodule）
│   ├── arch/xtensa_gcc/   … Xtensa 依存部（S3・LX6。窓例外・割込み・コンテキストスイッチ）
│   ├── arch/riscv_gcc/    … RISC-V の chip 層（P4・C6・C5・C3）
│   ├── target/            … ボード依存部
│   └── app/               … カーネル機能の probe（動的 ISR・クロスコア排他 等）
├── esp/                   … ESP-IDF 統合レイヤ
│   ├── shim/              … OS 抽象化シム（全チップ共通の土台）
│   ├── wifi/ bt/          … Wi-Fi・Bluetooth
│   ├── eth/               … Ethernet（P4）
│   ├── p4*/               … P4 固有（hosted Wi-Fi・SDIO・表示・タッチ・M5Unified 等）
│   ├── console/           … 液晶とキーボードを使う仮想コンソール（展示デモ）
│   ├── boot/ ld/ lib/     … seam ブート・リンカスクリプト・事前生成ライブラリ
│   └── app/               … Wi-Fi/BLE のアプリ
├── m5/                    … M5Stack 対応（M5GFX/M5Unified・ドライバ・シム）
├── esp-idf/               … ESP-IDF（submodule・v5.5.4）
└── docs/                  … 恒久ドキュメント（現況・設計・環境構築）
```

## 作業記録について

開発中は作業単位ごとに、受入基準（`AC.md`）・実測結果（`RESULT.md`）・一次ログを
`非公開作業記録/` に残している。公開版には含めていないが、文書中の参照はその名残である。
記録の作法は次のとおりで、`docs/` の書き方もこれに従っている:

- **合格条件は実機に触れる前に commit する**（結果に合わせて条件が動かないように）
- **過去の記録は書き換えない。** 誤りが判明したら**追記で訂正**する
- **事実と推測を分ける。測っていないことは「測っていない」と書く**
- **「潜在バグ（将来の地雷）」と「現行バグ（今壊れている）」を区別する**

## ライセンス

TOPPERS ライセンスのコード（`fmp3/arch`・`fmp3/target` 等。各ファイル冒頭に条項）、
Espressif / M5Stack の submodule、および自作コードが混在する。
**由来ごとの整理は未完である**。
