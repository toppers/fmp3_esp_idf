# 機能設計書 / Functional Design

> **2026-07-19(2) 陳腐化の注記**: 本書に残る「`../fmp3`（SVN管理、sibling ディレクトリ）」
> という記述は**現実と異なる**。FMP3 カーネル本体は git submodule `fmp3/fmp3_core` から供給される。
> SVN ツリーは存在せず、`svn commit` 運用も無い。
> **供給元・ディレクトリ構成の正本は `docs/repository-structure.md`**。
> 本書のそれ以外の記述（設計・方針）は有効。
>
> **2026-07-20 追記**: (1) `arch`/`target`/`fmp3_core` を `fmp3/` 配下へ集約
> （`fmp3/arch/xtensa_gcc/…`・`fmp3/target/…`・`fmp3/fmp3_core`）。(2) classic フローを全廃し
> **CMake が唯一のビルド系**（`cmake --preset <NAME>`）。symlink 連携（`setup_fmp3_links.sh`）は
> 廃止・削除。以下の本文中の `configure.rb`／symlink／`svn commit` を用いた記述は旧 classic フローの
> 歴史的記録であり、現行手順は `docs/repository-structure.md`・`CLAUDE.md` を正とする。


> 本書はXtensa arch層が実質ゼロから設計されるプロジェクト特性上、フェーズ1〜2着手時点での設計方針を記す「北極星」であり、レジスタレベルの一次情報（アドレス値等）はESP32-S3 Technical Reference Manualでの裏取り後に確定する。未確定箇所は「要調査」と明記する。

## 全体アーキテクチャ

カーネル本体（素のTOPPERS/FMP3、`kernel/`, `include/`, `library/`, `syssvc/`等）は**git submodule `fmp3/fmp3_core`**から供給し無改造を維持する（2026-07-19 改訂。それ以前の「`../fmp3`（SVN管理）」は**陳腐化**であり、SVN 運用は存在しない）。本リポジトリ（git管理）には**チップ依存部・ターゲット依存部の実ファイル**を `fmp3/arch/`・`fmp3/target/` に置く。**2026-07-20 改訂**：`asp3_core`/`asp3_esp_idf`（gitサブモジュール+CMake構成）方式を**採用**し、classic フロー（`configure.rb`+Makefile+`.trb`）は**全廃**した。CMake が唯一のビルド系で、`fmp3/arch`・`fmp3/target` を repo-root パスで直接参照する（symlink 連携は廃止・削除。詳細は`repository-structure.md`）。

```
esp32_s3/（本リポジトリ、git管理。2026-07-20 fmp3/ 集約後）
  CMakeLists.txt CMakePresets.json          正準ビルド（唯一のビルド系）
  fmp3/
    fmp3_core/                              [submodule] kernel/ include/ library/ syssvc/ 無改造
    arch/xtensa_gcc/
      common/                                core_*（Xtensa共通：Window Overflow/Underflow例外、
                                             ベクタテーブル、コンテキストスイッチ、コプロセッサeager save/restore）+ arch.cmake
      esp32s3/                               chip_*（ESP32-S3固有：割込みマトリクス、クロック、UART、cross-core interrupt）+ chip.cmake
      esp32/                                 chip_*（無印ESP32/LX6固有）+ chip.cmake
    target/esp32s3_devkitc_gcc/              target_*（リンカスクリプト、cfg、Wi-Fi OSAシム統合）+ target.cmake
                                             wifi/ 配下にesp_shim.c/h等（C3/C6の設計パターンをFMP3向けに再実装）
    target/esp32_devkitc_gcc/                無印ESP32(LX6)向け target 一式 + target.cmake
    app/                                     サンプル/診断アプリ（2026-08-01 に repo-root app/ から移動）
      smp_sample/ preempt_sample/ ctxsw_sample/ fpu_mix/ l3int/
  esp/app/hello_xtensa/                       標準ESP-IDFアプリ（FMP3非経由。2026-08-01 に repo-root app/ から移動）
  m5/app/m5_btn_led_buzzer/                   M5ボード固有サンプル（2026-08-01 に repo-root app/ から移動）
```

依存方向：アプリ（`fmp3/app/`・`esp/app/`・`m5/app/`）→ `fmp3/target/esp32s3_devkitc_gcc/` → `fmp3/arch/xtensa_gcc/` → `fmp3/fmp3_core/kernel/`。上位層は下位層の内部実装に依存しない（`target_kernel_impl.h`等のインタフェース経由）。ビルドは`cmake --preset <NAME> && cmake --build --preset <NAME>`（詳細は`architecture.md`・`repository-structure.md`）。

## メモリマップ・リンカ配置

- ESP32-S3はIRAM/DRAM（内蔵SRAM、合計512KB）とフラッシュ（Cache経由でマップされるコード領域）を持つXtensa標準構成。RTC domain（RTC FAST/SLOW memory）も存在するが、本プロジェクトの初期スコープでは未使用。
- リンカスクリプトは`asp3_esp_idf`の`esp32c3.ld`/`esp32c6.ld`と同様に、blob（Wi-Fiバイナリ）が要求する`.iram1.*`/`.dram1.*`/`.wifi0iram.*`等のセクション配置ルールを明示する必要がある（C6ではこのセクション定義漏れがorphan section扱いとなりリンクエラーになった実績あり。フェーズ4着手時に必ず踏襲）。
- エントリポイント／ロードアドレス、Direct Boot時のヘッダ形式（`flash_header.S`相当）、ROM lnkスクリプトの要否（C6は`esp32c6.rom.{net80211,pp,phy,systimer,coexist}.ld`が追加で必要だった）は**要調査**（ESP32-S3のROM構成を確認後に確定）。
- スタック／ヒープ：カーネルスタックはタスクごとに静的確保（FMP3標準の`get_mpf`/`rel_mpf`方針を踏襲、動的malloc不使用）。Wi-Fiシム用ヒープのみ、C3/C6同様に静的配列ヒープ（first-fit+coalescing）を`target/esp32s3_devkitc_gcc/wifi/`に用意する。
- DMA領域：Wi-Fi/BTペリフェラルDMAが利用するバッファのキャッシュコヒーレンシ要件は要調査（C6ではRXバッファ/キャッシュ整合性が疑われ実測で反証された経緯があるが、S3固有のキャッシュ構成は未確認）。

## クロック / 電源

- XTAL発振器→PLL→CPUクロックのツリー構成はESP32-S3のTRMに準拠（**要調査**：具体的なレジスタ名・アドレス）。
- **重要な設計方針（C6の教訓）**：Wi-Fi/BTのPHY/AGC（自動利得制御）等アナログブロックは、ESP-IDF公式のブート〜クロック初期化シーケンス（`bootloader_init()`→`rtc_clk_init()`→ICGマップ→`modem_clock_module_enable`等）に強く依存する。C6移植では、OSAシム自体は正しく実装されていたにもかかわらず、この初期化シーケンスの一部が再現できておらずWi-Fiスキャンが機能しない不具合が未解決のまま残っている（詳細は`product-requirements.md`制約参照）。S3のPhase4設計では、**独自の簡略化したクロック初期化（Direct Boot方式）ではなく、ESP-IDFのブートローダ〜`esp_wifi_init()`までの初期化順序を可能な限り忠実に再現する**方針を最初から採用する。**方針確定（2026-07-15ユーザー、シームS3）**：この「忠実な再現」は手書き再現ではなく、**実ESP-IDF 2nd-stage bootloaderにプラットフォーム初期化を委ね、bootloaderからFMP3自前エントリ（start.S相当）へ渡す**ことで達成する（FreeRTOSは一切リンクしない＝RAM節約、esp_shimのFreeRTOS API→FMP3写像路線は維持）。手書き早期初期化（`flash_cache_init.c`/`esp_wifi_clock_init_pll`/`periph_ctrl.c`のクロック手当て）を実bootloaderへ置換して退役させる。詳細・シーム比較(S1/S2/S3)・spike手順は`非公開作業記録/20260715-app-main-boot/design-analysis.md`。
- Phase1〜3（arch層ブリングアップ）では上記の忠実再現は不要で、UART/tick/コンテキストスイッチが動作する最小限のクロック設定で足りる。Wi-Fi対応が必要になるPhase4で上記方針を適用する。
- 電源ドメイン管理（PMU、C6以降新設の`esp_hal_pmu`サブシステム相当がS3にもあるかは要調査）は現時点でスコープ外。

## 割り込み設計

- ESP32-S3割込みマトリクスを介したペリフェラル割込みと、CPUのレベルベース割込み（level 1〜7）を分離して扱う。C6でCPU割込み線制御（Espressif呼称"PLIC"）とソースルーティング（INTMTX）が別ブロックだった教訓を踏まえ、S3でも両ブロックのベースアドレス・レジスタ配置を個別に確認する（**要調査**）。
- 割込み線の予約方針：C3/C6と同様に、下位の割込み線（例：線1〜15相当）をWi-Fi shim用に予約し、カーネル自身が使うタイマ・コンソール・テスト割込みは別線（例：線16以降）へ配置する。具体的な線番号割り当てはPhase3設計時に確定する。
- **Window Overflow/Underflow例外**はXtensa windowed ABI特有の例外であり、上記のペリフェラル割込みとは別カテゴリ（レジスタウィンドウのスピル/フィルを処理する例外ハンドラ）。ここには2つの異なるレベルがあることに注意する：(1) **汎用のスピル/フィル処理**自体はOS非依存であり、ESP32-S3ではブートROMが自身のVECBASE（リセット時デフォルト`0x40000000`）に既にインストール済みのハンドラを提供する（ROM ELF実測で`_WindowOverflow4/8/12`・`_WindowUnderflow4/8/12`が`_memmap_vecbase_reset`からの標準オフセット（0x0/0x40/0x80/0xC0/0x100/0x140）に存在することを確認済み、2026-07-06）。アプリ側がVECBASEを書き換えない限りこれをそのまま利用でき、`step1`のようなFMP3を経由しない検証プログラムだけでなく、**FMP3自体もarch層ブリングアップの初期段階（tick割込み実装含む）ではVECBASEを書き換えない方針とする**（後述「ペリフェラル/レジスタ」参照：tick割込みはROMのXTOS API経由で登録でき、VECBASE変更が不要なため）。(2) **カーネルのコンテキストスイッチとウィンドウ処理の統合**。当初は「FMP3が自前のVECBASE・自前のWindow例外ハンドラを持つ段階が必要」と想定していたが、**`非公開作業記録/20260706-context-switch/`（2026-07-06）でVECBASE非変更のまま同期ディスパッチを実装・QEMU検証まで完了した**（TOPPERS/ATK2-SC1のXtensaポートで実証済みの方式を移植）。方式：コンテキストスイッチ時に手放すタスクの全ライブウィンドウを**ROM常駐の`xthal_window_spill_nw`（`0x40053d60`）**で自スタックへスピルし、TCBには`{sp, pc}`だけを保存、復帰は`retw`のウィンドウフィル（＝ROM常駐のWindow Overflow/Underflowハンドラが処理）に委ねる。手動レジスタ退避は不要。新規タスク起動は`start_r`トランポリンでPS=UM|WOE|CALLINC1を設定し、`exinf`をa6に置いてタスクへ`jx`（タスクの`entry`がウィンドウを1回転させ第1引数a2に届く）。したがって**汎用スピル/フィル処理のためにVECBASEを自前化する必要はない**（ESP-IDFの`xtensa_vectors.S`の`WindowVectors.text`移植は不要になった）。実装は`arch/xtensa_gcc/common/core_support.S`（dispatch/dispatcher/start_dispatch/exit_and_dispatch/start_r/idle）。

**割込み駆動プリエンプション（`非公開作業記録/20260706-interrupt-preemption/`、2026-07-06完了）**：ROMの`_xtos_l1int_handler`を自前の割込みエントリ`_kernel_l1int_entry`（`core_support.S`）で置き換えることで、割込み復帰時のディスパッチ（プリエンプション）を実現した。**VECBASEは変更せず**（`xtos_exc_handler_table[4]`の差し替えのみ、Windowハンドラは引き続きROM利用）。自前エントリは中断コンテキストをタスクスタック上のフレーム（ROM確保の256Bフレームを再利用）へ退避し、全ウィンドウをスピルして割込みスタックへ切替、擬似call4でEXCM解除・windowed化して`target_hrt_handler_prc1`（signal_time）を実行、復帰時に`p_runtsk≠p_schedtsk`なら遅延ディスパッチ（既存`dispatcher_1`へ接続）、等しければフレーム復元して`rfe`。QEMU上で、サービスコールを呼ばずビジーループするタスクが周期通知の`iwup_tsk`契機で確実にプリエンプトされること、及び割込みハンドラ最深部でのウィンドウオーバフロー処理（OSフレームのスピル/再充填）が正常なことを確認した。

  - **重要な設計上の教訓（割込み時のPS.INTLEVEL復元）**：CPUロックを`rsil`（PS.INTLEVEL）で実現しているため、割込みエントリで中断タスクのPSを退避する処理は**必ず割込みマスク（`rsil`）より前**に行う必要がある。さもないと退避されるPS.INTLEVELがマスク値(15)になり、`rfe`復帰時にタスクが割込み禁止状態のまま再開して、API臨界区間の割込み禁止前提（「APIの入口で割込みを禁止してからglockを取得する」）が壊れ、サイレントな状態破壊を招く。INTENABLEマスク方式の実装（Cadence xtos等）では顕在化しないが、`rsil`方式では必須の注意点。

**残課題（別作業単位）として当初想定した項目 — 現状はいずれも実装完了**：コプロセッサ/FPU save/restore（**eager方式で実装完了**。当初はlazy／CPENABLEを想定したが2026-07-10にlazy不採用・eager採用へ変更。下記参照）、複数割込み源・ネスト対応の汎用ISRフレームワーク、SMP/cross-core interrupt（`chip_ipi.c`で実装完了）。
- コプロセッサ（FPU）は**eager save/restore方式を採用**（**lazy不採用**、2026-07-10ユーザー決定）。FPU使用タスク（`TA_FPU`属性）はコンテキストスイッチ毎に常時保存/復元する。lazyのCPENABLE trap＋所有者追跡はSMPでコア間の所有者移動が絡み複雑になるため、単純でSMP安全なeagerとした。**実装・QEMU+実機検証済み**（`core_support.S` dispatcher_1/2、詳細は`CLAUDE.md`フェーズ3・`docs/status.md`）。
- SMP用cross-core interrupt（IPI）は、割込みマトリクスを介したコア間メールボックス割込みとして実装し、FMP3のマルチプロセッサ共通フレームワークにXtensa版のトリガ/確認コードを追加する形をとる（既存のRISC-V版IPI実装（P4資産）を抽象化レイヤーの参照実装とする）。

## ペリフェラル / レジスタ

- **UART**：コンソール出力用。レジスタ配置は`chip_serial.c/h`相当のファイルに集約する（FMP3 target層の命名規則に従う）。
- **タイマ**：tick割込み用。**Xtensaコア内蔵のCCOMPARE0/CCOUNT特殊レジスタ**（SoCペリフェラルであるSYSTIMERではない）を使う方針で確定（2026-07-06、ESP-IDFの`components/xtensa/include/xtensa_timer.h`・`xtensa_vectors.S`の実装を根拠に確認。旧版の本ドキュメントにあった「SYSTIMER要調査」は誤った推測だったため訂正）。`RSR.CCOUNT`でカウンタ読出し、`WSR.CCOMPARE0`で次回割込み発生カウント値を設定する方式（割込み番号6＝`XCHAL_TIMER0_INTERRUPT`、レベル1）。**2026-07-06に`非公開作業記録/20260706-arch-bringup/`で実際にQEMU上での発火まで確認済み**。VECBASEを書き換えずにハンドラを登録して発火させるには、以下の**2段階の登録が両方必須**であることが実測で判明した（詳細な経路と根拠は`非公開作業記録/20260706-arch-bringup/tasklist.md`「2026-07-06 解決」）：
  1. **割込み番号ごとのハンドラ登録**：ROM提供の`_xtos_set_interrupt_handler(6, handler)`＋`_xtos_ints_on(1<<6)`。これは`xtos_interrupt_table`（RAM `0x3fcee170`）へ格納され、ROMの汎用Level1ディスパッチャ`_xtos_l1int_handler`が参照する。
  2. **Level1割込みディスパッチャ自体の登録**：ROMの`_UserExceptionVector`はEXCCAUSEで`xtos_exc_handler_table`（RAM `0x3fcedf68`）を引いて飛ぶ。Direct Boot直後は`EXCCAUSE_LEVEL1_INTERRUPT`(=4)スロットがNULLのため、ここへ`_xtos_l1int_handler`（ROM `0x40034eb8`）を**直接代入する**（リンカスクリプトでテーブル実体アドレスを結合しCで書き込む）。ROMの`_xtos_set_exception_handler()`は使えない——このAPIは該当スロットへ常に`xtos_c_wrapper_handler`（Cの例外ハンドラ用ラッパ）を書き込む2段間接方式で、vectorから直接呼ばれる前提の生ディスパッチャとは呼出し規約が合わないため。
  - なお**QEMUのCCOMPAREモデルはCPUロック中(PS.INTLEVEL=15)に発生した一致をラッチしない**（実機Xtensaはレベル保持）。`sta_ker`はロック中にCCOMPARE0を武装するため、初回タイムイベントを即時（位相0＝過去）にすると取りこぼす。初回イベントを将来に置けば`unlock_cpu`後に一致が発生し確実に配送される。
  - Wi-Fi blob側が別途SYSTIMERに依存するかはPhase4で別途確認する。
- **割込みマトリクス**：上記「割り込み設計」参照。
- **Wi-Fi/BTバイナリblobとのインタフェース**：`wifi_osi_funcs_t`（約120エントリの関数テーブル）経由。blobは動的なタスク/キュー/セマフォ/ミューテックス/タイマ/mallocを期待するが、ASP3は静的オブジェクト生成が前提のため、C3/C6で確立した「静的プールで動的割当てを模倣するシム層」をXtensa/S3向けに移植する。マッピングは以下の通り（C3/C6の`esp_shim.c`設計を踏襲、チップ固有部分のみ差し替え）：

  | osi要求 | ASP3での実現方法 |
  |---|---|
  | malloc（normal/internal/DMA/wifi の4種） | 静的配列によるfirst-fit+coalescingヒープ1本 |
  | semaphore（binary/counting、タイムアウト付き） | `CRE_SEM`×N プール、タイムアウトは`twai_sem` |
  | mutex（plain/recursive） | `CRE_MTX`×M プール、再帰はシム側でowner+countを追跡 |
  | queue（任意サイズ、タイムアウト、ISR送信） | シム実装のリングバッファ＋セマフォ2本（free/data）。ASP3標準dtqはintptr限定のため不採用 |
  | event group | シム独自実装（`CRE_FLG`プールまたは独自構造） |
  | task create/delete/delay | `CRE_TSK`×K プール、優先度はFreeRTOS（大＝高）→ASP3（小＝高）で反転変換 |
  | timer（ets_timer arm/disarm） | 専用シムタイマタスク＋ソート済みリスト（コールバックはタスクコンテキストで実行） |
  | interrupts（set_isr/ints_on/off） | Wi-Fi用割込み線を事前ルーティングし、共通ディスパッチャを`DEF_INH`で登録、シムが関数ポインタテーブルとして公開 |
  | critical section | `loc_cpu`/`unl_cpu`＋シム側ネストカウンタ |
  | random/time | HW RNGレジスタ／システムタイマ |

  チップ固有で必ず差し替えが必要になる箇所（C3→C6移行時の実績）：割込みルーティングのベースアドレス、HW RNGレジスタアドレス、eFuse MACレジスタアドレス。S3移行時も同様の差分洗い出しが必要（**要調査**）。

## ブート / 実行モード

- Phase1（QEMU）〜Phase2（実機）：Direct Boot相当の最小ブートフロー（リセットベクタ→arch初期化→カーネル初期化→タスクディスパッチ開始）で足りる。C3/C6のWi-Fi統合はDirect Bootに起因する初期化順序バグ（HW RNGレジスタ誤り、PSA Crypto未初期化等）を経験しており、S3でも同種の問題が起きうる前提でPhase2から作り込む。
- Phase4（Wi-Fi）：上記「クロック/電源」の方針のとおり、ESP-IDF公式のブートローダ〜`esp_wifi_init()`シーケンスを可能な限り忠実に再現する方針に切り替える。**「Direct Bootのままで済ませるか、ESP-IDF標準second-stage bootloaderを経由するか」は確定済み（2026-07-15ユーザー、シームS3）＝実ESP-IDF 2nd-stage bootloaderを経由し、bootloaderからFMP3自前エントリへ直接ジャンプする**（`cpu_start`のFreeRTOS依存末尾は通さない）。現行Direct Boot（モデルA、v6.1 known-good）はparity到達までフォールバックとして温存。詳細は`非公開作業記録/20260715-app-main-boot/design-analysis.md`。
- 実行モード／特権レベル：Windowed ABI前提のプロセッサ状態（Call0 ABI不採用）。Xtensaには特権レベルの概念としてPS.EXCM/PS.INTLEVEL等の例外・割込み無効化状態があり、カーネル内クリティカルセクションと割込みハンドラの状態遷移を明確に設計する。**arch層ブリングアップ（2026-07-06）で確定したマッピング**：CPUロック（全割込み禁止）は`PS.INTLEVEL`で表現する——`lock_cpu()`は`rsil %0, 15`（INTLEVELを15に）、`unlock_cpu()`は`rsil %0, 0`（INTLEVELを0に。**`wsr.ps 0`でPS全体をクリアするとPS.WOE(bit18)まで落ちWindowed ABIのレジスタウィンドウが壊れるため不可**）、`sense_lock()`は`(PS & 0xF) != 0`で判定。非タスクコンテキスト判定（`sense_context()`）はXtensaにハードウェア機構が無いため割込みネストカウンタ（ソフトウェア変数、`i_begin_int`/`i_end_int`で増減）で代替する。tickハンドラはROMのXTOSディスパッチャ経由でPS.INTLEVEL=0（＝ロック解除状態）で呼ばれることを実測確認済み。
- 状態遷移（概略）：リセット→ベクタテーブル初期化→（Window Overflow/Underflow例外ハンドラ登録含む）例外/割込みハンドラ登録→tick開始→カーネル起動→初期タスク生成→ディスパッチ開始→（Phase2以降）他コア起動→cross-core interrupt有効化→（Phase4）Wi-Fi初期化シーケンス。
