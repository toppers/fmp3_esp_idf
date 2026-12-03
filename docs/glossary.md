# 用語定義 / Glossary

> **2026-07-19(2) 陳腐化の注記**: 本書に残る「`../fmp3`（SVN管理、sibling ディレクトリ）」
> という記述は**現実と異なる**。FMP3 カーネル本体は git submodule `fmp3/fmp3_core` から供給される。
> SVN ツリーは存在せず、`svn commit` 運用も無い。
> **供給元・ディレクトリ構成の正本は `docs/repository-structure.md`**。
> 本書のそれ以外の記述（設計・方針）は有効。
>
> **2026-07-20 追記**: `arch`/`target`/`fmp3_core` を `fmp3/` 配下へ集約し、classic フローを
> 全廃して **CMake が唯一のビルド系**になった。symlink 連携（`setup_fmp3_links.sh`）と `.trb` は
> 削除済み。下記用語で「classic フロー固有」「.trb」に触れる項はこの状態に更新してある。


## ドメイン用語（組込み / Xtensa / TOPPERS）

| 用語 | 定義 |
|------|------|
| Windowed ABI | Xtensaのレジスタウィンドウ機構を使う呼び出し規約。関数呼出しごとにレジスタウィンドウをローテーションし、スタックへの退避を減らす。本プロジェクトではWi-Fi/BTバイナリblobとのリンク要件により採用必須 |
| Call0 ABI | Xtensaのもう一つの呼び出し規約。レジスタウィンドウを使わず、通常のスタックベース呼び出しに近い。実装は単純だが本プロジェクトでは不採用（blobがWindowed ABIでビルドされているため） |
| Window Overflow/Underflow例外 | Windowed ABIでレジスタウィンドウが物理レジスタ数を超えて回転する際に発生する例外。ウィンドウ内容をスタックへスピル（Overflow）／スタックからフィル（Underflow）する処理をカーネルモードで行う必要がある |
| CPENABLE | Xtensaのコプロセッサ（FPU等）有効化レジスタ。lazy save方式ならコプロセッサコンテキストの遅延退避に使う。**本ポートは lazy を採用していない**（下記）ので、所有者追跡の用途では使っていない |
| lazy save/restore | コプロセッサ（FPU）のコンテキストを、実際に使用されるまで退避/復帰を遅延させる最適化方式。**本ポートは不採用**（2026-07-10 ユーザー決定） |
| eager save/restore | **本ポートが採用している方式**。`TA_FPU` 属性を持つタスクは、実際に FPU を使ったかに関わらず**コンテキストスイッチ毎に常時保存/復元**する。lazy より単純で SMP 安全（lazy は CPENABLE trap ＋所有者追跡がコア間の所有者移動と絡む）。実装・QEMU＋実機検証済み。正本は `docs/functional-design.md` FPU 節 |
| cross-core interrupt（IPI, Inter-Processor Interrupt） | マルチコア環境でコア間の同期・通知に使う割込み機構。FMP3ではSMPのタスクディスパッチ通知等に使用 |
| TECS-less | TECS（コンポーネント記述言語）を使わない構成。本プロジェクトも `TOPPERS_OMIT_TECS` でTECSを使わない。**2026-07-20**：上流 `fmp3_core` は「TECS レス」という**呼称そのものを取り下げた**（pin `d34fbae`「docs:「TECS レス」の表記を削除」）ので、新規の文書では**この語を使わない**こと。かつては `asp3_core`/`asp3_esp_idf`（ASP3ベース）の実装バリアント名として使われていた |
| シンボリックリンク連携（廃止） | gitリポジトリ内の実ファイル（チップ/ターゲット依存部）を FMP3 ツリー内へシンボリックリンクとして配置していた連携方式。classic フローの `configure.rb` が SRCDIR 配下の固定パスしか参照できないための工夫だった。**2026-07-20 に classic 全廃に伴い廃止・削除**（`setup_fmp3_links.sh` ごと削除）。現在は arch/target が `fmp3/arch`・`fmp3/target` に実体として置かれ、CMake が repo-root パスで直接参照するため symlink は存在しない（`repository-structure.md`参照） |
| `configure.rb`（classic・全廃） | FMP3 の伝統的ビルドシステムが使う Ruby 製の設定生成スクリプト。ターゲット・カーネルルート・アプリ・システムサービス等を指定して Makefile を生成する。本リポジトリでは 2026-07-20 に classic フローを全廃し使わない（復元は branch `archive/trb-classic-cfg`）。現行ビルドは CMake（`cmake --preset <NAME>`） |
| `.trb`（削除済み） | `configure.rb` が使う Ruby テンプレート形式の設定ファイル（例：`core_kernel.trb`）。**2026-07-20 に削除**され、CMake フロー用の Python 版 `.py`（例：`core_kernel.py`）へ**一本化**された（かつては `.trb` の隣に同名 `.py` を併置し `cfg_equivalence.sh` で Ruby 版をオラクルに突き合わせていた） |
| `cfg_equivalence.sh` | `fmp3_core/tools/` にある等価性ハーネス。`.py` で生成した cfg 成果物と、同名 `.trb` を Ruby 版 `configure.rb` で生成したものをバイト比較する（**exit 0=MATCH / 1=MISMATCH / 2=前提未達**）。本リポジトリからは `.trb` を削除したため in-repo では突き合わせ対象が無い（submodule 側のツールとしては残存） |
| `PRC_NUM` | SMP（マルチプロセッサ）構成時の PE（プロセッシングエレメント）数。classic の `configure.rb` オプションだったが、現行 CMake フローでは preset（`seam-*-smp` は 2コア、`seam-*-wifi`/`ble` は 1コア）で決まる |
| Direct Boot | ESP-IDF標準の多段ブートローダを経由せず、リセットベクタから直接アプリケーションコードを起動する方式。C3/C6の初期ブリングアップで採用されたが、Wi-Fi統合時に初期化順序起因の不具合を招いた実績がある（`functional-design.md`参照） |
| PIE / HWLP | `esp32_p4`プロジェクト固有のRISC-V独自拡張（Xtensa/ESP32-S3には存在しない用語。混同注意） |

## ハードウェア・ペリフェラル・レジスタ用語

| 用語 | 定義 |
|------|------|
| 割込みマトリクス（Interrupt Matrix） | ESP32-S3のペリフェラル割込みソースをCPUの割込み線へルーティングするハードウェアブロック |
| レベルベース割込み（level 1〜7） | Xtensaの割込み優先度モデル。数値が大きいほど高優先度（NMI相当を含む） |
| INTMTX | 割込みソースルーティングを行うレジスタブロックの略称（C6実績、S3でも同様の構成と想定） |
| PLIC（Espressif呼称） | CPU側の割込み線制御を行うレジスタブロックのEspressifでの呼称。C6ではINTMTXと物理的に分離している |
| osi_funcs / `wifi_osi_funcs_t` | Wi-Fi/BTバイナリblobがOS機能（タスク/キュー/セマフォ/タイマ等）を呼び出すための抽象化関数テーブル（`esp_wifi_os_adapter.h`）。ABIはESP-IDFバージョンごとに変わる |
| AGC（Automatic Gain Control） | 無線受信機のアナログ自動利得制御ブロック。C6のWi-Fi不具合調査で焦点となったハードウェアブロック |
| PHY | 無線物理層（変調/復調、キャリブレーション等）を担うハードウェアブロックおよびそれを制御するソフトウェア層（`phy_init`等） |
| regi2c | ESP32シリーズのアナログブロック（PLL/PHY等）をI2C風の内部バスで制御する仕組み |
| modem_clock | C6以降のESP-IDFで新設された、Wi-Fi/BTモデム関連クロックを管理するサブシステム |
| coex（coexistence） | Wi-FiとBluetoothなど複数無線が同一アンテナ/RFを共有する際の調停機構 |
| SYSTIMER | ESP32シリーズの高精度システムタイマ。tick割込みやWi-Fi blob側のタイミング管理に使われる可能性がある（要調査） |

## 英語・日本語 対応表

| English | 日本語 |
|---------|--------|
| context switch | コンテキストスイッチ |
| dispatch | ディスパッチ |
| bring-up | ブリングアップ（初期動作確認） |
| shim | シム（薄い変換・仲介層） |
| static pool | 静的プール |
| spill / fill | スピル（退避）／フィル（復帰）（レジスタウィンドウ処理の文脈） |
| coherency | 整合性（キャッシュ整合性等） |
| root cause | 根本原因 |

## コード上の命名規則

- 関数名：小文字＋アンダースコア（例：`act_tsk`, `wai_sem`）
- 型：大文字始まりtypedef（例：`ID`, `ER`, `T_CTSK`, `PRI`）
- マクロ／定数：大文字＋アンダースコア（例：`TMIN_TPRI`）
- レイヤー別ファイル接頭辞：`core_`（arch共通）／`chip_`（SoC固有）／`target_`（ボード/SDK固有）
- 詳細は`development-guidelines.md`参照
