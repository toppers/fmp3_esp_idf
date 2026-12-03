# 要求定義書 / Product Requirements

## 目的・スコープ
- TOPPERS/FMP3をESP32-S3（Xtensa LX7デュアルコア）へ移植し、最終的にWi-Fiスタックを動作させる。
- 本プロジェクトはTOPPERS/FMP3のESP32-P4（RISC-V、独自拡張XespV/Xhwlp）、ESP32-C6（Wi-Fiスタック移植）への並行移植プロジェクトで得た知見（RISC-V arch層、Wi-Fi OSAシム設計）を可能な限り再利用する。
- スコープ内：Xtensa LX7向けarch層新規実装（コンテキストスイッチ、例外/割込みベクタ、レジスタウィンドウ処理）、QEMU/実機でのブリングアップ、SMP（cross-core interrupt）、Wi-Fiバイナリblobとのリンクによる疎通確認。
- ~~スコープ外（現時点）：Bluetoothスタックの移植（Wi-Fiシム資産の再利用は考慮するが本フェーズの目標ではない）。~~
  **2026-07-22 訂正：Bluetooth はもはやスコープ外ではない。**当初計画には無かったが実際には
  BLE へ拡張済みで、**controller enable・NimBLE ホスト統合・advertising・接続確立・GATT notify・
  SMP ペアリング/ボンディングまで実機達成**している（Phase BT-1〜BT-4 完了。BT-5 の
  暗号化再接続は iOS/iPadOS 限定の相性問題として既知の制限事項でクローズ）。
  LX6 では BT Classic SPP(W3) も実機 parity を達成済み。正本は `docs/status.md` の BLE 行と
  `CLAUDE.md` フェーズ4。
- **2026-07-22 追記：M5Stack 対応（M5GFX / M5Unified）もスコープに入っている**（当初計画外）。
  CoreS3 実機で **検出・PMIC(AXP2101)・IMU(BMI270)・LCD 描画・静電タッチ**まで動作確認済み
  （段階1／段階2、2026-07-22 に `main` へマージ）。submodule は**無改変**で使い、吸収は
  `m5/` 配下のスタブ/compat 側で行う方針。audio（Speaker/Mic）は段階3 の課題として未着手。
  経緯は `非公開作業記録/20260721-m5-stage2/` 配下。

## 対象ハードウェア
- ボード / 評価基板: ESP32-S3-DevKitC-1（フェーズ2以降）、QEMU（`espressif/qemu`フォーク、`esp32s3`マシンタイプ、フェーズ1）
- SoC / MCU / コア: ESP32-S3、Xtensa LX7デュアルコア、Windowed ABI採用
- 移植元・移植先: カーネル本体は素の**TOPPERS/FMP3**（`configure.rb`+Makefileの伝統的TOPPERSビルド＝classic フロー）。2026-07-19(2)改訂：カーネル本体は **git submodule `fmp3_core`**（top-level、`github.com/toppers/fmp3_core`）から供給する。かつて記していた`../fmp3`（SVN管理のsiblingディレクトリ）は**存在しない**。本リポジトリには依然としてカーネル本体の実ファイルは置かず、submodule 経由で参照する（詳細`docs/repository-structure.md`）
  - リポジトリ構成・連携方式（2026-07-19(2) 改訂）：チップ依存部（`arch/xtensa_gcc/`）・ターゲット依存部（`target/<board>_gcc/`）の実ファイルは本リポジトリ（git管理）に置き、**submodule `fmp3_core` の作業ツリー内**へシンボリックリンクとして配置する（classic フローの`configure.rb`が`SRCDIR`配下の`arch/<core>_<tool>/<chip>`と`target/<target>`を直接参照するため）。**SVN 運用（`svn commit`／`commit_p4_*.sh` 相当）は存在しない**。**2026-07-20 改訂**：「`asp3_core`/`asp3_esp_idf` 方式（gitサブモジュール+CMake）は採らない」という**当初方針は撤回し、採用する**（ユーザー決定。理由：`fmp3_core` の開発が進み、外部リポジトリから CMake で消費する受け口（`FMP3_TARGET_DIR` 契約）が実用水準に達したため）。**gitサブモジュールは採用済み**（2026-07-19）、**CMake 三点セット（`target.cmake`/`chip.cmake`/`arch.cmake`）と cfg テンプレートの `.py` 版も本リポジトリへ導入済み**（2026-07-20、S3／LX6／S3 SMP の3構成で `libfmp3.a` 生成と cfg 等価性 MATCH を実証）。**ただし当面は classic フロー（`configure.rb` + Makefile + `.trb`）が正準であり、CMake は併存**である（seam boot の2パス PADDR 自己整合が未移行のため）。詳細は `非公開作業記録/20260720-cmake-migration/README.md`
  - ESP32-P4/C6向けTOPPERS/FMP3移植資産（RISC-V arch層、Wi-Fi OSAシム設計）から得た知見は可能な限り再利用するが、C6のWi-Fiシム自体は`asp3_esp_idf`（別プロジェクト、ASP3ベース）の資産であり、本プロジェクトのFMP3への移植時は設計思想の参考とする（コードの直接流用ではなく、OS抽象化層の考え方の移植）

## 対応機能・ペリフェラル一覧
- UART（コンソール出力）
- タイマ割込み（tick）
- 割込みコントローラ（ESP32-S3割込みマトリクス、レベルベース割込み level 1〜7）
- コンテキストスイッチ（Window Overflow/Underflow例外ハンドラを含む）
- コプロセッサ（FPU等）**2026-07-22 訂正**：本項は当初 lazy save/restore（CPENABLE trap）を
  想定していたが、**2026-07-10 のユーザー決定で lazy は不採用**、**eager 方式**（`TA_FPU` 属性を
  持つタスクはコンテキストスイッチ毎に常時保存/復元）で**実装・QEMU＋実機検証まで完了**している。
  理由は「lazy の CPENABLE trap ＋所有者追跡は SMP でコア間の所有者移動が絡み複雑になる」。
  正本は `docs/functional-design.md`（FPU 節）と `CLAUDE.md` フェーズ3。
- クロスコア割込み（cross-core interrupt、SMP用IPI）
- Wi-Fi（`wifi_osi_funcs_t`経由のOS抽象化シムによるバイナリblobとのリンク）

## 動作コアと実行モード
- 使用コア: デュアルコア（Xtensa LX7 x2）、フェーズ1〜2ではシングルコア動作確認から開始し、フェーズ2でクロスコア割込み・SMPを検証
- 実行モード / 特権レベル / セキュリティ状態: Windowed ABI前提のプロセッサ状態（Wi-Fi/BTバイナリblobがwindowed ABIでビルドされているため、Call0 ABIは不採用）

## 成功の定義
- フェーズ1：QEMU上でarch層（コンテキストスイッチ・割込み・tick）が動作し、カーネルオブジェクト系サンプル（`sample1`相当：タスク/セマフォ/メールボックス）が動作する
- フェーズ2：実機でタスクディスパッチ・割込みコントローラ・クロスコア割込みが動作する
- フェーズ3：Window Overflow/Underflow例外ハンドラ、TCB拡張、lazy FPU save/restore、SMP用cross-core interruptが実装・検証される
- フェーズ4：実機でWi-Fi疎通確認（STAモード接続等）ができる

## 制約・前提
- vanilla QEMUの`xtensa-softmmu`は`esp32s3`マシンタイプ非対応のため、Espressif公式フォーク（`github.com/espressif/qemu`、esp-developブランチ）を使用する
- QEMUではWi-Fi無線部分は未実装（openeth仮想MACのみ）のため、Wi-Fi動作確認は実機必須
- トゥールチェーンは`xtensa-esp32s3-elf`（`idf_tools.py install esp32s3`、またはESP-IDF標準配布バイナリ）
- 既存のTOPPERS Xtensaポートは存在しないため、NuttX/Zephyrの`arch/xtensa`を設計リファレンスとする
- Wi-Fi/BTバイナリblobは`osi_funcs`構造体のABIがESP-IDFバージョンごとに変わるため、S3用に採用するIDFバージョンとC6/P4のシムのバージョンを揃える必要がある
- Wi-Fiバイナリblobはwindowed ABIでビルドされているため、arch層のABI選択と整合させる必要がある
- **C6移植（`asp3_esp_idf`、別プロジェクト・ASP3ベース）で判明した重大リスク**：Wi-Fi OSAシムの「静的プールで動的オブジェクト生成を模倣する」という設計パターン自体はチップ非依存でC3→C6へほぼ無改造で流用でき、正しく動作することを確認済み。一方でC6では、シムより下位の**PHY/AGC（自動利得制御）ハードウェア初期化**が原因と見られる未解決の不具合が発生している（`esp_wifi_init()`は成功するがスキャンでAP検出数が常に0。ROM常駐関数がASP3とNuttXで同一引数に対し異なる戻り値を返すことをJTAGで確認済みで、ESP-IDF公式のブート/クロック初期化シーケンスをASP3が完全には再現できていないことが濃厚。詳細は`asp3_esp_idf`リポジトリの`docs/wifi-shim-c6.md`）。S3のPhase4では、OSAシムの設計パターンをFMP3向けに再実装すること自体は（ASP3とFMP3のAPI差はあるものの）低リスクだが、**ESP-IDFのブートローダ〜`esp_wifi_init()`までの初期化順序（クロック初期化・PHYキャリブレーション等）を忠実に再現すること**が最大のリスク要因になると想定し、設計段階から作り込む

## 受け入れ条件
- QEMU上でUART出力・tick割込み・コンテキストスイッチが動作し、カーネルオブジェクト系サンプルが期待通りに動作することをログで確認できる
- 実機（ESP32-S3-DevKitC-1）でUSB-JTAG経由のデバッグ環境が構築され、QEMUで検証済みのarch層が実機上でも同様に動作する
- 実機でクロスコア割込み（IPI）が実装され、デュアルコア間でタスクが正しくディスパッチされることを確認できる
- Window Overflow/Underflow例外ハンドラが実装され、レジスタウィンドウのオーバーフロー/アンダーフロー発生時にカーネルが正しく処理することを確認できる
- 実機でWi-Fi STAモード接続が確立し、疎通確認（例: pingやHTTPリクエスト成功）ができる
