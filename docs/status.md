# 実装状況・進捗（ESP32-S3 FMP3移植）

最終更新: 2026-07-09（スキャン＋STA接続＋lwIP疎通、WiFi安定性2大killer解決）。別PC・実機での開発再開時の現在地。環境構築は
`docs/environment-setup.md`、実機手順は `非公開作業記録/20260706-smp/realhw_prep_notes.md`。

> ## 2026-07-22 追記：M5Stack 対応（本ファイルに記載が無かった）
>
> 本ファイルは M5 対応に一切触れていなかったので、現在地だけ先に書く（本文の全面更新は範囲外）。
>
> - **段階1（M5GFX）・段階2（M5Unified 統合）とも完了し、2026-07-22 に `main` へマージ済み**
>   （merge commit `e1edeed`）。
> - **M5Stack CoreS3 実機**で確認済み：ボード検出（`getBoard()=0x0a`）・PMIC(AXP2101)・
>   IMU(BMI270 @0x69)・LCD 描画・静電タッチ(FT6336U)。
> - 内蔵 I2C バスを全域掃引し、**公式仕様の 9 デバイスが過不足なく検出**されることを実測
>   （0x21 GC0308 / 0x23 LTR-553ALS / 0x34 AXP2101 / 0x36 AW88298 / 0x38 FT6336U /
>   0x40 ES7210 / 0x51 BM8563 / 0x58 AW9523B / 0x69 BMI270）。
>   BMM150(地磁気) は **BMI270 の Sensor Hub aux 配下**でメインバスには現れない（正常）。
> - **submodule は `m5/M5GFX`(0.2.25) と `m5/M5Unified`(0.2.18) を無改変**で使用。
>   吸収は `m5/` 配下のスタブ/compat 側。preset は `seam-s3-m5`（golden 5 構成には含まない）。
> - **未着手**: audio（Speaker/Mic_Class は現在ビルドから除外）。真の前提は
>   `ulTaskNotifyTake`/`xTaskNotifyGive` の実装で、compat に宣言が無い（＝fail-closed）。
> - 経緯・AC・実測ログは `非公開作業記録/20260721-m5-stage2/`（S1〜S7）と
>   `非公開作業記録/20260722-m5-i2c-sweep/`。
>
> 2026-08-02追記：M5対応は無印ESP32（classic ESP32/LX6、M5Stack Core Basic）を
> 第2ターゲットとして拡張し、requirements.md §4.1のAC-7〜AC-10（classicビルド/
> リンク・M5.begin()＋描画・I2Cユニット実読・非回帰）を全て実機達成してクローズした
> （`非公開作業記録/20260710-m5-arduino-idf-mode/`のM0C/M2C/M3C。センサはBH1750が
> 個体故障のためUnit ENV III(SHT30温湿度)で代替）。さらにLX6でM5とWi-Fiを
> 同一バイナリへ合成する構成（`seam-lx6-m5-wifi`preset）を新設し、実機でSTA接続・
> DHCP取得・クライアントテスト完走まで到達した（同steering §10.5〜§10.9）。
> 当初「開発は別リポジトリ（`~/TOPPERS/fmp3_m5`）で行う」という前提だったが、
> 実際には一度も別リポジトリは作られず、全て本リポジトリの`m5/`配下で実装された
> （同steering design.md冒頭の訂正追記参照）。

> 2026-07-17追記(F-10)：本ファイルのヘッダ日付は2026-07-09のまま更新されておらず、
> その後のseam標準化・ESP-IDF供給移行（`esp-idf` submodule v5.5.4、Direct Boot
> deprecated化）・hwcrypto統合等を反映していない。最新の状態は
> `CLAUDE.md`（起動方式・フェーズ4節）、`非公開作業記録/20260716-esp-idf-only-milestone-summary.md`、
> `非公開作業記録/20260716-migration-defect-review/findings.md` を参照のこと。本ファイル
> 自体の全面更新は本注記の範囲外（低優先・整備事項として起票のみ）。
>
> 2026-07-20追記：以降の本文に出てくる `arch/xtensa_gcc/…`・`target/…`・`../fmp3_trunk`・
> `configure.rb`・`scripts/run_tests.sh`・`setup_fmp3_links.sh` は**執筆当時（2026-07-09/10）の
> 記録**であり、現在は (1) arch/target が `fmp3/arch/…`・`fmp3/target/…` へ移動、(2) FMP3 本体は
> submodule `fmp3/fmp3_core`、(3) classic フロー全廃で **CMake（`cmake --preset <NAME>`）が
> 唯一のビルド系**、テストは `scripts/run_tests_cmake.sh`（QEMU）／
> `scripts/run_tests_seam_realhw_cmake_s3_4a58.sh`（実機）に置き換わっている。また (4) 以下に出てくる
> `step1/*`・`winexc/` は整理済み＝サンプル(`smp_sample`/`preempt_sample`/`ctxsw_sample`/`fpu_mix`/
> `hello_xtensa`)と `l3int` は `app/` へ集約、bring-up プローブと `winexc/` は削除
> （`archive/trb-classic-cfg` で復元可）。現在の手順は
> `docs/repository-structure.md`・`CLAUDE.md` を正とする。以下の歴史的記述はそのまま残す。
>
> 2026-08-01追記：上記の `app/` は依存関係を確認した上でさらに分割し、repo-root `app/` は
> 廃止した——`smp_sample`/`preempt_sample`/`ctxsw_sample`/`fpu_mix`/`l3int` は
> `fmp3/app/`（チップ非依存のカーネル/arch検証）、`hello_xtensa` は `esp/app/`（唯一の標準
> ESP-IDFアプリ）、`m5_btn_led_buzzer` は `m5/app/`（M5ボード固有）へ移動。詳細
> `docs/repository-structure.md`。

## Phase 1（QEMUでのarch層ブリングアップ）: ほぼ完了

Xtensa arch層（`arch/xtensa_gcc/`）とESP32-S3ターゲット層
（`target/esp32s3_devkitc_gcc/`）を新規構築し、QEMU（`esp32s3`マシン, `PRC_NUM=2`）で
検証済み。

| 項目 | 状態 | 実装/検証の場所 |
|---|---|---|
| ツールチェーン・QEMU・esptool導入 | ✅ | `docs/environment-setup.md` |
| vector table / UART出力 | ✅ | `非公開作業記録/20260706-arch-bringup/` |
| tick割込み（CCOMPARE0, per-core） | ✅ | `target_timer.c` |
| コンテキストスイッチ（Window Overflow/Underflow含む） | ✅ | `非公開作業記録/20260706-context-switch/`, `core_support.S` |
| 割込み駆動プリエンプション | ✅ | `非公開作業記録/20260706-interrupt-preemption/` |
| WiFiスタックのデュアルコア動作(PRC_NUM=2) | ✅ 追記26 |
| BLE bring-up(bt_smoke: controller enable完走＋VHCIループバック＝Phase BT-1達成) | ✅ 追記56 |
| BLE NimBLEホスト統合(ble_hs_smoke: `ble_hs` sync到達＝Phase BT-2達成) | ✅ 追記57 |
| BLE connectable advertising(ble_hs_smoke: `ble_gap_adv_start`実装＝Phase BT-3) | ✅ **完了**（`esp_intr_alloc`がsource8/5を同一CPU線1に畳みhandler上書きしていたtarget側routingバグと確定。source別CPU線割当で修正、コミット`5e6d4b3`。実機で線1(src8)≈31/s・線2(src5)≈160/sへ低下しstorm消滅、ホストBLEスキャンで`ASP3-S3-BLE`実検出(RSSI-26dBm)、BT-1/BT-2/Wi-Fi非回帰確認済み。詳細`非公開作業記録/20260709-ble-adv-storm-source/steering.md`） |
| BLE 暗号化再接続(bond再利用)のMIC failure(Phase BT-5残バグ) | 🟠 **既知の制限としてクローズ（最終: 2026-08-11 ユーザー決定。正本は台帳 LM-D-3 行）**——所在は**コントローラ blob 内部の180ms 窓**（LTK-Reply 受理後、ホストが HCI を 1 本も出さず ACL も届かない区間）まで確定し、**FMP3 側に手を入れる余地は設定値・初期化順序・純正に無い呼出しの全方向で潰し切った**。再開条件は BLE スニファでの LL 観測。以下は 2026-07-10／07-17 時点の記述で、**経緯として残す**（07-10 の「無線キャプチャが必要」は 07-17 に一度否定され、08-11 に別経路で再び妥当になった）。旧記述: **既知の制限事項としてクローズ**（判定表の全分岐=修正A(AddRL未実行)/B(Privacy Mode)/C(store keying誤り)を実機で否定。再接続時、identityへ正しく解決されたpeerに対し保存LTKと完全一致する鍵を返却しているにもかかわらずreason=0x3D(MIC Failure)で即切断。**central=Android/BlueZでは再接続を含め完全動作、central=iOS/iPadOSの場合のみ100%失敗**（AddRL・SetPrivMode・IRK配布・identity解決・LTK照合は全プラットフォームで同一コードパス・成功コードを通るため、S3側ホスト/コントローラ一般の欠陥ではなくiOS/iPadOS BLEスタックとコントローラBlobの無線プロトコルレベルでの相性問題と判断）。これ以上の追及にはBLEスニファでの無線キャプチャが必要で現有ツール(VHCI-DIAGはHCIレベルまで)の範囲外のため、優先度を下げてクローズ（コーディネータ判断）。回避策：central側で再接続毎に明示的な再ペアリングを行えば回避できる可能性が高い（未検証）。詳細・回避策・再開手順`非公開作業記録/20260710-ble-bt5-security-notify/steering.md`§9）。**2026-07-17 訂正（上の判断は一部が実測で覆された。上の記述は当時の判断過程として残す）**：同じS3実機(`xx:xx:xx:xx:4a:58`)・**同じcontroller blob**・同じESP-IDF v5.5.4供給・同じiPhoneで、**OSだけをFreeRTOSに替えた**ESP-IDF純正`bleprph`（SMP設定はFMP3と完全一致：`NO_IO`/`bonding=1`/`mitm=0`/`sc=1`/`key_dist=ENC|ID`）を実行したところ、**`reason=0x3D`は0件で暗号化再接続が成功**した。⇒ **「blob単独の相性問題」説は否定された**（同じblobでESP-IDFは成功する）。**「FMP3単独の欠陥」でもない**（同じ`ble_hs_smoke.c`でLX6は成功する）。⇒ 真因は「**FMP3のLX7対応（OSAシム／NimBLE porting／割込み）× blob の相互作用**」に絞られた（**まだ確定していない**。最有力候補は「アラームハンドラが`INTENABLE=0`のまま走る」実測との関連だが**その経路は一度も検証されていない**＝推測）。**上の「BLEスニファでの無線キャプチャが必要」という前提は不要になった**——次の一手は**OS層の差分調査**である。上の「確定した非原因」（AddRL・RPA解決・LTK照合・Privacy Mode）と「iOS固有」という範囲限定は**変わらず有効**。訂正の要点：問題の帰属は「iOS × blob」ではなく「**iOS × (FMP3のLX7対応 × blob)**」であり、**FMP3側に手を入れる余地がある（＝修正可能かもしれない）**点が決定的に違う。詳細`非公開作業記録/20260710-ble-bt5-security-notify/steering.md`§9.2、`非公開作業記録/20260717-ble-phone-central-s3-lx6-matrix/` |
| BLE 接続確立・維持(Phase BT-4) | ✅ **完了（2026-07-12、実Androidスマホ接続で実測確認）**（接続確立自体は成功=VHCIで`Status=0x00`直接確認。真の問題はコンマ秒〜1秒未満で切断=reason 0x08/0x3E、central非依存でS3側の問題。rc=3永久沈黙バグは修正済`bt_nimble_config.h`。**ble_xipのPOWERONブートクラッシュはZOL早期サニタイズ修正(`start.S`)で解消を実機確認済み**（2回の独立したPOWERONリセットでhardware_init_hook以降も生存しadvertising到達、`esp/boot/verify_ble_xip_zol_fix.sh`）。**タスク優先度一律問題(`esp_shim_task_create`のfreertos_prio無視)も修正**（BTコントローラ級タスクのみ高優先度スロットへ静的マッピング、`TOPPERS_BT_HOST_NIMBLE`限定でWiFi/BT-1は非退行。実機でadvertising安定継続を確認、`esp/boot/verify_ble_xip_priority_fix.sh`）。**CPUクロックが意図した80MHz PLLからXTAL/2(≈20MHz)へ稼働中に低下したまま復帰しない不具合をJTAG非破壊計測で確定**（`target_hrt_get_current()`のTCYC_PER_HRT=80前提と4倍の食い違い＝HRTが実時間の約1/4速度でしか進まない）。`ble_hs_smoke.c`で`esp_wifi_clock_init_pll()`をcontroller_enable直後＋観測ループ内で周期的に再アサートする暫定修正を実装し，実機で起動後60秒以上80MHz±数%を維持することを確認（`esp/boot/measure_cpu_clock_jtag.sh`）。根本の低下トリガ（vendored PHY/BTブロブ内部の周期較正と推定）は未特定。副次的に`npl_freertos_eventq_put`のBLE_LL_ASSERT失敗（`esp_shim_queue_send`がportMAX_DELAY契約に反し非ブロッキングでスロット枯渇時に即失敗）も発見・原因特定したが，最初のtimeoutより後発のため修正は見送り。詳細`非公開作業記録/20260709-ble-bt4-connection/steering.md`§5.4/§6/§7/§8）。**BT-5作業中にE_CTX保留リング修正＋GATTサーバ未コンパイルバグ修正（`CONFIG_BT_NIMBLE_GATT_SERVER`未定義でble_gatts.c等が空コンパイルされATT要求に無応答→30秒でBlueZ側タイムアウト切断）を実施し、ホストBTアダプタ(AX210)による10分保持試験で切断ゼロを確認済み**（`非公開作業記録/20260710-ble-bt5-security-notify/steering.md`§13.4/§13.5/§6）。ただしこの時点ではホストBTアダプタでの確認にとどまり、実スマートフォンでの検証は残っていた。**実機BT実行時クラッシュ（advertising消失・UART無音）の緊急調査**：疑われた「Level-3割込みエントリのLCOUNT暴走ガード欠落」は一次資料で否定（`_kernel_l3int_entry`はコミット8655280時点でL1と同一のガードを実装済み、診断カウンタ記録のみ後付け）。実機JTAGでLCOUNTガードがBT稼働中も頻繁に発動し正常にクランプしていること（無接続advertising単体で90秒に27回、val=0xFFFFFFFFで既知パターンと一致）を確認したが、報告された「advertising消失・UART無音」そのものはセッション内で再現できなかった（ホストBTアダプタでのcentral代替はGATT無しペリフェラルへの接続維持がBlueZ側制約で不安定、実スマホの挙動を完全には代替できず）。実運用ハードニングとして`esp_wifi_clock_init_pll()`のクロック源切替えレジスタ書換えをcritical sectionで保護（同関数がコミット5f680e4でBT割込み稼働中に周期実行されるようになったのに無防備だった穴）。QEMU回帰PASS=41/FAIL=0非退行、実機`verify_ble_xip_priority_fix.sh`でadvertising安定継続確認。詳細`非公開作業記録/20260709-ble-bt4-connection/steering.md`§9）。**フォローアップ（2026-07-10）**：直後のセッションが記録した「CPU0 SPが0/0xFFFFFEF0へ破壊される」クラッシュ（`crash-evidence/crash-20260710-0300.md`、3/3再現と記録）を、記録時とバイト単位で同一のコードで14回試行（UART連続監視9回＋JTAG単発確認5回）したが一度も再現せず。「LBEG/LEND完全一致」はROM memcpyのZOLレジスタ残留値（次にloop命令が実行されるまで保持される仕様）で健全時にも観測されること、`jtag_read_lcount_guard.sh`のcpu1 resume失敗も健全稼働中に10/10回起きる無害な既知現象であることを対照実験で確認し、crash-evidenceのシグネチャの一部がJTAG観測アーティファクトだった可能性が高いと判明。根本原因は未確定のまま（確度の低い修正は見送り）。詳細`非公開作業記録/20260709-ble-bt4-connection/steering.md`§9.7、`esp/debug/JTAG_DEBUG.md`追記61）。**実Androidスマホでの最終確認（2026-07-12）＝完了**：残っていた「実スマホでの接続維持テスト」を実施。DevKitC-1(S3-B, MAC `xx:xx:xx:xx:35:f0`)へ`EXTRA_OFLAGS="-DBLE_SMOKE_OBS_SEC=600"`でビルドした`ble_hs_smoke`（GATTサーバ・`ASP3-S3-BLE`サービス込み、既定設定のまま）を書込み、Android実機のBLEスキャナアプリ(nRF Connect系)から接続。UART0コンソールをt=107s〜318s（約3.5分、211秒間）連続監視した結果，**`conn=1 disc=0`が一度も変化せず，`DISCONNECT`イベントも一件も発生しなかった**（`gapev=11`のまま推移＝接続確立後の新規GAPイベント無し＝安定）。BT-4の元々の症状（central非依存のコンマ秒〜1秒未満切断）は実スマホでも再現せず。**Phase BT-4（接続確立・維持）はこれで解決確認・クローズ**とする。 |
| SMP（デュアルコア・per-core tick・ジャイアントロック） | ✅ | `非公開作業記録/20260706-smp/` |
| クロスコアIPI（FROM_CPU→INT13） | ✅ | `chip_ipi.c` |
| **CPU例外ディスパッチ（DEF_EXC）** | ✅ | `core_support.S`(`core_exc_entry`), `core_kernel_impl.c` |
| **割込み管理（CFG_INT/CRE_ISR, dis/ena/clr/ras/prb_int）** | ✅ | `core_kernel_impl.{c,h}`, `target_timer.c` |
| **対話的シリアルドライバ（SIO, UART0 割込み駆動 TX/RX）** | ✅ | `chip_serial.{c,cfg}`, `target_serial.h`（sample1で検証） |
| レジスタウィンドウ例外（カーネル内発生）検証 | ✅ | `winexc/`（下記） |
| コプロセッサ（FPU）eager save/restore（TA_FPU属性、lazy不採用） | ✅ | `core_support.S`(dispatcher_1/2)、`step1/fpu_mix/`でQEMU+実機PASS（2026-07-10） |
| タスクマイグレーション（dispatch_and_migrate/exit_and_migrate） | ✅ | `core_support.S`。QEMU+実機でmtrans3/4/5・mtskman2・mstress1完走（2026-07-10）。副産物で既存SMPバグ2件（dispatcher窓正規化欠落、t_set_ipmのunlock_cpu直呼びデッドロック）も修正。実機mtrans2のみタイマイベント喪失系の既存別バグでINCOMPLETE（要別調査）。2026-07-17追記：この「タイマイベント喪失系」という2026-07-10時点の仮説、および同じ症状に対し2026-07-16に立てられた「exit_and_migrate内（core_support.S）」という局所化は、いずれもJTAG実測（`非公開作業記録/20260716-mtrans2/evidence-11/-12`、コミット`69ae107`）により誤りと判明。真因はROM `rand()`の`syscall_table_ptr` NULL参照（マイグレーション・core_support.Sとは無関係）。詳細`非公開作業記録/20260716-handoff/HANDOFF-PROMPT.md`§2 |

## FMP3機能テスト結果（QEMU, 現在は `scripts/run_tests_cmake.sh`。`./scripts/run_tests.sh` は classic 全廃で**削除済み**）

**件数はこの文書に書かない。生成物である**（2026-08-07・Q2 条件4）:

```bash
bash scripts/test_list.sh | wc -l     # 件数（正本）
bash scripts/test_list.sh             # 対象名を 1 行 1 件
```

`scripts/test_list.sh` が対象一覧の**唯一の定義**であり、実際に走らせる
`scripts/run_tests_cmake.sh` も**同じ定義を読む**。⇒「走る集合」と
「数える集合」が構造的にずれない。

なぜ生成物にしたか: **宣言は腐った実績がある**。2026-08-04 の T-6 統一（53 件）は
当時正しかったが、1 日後に pin 更新が `fmp3_core/test/` へ 8 本を持ち込み、
翌日にはこの文書・`CLAUDE.md`・`README.md` の 3 箇所が再び三様に乖離した。
「この数字を信じず自分で数え直せ」と書いて逃げるのは**生成物ではない**。
（`perf*` / `simt*` は `test_*.c` という名前ではないので、そもそも対象の集合に入っていない
——「perf*/simt* を除く」という書き方は**除外条件として無意味**である。）
classicフローとの比較対象・実機ランナーは`test_dlynse`除外のみが効く集合（60件、classic側は
2026-07-20全廃済みなので比較対象という文脈自体すでに過去のもの）。
本更新は**ファイル数の数え直しのみ**であり、61件それぞれのPASS/FAIL/INCOMPLETE等の
個別結果は再検証していない（下記の内訳表は2026-08-04以前の実測に基づく。全件再実行は
別タスクとして扱うこと）。

旧記述（数値は下記のとおり 2026-07-22 時点で、対象も 51 件だった）:
`../fmp3_trunk/test` 配下（実機専用 test_dlynse を除く）:

**PASS=43 / DONE=6 / FAIL=0 / SKIP=1 / BUILD_ERROR=0 / INCOMPLETE=1**（2026-07-22 実測。`scripts/run_tests_cmake.sh`。最新の記録された基準＝`非公開作業記録/20260720-fmp3-core-migration-followup/A1-progress.md:181` と数値まで完全一致。残る INCOMPLETE は `test_spin1` のみ）〔以下は旧記述: **PASS=42 / INCOMPLETE=2**（2026-07-10、マイグレーション実装後の新基準。従来PASS=40/FAIL=0/BUILD_ERROR=2/INCOMPLETE=8。DONE=チェックポイント無しテストの完走。残INCOMPLETE=spin1/spinlock1のみ）〕

> **[注記 2026-07-17] 適用範囲の限界**：このQEMU回帰基準は`esp/ld/`配下のROM libc/newlib
> リンカスクリプト（`esp32s3.rom.newlib.ld`等）を一切張らないビルド構成で走るため、
> **ROM関数経路（rand()等）のバグを構造的に検出できない**。実際に`test_mtrans2`の
> 実機決定論的クラッシュ（ROM `rand()`→`syscall_table_ptr` NULL参照）はこの基準が
> PASS/DONEのまま検出できず、実機JTAGでのみ発見された。詳細・一次証跡：
> `非公開作業記録/20260717-qemu-rom-path-blind-spot/README.md`。

- PASS 40件: タスク/セマフォ/ミューテックス/データキュー/イベントフラグ/メールボックス/
  アラーム/周期ハンドラ/優先度/サスペンド/システム管理/CPU例外(cpuexc1〜9)/
  割込み管理(int1) 等、カーネルオブジェクト系と例外・割込み系の基本機能。
- SKIP 1件: `test_cpuexc10`（`TMIN_INTPRI-1`のIPMはXtensaの2値IPMモデルで範囲外。
  テスト自身が`chg_ipm`のE_PARを見て`ext_ker()`する設計上の対象外。失敗ではない）。
- 注意: フルスイート実行時、稀に`test_raster1`等が負荷下のキャプチャ超過で
  INCOMPLETEになることがある（単体再実行ではPASS）。機能退行ではなく採取タイムアウト。

## 対話的シリアルドライバ（SIO）: `chip_serial_sio.c` / sample1

sample1（`../fmp3_trunk/sample/sample1.c`）が使う対話コンソール用にUART0の割込み駆動
SIOドライバを実装（`sio_opn_por`/`sio_snd_chr`/`sio_rcv_chr`/`sio_ena_cbr`/`sio_isr`等、
RP2350版chip_serial.cのSIO枠組みを踏襲）。UART0のレベル割込みを**割込みマトリクス**で
CPU割込みINT5（EXTERN_LEVEL・レベル1）へ配線し、本ポートの**CFG_INT/CRE_ISR機構**で
`sio_isr`をディスパッチする（`chip_serial.cfg`）。低レベルsyslog出力`target_fput_log`は
従来どおりポーリング送信で、SIOオープン前から使える。

- 送信(TX): `serial_wri_dat`→`sio_snd_chr`（TX FIFO）＋TXFIFO_EMPTY割込みで`sio_irdy_snd`。
- 受信(RX): RXFIFO_FULL/TOUT割込み→`sio_isr`→`sio_irdy_rcv`→`sio_rcv_chr`（RX FIFO）。
- 検証(QEMU): sample1をPRC_NUM=1でビルドし、TCPシリアルで接続。タスクループ出力(TX)を
  確認し、's'コマンド送信で対象タスクがslp_tskし表示が切り替わることを確認（RX＝対話が動作）。
  ビルド: `-a ../fmp3_trunk/sample -A sample1 -S "syslog.o banner.o serial.o serial_cfg.o chip_serial_sio.o logtask.o"`。
- **[改変] 2026-07-07**: SIOドライバ本体（`sio_isr`等）は`chip_serial.c`から
  `chip_serial_sio.c`へ分離した。`chip_serial.c`（`target_fput_log`のみ）は
  Makefile.chipが全ビルドへ無条件でリンクするため、`sio_isr`がsyssvc/serial.cの
  `sio_irdy_rcv/snd`を参照する実装のままだと、serial.cfgをINCLUDEしない通常の
  FMP3機能テスト（`scripts/run_tests.sh`）がリンクエラーになる回帰があった
  （TTSP3移植でserial.cfg必須のcheck_library/timerをビルドした際に発覚）。
  対話コンソールを使うビルドは`-S chip_serial_sio.o`を追加で指定する。
- 注意: sample1をPRC_NUM=2でビルドする場合、sample1本体の割込みデモが各コア用の
  INTNO2〜4（`target_test.h`）を要求する（シリアルドライバ本体とは独立。UART割込みは
  コア0のINT5のみ）。ボーレート初期化は未実装（QEMU/ROM既定を使用。実機で要検証）。
- **[改変] 2026-07-10: USB-Serial-JTAG（USJ）コンソールのビルド時切替を追加**
  （`-o "-DTOPPERS_S3_CONSOLE_USJ"`。1ポートしか無い実機、M5Stack系ボード向け）。
  `chip_serial.c`/`chip_serial_sio.c`/`target_serial.h`を`#ifdef`分岐（未定義時は
  現行UART0パスと機械語レベルで完全一致、`.text`/`.rodata`を逆アセンブル比較して
  確認済み）。USJの割込みはINT17（EXTERN_LEVEL・レベル1、Wi-Fi blob動的選択範囲
  1〜15外・BT用INT23/27とも別）へ配線。QEMUのUSB_SERIAL_JTAGは読み出し常時0の
  スタブのため、USJコンソールとQEMU同時指定はビルド時`#error`で弾く。
  QEMU回帰（PASS=42/FAIL=0維持）・実機DevKitC-1（TX/RX/ドロップ耐性/リセット跨ぎ
  ログ欠落=788バイト・22行が5/5回再現）・実機M5Stamp-S3A（単一ポートでの
  banner/syslog表示）は確認済み。
  **解決（2026-07-12、実機根本原因確定＋修正）**：`TOPPERS_S3_CONSOLE_USJ`
  定義＋BT/WiFi blobリンク（`ble_hs_smoke`）の組合せで、BTコントローラ
  タスク生成前の早期（`Processor 2 start.`〜RTC_XTAL警告直後）にシステムが
  停止していた問題。中間ビルド実験（`TOPPERS_S3_USJ_CONSOLE_TO_UART0`、
  USJコードはリンクするがコンソールはUART0のまま）で実機再現に成功し、
  **H1（USJコード自体の存在によるコードサイズ/配置変化がレイアウト依存
  脆弱性を誘発）を確定**（USJの実行時挙動・割込み・クロックは無関係）。
  さらにopenocd+gdbでのライブ捕捉（実機停止点解析）により、**根本原因を
  Window Overflow例外時のスピル先アドレス破損と特定**：
  - EXCCAUSE=29（StoreProhibited）、EXCVADDR=0x60、ROM `memcpy`のZOL
    ループ内（LBEG=0x40056f5c/LEND=0x40056f72）での窓スピル中に発火。
  - `arch/xtensa_gcc/common/start.S`の`_start`は最外フレームの退避領域
    `[a1-12]`を自己参照初期化済み（2026-07-09/10のZOL調査で確定・修正済み、
    steering.md §5.4/§6）だが、**新規タスク起動時の最外フレーム
    （`activate_context`が設定する`tskctxb.sp`＝タスクスタック末尾。
    `start_r`はentry無しでタスク本体へjxする）には同じ初期化が欠けていた**。
    USJコード有無によるコールスタック深さのわずかな変化が、BTコントローラ
    タスクの呼出し深さをWindow Overflow発生の閾値の境界へ押し出したために
    顕在化した（USJ側のクロック/割込み/レジスタ操作は無関係）。
  - 修正：`arch/xtensa_gcc/common/core_kernel_impl.h`の`activate_context`
    マクロに、`_start.S`と同じ自己参照初期化（`[stk_bottom-12] =
    stk_bottom`）を追加。全タスク・全ビルドに影響する共通修正（USJ限定では
    ない）。
  - 検証：QEMU回帰`scripts/run_tests.sh`はPASS=42/FAIL=0を維持。実機
    DevKitC-1（2枚目、MAC xx:xx:xx:xx:35:f0）で修正後の
    `-DTOPPERS_S3_CONSOLE_USJ`単体ビルド（USJコンソール実体）が
    `esp_bt_controller_init`〜`esp_bt_controller_enable`〜advertising
    active（`adv_active=1`）まで到達し、t=64〜70sまで継続動作することを
    USJポートでのライブキャプチャで確認（従来は`Processor 2 start.`直後
    592バイトで完全停止・2回リセットで再現していたのが解消）。
    前回セッション末尾でボードがUSBから応答しなくなり、既定UART0ビルドの
    最終復元確認・sample1非回帰確認は未完了のまま持ち越しとなっていたが、
    物理電源断後の再接続を経て後続セッションで完了した（下記）。
  - 副次的にTX経路での低頻度単一文字欠落も発見（未修正、コンソール用途としては
    実用上大きな支障無し）。
  - **[2026-07-12続き] 未完了項目の完了**：(1)既定UART0ビルド
    （`ble_hs_smoke`）で最終復元・advertising安定を再確認（PASS、t=19s）。
    (2)sample1（USJ単体、BT/WiFi blob非リンク）の非回帰確認：TX（banner〜
    タスクループ、既知の単一文字欠落は同様に再現するが新規の悪化なし）・
    RX（`"1s"`送信→タスク選択メニュー再表示を確認、INT17経由のISR正常）
    とも問題無し。(3)USJ起動ログ採取は、native USBポートでの書込み・
    リセット・コンソール兼用という構成上、再列挙前のROM/カーネルbanner
    最初期部分の欠落は物理的に不可避（既知の限界として確定）と判明したが、
    banner通過後の安定部分はクリーンに採取できた。セッション終了時点で
    ボードは既定UART0ビルド・advertising動作確認済みの状態。詳細は
    `design-usj-console.md`§9.8。
  詳細設計・検証結果は`非公開作業記録/20260710-m5-arduino-idf-mode/design-usj-console.md`
  §9（§9.7に本修正の記録、§9.8に未完了項目の完了記録を追記）。
  **本来のユースケース実地確認完了（2026-07-12続き）**：単一USBポート機
  M5Stamp-S3A（`xx:xx:xx:xx:89:e0`、外付けUARTブリッジ無し）上で、
  USJコンソール経由の`wifi_sta`（`-DTOPPERS_S3_CONSOLE_USJ`）ビルドで
  WiFi STA接続〜DHCP取得（`wifi_sta: CONNECTED`→`net: DHCP bound
  ip=192.168.1.67`→`wifi_sta: GOT IP`→ping gateway安定ループ）を、
  同じくUSJコンソール経由の`ble_hs_smoke`（同マクロ）ビルドでBLE
  advertising開始（`advertising started as 'ASP3-S3-BLE'`、
  `adv_active=1`を45秒間維持・クラッシュ無し）を、それぞれ最初から
  最後までUSJコンソール単体で目視確認した。BLE側はキャプチャが
  `esp_bt_controller_init`時点から採取できており、修正前ハング地点
  （`Processor 2 start.`直後592バイト）を明確に超過していることを
  実地証明。ホスト側`bluetoothctl scan le`でもMAC・デバイス名
  （`ASP3-S3-BLE`）一致のOTA検出を確認し裏付けた。詳細は
  `design-usj-console.md`§9.9。

## レジスタウィンドウ例外（カーネル内発生）の検証: `winexc/`

Xtensa windowed ABIのWindow Overflow/Underflow例外はVECBASE非変更でROM常駐ハンドラ
（`0x40000000`）が処理する。タスクコンテキストの非破壊は`step1/ctxsw_sample`・
`step1/preempt_sample`で検証済みだが、**カーネルが動作中**にウィンドウ例外が発生する
2経路を`winexc/`で追加検証した（両方PASS、GDBで実際のオーバフロー発火も確認）:

1. **通常のAPI（サービスコール）実行時**: `chain_api(25)`が下りの各フレームで
   `loc_cpu`/`unl_cpu`（CPUロック区間）・`ref_tsk`を呼び、物理ウィンドウが埋まった
   状態でAPI内部がWindow Overflowを誘発する。オーバフローは**タスクスタック**へスピル
   （GDB実測: Overflowベクタ発火時SP=TASK1スタック範囲）。各フレームの生存ローカルと
   API結果が壊れないことを確認（g_api_errors=0）。
2. **割込みエントリからの割込みハンドラ呼び出し時**: 深いタスクウィンドウ中に
   `ras_int(INT7)`で発火し、`_kernel_l1int_entry`→`_kernel_l1int_dispatch`→demux→
   `_kernel_inthdr_N`→ISR の経路でISRが`deep_sum(30)`を実行。オーバフローは
   **割込みスタック**へスピル（GDB実測: isr_deep実行中にOverflowベクタが割込みスタックの
   SPで発火）。中断タスク（深いウィンドウ）の退避/復元とISR結果が壊れないことを確認
   （g_isr_errors=0）。CFG_INT/CRE_ISRのISRディスパッチ経路特有の検証。

ビルド/実行：
```bash
ruby ../fmp3_trunk/configure.rb -T esp32s3_devkitc_gcc -D ../fmp3_trunk -w \
  -a "$(pwd)/test_ovr $(pwd)/winexc ../fmp3_trunk/test" -A winexc \
  -S "syslog.o banner.o test_svc.o" -o "-DTOPPERS_QEMU" PRC_NUM=2
make && ./scripts/run_qemu.sh build/winexc/fmp 12   # → TTSP_RESULT: PASS
```

## TTSP3対応（適合性テストスイート）

`~/TOPPERS/TTSP3/work/ttsp3`（別git repo）にFMPプロファイル向け新規ターゲット
`library/FMP/target/esp32s3_devkitc_gcc/`（4ファイル一式）を追加した。zybo_z7_gcc
（ARM MPCore/QEMU版）を雛形に、実行系をESP32-S3ポート本体の`scripts/run_qemu.sh`と
同じ手順（esptool elf2image→merge_bin→Espressifフォーク版QEMU）に置換。詳細・作業ログは
TTSP3リポジトリ側で管理（本ポートのgit repoにはTTSP3側のファイルは含まれない）。

### 2026-07-07 時点の結果
- **check_library/timer: 完全PASS**（stop/start/gain_tickが1tickずつ正確に動作）。
- **check_library/interrupt: 対応見送り**（`FUNC_INTERRUPT=false`）。ESP32-S3の
  ソフトウェア割込みはINT7（レベル1、SIOドライバが使用中）とINT29（レベル3）の2本のみ。
  Level-1割込み専用ディスパッチ機構（`xtos_exc_handler_table[EXCCAUSE_LEVEL1_INTERRUPT]`）
  ではレベル3割込みを捕捉できず、TTSP3用に使える空きレベル1ソフト割込みが無い。
  Level2/3専用ベクタへの対応は将来課題。
- **check_library/exception: 未対応**（`FUNC_EXCEPTION=false`）。TTSP_EXCNO_C相当の
  フェイタル（復帰不可）CPU例外機構が本ポートに無いため（polarfire_soc_kit_gcc＝RISC-V版
  と同じ判断）。
- **APIテスト（TTG自動生成、60分割）: 53/60が完全PASS**（開始時点は0/60）。
  下記の根本原因を特定・修正して大きく前進した。残る7件は、単一コア構成での
  TTG生成テストの構造的制約（`mrot_rdq`系5件、詳細後述）と未特定2件
  （チェックポイントタイムアウト系）で、次セッションへの持ち越し課題。

### esp32_s3ポート本体側で必要になった変更（TTSP3対応で判明・実施）

**a. アラーム／HRT関連（APIテストが0→45/60まで改善した一連の根本原因）**

1. **HRT凍結機構**を`target_timer.h`/`target_timer.c`に追加
   （`_kernel_hrt_frozen`/`_kernel_hrt_frozen_val`、既定は無効で既存動作に影響なし）。
   XtensaのCCOUNTはハードウェア的に停止できないフリーランカウンタだが、FMP3の
   `time_event.c`（`update_current_evttim`）はHRT絶対値を直接参照して時刻を進める設計
   のため、tick割込みマスクだけでは`stop_tick`相当の「時間を完全に止める」動作を
   実現できなかった。`target_hrt_get_current()`が凍結中は固定値を返すようにして解決。
2. **`target_hrt_set_event`の取りこぼし救済ロジックを実CCOUNT基準に統一**
   （`target_timer.h`）。取りこぼし判定に凍結対応の`target_hrt_get_current()`を使うと
   凍結中は実際の経過を検知できず、CCOMPARE0が過去の値のまま放置されアラームが
   二度と発火しない不具合があった。判定を常に生の`xtensa_get_ccount()`ベースに変更。
3. **`HRTCNT_BOUND`（タイムイベント無し時の「十分先」値）の32bit演算オーバーフロー修正**
   （`target_timer.h`）。`hrtcnt(0x7FFFFFFF) * TCYC_PER_HRT(40)`が32bit乗算で
   ラップアラウンドし、さらに単純な`0xFFFFFFFFU`クランプでも`start_ccount+0xFFFFFFFF`
   が32bit加算で`-1`相当になり、いずれもCCOMPARE0が既に過去の値になってしまっていた。
   クランプ先を`0x7FFFFFFFU`（約53秒@40MHz、健全にオーバーフローしない範囲）に修正。
4. **`_kernel_l1int_entry`（割込みエントリ、core_support.S）のアライメント不安定を修正**。
   擬似call4前の`entry`命令を4バイト境界へ揃えるのに固定1個の`nop.n`で詰めていたが、
   これは関数のリンクアドレスの偶奇に依存する不安定な手法で、他ファイルの変更で
   リンクレイアウトが変わると整列がズレ、`entry`命令の位置にデータ値が来て
   illegal instructionパニックを起こすことがあった（cpuexc入口の`.Lexc_do_entry`で
   既に採用していた「`j`でパディングを飛び越す」方式に統一して解決）。
5. **`_kernel_l1int_dispatch`にgain_tick向けワンショット完了通知フック
   `_kernel_hrt_gain_tick_pending`を追加**（`target_timer.c`/`.h`）。TTSP3の
   `gain_tick`（stop_tick中に1 tick分だけ強制的にtick割込みを発生させ、また凍結し直す
   機構）は当初「CCOMPARE0の値をタスク側でポーリングし、変化を検知したら
   disable_int」という設計だったが、QEMU上ではCCOUNTの進み方が命令数に対して
   線形でない（数命令の実行で200サイクル超の飛びが起こることを実測）ため、
   タイトな設定では取りこぼされ、逆にマージンを増やすと1回の呼び出し中に2回目の
   一致が生じてネスト割込みパニックを起こす、という板挟みだった。ハンドラ自身が
   tick処理直後にこのフラグを見て即座にdisable_intする設計に変更し解決。

**b. TTSP3 APIテストがカバレッジを広げたことで新たに判明した根本原因（45→53/60）**

6. **単一コア用ロック実装（`chip_kernel_impl.h`）を状態追跡版に変更**。
   単一コアでは実際のCPU間排他制御は不要なため、`acquire_lock`/`release_lock`/
   `refer_lock`等は当初「何もしない・常にfalseを返す」ダミー実装だった。しかし
   TTSP3の`ref_spn`（スピンロック状態参照API）は実際のロック状態を正しく報告する
   ことを期待しており、常にfalseでは検証できず多数のAPIテストが失敗していた。
   単一コアでも実績のある`imx8mm_evk_arm64_gcc`ポート（PROCESSOR_NUM=1でのTTSP3
   実行例）が単一コアでも状態追跡する実装を採用しているのに倣い、排他制御自体は
   不要なままフラグ変数で状態のみを追跡する実装に変更（`giant_lock`・
   ネイティブスピンロック双方に影響）。
7. **`check_intno_cfg`/`check_intno_clear`/`check_intno_raise`を実装**
   （`core_kernel_impl.c`/`.h`）。当初「CFG_INT/DEF_INHの汎用テーブル機構を使わない
   設計のため常にtrue」の簡略実装だったが、TTSP3のAPIテストは「CFG_INT未設定の
   割込み番号を指定するとdis_int/ena_int/clr_int/ras_int/prb_intがE_OBJを返す」
   ことを期待しており（NGKI3098等）、常にtrueだとこの検証ができなかった。
   `config_int`実行時にセットする新規ビットマップ`_kernel_cfgint_mask`を参照して
   正しく判定するよう変更。
8. **`dispatch_and_migrate`を実装**（`core_kernel_impl.c`、従来は到達すると
   syslogを出して無限ループするスタブ）。単一コアでは`mig_tsk`で指定できる有効な
   プロセッサは自コアのみで、「自タスクを自コアへマイグレートする」操作は実質的に
   通常のディスパッチ（同一プロセッサ内でのタスク切替）と同じでよい。
   `make_runnable`→`release_glock`→既存の`dispatch()`（コンテキスト保存版、
   core_support.S）という構成に変更（posix_gcc等の参照実装と同じ流れ）。
   これによりFMP3本体側の`test_mtskman2`系も1件PASSに転じた
   （フルスイートPASS 40→41、INCOMPLETE 8→7）。

いずれもFMP3全体の回帰スイート（`scripts/run_tests.sh`、PASS=40→41/FAIL=0を維持）と
TTSP3 `check_library/timer`で都度回帰なしを確認済み。

### APIテスト残り7件（未解決、次セッション持ち越し）
- **5件**: `FMP_sys_manage_mrot_rdq_*`系の`E_ID`不一致。`mrot_rdq(2, -1)`のように
  存在しないPRCID(2)を指定して優先度エラー(E_PAR)を検証する意図のテストケースが、
  単一コア(PROCESSOR_NUM=1)環境ではPRCID=2自体が無効なため、優先度チェックより
  先にIDチェックでE_IDが返ってしまう。TTG（テスト生成ツール）が単一コア構成向けに
  この種のテストケースを調整しきれていない構造的な制約とみられ、esp32_s3ポート側の
  修正では解決できない可能性が高い。
- **2件**: `auto_code_50`（チェックポイントタイムアウト）、`auto_code_58`
  （ハング/クラッシュ）。原因未調査。

## 残作業（未実装機能。cpuexc/割込み管理とは別）

> **2026-07-22 訂正：下の表は陳腐化しており、同一ファイル内の記述とも矛盾していた。**
> 実測（`scripts/run_tests_cmake.sh`、2026-07-22）は
> **`PASS=43 / DONE=6 / FAIL=0 / INCOMPLETE=1 / BUILD_ERROR=0 / SKIP=1`（計 51）**で、
> 最新の記録された基準（`非公開作業記録/20260720-fmp3-core-migration-followup/A1-progress.md:181`）
> と数値まで完全一致する。すなわち：
>
> - **BUILD_ERROR は 0 件**（下表の `test_mtrans2/mtrans5` は解消済み。
>   mtrans2 の livelock も出荷構成で根治済み）
> - **INCOMPLETE は `test_spin1` の 1 件のみ**（`test_spinlock1` は PASS へ転じている）
> - `test_hrt1` は **DONE**（完走）
>
> 本節の上流にある `:56` の `PASS=42 / INCOMPLETE=2` も **2026-07-10 の値で 12 日古い**。
> 実際にこの古い基準に騙されて「`test_spinlock1` が改善した＝説明の要る差分だ」と
> 誤認しかけた事故が起きている（切り分けの結果、単に基準が古いだけだった）。
> **「差分が出た」と思ったら、まず自分が見ている基準の日付を疑うこと。**
>
> 下表は **2026-07-10 時点の歴史的記録**として残す。

| テスト | 不足機能 | 状態（2026-07-10 時点。現状は上記） |
|---|---|---|
| test_mtrans2, mtrans5 | タスクマイグレーション（他タスクのマイグレーション等） | ~~BUILD_ERROR~~ → **解消済み** |
| test_mtrans3, mtrans4, mtskman3, mstress1 | 同上（マイグレーション） | ~~INCOMPLETE~~ → **解消済み** |
| test_spin1, test_spinlock1 | スピンロック（`CRE_SPN`/`loc_spn`等） | test_spin1 は**現在も INCOMPLETE**／test_spinlock1 は **PASS へ** |
| test_hrt1 | 高分解能タイマ`fch_hrt`のエッジケース | ~~INCOMPLETE~~ → **DONE（完走）** |

`dispatch_and_migrate`実装により自タスクのマイグレーション（`test_mtskman2`）はPASSに
転じたが、他タスクのマイグレーション（`migrate_activate`系、`exit_and_migrate`含む）は
未対応のまま残っている。次の有力な残テーマ。

> **2026-08-13 訂正: 上の「未対応のまま残っている。次の有力な残テーマ」は stale である。**
> この文が書かれたのは 2026-07-07（`99cbee3`）で、その**3日後**の 2026-07-10 に
> `c9ba8c2`「arch: タスクマイグレーションを実装 — FMP3のSMP機能完備」が
> `dispatch_and_migrate`/`exit_and_migrate` の両方を Xtensa asm で実装済み
> （`fmp3/arch/xtensa_gcc/common/core_support.S:432,521`）。実装後に本文が
> 更新されなかった。現在の実測（2026-08-13・QEMU 61件）:
> `test_mtskman1/2/3` = **PASS**、`test_mtrans2/3/4/5`・`test_mstress1` = **DONE(完走)**
> （DONE 判定自体も同コミットが `run_tests*.sh` に追加したもの）。
> **⇒ マイグレーションは残テーマではない。** 実際にこの stale 記述を根拠に
> 「次の開発候補」として提案しかけた実害が出ている（本訂正の動機）。

## Phase 2以降（実機・Wi-Fi）

- **Phase 2（実機ブリングアップ）**: 実施済み。ESP32-S3-DevKitC-1実機でarch層＋Wi-Fiが
  動作。USB-JTAG（openocd-esp32 v0.12.0-esp32-20260703でLinux安定化）、esptool書き込み、
  実機デバッグ手順を確立（`esp/debug/JTAG_DEBUG.md`）。2台構成A/B差分・RTC_SLOW_MEM
  ステージマーカー等のデバッグ手法を整備。
- **Phase 4（Wi-Fi）: スキャン成功＋STA接続成功＋lwIP(DHCP/ping/TCP/UDP/HTTP/HTTPS client)成功（2026-07-08）**。実機で実在23APをSSID/RSSI/
  チャネル付きで検出（`esp/app/wifi_scan.c`, flash-XIP。ESP-IDF v5.5系blob）。
  PHY較正ハング→MAC初期化→割込み→supplicantの各層の根本原因を実機で確定・修正した
  （詳細は `esp/debug/JTAG_DEBUG.md` 追記13〜19）。要点:
  - system clock=PLL(80MHz)切替が必須（S3のWiFi BB較正はPLL由来クロックを要する。
    本ポートは従来XTAL 40MHz維持だった）。WiFiビルドはCPU/APB=80MHz動作。
  - WIFI_CLK_EN欠けビット補完、WiFi割込みintno=0対応＋ena_int、MACリセット、SAR電源フック、
    wpa cb登録（ダミーwpa_funcs）。
  - **残課題**: (a) no-op wpa_funcsはscan用暫定で、STA接続には本物のwpa_supplicantが必要。
    (b) デバッグ用ステージマーカーの整理。(c) 80MHz動作時のカーネル時間基準の全面検証。
  - **将来ToDo（低優先）**: ~~現状CPU/APBは80MHz固定運用（`SYSTEM_CPU_PER_CONF`の
    `CPUPERIOD_SEL=0`）~~ → **2026-08-05 訂正: この記述は stale である**。
    上の取り消し線は**2026-07-09 時点の事実**であって現在の事実ではない
    （当時は既定が80MHzだった）。**2026-08-05 に実機で測り直した結果、
    S3・LX6 とも CPU は 160MHz で動いている**（`CPUPERIOD_SEL=1`／
    `SYSTEM_CPU_PER_CONF=0x0000000d`・`SYSTEM_SYSCLK_CONF=0x000a8400`）。
    独立な2法（レジスタ直読＝160MHz／CCOUNT÷ホスト壁時計＝159.84MHz）が
    0.10%で一致し、`TCYC_PER_HRT=160` とも整合する。**非blob構成
    （`seam-*-smp`／`seam-s3-m5`）は `esp_wifi_clock_init_pll` を1個も
    リンクしていない**が、それでも160MHzである——**seam の ESP-IDF
    2nd-stage ブートローダが設定した値をそのまま使っている**。
    測定・判定表は `非公開作業記録/20260805-w1n3-preflight/`。
    ESP32-S3のハードウェア上限は240MHz（80/160/240MHzから選択可）
    であり、性能が必要になった際は240MHzへの引き上げを検討する余地がある。ただし
    `esp_wifi_clock_init_pll()`のコメント通り「CPUをXTAL、modemだけPLL駆動」という
    分離手段がS3には無いためCPU/APBともPLLに揃える必要があり、周波数を変える場合は
    (1) `target_timer.h`の`TCYC_PER_HRT`を新周波数に追随させる、(2) WiFi/BT
    ベースバンド較正がその周波数で正常動作するか実機で再検証する、(3)
    2026-07-10発見のCPUクロック後発的低下バグ（`非公開作業記録/20260709-ble-bt4-connection/
    steering.md` §8）の根本原因（vendored PHY/BTブロブ内部でクロックが変更される
    契機）を先に特定・恒久修正しておく、の3点が前提。現状の暫定ワークアラウンド
    （1秒周期での80MHz再アサート）を残したまま周波数だけ変えると危険なため、
    順序としては後回しでよい。

### WiFi安定性の総括（2大killer解決、実験X＝持続高レート送信再検証、2026-07-09）

実機でのWiFi安定性調査は、以下2件の実装バグ（いずれも`arch/xtensa_gcc/common/`）を
修正して決着した（詳細は`esp/debug/JTAG_DEBUG.md`追記50〜55）。

1. **HRT（高分解能タイマ）のCCOUNTラップ不整合**（53.7秒周期のフリーズ）→コミット
   `00829ef`で修正・実機検証済み（追記52）。
2. **ZOL（Zero-Overhead Loop）レジスタ(LBEG/LEND/LCOUNT)未退避による暴走**（割込み/
   例外をまたいでLCOUNTの残置値0xFFFFFFFFを踏むとROM memcpy等が最大68GBのメモリ掃射に
   暴走）→コミット`20f8a23`で退避/復元の有効化＋LCOUNT暴走ガード（閾値0xF0000000
   以上を0へ置換）を実装、実機検証済み（追記53/54）。

上記2件の修正後、**元々の発端だった「持続高レートUDP/TCP送受信でクラッシュ/ハング」
（追記29〜31、修正前は数百KB〜数MB送信後に高確率で再現）が解決したかを実験Xで
再検証**した（`-DWIFI_THROUGHPUT`の実TX/RXテスト、UDP-TXブラスト→TCP-TX→TCP-RXを
各30秒、うち1試行は各60秒、DevKitC-1実機）。

| 指標 | 結果 |
|---|---|
| 試行数・合計送受信時間 | 4試行（30秒×3区間×3試行＋60秒×3区間×1試行）、合計13.5分相当 |
| クラッシュ/ハング/自発リブート | **0/4（全試行で発生無し）**。各試行とも試験終了後97〜128秒の生存を確認（capture時間上限で打切り、それ以上のクラッシュは無し） |
| UDP-TXスループット | 2.85〜30.11 Mbps（3/4試行で従来値29.65Mbps（追記30）と同水準の29.5〜30.1 Mbps、1試行のみ低速だがWiFi環境変動と判定、クラッシュ無し） |
| TCP-TX/RXスループット | 12.3〜14.1 Mbps（新規基準値） |
| LCOUNT暴走ガード発動回数 | 高負荷下で1.7万〜18.6万回/試行（190〜1200回/秒オーダー、アイドル時の追記54実測1.3〜1.5回/秒より桁違いに高頻度）だが、発動しつつ安定動作を継続 |

**結論：持続高レート送信でのクラッシュ問題は解決したと判定する。** 真因はarch層の
ウィンドウスピルやWiFiタスクスタックのPCB侵食（追記31/32の当初仮説）ではなく、
HRTラップとZOL/LCOUNT未退避の2件であり、両修正が最も厳しい負荷条件（持続高レート
TX/RX）下でも有効であることを実機で確認した。残る留意点は、高負荷ほどLCOUNT暴走
ガードの発動頻度が上がること（緩和は実証済みだが、ROM/blob側の残置0xFFFFFFFFの
根本起源は未特定、`esp/debug/JTAG_DEBUG.md`追記54の残課題(a)として継続）。

## フェーズ3（SMP・Q1(i-b)：Wi-Fi/BTスタックをPRC1固定、アプリタスクをPRC2で走らせる）（2026-08-06）

`非公開作業記録/20260805-main-review/dev-agent-prompt.md` §8 の Q1 決定 (i-b) に基づく
実装。台帳の該当項目（N-3/B-1「`run_cpu` が PRC2 へ届くか」、
`非公開作業記録/20260805-item-ledger/DECISION.md` の表参照）は**「2 コアで再測」を
条件付きとして `STALE` 判定のまま持ち越していた**が、本フェーズで再測が完了した。

| 段 | 内容 | 判定 | 記録 |
|---|---|---|---|
| 3-1 | クロスコア排他マクロ配布のバグ修正（`seam_objs` にしか届いていなかった） | 修正・GATE_PASS | `非公開作業記録/20260806-phase3-1-smp-m5wifi/` |
| 3-2a | `esp_shim_bt_crit_wifi.c` の 2 コア実装（CAS ベース mux） | IMPLEMENTED_NOT_DEMONSTRATED | `非公開作業記録/20260806-phase3-2-btcrit-xcore/` |
| 3-2b | 実機での相互排除の直接実演（PRC1/PRC2 の mux 争奪） | 実機実証 | `非公開作業記録/20260806-phase3-2b-hw-mutex-probe/` |
| 3-3 | 「この構成では露出しない」をリンク時に強制する監査機構 | NOT_EXPOSED_AND_ENFORCED | `非公開作業記録/20260806-phase3-3-notlinked-audit/` |
| 3-4a/b | 合成2コアビルドの実機初回起動、Wi-Fi初期化サイクル完走 | BOOTS_BOTH_CORES_ALIVE / WIFI_INIT_CYCLE_CLEAN_2CORE | `非公開作業記録/20260806-phase3-4-hw-boot/`, `phase3-4b-hw-wifi-init/` |
| 3-4c | **N-3/B-1 の 2 コア再測本体**：PRC2 のアプリタスクから `esp_wifi_scan_start()` を実行 | PRC2_WIFI_CALL_SAFE（クラッシュせず、ドライバが `ESP_ERR_WIFI_STATE` で安全に拒否） | `非公開作業記録/20260806-phase3-4c-prc2-wifi-scan/` |
| 3-4d | スキャンのリトライ設計＋コンソール衝突源の除去（source-only、実機未検証） | GATE_PASS（ビルドのみ） | `非公開作業記録/20260806-phase3-4d-scan-retry-design/` |
| 3-4e | **段3-4d の実機検証**：リトライ後に実際にスキャン完了・AP件数取得 | SCAN_SUCCEEDS_WITH_RETRY | `非公開作業記録/20260806-phase3-4e-scan-retry-hw/` |
| 3-4f | `m5_log_now`系にコア間排他（`SIL_LOC_SPN`）を追加、実機で改善実証 | M5_LOG_NOW_XCORE_LOCK_FIXED（射程限定・4節参照） | `非公開作業記録/20260806-phase3-4f-console-lock/` |
| 3-4g | `bt_shim.c` を `esp_shim_xcore_crit.h` へ統合（`seam-s3-ble`バイト不変） | BTSHIM_XCORE_CRIT_INTEGRATED_BLE_BYTE_INVARIANT | `非公開作業記録/20260806-phase3-4g-btshim-xcore-crit/` |
| 3-4h | 旧実装（相互排除なし）の negative control。プローブの検出力を実証 | PROBE_HAS_DETECTION_POWER | `非公開作業記録/20260806-phase3-4h-old-impl-nc/` |

**N-3/B-1 の結論**: 2 コア（`TNUM_PRCID=2`）で PRC2 のアプリタスクから Wi-Fi API を
呼び出せることを実機で確認した。1 回目の呼出しはドライバが内部ステートマシンに
より `ESP_ERR_WIFI_STATE` で安全に拒否したが、**有界リトライ（2秒間隔・最大10回）
により2回目の呼出しでスキャンが実際に完了し、AP 18件を検出した**（段3-4e）。
「クラッシュしない」と「意図した動作をする」は元は別の主張だったが、
本フェーズを通じて両方を実機で満たした。

**実装上の副産物**（今後の作業で参照する価値がある事実）:
- 合成構成の 2 コア化による `.bss` 増分は **+4,784 B**（段13 の `seam-s3-m5` 単体
  2 コア化 +13,348 B より小さい）。DRAM 空きは 2 コアで 46,352 B (16.8%) 残る。
  フェーズ3の制約にはならない。
- **`ecfba035`（このPC）でも creds を焼かない golden 4 構成
  （`seam-s3-smp`/`seam-lx6-smp`/`seam-s3-ble`/`seam-s3-m5`）は golden と一致する**
  ことを確認した。creds を焼く残り6構成の cross-PC 一致は依然未解決（D-2、
  `esp/boot/wifi_credentials.sh` がこのPCに無いため照合不能）。

**段3-4f で判明した事実**: コンソール出力の文字化けは単一原因ではなく、
**少なくとも2つの独立した未保護経路**があった。(1) `m5_log_now`/
`m5_log_now_u32`（`m5/shim/m5_diag_core.c`）——**段3-4f で修正済み**、
実機で before/after を確認（3回連続喪失していた行が完全に読めるように
なった）。(2) `logtask.c` の非同期 `syslog_print`（`fmp3_core/syssvc/
logtask.c:261`）——**未修正・推定**。段3-4f の同じ採取で、GDMA診断区間
（`esp_shim_intr.c`の`syslog_2(LOG_NOTICE,...)`経由）に新たな断片汚染を
発見し、追跡した結果この経路に保護が無いことを確認したが、**この経路が
実際にGDMA区間の汚染の原因であることまでは実証していない**（他に
未保護の経路が無いことも確認していない、段3-4f RESULT §7の表現に
合わせる）。`logtask.c`は`fmp3_core` submoduleの一部で、その統治規則
（`DIVERGENCE_MAP.md`記録必須）に従う修正が要る。

**段3-4g で完了した事実**: `bt_shim.c` は `esp_shim_xcore_crit.h` へ
統合済み（`seam-s3-ble` golden はバイト不変を実測確認）。ただし
`bt.cfg` が全 BT タスク/ISR を `CLS_PRC1` 固定にしているため、
`TNUM_PRCID>=2` の新実装自体は実運用ではまだ未到達コードであり、
実機での BT/BLE クロスコア動作検証はできていない（CoreS3 では
BLE advertising 自体が既に動かないことが別途 negative control 済み）。

**段3-4h で完了した事実**: 段3-2a/3-2b が主張していた「実機で相互排除が
機能する」（`saw_occupied=0`）は、これまでプローブの検出力込みでは
裏付けられていなかった（常に PASS する検証は検証ではない、
`verification-that-actually-verifies.md`）。既定 OFF の opt-in
（`A1_XCP_NC_UNSAFE_CRIT`）で意図的に相互排除を壊した実装を実機で
走らせ、`saw_occupied_a=1`/`saw_occupied_b=1`（両 mux とも）を得て、
プローブが実際に破れを検出できることを実証した。

**既知の制限（直さないと決めた。2026-08-06 ユーザー決定）**:
`logtask.c` の非同期 `syslog_print` 経路（`fmp3_core/syssvc/logtask.c:261`）は
コア間排他を持たない。**直さない**——`fmp3_core` submodule の pristine ファイルで
あり、修正は upstream 追従ファイルへの恒久的な乖離（`DIVERGENCE_MAP.md` 記録必須）に
なるため。**制限の射程**（過大にも過小にも読まないこと）:

- 2 コア構成で、**logtask 経由の非同期 syslog 出力と即時出力（`m5_log_now` 系）の
  行の整合性は保証しない**。文字が行をまたいで混ざり得る。
- **これは観測（コンソール）の問題であって、RTOS の動作・Wi-Fi スキャンの成否・
  カーネルオブジェクトの一貫性には影響しない。**
- `m5_log_now` 系そのものは段3-4f で保護済み（別経路）。パニックダンプは
  デッドロック回避のため意図的にロック外（段3-4f §1）。
- 1 コア構成（golden 10 構成すべて）では `SIL_LOC_SPN` が自コア割込み禁止に
  縮退するため、この制限は現れない。

**旧「未解決（次に着手するとよい順）」の2件は、いずれも2026-08-07/08に解消した**
（下記「LX6 SMP合成の続き（2026-08-08）」参照）:
1. STA Wi-Fi接続 → `wifi_credentials.sh` を再プロビジョニングし、加えて
   `wc.sta.threshold.authmode` を `WIFI_AUTH_WPA2_PSK`→`WIFI_AUTH_WEP` へ修正
   （実 AP が WEP128 だったため）。実機で `CONNECTED`/`GOT IP` を確認済み。
2. LX6 の SMP 合成構成の割込み線衝突 → `ESP_SHIM_INTR_NSLOT` をチップ単位
   （S3=4・LX6=1）に再設計し解消（`非公開作業記録/20260808-lx6-smp-intr-redesign/`）。

### LX6 SMP合成の続き（2026-08-08）

段13 R-2 が残していた「LX6 SMP合成は割込み線衝突で未着手」を解消し、続けて
`m5/shim` のクロスコア排他プリミティブ（M5CRIT）を LX6 向けに2コア安全化した。

| 段 | 内容 | 判定 | 記録 |
|---|---|---|---|
| （日付無し） | 割込み確保シムの `ESP_SHIM_INTR_NSLOT` をチップ単位（S3=4・LX6=1）に再設計、`XT_IPI_INTNUM` との衝突を構造的に解消 | LX6_IPI_CONFLICT_RESOLVED_NEXT_BLOCKER_IS_XCORE_CRIT_AUDIT | `非公開作業記録/20260808-lx6-smp-intr-redesign/` |
| （日付無し） | M5CRIT（`esp_shim_m5_enter/exit_critical`）を `esp_shim_xcore_crit.h`（段3-2 の per-core nest/saved 設計、mux=NULL運用）へ載せ替え | M5CRIT_XCORE_SAFE_VIA_SHARED_HEADER | `非公開作業記録/20260808-m5crit-lx6-xcore-safe/` |

**直した範囲**：割込み禁止状態の退避・復元がコアをまたいで破損する（B-3型）
ことのみ。**コア間の相互排他は依然として「M5タスクはコア0固定」規約に依存
したまま**（mux=NULL のため）——コア1からM5CRIT区間へ到達するコードが
増えたら前提が崩れる（現状は呼び出しグラフの観測でのみ確認、構造的保証ではない）。

golden 10/10バイト不変・NC 10/10発火・QEMU機能テスト54PASS/6DONE/0FAILで
無退行を確認済み。詳細はBL-H-1〜BL-H-5（下記台帳）。

**続き（BL-H-4/BL-H-3、2026-08-08）**：BL-H-2検証で発覚した副次課題2件も
解消した。BL-H-4（`m5_cores3_eval/qemu`ハーネス破損）は既定`TNUM_PRCID=1`
化で解決（IRAM溢れも境界調整で解消）。BL-H-3（LX6 SMP+m5-wifi合成の
DRAM溢れ139,316B）は**実在しなかった**——検証コマンドの`-DA1_M5_WITH_CAM`
明示漏れによる見かけ上の問題で、コード変更は不要だった。

## 開発項目の台帳（正本。2026-08-07 新設）

**この節が開発項目・既知の制限の唯一の正本である**
（決定 `非公開作業記録/20260805-item-ledger/DECISION.md`＝ユーザー決定 (a)）。
移設元の 2 文書 `非公開作業記録/20260805-plan-and-backlog/`・
`非公開作業記録/20260805-limitations-inventory/` は**凍結**した（本節が正本）。

- **ID**: 移設元が衝突していた（両方に `C-1`／`D-1` 等が別の意味で存在した）ため
  名前空間を付けた。`BL-*`＝旧 plan-and-backlog、`LM-*`＝旧 limitations-inventory。
  末尾の記号は移設元の ID をそのまま残してある（追跡できるように）。
- **種別**: 現行バグ（今壊れている）／潜在バグ（将来の地雷）／原因未特定／未測定／
  能力の制限／打ち切り（蒸し返さない）／運用。
- **どこで**: 「どちらの PC でできるか」は実際に効く軸である
  （`非公開作業記録/20260806-handoff-2/README.md` §2）。
  **両方**＝どちらの開発 PC でも／**記録機**＝`2064e15d`（creds あり・golden の記録元）／
  **実機**＝板が要る／**機材無し**＝手持ちにない板が要る。
- **実測**: 「2026-08-07 実測」と書いた行は**この日に一次資料で確かめた**もの。
  それ以外は**移設元の記述を引き継いだだけで、再測していない**（区別すること）。

### 開発項目（旧 plan-and-backlog）

> **件数を見出しに書かない**（2026-08-08）。かつてここには「22 件」と書いてあったが、
> 実 ID は 27 件で**乖離していた**（同様に下の「既知の制限」は「18 件 ＋ 新規 2 件」＝20 に対し
> 実 ID 21 件）。CLAUDE.md が「件数の正本は**生成物**である／本文に固定値を書き写さない」と
> 定めているのと同じ欠陥が、台帳自身に在った。数えるときは:
> `command grep -cE '^\| \*\*BL-' docs/status.md` ／ `... '^\| \*\*LM-' ...`

| ID | 事項 | 種別 | 状態 | どこで |
|---|---|---|---|---|
| **BL-B-1** | `libbt_hal.a` の旧口参照 → BT の `run_cpu` が届かない | **前提が崩れた** | **2026-08-07 夜 実測（p17）**。(1) 静的: この PC の `libbt_hal.a` は**新口**（`esp_shim_ring_*`／`esp_shim_task_create_pinned`）を参照する＝「旧口参照」は成立しない。(2) 実機 2 コア（`TNUM_PRCID=2`）: `core_id=0 → want_prc=1 → mact_tsk=E_OK → ref_tsk prcid=1`＝**要求は割付けまで届き受理された**。**blob は PRC2 を要求していない**（`core_id=0` のみ）ので、載らないのは届かないからではない。`ref_tsk` の `prcid` は**割付け先**であって実行実績ではない。`core_id=1` を要求された場合は**未測**（要求が来ない）。記録 `非公開作業記録/20260807-p17-realhw-batch/RESULT.md` §4 | 両方 |
| **BL-B-2** | `spksig=FAIL_DOUT_STATIC`（段7） | **現行バグではなかった（測定器の欠陥）** | **2026-08-13 に精査して解決**（`非公開作業記録/20260813-blb2-spksig/`）。**この行は 2 つの別物を混線させていた。** (1) **S3 の `spksig=FAIL_DOUT_STATIC` は診断コードの観測窓の産物であり、製品の欠陥ではない**——2026-08-01 の**同一 run** で `spkwave=PASS_DOUT_MOVES_IN_SOME_WINDOW`（6 窓中 **6/6** で DOUT が動いた）・`spkwrite=PASS_NONZERO_PAYLOAD`（540 回・非ゼロ）・`audiopc=PASS_TONE_RAISES_MIC`（**マイクで空気の振動まで実測**）が揃っており、さらにユーザーが音を聞いている。S-1 と S-5 は同じピン・同じ番地・同じ数え方で、違うのは**譲らずに読む（S-1）／`vTaskDelay(20)` で譲ってから読む（S-5）**だけ。⇒ S-1 の判定は同一 run 内で反証されている。※`非公開作業記録/20260805-dcre-stage7-audio/RESULT.md` §9-7 が「未解決」と書いたのは**判定文字列だけを見た**ためで、値（6/6・PASS）を見ていなかった。(2) **旧記述の「`M5U_WITH_AUDIO` が ON の LX6 preset が無いのが障害」は問いの立て方が誤り**——**LX6 では `spksig` は原理的に測れない**。M5Stack Core Basic のスピーカは `M5Unified.cpp` の `board_M5Stack` 枝が示すとおり**内蔵 DAC(GPIO25)+NS4148 アンプ**（`use_dac=true`/`i2s_port=I2S_NUM_0`）で**デジタル DOUT 線が無い**ので、`spksig`/`spkwave`/`spkroute`/`spkoe`/`spkvol` は FAIL でも PASS でもなく **NA（適用外）**。Core Basic には内蔵マイクも無いので `audiopc`（positive control）も成立しない。**S3 側の S-1 判定そのものは直していない**（次の S3 run でも同じ FAIL 名が出る。既知であり退行ではない）。**LX6 で音声を建てて焼く作業は実施し、別の現行バグが 1 件出た ⇒ `LM-N-6`** | 実機（S3=CoreS3 個体B・LX6=Core Basic 板 A `xx:xx:xx:xx:5c:64`） |
| **BL-C-1** | QEMU テストビルドがパスの綴りに依存 | 潜在バグ→**現行バグだった→対処済み** | **2026-08-07 夜に実測して覆った。**「`${R}` は REALPATH ＝自己整合」という前進の根拠は**誤り**だった——自己整合しているのはマップ元だけで、symlink 綴りで起動すると**ソースは起動時の綴りのまま**コンパイラへ届き `__FILE__` が畳まれない。実測: 綴りを変えると**ロードされる中身そのものが変わった**（`c6a1447b…`↔`46be0a61…`）。⇒ 起動時の綴りも併せてマップして**ロード内容・strip 後ともバイト同一**にした。**デバッグ情報（DWARF）は依然として綴りを持つ**（`-fmacro-prefix-map` の射程外）。記録 `非公開作業記録/20260807-p9-items/RESULT.md` | 両方 |
| **BL-C-2** | 新カーネルの二重解放（freelist 自己循環で無限ループ） | 潜在バグ（**現行バグではないことを 2026-08-11 に再確認**） | **「未再測」を解消**（`非公開作業記録/20260811-blc2-doublefree/`、机上のみ）。到達の必要条件を4段で機械確認: (1)`alloc/free_mempool`への口は`malloc_mpk`/`aligned_alloc_mpk`/`free_mpk`の3つだけで全て`if (mpk_valid)`で守られている（`kernel_impl.h:326-352`、呼出し元を全数走査）、(2)**`_kernel_mpksz=0`/`_kernel_mpk=NULL`を全5構成のcfg生成物で確認**し、さらに`seam-s3-ble`のリンク済みELFの`.flash_rodata`実バイトが`00000000 00000000`であることも`objdump -s`で直読み確認、(3)`DEF_MPK`の宣言は0件（ヒットは「使わない」コメントのみ）、(4)バッファを取る`acre_*`呼出しは**全箇所で非NULL**を渡している（`esp_shim_tsk.c:383,478`の`stk`／`esp_shim_dtq.c:242`の`dtqmb`。`acre_sem`/`acre_mtx`はそもそもプールを使わない）——これは偶然ではなく「`stk==NULL`では足りる`DEF_MPK`の値が存在しない」ための意図的な設計判断（`esp_shim_tsk.c:24-37`）。**再発条件**: (a)`DEF_MPK`を宣言する、(b)`acre_*`に`stk==NULL`/`dtqmb==NULL`を渡す、(c)`fmp3_core`のpin更新で`free_mempool`の実装が変わる。**(a)(b)はArduino対応(BL-H-5)で現実味があるので着手時に本書を読むこと。****提案（ユーザー判断）**: この確認は既に2度手作業で行われた（08-05と本日）ので、`DEF_MPK`宣言と`stk=NULL`を渡す`acre_*`をgrepで検出してconfigureを止めるfail-closed検査（`ESP_SHIM_XCORE_NOTLINKED`監査と同型）をCMakeに足すのが安い。**同日実装した**（`cmake/a1_mempool_unreachable_audit.sh`、リンク時に毎回実行）。ただし**grepではなくリンク済みELFの`_kernel_mpksz`/`_kernel_mpk`の実バイトを見る**——grepは必要条件の代理でしかなく書き方を変えれば擦り抜けるが、mpksz/mpkの実値はそれら全部の**結果**なので1つで足りる（検査は少ないほど壊れにくい）。**3つの対照実験で監査の判別力を実演済み**: (1)golden再ビルドでOK・sha不変、(2)**実在の`DEF_MPK`宣言を持つ`test_dcre4`**をビルドすると`mpksz=0x800`を検出して**rc=1で停止**（合成した偽入力ではない）、(3)`-DA1_ALLOW_MEMPOOL=ON`でSKIPを明示して通過。`PRESETS=ALL`でgolden 10/10 MATCH、12構成すべての監査ログが`OK`であることをログファイルの実体で確認（matrix台本はビルド出力を捨てるので「出力に無い＝走っていない」と読み違えないこと）。**この監査がしないこと**: 二重解放が無いことは検査しない（検査するのは失敗モードへ到達しないことだけ。`mpksz>0`にした瞬間、二重解放の有無は別途確認が要る） | 両方 |
| **BL-C-3** | `esp_shim` の DTQ が `E_CTX` と「空」を畳む | 潜在バグ | **解決**（2026-08-07 実測）。`esp/shim/esp_shim.c:39` に報告口 `esp_shim_queue_recv_report_ectx()` が入り、`esp_shim_isr_ctx.h` を include。0-7 の C-3 修正。**2026-08-13 再検証**: send/send_from_isr/recv/recv_from_isr/msg_waiting/msg_waiting_from_isrの全経路（`esp_shim.c`・`esp_shim_isr_ctx.c`・`esp_shim_dtq.c`）を全数読み、E_CTX/満杯/空を診断なしで畳む経路が残っていないことを確認した（コード変更なし）。残る限界は従来どおり：ISR文脈からのDTQ受信成功は`iprcv_dtq`が無いため今も不可能で、直したのは黙るのをやめることだけ。詳細`非公開作業記録/20260813-blc3-dtq-silence/README.md` | 両方 |
| **BL-D-1** | 段5 QEMU 1 回目の `test_spin1`/`test_sysman1` INCOMPLETE | **再現せず。当時の原因は事後追跡不能**（旧「原因未特定」） | **2026-08-14 再測（QEMU のみ・実機不使用。`非公開作業記録/20260814-bld1-qemu-incomplete/`）**。現 HEAD・この機械（machine-id sha8 `2064e15d`）で **`test_spin1` 0/53・`test_sysman1` 0/53**——内訳は (a) 単体を独立に各 25 回（アイドル、所要 3.37-3.48 秒とばらつき 0.11 秒）、(b) 12 コアに busy loop 48 本を掛け **loadavg 53** まで上げた高負荷下で各 25 回（所要は 2.2 倍の 7.4-8.0 秒へ伸びたが判定は不動）、(c) 当時と同じ**フルスイープ（61 件）を 3 回**（3 回とも INCOMPLETE=0・件別まで一致）。判定器が always-pass でないことは **positive control 3 通り**で実演（採取窓 1 秒／serial ポート先取り／monitor ポート先取り＝いずれも INCOMPLETE、無故障の control 2 つは PASS）。**当時の読み（採取窓に対するホスト負荷依存）は測ると支持されない**: 61 件の QEMU 実時間を測ったところ問題の 2 件は **2.62/2.65 秒＝スイープ中最速の部類**（`test_spin1` は 61 件の最小値そのもの）で実効窓 約 14 秒に対し余裕 5 倍以上、窓が原因なら先に落ちるはずの `test_cyclic1`（8.19 秒）は 1 度も落ちていない。**「ランナーが直った」でも説明できない**——`scripts/run_qemu.sh` は段5 当時（`d01e628`）から**バイト単位で無改変**、`run_tests_cmake.sh` の分類ロジックも無改変。**当時の原因は原理的に特定できない**: 3 通りの故障がどれも「UART の節が空」という**同一の見え方**をし、QEMU 自身のログは `rm -rf "$WORKDIR"` で消え、`qemu_out.txt` は次回実行で上書きされる。⇒ 残る問題は「flaky かどうか」ではなく**採取系に診断情報が無いこと**。対処案 3 件（空採取時に QEMU ログを出す／非 PASS の `qemu_out.txt` を退避する／TCP ポートを `RANDOM` ではなく実際に確保する）は記録の 5 節。**2026-08-15 に3件とも実装済み**（`非公開作業記録/20260815-qemu-runner-fixes/README.md`、`scripts/run_qemu.sh`・`scripts/run_tests_cmake.sh`。判定ロジックは無改変——改修前後で61件フルスイープを回し件別まで完全一致。3件それぞれ positive control で実演: 採取窓1秒でQEMU自身のログが表出、強制INCOMPLETEを5回撃ってPRESERVE_KEEP件のみ残るローテーション、予約中/使用中ポートを強制指定すると別ポートへescapeしてPASSに到達。golden は `PRESETS=ALL` で10 MATCH・3 NO_ABSOLUTE_GOLDEN・DIFF/FAILED 0 のまま不変） | 両方 |
| **BL-D-2** | `s3-ble` が cross-PC で一致しない | **原因特定**（2026-08-14。旧「原因未特定」） | **解決**（2026-08-07 実測）。golden（記録機 `2064e15d` 由来）に対し `ecfba035` で **MATCH**＝cross-PC 一致（`非公開作業記録/20260807-p7-golden-rebaseline/RESULT.md:51`「creds 非依存 4 構成は採り直し前から MATCH」）。0-7 の採り直しで解消。**2026-08-14 に原因を特定した**（机上・実機不使用、`非公開作業記録/20260814-bld2-ble-crosspc/`）: 原因は **`esp/lib/bt_esp32s3_espidf/libbt_hal.a`（PC ごとにローカル生成される非追跡アーカイブ）に焼かれていたリポジトリ絶対パス**。3 本の独立な根拠が同じ結論を指す——(1) **差分論法**: 段9 で `s3-smp`/`lx6-smp`/`s3-m5` は cross-PC バイト一致していたのに `s3-ble` だけ不一致で、`s3-ble` だけが持つ入力は「ローカル生成の `libbt_hal.a`」と「submodule commit で pin された BT/PHY blob 4 本」のみ＝残るのは前者だけ。(2) **到達の実バイト確認**: 針 `esp-idf/components/hal/esp32s3/include/hal/clk_tree_ll.h` を リンク入力 5 アーカイブ＋CMake の `.o` 226 本＋`app_xip.bin` の計 232 ファイルでバイト検索すると、ヒットは **`libbt_hal.a` と `app_xip.bin` の 2 つだけ**。(3) **positive control**: 台本のコンパイル行を複製して {綴り 42 文字／163 文字} かける {`-fmacro-prefix-map` ON／OFF} の 4 セルを建てると、**OFF では綴りで `.a` の sha が割れ、ON では一致**（ON 側はリポジトリの実物とバイト同一＝複製が忠実であることの control）。サイズは `122416 + ceil_even(綴り長+1)` の関係で 2 点とも一致。段9 の PC の綴り `~/TOPPERS/esp32_s3`（28 文字）から予測される offset +30 は、記録値 122444 と 2 バイト差で整合（`esp/bt/hal/*.c` がその後 2 回変わっているので「一致」とは書かない）。**塞いだのは 2026-08-06 の `d1f813c`**（`esp/boot/build_repo_root.sh` 新設。`$HOME` ハードコード撤廃＋`-fmacro-prefix-map`＋`SOURCE_DATE_EPOCH`）で、現在この `.a` に `/home/` を含む文字列は **0 本**、`ar` も deterministic mode（mtime/uid/gid=0）。**なお `s3-ble` は creds を焼かない**（`build/seam-s3-ble/generated/` に `a1_wifi_credentials.h` が無い）ので golden 方針(b) は本件の説明ではない。**この機械単独では判定できないこと**: 当時の 2 台の綴りの実値（段9 側は記録に残るが段8 側の `.a` は現存しない）。再発検出のレシピは記録の 6-1 | 両方 |
| **BL-D-3** | wifi 系 golden がこの PC で再現しない | **解決**（2026-08-07・golden方針(b)） | **LM-C-2 と同一事象**。旧状態: creds がバイナリに焼かれるため原理的に PC 依存だった。**対処: CMake の既定を実 creds ではなくコミット済みダミー値（`esp/boot/wifi_credentials.golden.sh`）に切替**（`-DA1_LIVE_CREDS=ON` で従来どおり実 creds も使える）。10 構成すべてで golden 再現・NC 10/10 発火を実測。詳細 `非公開作業記録/20260807-p23-golden-policy-b/RESULT.md` | 両方 |
| **BL-E-1** | `.bss` 最逼迫 3 構成のヒープ高水位 | **測定・削減とも完了** | **2026-08-07 夜 実測（p17）**。総量 126,976 B に対し `seam-s3-ble` **50,312**（ピア未接続）／`seam-lx6-wifi` **66,912**／`seam-s3-wifi` **67,816・67,848**（2 回。いずれも `CONNECTED` 後）。**2 回の値が 32 バイト違う**ので「67,848 が上限」とは書かない。**2026-08-07 深夜、BLE ピア接続時を追加実測**（本機の Bluetooth アダプタをセントラルに使用）: **50,432**（未接続比 +120B）。⇒ 実測最大は Wi-Fi 系 67,848B のまま（BLE がボトルネックという懸念は否定された）。**この4点を根拠に `ESP_SHIM_HEAP_SIZE` を 124KB→96KB へ削減**（実測最大に対し約31%の余裕を残す。削減量28,672B）。GATE 影響は `seam-s3-ble` の golden 値のみ（re-baseline 済み・4/4 MATCH 確認済み）。記録 `非公開作業記録/20260807-p17-realhw-batch/RESULT.md` §3,§5、`非公開作業記録/20260807-p21-heap-reduction/RESULT.md` | 両方 |
| **BL-E-2** | 製品構成で `del_tsk` が回る手段が無い | 未測定→**実測で確定**（2026-08-14） | **Wi-Fi 製品相当構成（`seam-s3-m5-wifi`）で `esp_shim_task_delete()` は 0 回・`del_tsk` は 0 回**。実機 CoreS3 個体A で 2 種類の実ワークロードを流して同一の結果: (1) T5 probe＝STA 接続→DHCP→scan→閉ポート connect→TCP 16B echo（`t5=PASS_ALL`）、(2) A-4 R-1'＝接続→raw 切断→自動再接続 3 回発行→L2+DHCP 復帰（`a4alt=PASS_ALL`）。両 run とも `deltsk_calls=0`／`deltsk_pend_set=0`／`tsk_reaped=0`／`tsk_live=1`（blob の 'wifi' タスク 1 本が生存）。⇒ 「呼ばれるが `del_tsk` まで届かない」ではなく **そもそも入口に来ない**。**positive control**: 同じ run 内で本物の API（`esp_shim_task_create`/`esp_shim_task_delete`）で 1 本 create/delete すると `calls +1`／`other +1`／`reaped +1`／`live +-0` が観測される（両 run とも期待値どおり）＝**計装は always-pass ではなく、`del_tsk` の機構そのものは健全で、製品のワークロードが駆動しないだけ**。計装は opt-in（`-DA1_DELTSK_COUNT=ON`・`esp/shim/esp_shim.c` の `ESP_SHIM_DELTSK_COUNT` ＋ `m5/app/m5_cores3_eval/m5_deltsk_count.c`）で **golden 10/10 不変**を実測。**BLE 側は実機計数していない**——報告器が m5 の同期出力を要求するため。代わりに静的到達可能性を調べ、in-tree の唯一の経路（`nimble_port_freertos_deinit()`→`vTaskDelete`）は `nimble_port_run()` が戻らないと来ず、それを止める `nimble_port_stop()`／`esp_nimble_disable()`／`nimble_port_deinit()` の**呼出しが本リポジトリのソースに 1 件も無い**＝**構造的に閉じている**ことを確認した（BT コントローラ blob 側 osi の `_task_delete` は未測定）。**「駆動され得ない」の証明ではない**——`Speaker.end()` を呼ぶアプリを足せばその瞬間に駆動される。詳細 `非公開作業記録/20260814-deltsk-measure/README.md` | 実機（CoreS3 個体A） |
| **BL-E-3** | SMP での回収の窓（3 構成とも `TNUM_PRCID==1`） | 未測定→**実機実測（破損は検出されず）** | **2026-08-08 実装・実機実測**。`m5/app/m5_cores3_eval/m5_tsk_reap_probe.c` を新設（opt-in・既定OFF・`-DA1_M5_DELTSK_PROBE=ON`）。本物の生成/削除API（`esp_shim_task_create_pinned`/`esp_shim_task_delete`）をPRC1(driver)/PRC2(victim自己終了)で500回連続往復させた。CoreS3個体A実機（USJコンソール、120秒採取）で実行：生成失敗0・起動失敗0・削除失敗0・生存タスク数最終0・回収数=反復数+1（全て期待どおり）、以降の描画シーケンス・PRC2側hrt計時までクラッシュ/ハングなく到達。**500回では破損は検出されなかった**（「窓が存在しない証明」ではない——検出できる範囲・できない範囲を`非公開作業記録/20260808-bl-e3-deltsk-reap-probe/README.md`§1に明記）。golden 10/10不変 | 実機（CoreS3個体A） |
| **BL-F-1** | 段Y の実害判定（実景） | 進行中→**未決で中断** | **LM-C-5 を見ること**（`CLOSING.md` は M3 を棄却も昇格もしていない）。**2026-08-08 訂正: ここは長らく「LM-N-5 を見ること」と書いていたが誤り**——LM-N-5 は「ISR からセマフォを取れない」で本件と無関係。内容（段Y・M3・`CLOSING.md`）が指しているのは **LM-C-5** である。**M3 棄却（2026-08-14 ユーザー決定に基づく。新ハブでの1回試行も失敗——失敗モード: `INSUFFICIENT_POWER`。詳細は `LM-C-5` の欄・`非公開作業記録/20260814-camera-m3-retry/README.md`）** | 機材（要確認。LM-C-5 の欄も見ること——`CLOSING.md` は R-3 で「主 DUT がこの PC に無い」という前提を撤回している） |
| **BL-F-2** | CoreS3 が消える真因 | 未着手 | 置く（LM-N-1 と同一事象） | 実機 |
| **BL-F-3** | SD の exFAT/FAT16/SDXC・性能測定 | 未着手 | 置く | 機材無し |
| **BL-F-4** | `seam-s3-wifi`/`seam-s3-ble` の実機確認 | **前提が崩れた→実施した** | **2026-08-07 夜 実測（p17）**。「CoreS3 に UART ブリッジが無い」は事実だが、**USJ からコンソールを採れる**（既存台本 `esp/boot/flash_and_capture_m5_cores3_usj.sh` が元々そうしている）。`-DA1_CONSOLE_USJ=ON` で `seam-s3-smp` が `TTSP_RESULT: PASS`、`seam-s3-ble`・`seam-s3-wifi` とも実機で観測できた。⇒ **「機材無し」ではない** | 実機 |
| **BL-F-5** | BT-5 の iOS 暗号化再接続 MIC failure | **既知の制限としてクローズ**（2026-08-11 ユーザー決定） | **LM-D-3 と同一事象**（そちらが正本）。所在はコントローラ blob 内部の 180ms 窓まで確定し、FMP3 側の余地は全方向で潰し切った。再開条件は BLE スニファでの LL 観測。**2026-08-07: 「機材無し」は誤り**——ユーザーは iPhone を所持しており実施可能 | 実機（iPhone 有り） |
| **BL-G-1** | NimBLE の警告 11 件 | 片付け→**確認済み・対処しない（ユーザー決定）** | **2026-08-08 実測**。`seam-s3-ble` を実ビルドし全11件を収集：`-Wunused-but-set-variable`7件（`ble_hs.c:705,887`／`ble_svc_gatt.c:241`／`ble_svc_gap.c:579`／`esp_nimble_hci.c:288`／`os_msys_init.c:185`／`transport.c:553,604`）と`-Wunused-const-variable=`4件（`ble_gattc.c:451`他）——件数は台帳どおり変化なし。**全11件が`esp-idf` submodule（NimBLEホストスタック本体）に存在し、本ポート自前コード（`esp/bt/`）には0件**。符号比較・フォーマット不整合等の実害に繋がる種類ではなく、ロジックバグの兆候は無い。`logtask.c`（`fmp3_core`のpristineファイル）と同じ統治判断——submoduleへのパッチはupstream追従との恒久的乖離になるため、**対処しない**とユーザーが決定した | 両方 |
| **BL-G-2** | lib 台本が `SOURCE_DATE_EPOCH` 未設定 | 再現性の穴 | **対処済み**（0-7a）。移設元は「`build_bt_hal_lib_*.sh`」と書いたが**実測は lib 台本 14 本すべて**だった（`20260805-main-review/README.md` 訂正5）。**2026-08-13 再検証**: 対象は現在16本（0-7a以降に`build_bt_hal_lib_classic_espidf_esp32.sh`・`build_i2s_lib_espidf_esp32.sh`が追加）に増えているが、16本すべてが共通の`esp/boot/build_repo_root.sh`をsourceしており新台本も自動的に追従することを確認（列挙式ではなく1箇所方式のため漏れない）。代表1本（lwip s3）を`.o`ごと削除して再生成→baselineとバイト同一、EPOCH=1000000000でも不変（この`.a`自体にEPOCH依存が無いことを確認——修正は将来の保険）、フラグ機構自体が効くことは合成TUで独立に確認（同値2回で同一sha・異値で別sha）。golden matrix 10/10 MATCH（不変）。詳細`非公開作業記録/20260813-blg2-lib-epoch/README.md` | 両方 |
| **BL-G-3** | リング実装の一本化／Wi-Fi 系統のリング移行 | **完了**（段1/段2/段3 すべて完遂。2026-08-15） | **旧「やらない」の理由（`.a` 再生成と m5 系 golden）は本項目の後半（Wi-Fi 移行）には当たらないことが実測で分かった**——Wi-Fi 系統の `esp_shim_queue_*` 利用者は **in-tree の `esp_wifi_adapter.c` ただ 1 本**で、事前生成 `.a` は 1 つも参照していない（12 preset のリンク集合を `nm -u` 全走査）。もう 1 つの保留理由「T-1 未解決」も golden 方針(b)（BL-D-3）で消滅済み。**実装の全数（機械列挙）**: (1) `esp_shim_queue_*`（DTQ 実体・**リングではない**）、(2) `esp_shim_ring_*`（`esp/shim/esp_shim_ring.c`）、(3) `m5_que_*`（`m5/shim/m5_kernel_shim.c`）、(4) `xRingbuffer*`（`esp/bt/classic/ringbuf_shim.c`・**API が別物**＝可変長バイト列。統合対象外）。⇒ **同じ役目を負うのは 3 系統**。**段1（Wi-Fi 系統 → `esp_shim_ring_*`）を完遂**: 写像先を無条件に移し（マクロ分岐を作らない＝H4 第2段の教訓）、`esp_shim_queue_*` の利用者は **0** になった。動機は実測に基づき 2 点——(a) `_queue_send_to_front` が旧実体で `(void) to_front;` と黙って捨てられ FIFO に落ちていた**潜在バグ**、(b) 系統の一本化。**「ISR 受信不能の穴を塞いだ」ではない**: Wi-Fi の OSA ABI に `_queue_recv_from_isr` は**存在せず**、実機でも `esp_shim_isr_ctx_ectx_q_recv` は 2 ワークロードとも **0**（BL-E-2 の run と同じ採取）。検証: 実機 CoreS3 個体A で T5 probe `t5=PASS_ALL`（PC 側 echo サーバでも 16B echo を独立確認）・QEMU 全件 **FAIL=0**（`PASS=54 DONE=6`）・リング側カウンタ全健全（`create_fail`/`send_full`/`waiter_conflict`/`recv_nowait_ctx`/`wake_deferred` いずれも 0）。**golden は宣言どおり 6 構成が動き 4 構成（`s3-smp`/`lx6-smp`/`s3-ble`/`s3-m5`）はバイト不変**、更新後 10/10 MATCH。**予測が外れた点も記録**: 「ヒープ純減」と見込んだが実測は **+72 バイト**（高水位 76,864→76,936 B。差は 0.1% 未満・原因未特定）。**残り**: 段2（`m5_que_*` の統合。`libsdspi.a`/`libi2s.a` 再生成と m5 系 5 preset の golden 更新を伴う＝旧「やらない」の理由が**残っているのはここ**）、段3（DTQ 実装の撤去。`-ffunction-sections` が無く `esp_shim_isr_ctx.c`/`bt_shim.c` の参照を先に外す必要・`SHIM_QSEM*` は `AID_SEM(28)` に触る）、および ~~**LX6 実機での段1 確認**（golden は更新したがビルドまで）~~ **→ 2026-08-14 同日に LX6 実機（Core Basic）で非退行を実測**——リングのみのリンクを nm で確認し、T5 判定 N1〜N6 全 PASS（`非公開作業記録/20260814-par-verify/`）。詳細 `非公開作業記録/20260814-ring-unification/{AC.md,RESULT.md}`。**2026-08-15（段2 の準備まで。実装は 1 行も入れていない）**: ユーザー承認のうえ段2/段3 に着手し、**判定基準を `AC.md`「追記（2026-08-15）」へ先行固定**したところで区切った。済んだのは (i) base の golden matrix 実測＝**10 MATCH ＋ 3 NO_ABSOLUTE_GOLDEN**（`logs/50-matrix-base-stage2.txt`）、(ii) 変更が届く構成を `build.ninja` 実測で確定（`.a` が届くのは `seam-s3-m5-factory`＝sdspi+i2s と `seam-lx6-m5-factory`＝sdspi のみ。**LX6 factory は `libi2s.a` をリンクしていない**）、(iii) **`m5_que_*` と `esp_shim_ring_*` の意味論差の全数**＝段2 の前提条件 (ii)（**等価 4・改善 4・退行リスク 4**。リスクは枠 8 の Wi-Fi/BT との共有・失敗告知が `m5_log_now` から `syslog` へ・待ちが 50ms スライスに刻まれる・2 コアでロックを共有する。全件に実機での観測手段を割当済み）、(iv) 段3 の下調べ（`esp_shim_queue_recv_from_isr`/`_msg_waiting_from_isr` は **in-tree 呼出し元 0 件**、`bt_shim.c` の `esp_shim_queue_flush_pending()` が 2 箇所＝**当初見積りより軽い**）。**ソース・CMake・`CMakePresets.json`・`esp/lib/*.a` は 1 バイトも触っていない**（`.a` の退避も不要だった）。副次的な実測: `m5_que_*` が最終 ELF に残るのは factory 2 構成だけで、`seam-s3-m5`/`seam-s3-m5-wifi`/`seam-lx6-m5-wifi` では `--gc-sections` で既に落ちている⇒撤去してもバイト不変**と予測**（未実測）。区切りにあたり両板を golden へ復旧済み（CoreS3=`seam-s3-m5` `2fb7bc66…`／Core Basic=`seam-lx6-m5-wifi` `e42342ac…`。いずれも起動・クラッシュ 0 件を採取ログで確認）。再開の入口条件は `RESULT.md` §14。**2026-08-15（段2・段3 を完遂＝本項目は完了）**: **キュー実装の系統は 3 → 1 になった**（残るのは `esp_shim_ring_*`。`xRingbuffer*` は API が別物＝可変長バイト列で対象外）。**段2**（`b0b8d7e`＋`db402a2`）: `m5/compat/freertos/queue.h` の写像先を `m5_que_*` → `esp_shim_ring_*` へ無条件に移し、`m5_que_*` の実装を撤去。事前生成 `.a` 4 本（libsdspi/libi2s の S3・LX6）を再生成した——**旧「やらない」の理由だった再現性は実演で潰した**（無改変の台本で作り直した `.a` が木の中身と 4/4 バイト同一・変更後も同一入力 2 回で一致）。golden は宣言どおり factory 2 構成だけが動き、`seam-s3-m5`/`seam-s3-m5-wifi`/`seam-lx6-m5-wifi` は**予測どおりバイト不変**。実機: CoreS3 factory の VERDICT 23 行が段2 前の基準線と**本文まで完全一致**（SDXFER 8/8・H4 再現 0）。リングのカウンタは `create_fail=0`、**`recv_isrctx=1356`＝非タスク文脈での受信が実際に成功している**（写像先が ISR 経路で働いていることの直接証拠）。ただし **S3 factory の `create` はプール上限 `ESP_SHIM_RING_MAX(8)` ちょうど**で余裕 0（失敗していないので AC の規定に従い枠は変えていない。1 本増えたら落ちる）。**段3**（`584298f`）: `esp_shim_queue_*`（DTQ 実体）を実装ごと撤去。撤去前に 13 preset のリンク集合を `nm -u` で全走査して利用者が撤去対象 3 関数だけであることを確認し、撤去後は 13 構成すべて 0 件。`esp_shim_dtq.c` はファイルごと削除、`esp_shim.cfg` の `SHIM_QSEM1..16`/`SHIM_DTQ_AID_GUARD`/`AID_DTQ()` と `esp_shim_cfg.h` の `ESP_SHIM_NUM_DTQ`/`ESP_SHIM_DTQ_CNT` も削除（**`AID_SEM(28)` の数は 1 も動かしていない**——消えたのは静的セマフォで、AID のガードは `SHIM_TIMER_SEM`/`ESP_TIMER_SEM` が満たす）。golden は宣言どおり 9 構成が動き 4 構成（`s3-smp`/`lx6-smp`/`p4-smp`/`s3-m5`）はバイト不変、matrix は 10 MATCH ＋ 3 NO_ABSOLUTE_GOLDEN。QEMU 61 件は段2 と件別一致・FAIL=0（**ただし smp variant は `esp_shim.cfg` をリンクしないので cfg 変更の射程には届いていない**）。実機: CoreS3 で T5 probe を 2 回とも `t5=PASS_ALL`（PC 側 echo サーバの独立ログつき）。回収 text −2.7〜−6.9KB / bss −0.5〜−1.0KB。**残件（本項目の外）**: (a) **`seam-lx6-m5-factory` の SD-over-SPI が現行 HEAD で動かない**——2026-08-08 の LX6 割込みスロット 4→1 の帰結で、LCD が唯一のスロットを先に取るため SD の `esp_intr_alloc` が `ESP_ERR_NO_MEM` になる（段2 の**前**に採った基準線で既にこうなっていた＝リング統一とは無関係。今日 factory を実機で撃って初めて分かった）。(b) BLE/BT Classic の実機非退行は**未確認**（実機許可外。段3 で最も .text が減ったのは `seam-s3-ble`）。(c) セマフォ側の ISR 文脈の穴は残っている。詳細 `非公開作業記録/20260814-ring-unification/RESULT.md` §17-§31。**2026-08-15 C-3段4 で定量化**: 実BLEワークロード（4a58・接続確立＋GATT notify 23件送出fail=0・約16秒間の購読維持）で`from forbidden ctx`診断は0件——「受容（実害なし）」と判定した。射程は限定的（1回・60〜75秒・coex（Wi-Fi+BLE同時）は未測定・ISR文脈からのtake呼出しが実際に発生したかは分離できていない）。詳細`非公開作業記録/20260815-c3-smallitems/item4-isr-sem-ectx-quantify.md`。**2026-08-15 追記（残件(b)のうち BLE 分を解消）**: ユーザー許可で 4a58 DevKitC（本セッション初使用、指紋照合済み）へ現行 golden `seam-s3-ble`（sha256=`8325e783…`）を実機焼込みし非退行を確認した。判定は BL-H-6 期（`非公開作業記録/20260811-blh6-dynisr/README.md`）の実測値をそのまま AC として踏襲——動的ISR 6本登録（線00/01/02/03/23/27、erid すべて正値）・advertising成立（`FMP-ESP32S3-BLE`）・L3(線23)割込みレート30-32回/秒・Wi-Fi系(線0)発火0・64秒間クラッシュ/再起動/adv停止なし、の6項目すべて一致（**FAIL 0件**）。**BT Classic（`seam-lx6-btclassic-spp`）は今回の射程外のまま未確認**（LX6板が要る）。詳細 `非公開作業記録/20260815-ring-ble-verify/{AC.md,README.md}`。**2026-08-15 追記（残件(d)＝C-2で解消）**: §20-1（`非公開作業記録/20260814-ring-unification/RESULT.md`）が記録した「S3 factory の実測 `create=8`＝プール上限ちょうど・余裕0」を解消した。**利用者を機械列挙**（13 preset を `build.ninja` で走査、`esp_shim_ring.c` が届くのは9構成・不変4構成`s3-smp`/`lx6-smp`/`s3-m5`/`p4-smp`——`seam-p4-smp`は実測でも届かないことを確認）した上で、コンポーネント単位の同時本数を `esp-idf` ソースから実測（SPI Master 2＋SDMMC event 1＋I2S 1＋Wi-Fi推定4=8＝S3 factoryの実測と一致。NimBLE推定2・BT Classic Bluedroid推定6）。**新枠 = 現行実測最大8 + BLE+WiFi近未来2 + 段7a hosted近未来見積り4 + 明示的余裕2 = 16**（導出表はC-1と同型で `esp/shim/esp_shim_ring.c` の `ESP_SHIM_RING_MAX` 直上コメントに常駐）。メモリ単価は実測 sizeof=32B（nm実測）、8→16で`.bss` +256B（無視できる規模）。golden: base 11 MATCH+2 NO_ABSOLUTE_GOLDEN→宣言どおり9構成が動き4構成はバイト不変を実測→更新後11 MATCH+2 NO_ABSOLUTE_GOLDEN（形不変）。実機CoreS3個体Aでnew golden `seam-s3-m5-factory`を実行し、VERDICT 23行が段2基準線と**本文まで完全一致**、`[RING] create=8・create_fail=0`（旧MAXでは余裕0だったのが新MAXで**余裕8**に）。板は`seam-s3-m5`へ復旧。詳細 `非公開作業記録/20260815-ring-max-expand/README.md`。BL-G-3は全残件（a〜d）のうちa/b(BLE分)/dを解消、b(BT Classic分)/cは引き続き未解決。 | 両方 |
| **BL-G-4** | Cardputer | 未着手 | 機材が無い | 機材無し |
| **BL-A-1** | main への rebase／ブランチ統合 | 運用 | **完了**（2026-08-07 実測: `feature/dynamic-creation` は存在しない＝マージ済み） | 両方 |
| **BL-A-2** | pin 更新（上流の連絡待ち） | 運用 | 待つ（`PIN-DECISION-20260804.md`） | — |
| **BL-H-1** | LX6 SMP合成の割込み線衝突（`ESP_SHIM_INTR_LINE1=13`＝`XT_IPI_INTNUM`） | 現行バグ→**解決** | **2026-08-08 対処**。割込み確保シムのスロット数をチップ単位（S3=4・LX6=1、LX6の実要求はSD-over-SPIの1本のみと実測）に再設計し、IPIとの衝突を構造的に解消。golden 10/10不変 | 両方 |
| **BL-H-2** | M5CRIT（`esp_shim_m5_enter/exit_critical`）が大域ネストカウンタで2コア非安全 | 現行バグ→**解決（範囲限定）** | **2026-08-08 対処**。`esp_shim_xcore_crit.h`（per-core nest/saved、mux=NULL運用）へ載せ替え。直したのは割込み状態退避の破損（B-3型）のみ——**コア間相互排他は「M5はコア0固定」規約に依存したまま**（構造的保証ではない）。golden 10/10不変・NC 10/10発火・QEMU 54/6/0。**2026-08-15 C-3段5でmux=NULLを解消**——M5QUE/ATOMIC64と同型の実mux（`esp_shim_m5_crit_mux`）へ載せ替え、コア間相互排他が規約非依存になった。1コアgolden不変・2コア合成（LX6/S3）ビルド成功・mux配線をnm/逆アセンブルで確認。実機2コアは未実施（該当板の割当がなかったため）。詳細`非公開作業記録/20260815-c3-smallitems/item5-m5crit-mux.md` | 両方 |
| **BL-H-3** | LX6 SMP+m5-wifi合成がDRAM溢れ（`-DA1_SMP_EXPERIMENT=ON`時139,316B超過） | 未着手→**実在しなかった** | **2026-08-08 判明**。BL-H-2検証時の隔離ビルドコマンドが`-DA1_M5_WITH_CAM`を明示していなかったため、golden presetが暗黙に効かせる`OFF`（カメラスタブ差替・168,960B節約）が効かず、実カメラの`frame_buf`(153,600B)等を含んだまま2コア化した見かけ上の溢れだった。`-DA1_M5_WITH_CAM=OFF`を明示すれば2コア化の純増分は+84B程度（1コアgoldenのDRAM margin 79,332Bに対し無視できる規模）で、`app_xip.bin`まで正常にリンクできることを再現確認済み。コード・リンカスクリプトいずれも無改変。詳細`非公開作業記録/20260808-bl-h3-dram-overflow-was-cam-flag/README.md` | 両方 |
| **BL-H-4** | `m5_cores3_eval/qemu` ハーネスが壊れている | 未着手→**解決（範囲限定）** | **2026-08-08 解決**。ハーネスを既定`TNUM_PRCID=1`へ変更（IPI/SMP自体の検証コードはこのハーネスに元々無く、2コアはtest(F)専用だった）。test(A)-(E)は無改修で1コア分岐（実際に出荷される経路）を検証、test(F)（PRC2からの規約違反検出）はBL-H-2で検証対象自体が消えたため`#if TNUM_PRCID>=2`で除外。副次的に発覚したIRAM溢れ（7,604B、TNUM_PRCID変更とは無関係・M5GFX/M5Unified側のコード増加による蓄積）は`m5_qemu_sram.ld`のIRAM/DRAM境界を8,192B調整して解消。`M5_QEMU_DIAG=stage1`でtest(A)-(E)全項目のPASSを直接確認、NC=1/2/3すべて期待どおりFAIL、golden 10/10 MATCH不変。詳細`非公開作業記録/20260808-bl-h4-qemu-harness-fix/README.md` | 両方 |
| **BL-H-5** | Arduino互換ファサード層（T1 Serial〜T5 WiFi） | **T1〜T5 完了＝段階表の全段完了**（2026-08-13。CoreS3・**LX6（M5Stack Core Basic）とも実機実測でT1/T2/T4/T5 すべて PASS_ALL**。T3 のみ LX6 対象外＝CPU 線の再選定が要る。旧記載の「LX6 は T1/T2 のみ PASS・T4 判定保留・T5 未実測」は同日中に解消した——根本原因は ROM 予約 SRAM1 と `.bss` の重なりで、`非公開作業記録/20260813-lx6-i2c-hang/` を読むこと） | 段階表は決定済み（`非公開作業記録/20260805-arduino-p4-scope/DECISION.md`）。**2026-08-13 に T1（Serial TX/delay/millis/micros）を実装し実機で全 PASS**（`非公開作業記録/20260813-arduino-t1/`。`arduino/` 新設・`A1_ARDUINO_T1`/`A1_ARDUINO_T1_PROBE`いずれも既定OFF・golden 10/10 MATCH。CoreS3個体Aで判定表6件 PASS_ALL、delay(100)実測100,013us・delayMicroseconds(1000)実測1,003us）。**T1で出さなかったもの**: Serial RX（スタブ。SIO受信口の選定が要る＝T1.5）・String・baud解釈。**T2(GPIO)も同日完了**（`非公開作業記録/20260813-arduino-t2/`。読返し・交差negative control・プル両方向すべて実機PASS_ALL、T1回帰なし、golden 10/10 MATCH）。**T3(attachInterrupt/detachInterrupt)も同日完了**（`非公開作業記録/20260813-arduino-t3/`。**BL-H-6で既定化した動的ISRの最初の外部利用者**——初回attachで`acre_isr`登録(実測erid=7)＋`intr_matrix_set`でGPIOソース16をINT18へ配線。線の選定は**INT18**(EXTERN_LEVEL・L1・S3未使用)で段9 RESULT 6節の残課題を解消——線17=USJコンソール・19-21=L2配送未整備・22=EDGE型のため除外、段9の{29,22}は「ソフト起動可能な線」当時スコープの選定であり外部ソース配線には18が正しい。G8自己駆動probeでRISING=5/FALLING=5/CHANGE=10/detach後=0(negative control)すべてPASS_ALL、診断カウンタ完全整合(dispatch=20=handler呼出、orphan=0)、T1/T2回帰なし、golden 10/10 MATCH。**T3で出さなかったもの**: ONLOW/ONHIGHの実測(実装済み・自己駆動ではレベル型を解除できず未実測)・LX6対応(CPU線18はUART——CMakeがS3限定FATALで弾く。LX6は線の再選定から)・ISR文脈からのattach(acre_isrがタスク文脈のみ)）。前提の動的ISR登録（`acre_isr`/`ENA_DYNISR`）は段9で実証済み（`非公開作業記録/20260805-dcre-stage9-dynisr/`、DYNISR_SUBSTRATE_OK）。**T4(Wire/SPI)も同日完了**（`非公開作業記録/20260813-arduino-t4/`。Wire=`m5::I2C_Class`（Wire=Ex_I2C/PortA・Wire1=In_I2C内蔵）、SPI=スタブbus_initialize直呼び+lgfx beginTransaction+自前32bit転送コア。実機で内蔵バスAW9523B ID読取(0x23)・空きアドレスNACK・PortA空バス・G8ループバック全echo、すべてPASS_ALL。cfg変更なし・golden 10/10 MATCH。**実装中に胴体のバグ/作法を2件確定**——(1)lgfx i2cのNACKは遅延検出でstop()に表面化（scanIDがstart&&stopなのはこのため。endTransmissionの写像はstop失敗→2が正しい）、(2)lgfx spi::readBytesはW0レジスタへmemcpyで書くため非アラインsrcでバイトストアに落ち0が送信される（W0はバイト書き不可。表示はBus_SPI別実装で動いており、common.cppのspi::readBytesは本ポートで走ったことが無かった——同一ブートの対照計装で確定、`M5_ARDUINO_T4_DIAG`）。**T4で出さなかったもの**: SPI3ホスト（m5スタブがSPI2固定）・DMA・64B超単発・LSBFIRST・Wireスレーブ・LX6実測）。**T5(WiFi/WiFiClient)も同日完了＝これで段階表(T1〜T5)は全段完了**（`非公開作業記録/20260813-arduino-t5/`）。**対象は m5+wifi 合成（`seam-s3-m5-wifi`）のみ**——顔(C++クラス)はC++ランタイムを要し、胴体(esp_wifi/lwip)はwifi側のincludeを要し、その両方が同居するのは合成構成だけ（CMakeが`A1_M5_WIFI`必須でFATAL）。**2層構成**: C胴体`arduino/core/{arduino_wifi.c,arduino_net.c}`は`_seam_wifi_srcs`側、C++の顔`{WiFi,WiFiClient}.{h,cpp}`とprobeは`_m5uni_cpp`側（hal_stubのstdlib.hがlibstdc++と衝突する既知の境界を跨がせない）。init列は`esp/app/wifi_sta.c`の写しで**同ファイルは無改変**（golden側）、probeは`m5_cores3_eval.c`で`wifi_sta_run()`の**代わりに**呼ぶ（両方走らせるとesp_wifi_initが二重になる）。実機PASS_ALL（CoreS3個体A・run2）: begin前ベースライン/接続(WL_CONNECTED+IP)/scanに自分のAPが居る(9件・RSSI -55)/閉ポートconnect失敗(NC)/5001番へ16B送受信の内容一致——**PC側echoサーバのログでも独立に確認**。golden 10/10 MATCH・cfg変更なし。**実装中に確定した知見2件**——(1)**DHCP再試行の「簡約」が遅延そのものの原因になる**: 8秒毎・link down 200msに簡約したrun1はN-2 FAIL（25秒でIP未取得）だったが、**同じ板・14分後の対照**（同ツリーを`T5_PROBE=OFF`で建て純正`wifi_sta_run()`を走らせた採取）は**再試行0回**でboundしており、この環境のDORA所要は数秒〜10秒。8秒で叩くと`dhcp_release_and_stop()`が進行中のDORAを毎回破棄する⇒wifi_sta.cと同値(10秒毎・down 500ms)へ戻してPASS。(2)**`available()`が常に0だった**: lwIPの`lwip_ioctl`の`case FIONREAD:`は`#if LWIP_SO_RCVBUF || LWIP_FIONREAD_LINUXMODE`の中にあり本ポートの`lwipopts.h`はどちらも未定義。run1は**N-5がPASSしたのに`available=0`の直後に`read=16`**という矛盾を残していた（判定式がavailableを見ていなかったため通った＝**PASSしたが正しくなかった**実例）。lwipopts.hはgolden側なので触らず`MSG_PEEK|MSG_DONTWAIT`の覗き見(上限128B)へ変更。**T5で出さなかったもの**: ホスト名指定のconnect（`LWIP_DNS=0`）・WiFiServer/WiFiUDP・APモード・onEvent・自動再接続・setSleep・静的IP・LX6実測・純wifi構成への展開（C++ランタイムが無い）。**残件**: N-2の余裕が6.2秒しかない（run2実測: IP取得18.8秒/予算25秒）——修正で消えた欠陥ではなく**環境のDHCPが遅いこと**の測定値で、runによっては25秒を超えうる（n=1のPASSしか主張していない）。**段階表は全段完了。配布形態は 2026-08-13 に決定**——薄い配布形（examples+手順+manifest pin、バイナリ同梱なし）の別 repo `fmp3_esp_idf_arduino`（ユーザー指名）。staging 作成済み（初版 0.1・公開スナップショット 3225afb を pin、`非公開作業記録/20260813-arduino-dist-repo/`）。公開済み（2026-08-13、https://github.com/exshonda/fmp3_esp_idf_arduino、main=90a239d）。 **2026-08-13 に LX6（無印ESP32・M5Stack Core Basic 主検証機 `xx:xx:xx:xx:5c:64`）で実機実測した**（`非公開作業記録/20260813-arduino-lx6/`。判定表は実装より先に固定し、実測後は AC.md §7/§8 へ追記——期待値は1つも書き換えていない）。**結果: T1=PASS_ALL（4回の採取すべてで再現）／T2=PASS_ALL／T4=判定保留／T5=未実測／T3=対象外。**すなわち「胴体は S3/LX6 共通」は **T1・T2 については実測に変わったが、T4・T5 についてはまだ主張できない**。**コンパイルが通らなかったのは `arduino/core/SPI.cpp` の2行だけ**で、他の胴体（arduino_time.c/arduino_gpio.c/Wire.cpp/arduino_wifi.c/arduino_net.c/WiFi.cpp/WiFiClient.cpp）とCMakeは無改変で載った。SPI.cpp の差分は2点——(1)**ホストがチップで違う**（S3=SPI2/FSPI・LX6=SPI3/VSPI。m5のバス初期化スタブがチップごとに別ファイルで`host_id`を無視し各1ホスト固定。合わせないと「配線はVSPI・レジスタはHSPI」の無音の不一致になる）、(2)**転送レジスタが違う**（LX6は`SPI_MOSI_DLEN_REG`+`SPI_MISO_DLEN_REG`の2本・`SPI_UPDATE`無し・`SPI_USR`=BIT(18)・W0=base+0x80／S3は`SPI_MS_DLEN_REG`1本・BIT(24)・W0=base+0x98）。判別は lgfx と同じ`CONFIG_IDF_TARGET_ESP32`を使う——**`TOPPERS_ESP32_LX6`は使えない**（カーネルヘッダ`chip_stddef.h`の中にあり、kernel.hをincludeしないC++ TUからは見えない。実測で確認）。全二重なのでLX6では**MISO_DLENも書く**（lgfxの`writeBytes/readBytes`はMOSI_DLENしか書かないが、それらはT4で既に排除済み）。**弱めた判定2件（黙って弱めていない）**: (a)**B-3（プル判定）を2本からG5の1本へ**——候補6本のプル掃引をIO_MUX読み戻しつきで実施し、**IO_MUXは6本すべて期待どおり変化**（FUN_PU/FUN_PDが正しく立つ）＝ファサードとスタブは正しい、**G5だけが追従**（positive control成立）、G2/G13がLOW・G16/G26がHIGHに**外部で保持**されていると確定。直したのは判定の期待値ではなく試験治具（どのピンで観測するか）で、胴体（arduino_gpio.c/m5_gpio_stub.c）は無改変。B-1/B-2はピンを駆動して読み返すので外部プルの影響を受けずG16/G13のまま。(b)**W-2の「既知の中身」を固定バイト完全一致から値域＋安定性＋1ビットへ**——この個体のI2Cデバイスは**0x75(IP5306)の1個だけ**（掃引実測。素のBasicでIMU/RTC非搭載）で**IDレジスタが無く**、安全に書けるレジスタも無い（0x00はboost/charger制御＝電源が落ち得る）。実測 v78=0x00・v70=0x19 により、**「上位ニブルの値域」だけでは「常に0x00を返す」偽実装を殺せない**ことが確定し、効いているのは「v70 bit3=充電中」の側だと分かった（弱めた判定の中でどの条件が働いているかまで確認できた）。なおW-4は**Core Basicでは Port A と内蔵バスが同一ピン(21/22)**（`M5Unified.cpp:122`）で「空バスのNACK」が原理的に成立しないため、port1で「実在アドレスで0・空きアドレスで2」の2点を要求する形に変えた（S3の1点より判別能力は高いが、同じものを見てもいない）。**この作業で新しい欠陥を1件見つけた（T4/T5の判定を止めている）**: `A1_ARDUINO_T*`をONにすると**最初のI2Cトランザクションでmain_taskが停止することがある**。停止点は共通で、run1/run3はT4のWire経路（W-1直後＝最初の読み）、**run4はT4をOFFにしてもM5GFX自身のautodetectのI2C**で止まる⇒**Wire/SPIファサードは原因ではない**。`A1_ARDUINO_LX6_DIAG=ON`のrun2だけが完走し、そこでは**T4判定表6項目すべてPASS**（VSPIループバックのecho 0xA5/0x5B/0xC3/0xBEEF/0xDEADBEEF一致、未配線NCは0xFF）だった——1回通ったことは動く証拠ではあるが**合格の主張には足りない**。停止中も`[HB] alive`は10秒毎に出続ける（止まっているのはmain_taskだけ）。**golden `seam-lx6-m5-wifi`（sha 622b2d64…）は同じ板で完走する**（表示init・60秒運転・`wifi_sta_run`復帰まで。対照実験で実証）ので板の故障ではなく、**goldenも汚していない**（`A1_ARDUINO_T*`はすべて既定OFF）。**根本原因は特定できていない**——容疑は`m5/shim/m5_idf_stubs.c:239`の`rtc_clk_cpu_freq_get_config`がLX6でも**S3用マクロ`TOPPERS_S3_CPU_FREQ_MHZ`**を返しており lgfx の I2C SCL 分周がこの値から作られること、および lgfx `i2c_wait()`の打ち切り時間が同じ分周レジスタから作られること（**どちらも未検証の推測**。引き継ぎ手順は AC.md §8-6）。**副産物として`m5_route_u0txd_portc()`（`m5/shim/m5_diag_core.c:582`）がLX6では別ピンを撃っていることを実測で確定した**——S3のレジスタ番地をハードコードしており、LX6では`GPIO_FUNC17/18_OUT_SEL`のつもりが**`GPIO_FUNC26/27_OUT_SEL`**に、IO_MUXの+0x48/+0x4cが**GPIO4/GPIO16**のパッドに当たる（`GPIO_ENABLE_W1TS`のbit17/18だけは両世代共通なので**G17/G18がLOW駆動になる**）。⇒ LX6では「Port CへのU0TXD複製」は成立しておらず、`m5_cores3_eval.c:175`の該当ログはLX6では嘘。**golden側ソースなので本作業では直していない**（LX6は本体UART0で採れているので実害なし）。**非回帰**: `PRESETS=ALL`で**10/10 MATCH**（DIFF 0）。**残件**: (1)T5のLX6実測（最優先）、(2)T4のLX6判定の確定、(3)上記I2C停止の根本原因、(4)`m5_route_u0txd_portc()`のLX6不整合、(5)T3のLX6対応（CPU線の再選定）、(6)`SPI.cpp`を触ったのでCoreS3でのT4再実測（本作業では机上照合のみ＝実測ではない）。 **2026-08-13（同日・後続タスク）に上記「I2C 停止」の根本原因を突き止めて修正し、LX6 の T4/T5 を確定させた**（`非公開作業記録/20260813-lx6-i2c-hang/`）。**原因は I2C でも lgfx でもなかった**——LX6 の flash-XIP リンカ（`esp32_xip_m5_wifi.ld:38`、DRAM 0x3FFB0000+0x48000）が **ESP-IDF の言う ROM 予約 SRAM1（0x3FFE0000〜）をアプリの `.bss` へ配っており**、その中に在る ROM の `g_ticks_per_us_pro`（**0x3ffe01e0**、`esp32.rom.ld:1368`。ROM の `ets_delay_us()`＝`esp_rom_delay_us()` が読む語）が**アプリ/blob の変数に上書きされる**。⇒ どの変数がその語に載るかは**ビルドごとに変わり**、書込みが起きた瞬間にすべての `esp_rom_delay_us()` が壊れる。`A1_ARDUINO_T*` 版では 0x3ffe01e0 が `.bss.M5`（M5Unified の大域 `M5`）の中に落ちており、実機観測で main_task 開始時 `0xa0`(=160) → T4 probe 突入と同時に **`0x3ffe00ac`**（`M5` 自身を指すポインタ）へ化けた。この値だと `delayMicroseconds(2)` は **13.42 秒**、1000us 刻み 1 つは **26.03 秒**回る。lgfx の `i2c::init()` は `i2c_new_master_bus()` の前に `i2c_stop()` で `delayMicroseconds(2)` を最低 5 回呼ぶ⇒**約 67 秒**（＝旧記録の「Wire.begin に約 60 秒」）、続く**読み**は `readBytes()` が `delayMicroseconds(最大 8192)` を呼ぶので採取窓を超える⇒「停止」。**書きが通って読みで止まっていた**のも、`writeBytes()`/`i2c_wait()` が `micros()` 打ち切りループで回り `delayMicroseconds` を呼ばないため。**「DIAG=ON の run2 だけ完走した」も同じ欠陥**で、run2 は逆に**速すぎる**側に壊れていた（同ログの 60 秒 liveness ループに 1Hz 周期ハンドラの `[HB]` が1 行も挟まっていない＝ROM 遅延が 6 倍以上短かった。golden 対照では 6 行挟まる）。**旧・容疑2件（`rtc_clk_cpu_freq_get_config` が S3 マクロを返す／`i2c_wait()` の打ち切りが伸びる）はどちらも棄却**（LX6 でもフォールバック値は 160 で実クロックと一致し、かつ lgfx は classic ESP32 では `src_clock=80MHz` 固定枝を通る）。**修正**: LX6 の `ets_delay_us()` を ROM 版から自前実装（CCOUNT ベース・周波数は `.data` に保持）へ置き換えた（`fmp3/target/esp32_devkitc_gcc/target_kernel_impl.c`。`esp32.rom.ld` は `PROVIDE` なので強い定義 1 つでアプリ・シム・Wi-Fi/BT blob の全参照がこちらへ解決される）。リンカ側で重なりを無くす案は DRAM が 55KB 足りず入らない（`ESP_SHIM_HEAP_SIZE`=96KB が穴の上下どちらにも入らない）。**positive control 済み**——修正前ビルドで「毎秒 160 へ戻す」だけで T4=PASS_ALL・全経路完走（`A1_LX6_ROMDATA_FIXUP`）、修正後は語が壊れたままでも完走する。**判定**: 素のビルドで **2 回連続** T1/T2/T4/T5 すべて PASS_ALL（T5 の N-5 は PC 側 echo サーバのログでも独立確認）。**期待値は 1 つも書き換えていない。****旧記載の「golden を汚していない」は症状としては正しかったが原因としては誤り**——`seam-lx6-wifi` は同じ語が Wi-Fi blob の `g_cnxMgr` の中、`seam-lx6-m5-wifi` は `netif_esp32s3.o` の中、`seam-lx6-m5-factory` は SD バッファ `m5_sd_b1` の中に在った（`seam-lx6-smp` だけ `.bss` が 0x3FFE0000 に届かない）。**golden への影響**: 修正は LX6 ターゲット層なので **LX6 4 構成の golden が動き**（`build.ninja` で「変更が届く構成／届かない構成」を実測。S3 7 構成は MATCH で不変）、`CMakePresets.json` へ新値を既存記述を消さずに追記のうえ、絶対 golden を持つ **10 構成すべて MATCH** を再確認した（`seam-lx6-smp` 32d415d4→b5a4a327・`seam-lx6-wifi` 3e8a7f68→6e3be9ac・`seam-lx6-m5-wifi` 622b2d64→f66e6c48・`seam-lx6-m5-factory` 2dca8fd5→a3a5e838）。新 golden `seam-lx6-m5-wifi` の実機完走も確認済み。**残る危険（未解決）**: ROM 予約域とアプリ `.bss` の重なり自体は残っており、本修正が外したのは「`ets_delay_us` が読む 1 語」だけである（ROM 関数が内部で読む他の ROM データ、および ld が 0x3ffe0000 と宣言する `_xtos_exc_handler_table` は今も踏まれ得る）。**残件の更新**: 旧残件 (1)(2)(3) は解消。(4) `m5_route_u0txd_portc()` の LX6 不整合、(5) T3 の LX6 対応、(6) CoreS3 での T4 再実測、および新規 (7) ROM 予約域の重なりそのもの、(8) `rtc_clk_cpu_freq_get_config` スタブの LX6 値が事実として誤り（現状どの経路も参照していないので未修正）。 **2026-08-14: 残件 (5)「T3 の LX6 対応」を解消した**（`非公開作業記録/20260814-arduino-t3-lx6/`。判定表は実装前に固定）。**CPU 線は LX6=INT17／S3=INT18**——EXTERN_LEVEL・レベル1 の線を一次情報（`core-isa.h:373-442`）で棚卸しし、0-3=Wi-Fi blob・4=`ESP_SHIM_INTR_LINE0`・5/7/8=BT blob・6=tick・13=IPI・18=UART0 コンソール（`target_serial.h:87`。LX6 は `TOPPERS_S3_CONSOLE_USJ` が立たないので `#else` 枝＝18）を除外、9/12 は空きだが **blob の動的選択範囲 1〜15 の内側**（`esp_shim_cfg.h:425-429` の設計原則）なので見送り、19-21 は L2 配送未整備、10/22/28/30 は EDGE 型、23/27 は BT L3 ⇒ **17 だけが残る**（1〜15 の外側でもある）。S3 と LX6 は「相手のチップがコンソールに使っている方」を採る形になった。**実機 PASS_ALL（Core Basic 主検証機・1 回目の採取で全 PASS）**: G16 自己駆動で RISING=5／FALLING=5／CHANGE=10／detach 後=0（negative control）、診断カウンタ完全整合（dispatch 起動=20=handler 呼出、orphan=0）、同一バイナリで T1/T2 も PASS_ALL（回帰なし）。動的 ISR の erid は 2（LX6 は BL-H-6 の既定 dynISR が線 0-3/5/7/8 を先に取るため S3 の 7 とは違う番号になる）。実装: `arduino/core/arduino_interrupt.c` をチップ分岐（`CONFIG_IDF_TARGET_ESP32`）にし、**線の衝突をビルド時に `#error` で機械照合**（tick/IPI/コンソール/`esp_shim_intr` 全スロット。`esp_shim_intr_lines.h` と同じ作法で、参照定義が見えないときも `#error` にして検査の素通りを塞ぐ）。cfg は `m5/app/m5_wifi_smoke/m5_wifi_smoke.cfg` の `M5_ARDUINO_T3` ガード内へ（`CFG_INT`/`ENA_DYNISR` はクラス内・`AID_ISR(1)` はクラス外。AID_ISR の個数は `esp_shim.cfg` の分と**足し合わされる**ので組合せ列挙には触れていない＝`interrupt.py:446-448` で確認）。CMake の S3 限定 FATAL は「S3 または LX6」へ緩め、代わりに **cfg に T3 ブロックを持つ app（S3=eval/wifi・LX6=wifi）以外を FATAL で弾く**検査を足した（無いまま ON にすると失敗が実行時まで遅れる）。**非回帰**: golden `PRESETS=ALL` で **10/10 MATCH**（全変更が opt-in ガード内）、cfg を触ったので QEMU 全件も実行し **FAIL=0**（PASS=54／DONE=6／SKIP=1、対象 61 件）。**T3 で出さなかったもの（LX6 も同じ）**: ONLOW/ONHIGH の実測・ISR 文脈からの attach。**残件の更新**: (5) は解消。(4)(6)(7)(8) は継続。 **2026-08-14: 残件 (4)「`m5_route_u0txd_portc()` の LX6 不整合」も解消した**（`非公開作業記録/20260814-m5route-lx6-fix/`。判定表は before の測定より前に固定）。**方針は「LX6 では複製をやめて正直に振る舞う」**——(i) この機能の動機は「CoreS3 は USJ 1 ポートしか無くハング時に観測が消える」ことで LX6 にはその問題が無い（LX6 の実機採取 10 回以上はすべて本体 UART0 だけで完走）、(ii) **Core Basic では G18 が LCD の SPI SCK** なので正しく複製したら表示が壊れる。⇒ LX6 では `m5_route_u0txd_portc()`（`m5/shim/m5_diag_core.c`）を no-op にした。**同じ欠陥がもう1箇所あることを本作業で発見**——`m5_console_repair()`（`m5/app/m5_cores3_eval/m5_diag_investigate.c`）が**1秒周期ハンドラから無条件に**同じレジスタを読んで書き戻す（`#ifndef M5_DIAG_VERBOSE` の外側＝診断 OFF でも動く）ので、これも直さなければ「G17/G18 を駆動しない」は毎秒破られた。**実機 before/after 対照（計装 `A1_LX6_U0TXD_DIAG`・既定 OFF）**: P1（route 直後）`GPIO_ENABLE` 0x00060f80→0x00000f80（差分は bit17/18 だけ）、P2（表示 init 後）0x0ae6cf90→0x0ae4cf90（**差分は bit17 だけ＝bit18 は残る**）。bit18 が残るのが positive control で、`FUNC18_OUT_SEL=0x3f`（VSPICLK）＝**SPI SCK の正当な所有者**が許可した側である（表示経路を壊していたら 0 になり`静止画の描画完了` も出ない）。誤爆先も実測で確定: `FUNC26/27_OUT_SEL` は0x0c（=U0TXD）→0x100（既定値）、IO_MUX GPIO16 の MCU_SEL は 1→0。**ログ文言も直した**（LX6 では「本体 UART0 で採取する（Port C への複製はしない）」）。**触らないと決めたもの**: `m5/shim/m5_gpio_stub.c` のコンソールピンガードは**駆動しない**（拒むだけ）ので本件の実害を作らず、表示も壊していない——`m5_spi_wire_out()` の `gpio_set_direction(18)` が弾かれても`esp_rom_gpio_connect_out_signal()` が out_sel と `GPIO_ENABLE_W1TS` の両方を書く（`esp_rom/patches/esp_rom_gpio.c:24-30`。ROM 版は「先に出力許可してから信号を繋ぐ」）。**golden**: 変更が届くのは m5 系5構成（保護5構成は `build.ninja` で 0 件）だが、全変更が `#ifdef TOPPERS_ESP32_LX6` の内側なので**動いたのは LX6 の2構成だけ**（`seam-lx6-m5-wifi` f66e6c48→0f796688・`seam-lx6-m5-factory` a3a5e838→82ddb145）。**変更ファイルを実際にリンクしている S3 の m5 3構成（`seam-s3-m5`/`s3-m5-wifi`/`s3-m5-factory`）が MATCH＝1バイトも動いていないことを実測**（`#if` で丸ごと分岐し、両ファイルに `assert()`/`__LINE__`/`__FILE__` が無いことを事前確認したので行番号ずれも出ない）。新値は `CMakePresets.json` の description へ旧値を残して追記し、追記後に**10/10 MATCH** を再確認。cfg は触っていないので QEMU 全件は不要。板は新 golden `seam-lx6-m5-wifi` へ復旧し起動完走を採取で確認済み。**残件の更新**: (4) は解消。**(6)(7)(8) は継続**、および新規 (9) `m5_diag_investigate.c:366-369` の `m5_surv.reg[6]/[7]` は LX6 でも S3 の番地を**読む**だけ残っている（副作用は無いが `[SURV]` の値が LX6 では無意味）、(10) `m5_gpio_stub.c` のコンソールピンガードは LX6 でも G17/G18 を弾き続ける（LX6 のコンソールは UART0＝G1/G3 なので前提が無い。意図的な非変更）。 **2026-08-14: 残件 (6)「CoreS3 での T4 再実測」を解消した**（`非公開作業記録/20260814-arduino-s3-regress/`）。SPI.cpp（`bcea39d`）と arduino_interrupt.c（`34e0cff`）書き換え後、S3 側は机上照合のみだったのを実測で閉じた。`seam-s3-m5-wifi`＋T1〜T5 全 probe ON（`-DA1_LIVE_CREDS=ON -DA1_ALLOW_NONGOLDEN=ON`、非golden sha256=`d3ad1035c29668611b4592a675843da8fdff15550079af197e296a13a12dd1c8`）を1本のバイナリでビルドでき（T3 用に別ビルドを用意する必要は無かった＝`m5_wifi_smoke.cfg` に `M5_ARDUINO_T3` ブロックが既に在ったため）、実機1回目の採取で**T1〜T5 全段 PASS_ALL**（個別判定も全PASS）。**N-2（DHCP取得時間）の分散も追加測定した**（`非公開作業記録/20260814-t5-dhcp-variance/README.md`）——7 boot 中6 boot は9.3〜10.0秒でIP取得（予算25秒に対し余裕15秒超）、残る1 boot は予算超過ではなく `WIFI_REASON_NO_AP_FOUND` によるL2未達（自動再接続はT5の対象外。既知の設計限界の顕在化であり新規欠陥ではない）。合わせて**LM-N-1「CoreS3が消える」を9 boot 実施し脱落0/9**（`非公開作業記録/20260814-lmn1-quantify/README.md`）。 **2026-08-14: 残件 (7)「ROM 予約域とアプリ `.bss` の重なり」を全数調査し、(8)「`rtc_clk_cpu_freq_get_config` スタブの LX6 値」を解消した**（`非公開作業記録/20260814-lx6-rom-deps/`）。**調査は全数**——ROM ELF（`esp-rom-elfs/20241011/esp32_rev0_rom.elf`）を逆アセンブルし、各 ROM 関数の `l32r` リテラルのうち本ポートの DRAM 域（0x3FFB0000..0x3FFF8000）に落ちるものを直接呼びの推移閉包で集めた（Xtensa は 32bit 絶対番地を `movi` で作れないので DRAM 番地は必ず `l32r` に出る。既知の実害 `ets_delay_us` がこの方式で 0x3ffe01e0 を持つことをpositive control にしてから全数へ適用）。**ROM 関数 1280 本が届き、そのうちリンク後の LX6 ELF が実際に参照しているのは 4 番地だけ**（`ets_update_cpu_frequency`(=`_rom`)・`phy_get_romfuncs`・`rom_i2c_writeReg`・`rom_i2c_writeReg_Mask`）で、**4 番地すべてが `g_ticks_per_us`(0x3ffe01e0) の 1 語に帰着する**。ROM の uart/gpio/ets_timer/`_xtos_*` 群・BT ROM 群は**リンク後の ELF に 1 本も居ない**（非該当）。**新しく分かった重要な事実**: e3ce805 の直しは「`ets_delay_us` が読む 1 語への依存を外した」ものだったが、**その 1 語への依存はまだ残っている**——libphy.a が `phy_get_romfuncs()` で受け取る `rom_phyFuns` 表（0x3ffae0c0、実体を読んで解決）越しに `callx` で呼ばれる **ROM PHY 校正 10 本**（`rom_iq_est_enable`/`rom_pbus_force_mode`/`rom_rfcal_pwrctrl`/`rom_txdc_cal_v70`/`rom_wait_rfpll_cal_end` 等）が、**ROM 内部の直接呼び**で ROM 版 `ets_delay_us`（0x40008534。強シンボル置換では奪えない）を通してこの語を読む。⇒ この語は正しい値（160）でなければならず、同時にアプリ `.bss` とも重なっている（`seam-lx6-wifi` では `.bss.g_cnxMgr`、`seam-lx6-m5-wifi` では `netif_esp32s3.o` の `.bss`）。**受容 1 件**として記録した（`ets_update_cpu_frequency_rom` が起動時に正しい値を書くことに依存。順序の保証は無く、RF 特性の実測は未実施）。**対処 2 件**: (A) `define_exc()`（`fmp3/arch/xtensa_gcc/common/core_kernel_impl.c`）が LX6 でも ROM 例外表へ`core_exc_entry` を書いていたのをやめた——LX6 は 2026-07-14 の自前 VECBASE 化以降この表を引かず（`chip_vectors.S` が EXCCAUSE を自前 demux、表引き 0 命令）、しかも XIP 系 ld 5 本の結合値 **0x3ffe0000 は ROM 実測値 0x3ffe0448 と違い**（`esp32_devkitc.ld` は当初から正しかった＝XIP 系だけがズレていた）、その番地は wifi/m5 系で**アプリ `.bss` の中**にある。⇒ `DEF_EXC` を持つ LX6 アプリが起動時に `.bss` の任意の語へ関数ポインタを書き潰す**潜在バグ**（golden 10 構成は `_kernel_excinib_table` が空で未発火。実測）。読まれない書込みを消して依存ごと外し、ld の値も 0x3ffe0448 へ訂正した（修正前後の `define_exc` 逆アセンブルで実演。S3 は `l32r (3fcedf68)` + `s32i.n` が残っており無改変）。(B) 残件 (8)：`m5/shim/m5_idf_stubs.c` の `rtc_clk_cpu_freq_get_config()` を LX6 分岐にした（`TOPPERS_ESP32_CPU_FREQ_MHZ`・BBPLL 320M。実測 `movi a8,0x140`(=320)/`div=2`。S3 は 0x1e0/3 のまま無改変）。**予防的修正**（この値を読む経路は現在も無い）。**構造的な残件（未解決）**: 重なりそのものは残る。代わりに**リンク時監査**を入れた（`cmake/a1_lx6_romdata_audit.sh` ＋ 機械生成表 `a1_lx6_romdata.conf`（生成器 `a1_lx6_romdata_gen.py`）。「(a) その ROM 関数が参照されている」かつ「(b) その語がこの ELF の `.bss`/`.data` に実際に載っている」の両方が成り立つ組合せだけを FAIL にする。(b) は毎回 `readelf` で実測するので構成ごとに答えが変わる＝BT Classic 構成が素通りするのはこのため）。**リンク後の ELF を見るだけなのでバイト非影響**（`seam-lx6-smp` の sha256 が監査追加の前後で同一であることを実測）。**positive control**: ALLOW を全除去すると 4 件検出して FAIL、かつ **2026-08-13 の欠陥ビルド（`build/ard-lx6`、`ets_delay_us=0x40008534`）に当てると実際に FAIL する**＝この監査が在れば T4/T5 を止めた欠陥を実機に降ろす前に止められた（合成例ではなく実際に起きた欠陥で測定）。**未判定 64 入口**（閉包に `callx` を含む）は残るが、間接の出所は 4 つ（syscall table 0x3ffae024＝DRAM 域外かつ飛び先は本ポートの自前関数／FILE の関数ポインタ／`qsort` の比較コールバック／`rom_phyFuns`＝解決済み）まで絞った。**golden**: 変更は `#ifndef TOPPERS_ESP32_LX6`／`#if defined(TOPPERS_LX6_PROCEED_TO_KERNEL)` の内側なので **S3 7 構成は MATCH で不変**（`core_kernel_impl.c` は 10 構成すべてに届き、`m5_idf_stubs.c` は S3 の m5 3 構成にも届くが 1 バイトも動かない＝これが `#if` が効いていることの実測）。LX6 4 構成が動き（`seam-lx6-smp` b5a4a327→c6eed445・`seam-lx6-wifi` 6e3be9ac→b23304ce・`seam-lx6-m5-wifi` 0f796688→cbed2f11・`seam-lx6-m5-factory` 82ddb145→e68f328b）、`CMakePresets.json` へ旧値を残して追記のうえ **10/10 MATCH** を再確認。cfg は触っていないので QEMU 全件は不要（S3 側がバイト不変なのでテストバイナリも変わり得ない）。**実機**: 新 golden `seam-lx6-m5-wifi` を主検証機へ書込み 200 秒採取し、`非公開作業記録/20260813-lx6-i2c-hang/logs/run-f` と数字を除いて diff＝差分はイメージ長と（本作業と無関係な）U0TXD 複製の文言 2 箇所のみ。判定行はすべて一致（表示 init・60 秒運転・描画非退行・`wifi_sta_run` 復帰・`shimheap=PASS_MEASURED`）。**板は現行 golden の状態**。**残件の更新**: (8) は解消。**(7) は「調査は全数・対処 2 件・受容 1 件・未判定 64 入口」へ更新（重なり自体は継続）**。(9)(10) は継続。新規 (11) ROM PHY 校正が実際にどれだけ壊れているかは未測定（RF 特性の実測は範囲外）、(12) `esp32.rom.eco3.ld`（ESP32 rev3 の ROM 差分）は本ポートの `-T` に無いため調査対象外にした。  **2026-08-14 に承認済み拡張 2 件を実施した（A-4 / A-5）。** **A-5＝T1.5（Serial RX）は完了**（`非公開作業記録/20260814-arduino-t15-serial-rx/`）——T1 の残件「SIO 受信口の選定」を閉じた。**読み口は FMP3 シリアルドライバの受信バッファ**（`serial_ref_por`で残量・`serial_rea_dat`で取出し）で、**USJ/UART の FIFO 直読みは採らない**——コンソール（logtask）が`serial_opn_por`経由で`sio_ena_cbr(SIO_RDY_RCV)`を張っており、受信は割込み文脈の`sio_isr`が FIFO を吸い出すので直読みは取り合いになる（根拠の連鎖は AC.md §1）。一方その受信バッファは本ビルドで誰も読んでいない（`serial_rea_dat`の呼出し 0 件。`logtask_terminate`の`serial_get_chr`は**送信**バッファ）。**golden 側ソースを 1 行も触らず、S3/LX6 でチップ分岐 0**。実機判定はホストからの**実データ注入**で行い（新設`esp/boot/flash_and_capture_m5_cores3_usj_rxinject.sh`。既存の採取台本は無改変）、**X-0/X-2/X-1/X-3/X-4 すべて 1 回目の採取で PASS**（`VERDICT t15=PASS_ALL`。注入前 available=0(NC)・16B の内容一致・2 連注入で順序保存＋中間 available=16）。cfg 変更なし・golden 10/10 MATCH。**T1 の記述との整合**: T1 の「出さないもの」に挙げた Serial RX は**もう射程内**（T1 の AC.md へ追記済み）。ただし`A1_ARDUINO_T15`が OFF なら`available()/read()`は従来どおりのスタブ（0/-1）で T1 単独ビルドは不変。**T1.5 で出さなかったもの**: `peek()`・`setTimeout()`・`Stream`の`readStringUntil`/`parseInt`系・`serialEvent()`・**LX6 実測**（CMake の m5 分岐が`chip_serial(_sio).c`を`esp32s3/`決め打ちでリンクし、その中の割込みマトリクス番地`INTR_CORE0_UART_MAP_REG=0x600C206C`は S3 専用＝LX6 では受信割込みが配線される根拠が無い。直すには golden の LX6 m5 系 2 本に触るので射程外とした）。 **A-4＝WiFi 自動再接続ポリシーは完了**（`非公開作業記録/20260814-arduino-a4-reconnect/`。**当初は「実装済み・判定表未達」だったが 2026-08-14 中に判定表 R-0〜R-4 を全 PASS で閉じた**）。意味論は arduino-esp32 準拠（既定 ON・`setAutoReconnect`/`getAutoReconnect`・**ユーザーの`WiFi.disconnect()`後は再接続しない**・最小 1 秒間隔・上限なし）。**再発行はイベント文脈ではなくタスク文脈**（`WiFi.status()`/`waitForConnectResult()`のポーリング）——`esp/app/wifi_sta.c`が既に採っている「ハンドラはフラグ、再接続はポーリングループ」（:245-250 と :1179-1185）の写し。**実測（run11・計装なしイメージ `a403ca07…`）**: R-1 再接続 9,109ms（再発行 1 回）・R-2 auto=OFF で 10 秒観測して戻らず最終 status=6(NC 成立)・R-2b 復帰 9,211ms・R-3 ユーザー切断では再発行 0・`VERDICT a4=PASS_ALL`。**期待値は 1 つも緩めていない**。判定を止めていた「`esp_wifi_disconnect()`で全タスクが停止する」現行バグは **BL-H-7 として根治済み**（下記行）——**当初の容疑`dhcp_release_and_stop()`は実測で否定され**、真因はシムのタイマタスクの空転だった。**補足実験 R-1'**（`A1_ARDUINO_A4_ALT`。`esp_wifi_disconnect()`を一度も呼ばない）も PASS_ALL のまま有効: 存在しない SSID で begin すると自動再接続が撃ち続け（7.1 秒で 2 回・系は生存）、接続先だけを差し替えると 11.8 秒で L2＋DHCP まで復帰する。**A-4 の残件**: (1) LX6 未実測、(2) 再接続中の`status()`は`WL_IDLE_STATUS`を返す（`WL_DISCONNECTED`ではない）、(3) **新規**: R-0 フォールバックの`begin()`再入で詰む——接続済みのまま`WiFi.begin()`を撃つと blob が`sta is connected, disconnect before connecting to new ap`で拒否し、新しい`STA_CONNECTED`が来ないので`ard_evt_connected`が false のまま固定される（DHCP bound・ping OK なのに`status()`が`WL_CONNECTED`にならない。run10 で実測）。arduino-esp32 の`begin()`は接続済みなら先に`esp_wifi_disconnect()`する作法で、本修正でそれが安全になった。**A-8（スケッチランナー・2026-08-14・完了）**: 利用者コードの実行枠が probe（判定専用）しか無かったのを解消し、`setup()`/`loop()`を直接置ける opt-in 枠を足した（`A1_ARDUINO_SKETCH`＝既定 OFF・`A1_ARDUINO_SKETCH_FILE`で任意の`.cpp`へ差し替え。正本`非公開作業記録/20260814-arduino-sketch-runner/AC.md`——判定表は実装前に固定し期待値は 1 つも緩めていない）。**設計判断**: (a)依存は**自動 ON にせず FATAL**（T1 のみ必須。T2/T4/T5 はリンクエラーに任せる＝ビルド時に落ちる。自動 ON はコマンド行に現れないまま`A1_EXTRA_DEFS`が動き golden 汚染 assert の「実値」を汚す）、(b)呼出し位置は構成で違う——**非 wifi は probe 群の直後**（T1〜T4 が実機 PASS 済みの地点と同じ板の状態。返らないので表示スモークは走らない＝仕様）、**wifi 合成は`wifi_sta_run()`の代替**（T5 probe と同じ枠。`esp_wifi_init`の二重を避ける）、(c)後者は T5/A-4 probe と枠を奪い合うため**同時 ON を configure で FATAL**（`#elif`連鎖で先着が黙って勝つのを防ぐ）。**実機実測（CoreS3 個体A）**: S-1 既定スケッチ＝setup 1 回・loop 反復 8 回・GPIO 読み返し HIGH=1/LOW=0・I2C ACK 9 個（0x34/0x58 込み）・空き 0x2A は`endTransmission=2`／S-2 `01_blink`＝駆動値と読み返しが 1/0 で交互（毎周回本体が呼ばれている NC）／S-3 `03_wire_scan`＝9 個を列挙／S-4 golden 12 構成（10 MATCH＋2 NO_ABSOLUTE_GOLDEN）／S-5 残り 3 本はビルド通過のみ。4 つの FATAL が実際に発火することと正しい組合せが通ること（PC）も実演済み。**A-8 の残件**: ~~02/04/05 の実走（05 は実 AP が要る）と **LX6 での実走は未実施**~~ **→ 2026-08-14 同日の並列検証で解消**——CoreS3 で 02（delay 実測 101ms）/04（G8 ループバック echo）/05（実 AP・TCP 応答 15B を PC 側ログでも独立確認）全 PASS、LX6（Core Basic）でスケッチランナー実走 PASS（01_blink・G16・駆動/読返し交互）。あわせて A-4 の LX6 実測は R0/R1/R2 PASS・**R2b で新規の現行バグ BL-H-8 を発見**（再接続 2 巡目で MAIN_TASK 飢餓。**2026-08-15 に根本原因を確定し修正済み**——詳細は BL-H-8 行と `非公開作業記録/20260814-lx6-r2b-hang/`）。記録 `非公開作業記録/20260814-par-verify/`。**配布 repo `fmp3_esp_idf_arduino` は v0.3 へ更新**（examples 5 本を実走形式へ昇格＝供給元`arduino/examples/`とバイト同一・README に「スケッチランナー」節・実証状態表へ T1.5/A-4/A-8 を反映・MANIFEST は公開スナップショット`4b79a323dab7`を pin。commit `e6d1d6a`）。 | 両方 |
| **BL-H-6** | **新規**（2026-08-08）。**動的ISR の「消費側」が未移行**——カーネル基盤（`acre_isr`/`del_isr`/`ENA_DYNISR`/`AID_ISR`）は段9で実証済みだが、`esp/shim` はそれを一切使っていない | **完了**（2026-08-13・既定ON・golden採り直し済み） | **これまで台帳に行が無かった**（`docs/status.md` 全体で唯一の言及は BL-H-5 行の「下地は実証済み」だけで、CLAUDE.md:166 の「下地のみで本実装は未着手」が実質の正本だった）。実態（2026-08-08 実測）: `esp/shim/esp_shim.cfg:195-236` が **静的 `DEF_INH` を 9 本**（線 0/1/2/3 ＋ LX6 限定 5/7/8 ＋ L3 用 23/27）並べ、`esp/shim/esp_shim.c:3019-3052` に **線の数だけ手書きの `esp_shim_inthdr_N()`** がある。動的なのは `shim_isr_tbl[]`（ハンドラの中身）**だけ**で、**線そのものは cfg 固定＝実行時に増やせない**。Arduino の `attachInterrupt()` は任意 GPIO へ実行時に付けるので、**BL-H-5 の直接の前提**。設計上の追い風: 段9 の probe は **INT29 の L3 経路**を実機 S3/LX6 の両方で通しており、L3 での動的 ISR は実証済み。制約: `esp_shim.c`/`.cfg` は golden 保護 5 構成にリンクされるため、**既存 9 本まで置換すると golden 値の全面採り直しが要る**（新しい線を足すだけなら golden 不変にできる見込み）。2026-08-08 のユーザー決定は**置換**。進め方は段階置換（L1 の 0/1/2/3 → LX6 の 5/7/8 → L3 の 23/27、各段で QEMU 全件＋実機）を推奨。**未確認の懸念**: 動的ディスパッチはランタイムキュー走査を挟むため、Wi-Fi/BT の高頻度 ISR で性能退行が出うる（未測定）。**2026-08-11 に BT 側を実測して数値にした**（`非公開作業記録/20260811-blh6-dynisr/`）——既存計装 `-DA1_BT_L3LAT_DIAG=ON` で `seam-s3-ble` を実機採取: **線23の発火は30-32回/秒**、ISR実行時間 max 16,272cyc(=102us)。`call_isr` の追加コストを仮に100/300/1000cyc としても CPU の 0.0019/0.0058/0.0194% にしかならず、**CPU 1% を食うには 1,600〜16,000 回/秒が要る＝実測に対し3桁の余裕**（ISR本体は既に毎秒3.2ms相当を使っており、追加分はその1/100以下の桁）。⇒ **BT側の性能リスクは無視できる。** **ただし Wi-Fi 側は未測定のまま残る**——本走行はBLE構成で `d[0]=0`（Wi-Fi線は1度も発火せず）、当日はAP不在でトラフィックを流せなかった。上限で押さえると 5,000回/秒 x +300cyc で0.94%、20,000回/秒 x +1000cyc で12.5% なので**Wi-Fiが毎秒1万回級で割込むなら無視できない**（そのレートが出るかは未測定）。**段階順の見直しを提案**: 台帳推奨は「L1の0/1/2/3 -> LX6の5/7/8 -> L3の23/27」だが、実測を踏まえると**逆**（発火レートの低い順）にすべき——(1)23/27〈実測31/s・危険度低〉 -> (2)5/7/8〈未測定〉 -> (3)0/1/2/3〈Wi-Fi系・未測定・最後〉。段1を先に撃てば同じ計装で移行前後を比較でき、**「仮に100/300/1000cyc」が実数に置き換わる**。**ユーザー判断が要る点**: (a)段階順を低レート先行へ変えてよいか（台帳推奨と逆）、(b)段ごとにgolden 10構成の採り直しを伴うこと、(c)Wi-Fi割込みレート測定を段3の前に入れるか（`esp_shim_int_count[]`は既に全線を数えているので`wifi_sta.c`に読み出しを1つ足すだけ）。**私見**: 段1だけ先に実施して実コストを測ってから段2・3の可否を決める（9本まとめて置換は、実コストが分からないままgoldenを10構成動かすことになる）。**2026-08-11 ユーザー承認: (a)(b)(c)すべてOK。**まず(c)に着手し`A1_BLH6_INTRATE`（既定OFF・非golden）を新設——`wifi_sta.c`末尾で`esp_shim_int_count[]`を10秒の2点差分で読み、発火した線だけ`line/delta/rate`で出す（ホットパスには触れず既存カウンタを読むだけ。0の線は出さないが`intrate done`は必ず出して「沈黙」と「発火なし」を区別する）。golden保護5構成MATCH。**ただし測定はこのPCでは撃てない**——`wifi_credentials.sh`に入っているのはテスト用ダミー値で実APのものではなく（sha8比較で確認・値は記録しない）、associateできないのでWi-Fi割込みは1度も発火しない（同日のLM-W-1アームA/Cでも両アーム`reason=201`(NO_AP_FOUND)だった）。**2026-08-13 に実APの資格情報を受領して実施**（値は記録に出さない。SSIDのsha8一致で書き込み確認）。**Wi-Fi線0の実測レート**: 負荷なし(ping only)=29/s / UDP-TX 1.99Mbps=270/s / UDP-TX 7.80Mbps=754/s。アイドルのdeltaだけで判断せず、**累積カウンタ(`intcum`)と稼働時間から負荷区間を分離**した（最初の10秒窓の29/sはクライアント試験終了後のアイドル区間だった）。帯域3.9xに対しレート2.8x＝ほぼ線形で、**分岐点1,909/sに達するのは約20Mbpsの持続送信**。⇒ **段3は実施してよい**——実用域(〜8Mbps)でCPU 0.4%未満・分岐点まで約2.5xの余裕。20Mbps級は無視できないが、本ポートには持続高レート送信でクラッシュする既知問題があり（`wifi_sta.c:1256-1262`、blob `libpp.a`の境界外書込み・ソース非公開で修正不可）**そもそも運用範囲外**である。**測定の限界（明記）**: (i)送信(UDP-TX)のみで受信主体は未測定、(ii)線1/2/3はこの走行で1度も発火せず（`intcum`に現れたのは線0のみ）＝段3で4本まとめて移すならAPモード等での別途確認が要る。装置は`A1_BLH6_TP_KBPS`/`A1_BLH6_TP_SECS`（`A1_BLH6_INTRATE`との併用をCMakeが強制）。**同日 段3も実施完了**（`A1_BLH6_DYNISR_WIFI`・既定OFF）——`DEF_INH(0..3)`を`ENA_DYNISR(0..3)`へ置換。`AID_ISR`の個数は段の組合せで決まる（段1のみ=2／段3のみ=4／両方=6）ので**対応表をcfgの1箇所に集めた**（足りないと`acre_isr`が`E_NOID`を返しその線の割込みが誰にも届かず、症状は「Wi-Fi/BLEが動かない」になる）。実機で**4本とも登録成功**（`[DYNISR] line=00..03 erid=02..05`）、接続・DHCP・ping・UDP-TX持続送信すべて動作。**計装の欠落を1件直した**: 初回走行で登録ログが1行も出ず「登録されていない」と誤診しかけたが、ELFでは静的ハンドラが消えており`acre_isr`もリンク済み＝登録は走っていた——`messages are lost`が出ておりsyslogのドレインが追いつかず落ちていた（この登録は`esp_shim_initialize()`冒頭＝起動直後）。`target_fput_log()`の同期出力へ変更（本日、同期出力を要する場面の3例目）。**スループット比較は単発で誤った**: 静的7.80対動的6.66Mbps＝-14.6%と出たがコスト計算(CPU 0.4%)と桁が合わず、交互に撃ち直すと静的7.80/7.72/**2.33**（ばらつき5.47Mbps）対動的6.66/**7.99**（同1.33）で、**アーム内ばらつきがアーム間の差より遥かに大きく、動的の最良が静的の最良を上回った**⇒ -14.6%は測定ノイズ。**UDP-TXスループットはA/Bの指標として使えない**（AP・電波・再送で振れる）。動的化のコストは`l3e`（CCOUNTで入口->出口を挟む）で測るのが正しい。golden保護5構成MATCH。**段1+段3の同時有効化も実機検証済み**——段ごとに撃つだけでは`AID_ISR(6)`の分岐が一度も走らないので、両方ONで確認した: **6本すべて登録成功**（`line=00..03,23,27` / `erid=02..07`、`E_NOID`なし）、BLE advertising動作、L3割込みも通常レート(30-32/s)で到達。**非回帰**: golden保護5構成MATCH＋QEMU 61件 PASS=54/DONE=6/SKIP=1/FAIL=0（`esp_shim.cfg`を触ったので撃ち直し。段9・段1と件別まで一致）。**BL-H-6の現在地**: 段1(線23/27)=完了、段3(線0-3)=完了、**段2(線5/7/8)=未着手**——これらは`#ifdef TOPPERS_ESP32_LX6`内でLX6にしか存在せず、検証にLX6板の接続が要る（今この機械に繋がっているのはS3 DevKitC-1のみ）。さらにBL-H-1(2026-08-08)でLX6の`ESP_SHIM_INTR_NSLOT=1`（線4のみ）へ再設計済みなので、**線5/7/8が今も使われているのかから確認が要る**（使われていないなら移行ではなく削除が正しい可能性）。**段2(線5/7/8)も実装した（`A1_BLH6_DYNISR_LX6`・既定OFF・LX6限定のfail-closed検査つき）が、実機未検証である**。まず「移行か削除か」を確認した——§17で「使われていないなら削除が正しいかも」と書いたが**使われている**: `esp_shim_intr_lines.h:107-110`が「`esp_shim.cfg`のLX6ブロックが線5/7/8をBT/Wi-Fi blob用に既に使う（線8を使うとcfgが`intno 8 is duplicated`で落ちる。実測）」と明記し、だからSD-over-SPIを線4に寄せている。出所は2026-07-15のW3実機トレース（LX6のBT blobは`xt_set_interrupt_handler()`でこの3本を動的に選ぶ）。⇒ 移行が正しい。**`AID_ISR`は組合せ列挙に戻した**——当初マクロ加算にしたが**cfgファイル内に`#define`は書けない**（`unknown preprocessor directive`。ファイル冒頭の`SHIM_TA_FPU`の注記が既にそう書いていた）。静的検証は生成物で実施: LX6段2で`_kernel_isr_queue_list[3]={5,7,8}`・`TNUM_ISRID=4`、段2+段3で`_kernel_tnum_isr_queue=7`を確認。**残っていること**: 実機で1度も動かしていない（LX6板が繋がっていない）／発火レート未測定（段3は実測29-754/sに基づいて判断したが段2にはその材料が無い）⇒ **段2を既定にしてよいとは言えない**。LX6板を繋いだら(i)`[DYNISR] line=05/07/08`が出ること(ii)BTが動くこと(iii)レートを測って分岐点1,909回/秒と比べること、の順で確かめること。**2026-08-13 ユーザー決定により3段すべてを既定ONに統一し、goldenを全面採り直した。**既定化で**opt-in前提のガードが2つ壊れた**（`_L3`は「S3以外ならFATAL」、`_LX6`は「LX6以外ならFATAL」＝opt-inの間は正しいが、既定ONでは全LX6/全S3ビルドがconfigureで落ちる）ので「対象チップでなければ黙って無視」へ変更。**golden汚染assertの期待集合も更新**した（S3=`ESP_SHIM_DYNISR_L3 ESP_SHIM_DYNISR_WIFI`／LX6=`TOPPERS_LX6_PROCEED_TO_KERNEL ESP_SHIM_DYNISR_WIFI ESP_SHIM_DYNISR_LX6`。片方だけ変えると全golden構成が落ちるので忘れられない）。**新golden**: s3-ble=`9940a305…`／s3-wifi=`8f93650e…`／lx6-wifi=`3e8a7f68…`／s3-m5-wifi=`0142bb84…`／s3-m5-factory=`a3078dcd…`／lx6-m5-wifi=`622b2d64…`／lx6-m5-factory=`2dca8fd5…`。**s3-smp/lx6-smp/s3-m5の3構成は不変**で、これは`build.ninja`が`esp_shim.c`/`.cfg`を**0件**参照する（対照: ble/wifiは5件）ことを確認済み＝偶然ではない。**検証**: `PRESETS=ALL`で10/10 MATCH、clean再ビルドで3構成同値（再現性）、QEMU 61件 FAIL=0、実機で新golden `seam-s3-ble`そのものが6本登録・advertising・L3到達30-32/s、実APでWi-Fiも6本登録・CONNECTED・GOT IP・ping OK。ELFでも静的`esp_shim_inthdr_0..3`が消え`acre_isr`/`esp_shim_dynisr`が入っていること、LX6のみ`inthdr_23/27`が残る（段1はS3限定＝正しい）ことを確認。**残る未検証（重要）**: **LX6の線5/7/8（段2）は実機で1度も動かしていない**。既定ONにしたので**LX6の5構成は未検証の経路で出荷される**。LX6のBT blobは`xt_set_interrupt_handler()`で実際にこの3本を使うので、壊れていればBTが黙って動かなくなる。⇒ **LX6板を繋いだら最優先で**(1)`[DYNISR] line=05/07/08`が3本とも出る(2)BTが動く(3)レートを分岐点1,909回/秒と比べる、を確認すること。壊れていたら`-DA1_BLH6_DYNISR_LX6=OFF`で静的へ戻せる。**2026-08-13 に LX6 実機（M5Stack Core Basic 主検証機 `xx:xx:xx:xx:5c:64`）で検証し、この懸念は解消した**（`非公開作業記録/20260813-blh6-lx6-verify/`）——(1)golden `seam-lx6-wifi` そのもので**7本すべて登録成功**（`line=00..03,05,07,08`／erid はすべて正値）、(2)実AP接続で CONNECTED・GOT IP・ping OK、線0のレートは21-26/s＝**分岐点1,909/sに対し72xの余裕**（LX6既定240MHzなのでCPU占有0.009%）、(3)**線5/7/8はBTの線**なのでwifi構成では登録されても発火しない（`intcum`は線0のみ）ため**`seam-lx6-btclassic-spp`でBTを起動して確認**——コントローラinit→Bluedroid有効化→SPPサーバ起動(`SPP_START_EVT status=0 scn=1`)→discoverable→heartbeat継続まで到達。⇒ **線5/7/8の動的ISRは実際に機能している。既定ONのまま出荷してよい。****残る限界**: RFCOMMの実データ転送は未確認（SPPサーバ起動までで、PC/スマホから繋いでいない。preset自身が「実データ転送は次段」と書いており本作業の射程外）／**線5/7/8の発火レートは未測定**（`A1_BLH6_INTRATE`は`wifi_sta.c`末尾にある wifi 構成専用の計装）——線0で72xの余裕があるのでBTがその70倍を超えるとは考えにくいが、**推定であって実測ではない**（`PRESETS=ALL`で10/10 MATCH、QEMU 61件 FAIL=0）。2026-08-08の決定「既存9本もacre_isrへ統一（置換）」を既定にするかは**goldenの全面採り直しを伴うためユーザー判断**であり、本作業はその判断に必要な材料（動くこと・コスト・非回帰）を揃えた段階である。**次の一手**: 段1（線23/27のacre_isr化）はBLE構成なのでAP不要＝この環境で撃てる。段9（`非公開作業記録/20260805-dcre-stage9-dynisr/`）が`CFG_INT`+`CRE_ISR`(静的1本必須)+`ENA_DYNISR`+`AID_ISR`の書き方と実機成立を実証済みで、`fmp3/app/dynisr_probe/`に動く実例がある。**2026-08-11 段1を実施し完了**（`A1_BLH6_DYNISR_L3`・既定OFF・S3限定）——cfgの`DEF_INH(23/27)`を`ENA_DYNISR`+クラス外`AID_ISR(2)`へ置換し、`esp_shim_dynisr_l3(EXINF)`が線番号を受けて**既存の`shim_int_dispatch()`へそのまま渡す**（ディスパッチの中身は静的版と1命令も変えない＝動的化のコストと実装差のコストを混ぜないため）。実機で`dynisr L3 line=23 erid=2`/`line=27 erid=3`、割込みは静的版と同レート(30-32/s)で到達、advertising成立＝機能の非回帰も確認。**計器が足りていなかった点を記録する**: 既存の`l3ld_isr_dur_max`(i23 dmax)で前後を比べると差33cycで「コストほぼ無し」に見えたが**誤り**——`l3ld`のt0は`shim_int_dispatch()`の**内側**で取られ、`call_isr`のジャイアントロック2往復とキュー走査は**計測窓の外**にある（本日4度目の同型の見落とし）。`_kernel_l3int_dispatch()`の入口->出口を挟む`A1_BLH6_L3ENTRY`を新設して測り直した結果、**実測 +838 cyc/回 (=5.24us/回)**。**単発では報告できなかった**——1回目は+778cycだったが順序を逆にした2回目は+447cycで大きく食い違い、原因は集計が`sum/cnt`＝**起動直後の立ち上がり期を含む累積平均**だったこと。**定常区間(後半のみ)の増分**で取り直すと安定し、静的10,848.8/11,012.4（ばらつき164cyc）対 動的11,736.3/11,801.4（同65cyc）＝**アーム内のばらつきよりアーム間の差(約840cyc)が大きい＝差は実在する**（範囲+724〜+953）。見積り「仮に100/300/1000cyc」の上端に実測が入った。**各レートでのCPU占有**: 31/s(実測)=0.016% / 1,000/s=0.52% / 5,000/s=2.62% / 20,000/s=10.5%、**CPU 1%を食う発火レート=1,909回/秒**。⇒ **段1は妥当**（実測31/sで0.015%）。**段3(Wi-Fi線0-3)はレートが2,000/sを超えるなら見送るべき**であり、`A1_BLH6_INTRATE`の測定が段3の可否を**推測ではなく数字で**決める状態になった。段2(LX6の5/7/8)も同様にレート測定が先。golden 10構成は不変（PRESETS=ALLで10/10 MATCH） | 両方 |
| **BL-H-7** | **新規**（2026-08-14）。**`esp_shim_timer_task()`（`esp/shim/esp_shim.c`）が`twai_sem()`の tmout を`TMAX_RELTIM`(4,000,000,000us)で頭打ちにせず、戻り値も捨てていた** | 現行バグ→**解決** | **2026-08-14 根治**（`非公開作業記録/20260814-wifi-disconnect-hang/`）。期限が 4,000 秒より先のタイマが 1 本でも最短期限になると`twai_sem`が E_PAR(-17)で即座に返り、`for(;;)`が**1 秒あたり約 409,000 回**空転する。本タスクの優先度は 2 で LOGTASK(3)・NET_TSK(4)・ESP_TIMER_TSK(5)・MAIN_TASK(10)・blob タスクプールより高いため、**割込みだけが動きタスクが 1 つも進まない**（周期ハンドラの`[HB]`だけが出続ける）。遠すぎる期限を作っていたのは`esp/shim/esp_wifi_adapter.c`の`timer_arm_wrapper()`の`tmout * 1000U`＝**32bit 乗算の折り返し**で、blob が association 時に渡す`0xfffffffe` ms（≒49.7 日＝「発火させない」の番人）が`0xfffff830` us＝約 4,294.97 秒になり上限を 294.97 秒だけ超えていた（**295 秒で自己修復する**＝永久ハングではないが全系飢餓 295 秒）。**対処**: (a) 待ちを`TMAX_RELTIM`で頭打ち（意味論不変＝長い待ちを分割するだけ）、(b) 戻り値を受け E_OK/E_TMOUT 以外は`esp_shim_timer_wait_err`を数え`syslog(LOG_ERROR)`で申告し**必ず`dly_tsk(1000)`する**（この経路が二度と 100% CPU を占めない構造保証）、(c) ms→us を`esp_shim_timer_arm_ms()`で 64bit 化。**実機実証**（CoreS3 個体A）: 修正前は`get_tid()`が205 秒連続で ID 2(SHIM_TIMER_TSK)を返し E_PAR と 40 万回/秒を実測、修正後は**同じ`0xfffffffe ms`の arm が今も起きているのに空転 0 回**で A-4 が PASS_ALL（＝入力を変えずに直した A/B）。**発見経路**は BL-H-5 の A-4 で`esp_wifi_disconnect()`を撃ったこと。**この API に固有の欠陥ではない**——止まる条件は「(1)associate まで行き(2)リンクを失い(3)再 associate しない」で、本ポートで観測された AP 起因の切断はすべて association 前（reason=201/205）だったため条件(1)を満たしていなかっただけである（**AP 起因 deauth の実機再現は未実施**）。**golden**: `esp_shim.c`/`esp_wifi_adapter.c`をリンクする 7 構成が動き、リンクしない`seam-s3-smp`/`seam-lx6-smp`/`seam-s3-m5`は同一 build でバイト不変。**修正前の同一 PC の base が 10/10 MATCH** であることを先に実測してから採り直したので、DIFF は本修正に帰属する。旧値つきで`CMakePresets.json`へ追記し 10/10 MATCH 再確認（照合器の判別力は`NC=1`で 12/12 発火）。cfg 変更なしにつき QEMU 全件は不要。**残件**: LX6 実機未確認・`esp_shim_timer_wait_err`の発火は未実演（修正後は E_PAR が起きないので発火させられない） | 両方 |
| **BL-H-8** | **Wi-Fi 再接続を重ねると MAIN_TASK が二度とスケジュールされない**（初出は LX6 の A-4 R2b）——`esp_wifi_connect()` 成功・link up 直後から `runtsk` がほぼ常に NET_TSK(4) になり MAIN_TASK(5) が消える | **解決済み（2026-08-15）** | **根本原因は 2 つで、どちらも Wi-Fi/DHCP ではない**（正本 `非公開作業記録/20260814-lx6-r2b-hang/`）。(1) **引き金**: `netif_esp32s3_ping_gateway()` を DHCP bound のたびに呼んでいたが、$ESPIDF v5.5.4 の contrib `ping.c` の `ping_raw_init()` は `raw_new` と `sys_timeout` を**捨てずに足すだけ**（同ファイルに `raw_remove` は 0 件＝実測。`netif_esp32s3.c` の「再 init で自動クリーンする」というコメントは**事実ではなかった**）。常設 cyclic 4 本＋TCP TIME_WAIT 1 本＋bound ごと 1 本で `MEMP_NUM_SYS_TIMEOUT`(8) が満杯になり、次の `sys_timeout()` 要求で lwIP の assert `"sys_timeout: ... pool MEMP_SYS_TIMEOUT is empty"` が発火する（実機で行番号つきに実測）。(2) **症状を永久ハングにしていた本体**: `LWIP_PLATFORM_ASSERT`（`port/include/arch/cc.h`）が申告を **syslog＝logtask 経由**（LX6 では実測で 1 行も線に出ない）で出したうえ**その場で `for(;;)`**——tcpip_thread の優先度 4 のまま空転するので**下位の全タスクが永久に飢餓**し、原因を示す行は 1 行も残らない（BL-H-7 と同型）。**修正**: ping 起動を生涯 1 回に／assert を同期出力＋`dly_tsk` 待機の `lwip_port_assert_fail()` へ移設（cc.h 変更のため `liblwip.a` を両チップ再生成）。**LX6 固有ではない**——分けていたのは PC 側エコーサーバの有無（TCP TIME_WAIT の 1 枠）で、S3 が 9.2 秒で通った run は `n5_echo=FAIL` だった（枠が 1 つ空いていた）。**実測**: LX6 で A-4 R0〜R4 全 PASS＋追加 5 周回も全 PASS（DHCP bound 計 9 回。修正前は 3 回目で死ぬ）、S3 も同条件で全 PASS＝非退行。golden は lwIP をリンクする 6 構成が更新（smp/s3-ble/s3-m5 は不変）、matrix 10/10 MATCH＋NC 13/13。**検証装置** `A1_ARDUINO_A4_CYCLES=<n>`（既定 OFF）を新設 | LX6・S3 とも |
| **BL-H-9** | **新規**（2026-08-15）。**`seam-lx6-m5-factory` の SD-over-SPI が現行 HEAD で動かない**——LCD の SPI3 が唯一の割込みスロットを先に取り、SD の `esp_intr_alloc(source=0x1e)` が `ESP_ERR_NO_MEM` になる | **解決・クローズ（2026-08-15）** | リング一本化 段2 の factory 実機基準線採取（`非公開作業記録/20260814-ring-unification/RESULT.md` §16 系）で発見。**原因はリング統一ではない**——2026-08-08 の BL-H-1 対処（LX6 の割込み確保シムのスロット数 4→1、`bc05f14`。「LX6 の実要求は SD-over-SPI の 1 本のみ」という当時の実測に基づく再設計）の帰結で、**factory 構成では LCD も同じ確保口を使うため 1 スロットでは足りない**。当時の変更は factory 実機未確認のまま golden だけ更新されていた（2026-08-15 に factory を実機で撃って初めて発覚）。段2 の判定への影響は無し（before/after とも同じ状態）が、**LX6 では H4 型の中心指標（SDXFER 8/8）が観測不能**という代償が続いている。対処の方向: LX6 のスロット数を構成依存（factory=2）へ戻すか、LCD/SD の確保順序・共有の再設計——BL-H-1 の「構造的に IPI と衝突しない」制約（線13 回避）を保ったまま行うこと 　**2026-08-15 対処**（`非公開作業記録/20260815-blh9-lx6-intr-slots/`）: `esp_shim_intr_lines.h` の LX6 を **NSLOT=1（線4）→ 2（線4・線9）**へ。実要求が 1 本という 2026-08-08 の見積りが LCD を数え落としていたのが原因で、SPI ホストが 2 つある factory では 2 本要る（IDF の SPI マスタはホストあたり 1 本 alloc する）。線9 は LX6 に残っていた空きレベル1 EXTERN_LEVEL 線 2 本（9/12）のうちの 1 本。併せて (1) `m5_factory_demo.cfg` の分岐条件をチップ名から `ESP_SHIM_INTR_NSLOT` へ変え、(2) コンソール線（`USART_INTNO`）との衝突をビルド時に禁じる検査(D) を新設した。**実機（Core Basic 新個体 `xx:xx:xx:xx:ca:44`）で `sdspidev` が FAIL→PASS**・`esp_intr_alloc` の `ESP_ERR_NO_MEM` は消滅（`n_alloc_fail` 1→0・slot1=線9 に `source=0x1e`）。LCD 非退行・`seam-lx6-m5-wifi` 非退行（バイト不変）・SMP 合成ビルド可（`TNUM_PRCID=2` で IPI ガード非発火）・golden は `seam-lx6-m5-factory` のみ更新（10 MATCH+3 NO_ABSOLUTE_GOLDEN）・QEMU 61 件件別一致。ガード発火の実演 12/12 PASS。**残件**: その先の `sdmmc_card_init()` が全コマンド `ESP_ERR_TIMEOUT`（応答 0xff）で、**`SDXFER 8/8` は未観測**——新個体に microSD が挿さっていない疑いが濃厚だが未確認。**カード挿入状態を確認して採り直すまで、SD 動作を「直った」と書かないこと。** **2026-08-15 C-3段6で再測定**（別セッション・同一個体）: `esp_intr_alloc`の主因解消は再確認できたが（n_alloc_fail=0）、`sdmmc_card_init()`は依然2回ともTIMEOUT（0xff相当）で`SDXFER`行にすら到達しない——**前回と同じ症状が再現した**（偶発ノイズではなく再現性あり）。BL-H-9は引き続き保留。詳細`非公開作業記録/20260815-c3-smallitems/item6-blh9-coreBasic-sd.md`。 **2026-08-15 最終判定（クローズ）**: ユーザーが Core Basic 新個体へ microSD を挿入したとの申告を受け、同じ golden（`d0c561fa…`・無改変）を焼き直して再採取したところ、`sdmmc_card_init()` が1回目で通り（`sdcardinit=PASS_CSD_PLAUSIBLE`）、**`SDXFER 8/8`・H4再現0件・`sdspidev=PASS`**を実測（AC `F-1` 合格）。FAT読み書き・再マウント後の永続性も含め`[FAT]`/`[FATW]`の全VERDICTがPASS。カード未挿入が原因だったとの推測（RESULT.md §4）が裏付けられた——我々の割込みスロット対処に残課題は無い。**BL-H-9をクローズする。** 詳細`非公開作業記録/20260815-blh9-lx6-intr-slots/FINAL.md`。板は`seam-lx6-m5-wifi`（golden `45fc5863…`）へ復旧済み。 | LX6 |
| **BL-I-1** | **新規**（2026-08-14）。**ESP32-P4（RISC-V デュアルコア）を第3のチップとして統合する** | **段 7 系（7a〜7f）完了（2026-08-16）。段1〜6 も完了**——以下は各段の実施記録の積み上げで、最新の到達点は末尾の「段 7f」段落。**残るユーザー判断は判断点 C（P4 repo の処遇）のみ**。（訂正 2026-08-16・段7f: 直前までここには「**計画作成済み・ユーザーレビュー待ち**（コード変更ゼロ・実機不使用）」とだけ書いてあり、2026-08-14 時点の状態のまま止まっていた。実施記録は同じセルの中に積まれていたので、**先頭の一言だけが古い**という形になっていた。以下 2026-08-14 当時の記述を残す。**計画作成済み・ユーザーレビュー待ち**（コード変更ゼロ・実機不使用）。）**2026-08-14 ユーザー決定で射程変更**: C6 経由 Wi-Fi（esp-hosted/SDIO）も統合対象に含める（PLAN.md §8 改定——段7 を射程内へ昇格・3 分解（7a SDIO/7b hostedシム/7c C6ファーム供給）・判断点 C は「統合完了まで凍結→廃止候補」へ部分確定・Ethernet は射程外のまま）。**判断点は 2026-08-14 に全確定**（PLAN.md §9）: A=A-1（v5.5.4 タグ・submodule 単一）/B=B-2（chip 層を本 repo へ複製＋pristine 監査）/D=ハイブリッド（段2 eager・段4 以降 OFF から）/E=E-1 実機ランナー正本（**esp-emulator は評価の結果「現状使えない」と判定**——2nd-stage BL 序盤のバスフォルト嵐/ROM ハング、positive control で emulator 側非互換と確定。`非公開作業記録/20260814-esp-emulator-eval/`）/F=F-1（段4 で NO_ABSOLUTE_GOLDEN→安定後昇格）。**段1（受け皿の骨格）完了（2026-08-14）——ただし実機起動は未確認＝残件**。記録 `非公開作業記録/20260814-p4-stage1/README.md`。入口条件は**足りる**と判定: P4 のチップ層・ターゲット層は **esp-idf のヘッダ/ld を 1 本も使っていない**（`ninja -t deps` の実依存 120 本中 esp-idf 由来 **0**、ld に `INCLUDE` 0 本）ので、段1 の範囲では IDF の版が効かない。v1.3 シリコン回避策 `CONFIG_ESP32P4_SELECTS_REV_LESS_V3` / `CONFIG_ESP32P4_REV_MIN_100` は **v5.5.4 タグに実在**（`components/esp_hw_support/port/esp32p4/Kconfig.hw_support:4,31`）。作った受け皿: 新規 6 本（`cmake/toolchain-riscv-esp32p4.cmake` / `cmake/a1_p4_stage1.cmake` / `cmake/a1_p4_chip_pristine_audit.sh` / `fmp3/arch/riscv_gcc/esp32p4/chip.cmake` / `fmp3/target/m5stamp_esp32p4_gcc/target.cmake` / `CMakeLists.txt` の +25 行分岐）＋ cfg_py テンプレート 5 本 ＋ chip 層 26 本のバイト同一複製（B-2）＋ svn target 26 本の取り込み。**cfg 等価性は cfg.rb+.trb とバイト一致（4 生成物すべて MATCH）**、positive control 3 本（`clic_kernel.py` / `chip_kernel.py` / `target_class.py` を各 1 箇所壊す）とも MISMATCH を出す。**pristine 監査は configure 時 fail-closed**（乖離・欠落・未申告追加の 3 型を実演で検出、configure が FATAL_ERROR で止まることも実演）。**`FMP3_DUMP_FORMAT` は srec で決着**（未調査 #3）——上流の実効値が srec（`DUMP` を上書きする Makefile が chain に 1 本も無い）で、A/B 実測でも dump と 4 生成物がバイト同一。pass2 が ROM イメージを実際に読んでいることは PC で確認済み。副産物: **`--rom-image` は pass2 の `offsetof_*` には効かない**（`cfg_py/pass2.py:93-102` が固定名 `cfg1_out.srec`→`cfg1_out.dump` の順で読む）＝同じ build dir で形式を切り替えると古い srec が黙って勝つ。**ELF リンク成功**（RISC-V / ilp32f / entry `0x4ff00000`＝`toppers_start`）——test_int1@PRC=2 と sample1@PRC=1 の 2 構成、pass3(check) まで通る。実行はしていない。**非回帰: 既存 12 preset の sha256 が前後で 12/12 完全一致**（MATCH 10 + NO_ABSOLUTE_GOLDEN 2。段1 は preset を 1 本も足していない＝F-1）、**QEMU 61 件 FAIL=0**（PASS=54/DONE=6/SKIP=1）。**段1 で見つかった 2 件**: (a) sample1 は P4 では PRC=1 でしか建たない（`target_test.h:61` が `INTNO1` しか定義せず、`sample1.c:321-342` が PRC 数だけ `INTNO` を要求する。svn も同じ理由で `tools/fmp_app` へ差し替えている）、(b) `--gc-sections` + pass3(check) の穴——`kernel_check.py` は tinib/mpfinib/cycinib/alminib の 4 表を cfgData が空でも無条件に引くのに svn `Makefile.target:35` は mpfinib 1 本しか保持しておらず、CRE_CYC が 0 個のアプリで pass3 が落ちる（4 本すべて保持するよう `target.cmake` で是正）。**残件**: 実機起動の確認、段2 以降で esp-idf を実際に使うときの版差再判定（`soc/esp32p4`+`esp_rom/esp32p4` で 22 ファイル差分・ROM ld 2 本）、`tools/`（2,347 行）の取り込み、実機ランナー（E-1）。なお P4 repo のコミットメッセージが書く `v5.5.4-1169` は本機の実測（`git describe` で `v5.5.4-48358`、first-parent 18188）と食い違う（**未確認**、段2 の前に要確認）。**段2（svn 版との等価再現・実機）完了（2026-08-14）**——記録 `非公開作業記録/20260814-p4-stage2/`（判定基準 `AC.md` は**実機を焼く前に固定**）。実機は **M5Stamp ESP32P4 rev v1.3・MAC `xx:xx:xx:xx:98:86`** の 1 枚のみ（P4 repo の 52 件記録が使った板は `XX:XX:XX:XX:98:0E` で**別個体**＝「同型の別個体で同じ判定」）。**判断点 A-1 は実機で最終確認できた**: `v5.5.4` タグの IDF で `fmp_loader` が**ビルドでき・起動した**（`ESP-IDF: v5.5.4` / `Min chip rev: v1.0`・`Chip rev: v1.3` ＝ v1.3 回避策が実際に効いている。段1 は Kconfig の存在までしか見ていなかった）。**`test/` 52 件を実機実行して svn 実績と食い違い 0 件**（PASS 44 / DONE 7 / SKIP 1 / **FAIL 0**、`行数=52 内訳合計=52`）。SMP canary `test_mtrans2` は 5 回とも DONE（`E_OK=1000` / `E_QOVR=0`）。**等価の実測**（バイト一致は原理的に不成立＝dcre で `kernel/` 41 本差分）: `libfmp3.a` の member 43 本を`objcopy --strip-debug --discard-locals` で比べて **SAME 21 / DIFF 22**。SAME 側に**チップ層・ターゲット層・RISC-V 共通部・非TECS版システムサービス・library がまるごと入る**（＝build system の差に起因する不一致 0 件）。DIFF 22 は (a)dcre のソース差 16 /(b)dcre のヘッダ差 1（`sys_manage`）/(c)cfg 生成物の dcre 差 1（`kernel_cfg`）/(d)`__FILE__` のパス長のみ 3（`.text` はバイト同一）/(e)`__DATE__` のみ 1（`banner`）に**全件分類でき、説明できない差分は 0**。比較器の positive control（`.text` 1 バイト改竄で DIFF・真に同一な obj で SAME）も実演済み。**取り込み（段1 残件 4）**: `tools/` 2,347 行のうち **7 本・約190 行だけ**を svn とバイト同一で取り込み（`fmp_app` 3 本＋`fmp_loader` の IDF 側 4 本）、除外 7 アプリ＋3 台本の理由を `tools/IMPORT_PROVENANCE.md` に固定。**`build_fmp3_lib.sh` だけを同名・同出力先の CMake 駆動版へ差し替えた**ので**「svn ビルドと本 repo ビルドの違いは libfmp3.a だけ」が構造的に成立する**（`cmake/a1_p4_tools_import_audit.sh` が configure 時に sha256 で fail-closed 検査）。**書込み台本 `esp/boot/flash_and_capture_p4_usj.sh` は MAC 照合を内蔵**（期待値違い・禁止 MAC の 2 型で実演。上流 `run_fmp_test.sh` は `/dev/ttyACM0` 直書きで複数板環境では別の板を焼くため不採用）。実機ランナー `scripts/run_tests_p4_realhw.sh`＋対象一覧 `scripts/p4_test_list_svn52.txt`（件数の正本は生成物）で **判断点 E-1 を達成**。**非回帰: 既存 12 preset が段1 の記録と 12/12 完全一致**（MATCH 10＋NO_ABSOLUTE_GOLDEN 2、preset は 1 本も足していない＝F-1）。cfg 共通部は無改変（`git diff --stat` が `cmake/a1_p4_stage1.cmake` 1 本のみ）なので QEMU 全件は**実施していない**（代わりに段1 経路の再ビルド＋`cfg_equivalence.sh` MATCH を確認）。**段1 残件 3（pin の食い違い）は決着**: **`v5.5.4-1169` が正しく、段1 の 48358 は shallow clone の産物**——`esp-idf/.git/shallow` の graft 点が `v5.5.4` ちょうど 1 点なので `A..B` の除外集合が {A} に縮み範囲がほぼ全履歴に膨らむ。実際の親も除外した `git rev-list --count bb2188bf ^7355072 ^5b04915f` は **1169**（一般則: **shallow clone で `git describe`/`A..B` の件数を根拠にしない**）。**途中で踏んだ罠（記録）**: 上流 `main/CMakeLists.txt` の `add_custom_command(OUTPUT=libfmp3.a)` は `DEPENDS` を持たず**ファイルが在るだけで最新扱い**になるため、最初の smoke run は前のアプリを焼いたまま **3 件とも「もっともらしい NO_MARKER」**を出した（実ログを開いて発覚。runner に `rm -rf fmp3_build` と「頼んだアプリが入ったか」の build ログ検査 `WRONG_APP` を追加）。**板の最終状態**（P4 に golden は無いので「最後に焼いた物」を記録）: 本 repo CMake ビルドの `fmp_app`（方式(a)・PRC_NUM=2・eager）、`fmp_loader.bin` 237,264 B / sha256 `39b8321e05536cbc3c570de0b7b8e9b824a548d2378a541f6657ec0027740b09`（`__DATE__`/絶対パスが入るので golden ではない）。**読み取り専用の約束は守った**（P4 repo・svn 作業コピーとも今日触られたファイル 0 件。参照ビルドは scratchpad の複製で実施）。**残件**: 段3 は「dcre 版で 52 件」が段2 で済んだので **dcre 固有テスト（`test_dcre*` 等）の洗い出しから**、PIE/HWLP 自体を狙うテストは未実施（`fmp_pie_*`/`fmp_hwlp_app` は未取り込み）、`assert(rom_index == 2)` の実機確認は依然**未確認**（段2 は方式(a) なので通っていない）、`SOURCE_DATE_EPOCH` が方式(a) 経路に通っていない（段4/5 で golden 化するときに要る）。**段3（dcre固有テストの実機再現）完了（2026-08-14）**——記録 `非公開作業記録/20260814-p4-stage3/`。**段4（seam 化）完了（2026-08-14）——実機で hello 到達**。記録 `非公開作業記録/20260814-p4-stage4/`（判定基準 AC.md は焼く前に固定）。**可否判定**: `assert(rom_index == 2)` は**生きている**（本 repo が建てた P4 bootloader で `CONFIG_COMPILER_OPTIMIZATION_ASSERTION_LEVEL=2`／`-DNDEBUG` 0 件／`bootloader.elf` の strings に実在。3 通りで確認）。`rom_index` は「load_addr が `[0x4000_0000,0x4400_0000)`（P4 は D/I 窓が同一）か PSRAM 窓に入るセグメントの本数」（`bootloader_utility.c:820-843`）で、**seam は「マップされるセグメントをちょうど 2 本にする」だけで成立する**（実 IDF アプリ `tools/fmp_loader.bin` も 2 本）。**S3 との最大の差: P4 では FMP3 側の flash MMU 設定コード（S3 の `flash_cache_init.c` 相当）が要らない**——bootloader の `set_cache_and_start_app` が cache 無効化→`mmu_hal_unmap_all`→2 本 map→bus 有効化(core0/1)→cache 有効化 をしてから entry へ jump する。app_desc は S3 と同じく必要（`esp/boot/seam_p4_appdesc.c` 新設）。**新設**: `fmp3/target/m5stamp_esp32p4_gcc/esp32p4_xip.ld`（複製ベース・`esp32p4_fmp.ld` は無改変＝方式(a) 不変）／`cmake/a1_p4_seam_image.sh`（elf2image ＋ 焼く前の C-1〜C-5 検査・**ビルドに組み込んだ fail-closed**）／`esp/boot/seam_p4/`＋`build_seam_p4_bootloader_esp32p4.sh`（bootloader/ptable。**`CONFIG_BOOTLOADER_WDT_ENABLE=n` 必須**・UNICORE にしない）／`flash_and_capture_p4_usj.sh` の `SEAM=1` モード（MAC fail-closed は共有）。**判定表**: H-1 受理（`Loaded app from partition at offset 0x10000`・assert 非発火）／H-2 バナー到達／H-3 tick 連番 31 個／H-4 60 秒 例外・ハング・リブート無し／H-5 **既存 12 preset は段1・段2 の記録と 12/12 同一 sha256**、`seam-p4-smp` を `GOLDEN_STATUS=NO_ABSOLUTE_GOLDEN` 付きで追加して **13 構成 MATCH=10／NO_ABSOLUTE_GOLDEN=3・rc=0**。**ld 設計で判明した制約**: `start.S:150` の `jal` は ±1MB なので start.S を RAM・カーネルを flash に置くと `R_RISCV_JAL` truncated でリンク不能（fmp3_core 無改変の約束のため **text は全部 flash XIP**）。**最大の落とし穴（実測・JTAG で確定）**: flash の並びを「rodata が低位・text が高位」にすると**起動しない**——`lw sp,0(_kernel_istkpt_table)`（DROM のデータ読み）が IROM 側物理ページの中身を返し、sp が壊れて Store access fault→mtvec 未設定のため ROM で無限ループ。**実 IDF アプリと同じ並び（text 低位・rodata 高位、app_desc は `.flash.appdesc` 名で esptool に先頭へ移させる）に合わせると一発で起動**（機序は未確認。有力な読みは bootloader 自身の flash mmap 窓が `MMU_BLOCK0_VADDR=SOC_DROM_LOW=0x4000_0000` であること）。**`SOURCE_DATE_EPOCH` が P4 経路に通った**（バナーが `Jul 14 2017`＝段2 残件の解消）。**段5 の入口条件**: (1) **CPU クロック**——seam の実クロックは bootloader が残した **90MHz** で `MTIMER_FREQ_MHZ=360` と食い違い、**tick が実測 約4倍遅い**（500ms 指定が約1.94s。焼く前に立てた予測どおり＝mtime が CPU コアクロックで歩進することの seam 側からの裏付け）。時間依存テストの前に (a) 360MHz へ上げる か (b) 定数を実クロックへ合わせる かを決着させること。(2) PRC_NUM=1 のまま（core1 起動は段6。`A1_P4_SEAM` は PRC>=2 を fail-closed で拒否）。(3) seam 用の実機テストランナーが無い（段2/3 のランナーは方式(a) 前提）。(4) `target_test.h` は `INTNO1` のみ。(5) **JTAG を板固定で包む台本が無い**——本段で openocd をシリアル無指定で起動し**禁止一覧の別の板の TAP を read-only で叩く事故**を起こした（halt も書込みも不成立。以後はシリアル固定。詳細は段4 README §7） **段5（seam の実用化）完了（2026-08-15）**——記録 `非公開作業記録/20260815-p4-stage5/`（判定基準 `AC.md` は**コードを 1 行も変える前・実機へ焼く前に固定**）。**(1) CPU クロック 360MHz 昇圧（ユーザー決定 (a)）**: 一次資料で分かった核心は**「90MHz は CPLL=360MHz を cpu_div=4 したもの」**（`esp-idf/components/esp_hw_support/port/esp32p4/rtc_clk.c:339-343`）＝ CPLL は既に enable・校正済みで、**昇圧に必要なのは分周器 4 本の書き換えだけ**（regi2c も PLL 再校正も IDF ソースの追加リンクも不要）。目標値と順序は同 `:224-262,292-300` のUpscaling 経路そのまま（APB→SYS→MEM→CPU、各段 `bus_update`）。実装は新規 `esp/boot/seam_p4_clk.c`（**RAM 常駐 `.iram_text`**＝切替中に flash から命令をフェッチしない。IDF も既定で IRAM 実行）で、**seam のエントリから `toppers_start` へ飛ぶ前**に呼ぶ＝**svn 取り込みの target 層を 1 バイトも触らずに済む**。ガード 2 本（源が CPLL・cpu_div==4）と読み返し検査つき・`A1_P4_SEAM_CLK360`（既定 ON）で切れる。**実測（新設の測定器 `scripts/p4_tick_measure.py`＝行ごとにホスト時刻を打つ・読み取り専用・MAC fail-closed）**: 昇圧前 **2001.11ms**（指定 500ms の 4.0022 倍・sd 2.02ms）→ 昇圧後 **499.89ms**（比 0.9998・sd 2.96ms）。**測定器自体を 2 回直した**——(a) 繋いだ瞬間の 1 回目の read に溜まっていた分が入り間隔 0ms が混ざる、(b) 板は誰も読んでいない間 syslog をため込み、繋ぐと `51 messages are lost.` と共に数百行が同一時刻で流れ込む（warmup 4 秒を捨てる形へ）。段4 の『約1.94s』は測り方の粗さで、**正しくは 2.00s**（予測の 4 倍は当たっていた）。60 秒 tick 131 個・欠番ゼロ・事故マーカー 0。XIP 実行中の昇圧で flash が壊れていないことは「昇圧直後に flash IROM 上の関数が flash DROM 上の文字列を読んで印字できた」（`nm`/`objdump` で所在を確認）＋全機能テスト通過で示した（**ただし『XIP 中の分周器切替が安全』という一次的保証は esp-idf からは得られない**——IDF は常に IRAM 実行。条件を揃えただけ）。方式(a) のビルドに昇圧コードが入らないことは `build.ninja` の機械照合（0 件 vs 3 件）で確認。**(2) seam 用実機ランナー** `scripts/run_tests_p4_seam_realhw.sh` 新設（**方式(a) 版は 1 行も変えていない**）。判定規則は同一、焼くのは共通台本の `SEAM=1` 経路（MAC fail-closed）、**WRONG_APP をビルド側と実行側の 2 段で検出**（採取ログの `Test program: …/<name>.c` ＝板が実際に何を実行したかで判定）、`build/seam-p4-smp` を上書きしない（台本自身が拒否）、`BUILD_ONLY=1` で実機に触れず分類だけできる。**(3) `target_test.h` の INTNO 拡張**: **INTNO2=45 / INTNO3=19**（`INTNO1=17` は無改変）。選定は一次資料（3=IPI・7=tick・16=SIO・18=`INTNO_UNOPTED`＝登録禁止・22/40-44=IDF 予約・46=EMAC・47=SDMMC）に基づき、**新設 `cmake/a1_p4_intno_audit.sh` が現物のヘッダから抽出して毎 configure で機械照合**（positive control 5 通りとも発火）。cfg テンプレート側の追加検査は不要（`chip_kernel.py:16-25` が 0..47 を全 prcid で有効化済み）。**乖離の申告**: 既存監査の射程を先に確かめた（chip 層と tools のみで **target 層直下を見る監査は無かった**）ところ、**段E/段T1 で `target_kernel_impl.h`・`target_syssvc.h` が申告なしに書き換わっていた**ことが判明。新設 `fmp3/target/m5stamp_esp32p4_gcc/IMPORT_PROVENANCE.md`（§1 無改変 23 本の sha256／§2 申告済み乖離 3 本の**乖離前・乖離後の両 sha256 と理由**／§3 本 repo 産 7 本）＋ `cmake/a1_p4_target_import_audit.sh`（configure 時 fail-closed、positive control 5 通り）で、段E/T1 の 2 本も遡って記録した。**検査器自身の欠陥も 1 件直した**（sed の後戻りで §1 の行が §3 にも当たり内訳が二重に数えられていた→awk で列に割る）。**(4) 機能テスト全件（seam・PRC=1・360MHz）**: 対象は `fmp3_core/test/test_*.c` 全件（`行数=61 内訳合計=61`）で **PASS 40 / DONE 3 / SKIP 1 / FAIL 2 / BUILD_FAIL 15**、NO_MARKER=0・WRONG_APP=0・FLASH_FAIL=0。焼いた 46 件**すべて**のログに `P4CLK … cpu=360MHz` があり全件が昇圧後で走った。**方式(a)・PRC=2 の実績との件別突合は 一致 44 / 差 17**で、**差 17 件はすべて PRC 数に帰着**（15 件は `CLS_PRC2`/`CLS_ALL_PRC2` が `TNUM_PRCID==1` で未定義＝cfg で建たない、2 件（`test_dcre1`/`test_dcre2`）は**方式(a)・PRC=1 でも同一行・同一エラー**で FAIL することを対照実験で確認——`mact_tsk(…,2)` 等が PRC2 を実行時に要求するため）。**AC の「FAIL=0」は満たしておらず、緩めずに不合格として記録した**（止まる条件 S-2＝カーネル/チップ層の欠陥には該当しない）。差 17 件は**全部 PRC=2 で PASS/DONE の実績がある**（段2 の 12 件・段3 の 4 件・本段の `test_dcre5`）＝カーネル層としては 61 件すべてに実機通過実績がある。**`test_dcre5` は本段で初めて P4 で成立**（方式(a)・PRC=2 で PASS。段3 は `'INTNO3' undeclared` で建たなかった）。**(5) 分類中に見つけた seam 固有の欠陥（直した）**: `test_notify1` が `E_SYS: symbol '_kernel_almhdr_ALM3_p_evar' not found` で建たない。3 通り建てて分離（seam PRC=1 落ちる／方式(a) PRC=1 建つ／seam PRC=2 落ちる）＝**PRC ではなく seam 固有**。機序は `-fdata-sections`＋`--gc-sections` で `intptr_t *const` が定数畳み込みされ**参照されなくなったセクションが gc で落ちる**こと（方式(a) は `-fno-function-sections` でたまたま生き残っていた）。`esp32p4_xip.ld` の `.flash_rodata` に `KEEP(*(.rodata._kernel_* .srodata._kernel_*))` を追加して解消（`.rodata` +296B。段1 の `-Wl,--undefined=<表名>` はアプリ依存の名前には使えないため）。**段4 では見えなかった欠陥**——アプリが `fmp_app` 1 本だけだったため。**(6) JTAG 板固定台本** `esp/boot/openocd_pinned.sh` 新設（段4 §7 の事故の再発防止）: `--serial <MAC>` 必須（無指定なら openocd を 1 回も起動しない）・禁止 MAC 内蔵・by-id 実在確認・**起動後に `esp_usb_jtag: serial (<MAC>)` が出たことを事後照合**・**禁止一覧が `flash_and_capture_p4_usj.sh` の一覧と食い違ったら止まる**（写しの腐敗を検出。相手の台本を書き換えないのは並行セッションが実行中の台本を作業中に変えないため）。positive control 3 型＋正常系 1 本。**(7) golden**: 前後で `PRESETS=ALL` が **13 行・MATCH=10／NO_ABSOLUTE_GOLDEN=3・rc=0**、**動いたのは `seam-p4-smp` の sha だけ**（`2a4d207a…`→`8a9108d7…`。昇圧コードと ld の KEEP が入ったので**ロードされる中身が実際に変わっている**＝段E/T1 の『差は app_desc の sha だけ』とは別種）。`GOLDEN_STATUS=NO_ABSOLUTE_GOLDEN` のまま（昇格はユーザー判断）。**昇格の判断材料**: (i) 再現性あり（stash 復元＋`rm -rf` からの再ビルドで前後とも同値）、(ii) **デバッグ情報敏感性あり**（`A1_P4_SEAM_CLK360=OFF` 版と段5 前版の差は **63 バイト＝`app_desc.app_elf_sha256`(32B) ＋ 末尾チェックサム/イメージ sha256(33B) のみ**、**ロードされる中身の差は 0 バイト**＝`.S` のコメント 1 行で sha が動く。代替案として『マップ 2 セグメント＋RAM セグメントだけの sha』は未実装・提案のみ）。cfg 共通部は無改変なので QEMU 全件は**実施していない**（明記）。読み取り専用の約束は守った（P4 repo・svn とも作業時間内に触られたファイル 0 件）。**板の最終状態**: seam・`fmp_app`・PRC=1・**360MHz**、app sha256 `8a9108d7580430e9cedc6b1f3833d33168f2ad908015d19937e5189c96084308`（bootloader/ptable は段4 と同一・再ビルドせず）。**段6（SMP/core1）の入口条件**: (1) **seam に core1 を起こす主体を作る**（方式(a) は `fmp_loader.c:38-41` が HP_SYS_CLKRST／`ets_set_appcpu_boot_addr`／`esp_cpu_unstall(1)` を実行していた。`cmake/a1_p4_stage1.cmake:192-197` の fail-closed を開けるのはその後）、(2) 段5 で回せなかった 17 件が seam・PRC=2 で通ること、(3) `test_mtrans2` を複数回（storm breaker の定数 `CLIC_STORM_*` は **360MHz 実測のチューニング値**で、段5 で実クロックが 360MHz に揃った今ようやく方式(a) と同じ前提になった）、(4) bootloader が core1 の cache bus を有効化していること。**その他の残件**: `SIL_DLY_TIM1/TIM2` の実測較正は**M5Stamp ESP32P4 のみ 2026-08-15 C-3段1 で完了**（旧値14/8→較正値8/6、`test_dlynse` OK7/NG10→OK17/NG0、seam-p4-smp golden sha256更新。Unit PoE-P4・Tab5 の2ボードは未実施のまま。`非公開作業記録/20260815-c3-smallitems/item1-p4-dlynse-calibration.md`）、`test_ipmmask` は**2026-08-15 C-3段2 でビルド経路（A1_P4_APPDIR=test_ovr 新設）は解消し実機まで焼けるようになったが、INTNO1優先度をTMAX_INTPRIへ揃えても依然FAIL**——CLIC優先度マスク（t_set_ipm/threshold）が境界条件（閾値=割込み自身のレベル）で実際にマスクしていない疑いが実測で判明、カーネル/CLIC HALの検証を要するため未解決のまま台帳へ残した（`非公開作業記録/20260815-c3-smallitems/item2-p4-test-ipmmask.md`）。**2026-08-15 の深部調査（`非公開作業記録/20260815-p4-ipmmask-deep/`）で原因を同定した**——実機 probe（`esp/p4probe/app/ipmthresh_probe/`、`A1_P4_APPDIR=probe` 新設）でレジスタの書き戻しと配送を直接測ったところ、**線側の優先度バイト `clicintctl[31:24]` は下位5ビットがハードで1に強制される（書いた0x20が0x3fとして読める）のに、閾値レジスタ `CLIC_INT_THRESH[31:24]` は書いた値をそのまま保持する（0x20は0x20のまま）という非対称**があり、`INT_IPM(ipm)=(-ipm)<<5`（`fmp3/arch/riscv_gcc/esp32p4/chip_kernel_impl.h:143`）が**下位5ビットの1詰めを欠く**ため閾値だけが0x1F低くなる。結果、閾値と同じレベルの割込みだけが通り抜ける。配送マトリクス9行すべてが撃つ前に固定した期待と一致（FMP3符号化の境界 C2/C6/C8＝DELIVERED＝欠陥、IDF符号化 `(L<<5)|0x1F` の境界 C3/C7/C9＝MASKED＝修正案が効く、positive control C1＝DELIVERED、negative control C4＝MASKED）。**修正は未実施**（`INT_IPM` は pristine 監査つき chip 層なのでユーザー判断待ち。1行修正案＋tick/IPIを殺さないことの確認＋同根の別欠陥2件 D2 `chip_support.S:135-142` の `li a3,1`（内部割込みハンドラ中の閾値がレベル0）・D3 同`:204-208` `irc_get_intpri` の `>>5` 欠落 は RESULT.md §5）。**golden 影響ゼロ**（11 MATCH+2 NAG 実測）、PIE/HWLP の OFF との A/B は**2026-08-15 C-3段3で実施**（seam・PRC=2・機能テスト61件、両腕ともFAIL 0・件別完全一致——ただし現行対象集合にPIE/HWLPを使うテストが無いため「差が出ないことの確認」に留まる。`fmp_pie_*`/`fmp_hwlp_app`の取込みは実施せず残件。詳細`非公開作業記録/20260815-c3-smallitems/item3-p4-pie-hwlp-ab.md`）、seam・PRC=2 を開けたら `esp/eth/os/fmp3_eth_pools.h:129-134` の「線17=crosscore」記述と `INTNO1=17` の食い違いを再検討すること。 **段6 完了・**`seam-p4-smp` は同日 実 sha へ昇格**（F-1 最終段・matrix 11 MATCH+2 NO_ABSOLUTE_GOLDEN 実測・デバッグ情報敏感性の注意は preset description）（2026-08-15・実機。記録 `非公開作業記録/20260815-p4-stage6/`。判定基準 `AC.md` はコードを 1 行も変える前・実機へ焼く前に固定してコミット `a7c8464`）**——**seam で core1(PRC2) が起き、機能テスト 61 件が seam・PRC=2 で FAIL=0・方式(a)・PRC=2 の実績との件別食い違い 0 件**。**(1) 実装位置**: `target_mprc_initialize()`（ESP32-S3 の seam と同じ作法）から本 repo 産の `esp/boot/seam_p4_core1.c` を呼ぶ。seam のエントリから起こさないのは**構造的な理由**——core1 が `slave_wait` で読む `start_sync[]` は **.bss** で、そのゼロ埋めは master が `toppers_start` の中で行う（`start.S:109-138`）。方式(a) では IDF の起動処理が `app_main` より前に済ませていたが seam にはその前段が無い。`target_mprc_initialize()` は `start.S:174` から＝**.bss/.data 初期化後・master のみ・MAGIC 書込みの直前**。svn 取込み層への**申告つき乖離**（`IMPORT_PROVENANCE.md` §2、乖離前 `f76c5020…`→乖離後 `b542d93a…`）。**(2) 方式(a) の列をそのまま写しただけでは動かなかった**（実機で確定・本段の中心的発見）: JTAG 実測で cpu0 は `barrier_sync`（`startup.c:97`）、cpu1 は ROM のパニック（`mcause=0x30000001`＝Instruction access fault・`mepc=mtval=0xd9d3514a`・`mtvec` は ROM のまま＝`chip_initialize` 未到達）。ROM の `ets_set_appcpu_boot_addr`(0x4FC000A8) を逆アセンブルすると `lui a5,0x50110 / sw a0,356(a5) / ret` ＝ `LP_SYSTEM_REG_BOOT_ADDR_HP_CORE1_REG`(**0x50110164**) を書くだけで、**そこは LP_AON＝常時給電ドメイン＝リセットを跨いで前回値が残る**。しかも FMP3 が制御を受け取った時点で core1 は既に clk 有効・reset 解除・stall code=0xFF（走行中）＝**方式(a) の 4 手はすべて no-op**（新設の `P4CORE1pre` 診断行で実測）。⇒ core1 は bootloader が RAM を載せる前に「前回の番地」へ飛んでいた。**方式(a) で表面化しなかったのは IDF の core1 入口 `call_start_cpu1` が先頭で `ets_set_appcpu_boot_addr(0)` を呼んでいたため**（`cpu_start.c:250`）。⇒ 順序を「stall → 入口アドレス=0 → clk/reset → **core1 ソフトリセット**(`LP_CLKRST HPCPU_RESET_CTRL0` bit29) → 入口アドレス → unstall」へ組み替え、**入口を RAM 常駐トランポリン**（方式(a) の ld は全 text が L2MEM なので入口も RAM だった）にし、トランポリン先頭で IDF と同じ後始末（0x50110164 を 0 に戻す）をする。レジスタ番地は**手で覚えず** bootloader サブビルドの `compile_commands.json` の指定で esp-idf ヘッダをプリプロセスして導いた。**(3) 入口条件4 は確かめたら空振りだった**: P4 の `cache_ll_l1_enable_bus()` は `//not used, for compatibility` の**空実装**（`hal/esp32p4/include/hal/cache_ll.h:1021-1024`）。段4 の記録は「その行が在る」までは正しいが「core1 に効いている」という含みは P4 では成り立たない（外部メモリは共有 L2 経由）。十分性は実動作でしか言えず、実際 core1 が flash IROM のカーネルを走らせて裏が取れた。検査器自体の判別力は positive control（`-DCONFIG_ESP_SYSTEM_SINGLE_CORE_MODE=1` で該当呼出しが 2→0 件）で確認済み。**(4) 判定**: 61 件で **PASS=53 / DONE=7 / SKIP=1 / FAIL=0**、行数=内訳合計=61、**svn 実績（方式(a)・PRC=2）との食い違い 0 件**。PRC=2 要求 17 件は**件別に全一致**（`cyclic1`/`malarm1`/`mmutex1`/`mtskman1-3`/`spin1`/`spinlock1`/`dcre1-5` が PASS、`mtrans2-5` が DONE）。段5（seam・PRC=1）との差は 17 件ちょうどで、その集合は「PRC=2 を要求する 17 件」と**完全に一致**し全件が改善方向（BUILD_FAIL/FAIL→PASS/DONE）。61 件すべてのログに `cpu=360MHz` と `P4CORE1 rc=00000000` がある。**`test_mtrans2` は 6 回とも DONE**（storm breaker の前提が 360MHz で揃っていることも毎回確認）。60 秒 smoke は両 PE の tick が各 **131 個・欠番ゼロ**・事故マーカー 0・`rst:` 1 本。**(5) positive control**: 起床コードだけを切った版（`-DA1_P4_SEAM_CORE1=OFF -DA1_P4_SEAM_ALLOW_PRC2=ON`、`nm` で 0 件を確認）では **`Processor 2 start.` が出ない**（`Processor 1 start.` すら出ない＝master が `barrier_sync` で待つ）。fail-closed の維持も 4 通り撃って確認。**踏んだ罠（同型の 3 度目）**: `TOPPERS_SEAM_P4_CORE1` を `target_compile_definitions(fmp …)` で渡したが、呼び手 `target_kernel_impl.c` は **`fmp3` ライブラリ側**なので届かず、**「ビルドは成功し起床コードは 1 命令も実行されない」イメージ**ができた。焼く前に `nm` と `objdump --disassemble=_kernel_target_mprc_initialize`（`j` 1 命令だけ）で捕まえ、`add_subdirectory` の前の `FMP3_COMPILE_DEFS` へ移した（同ファイルで `set_source_files_properties` のスコープ違いを既に 2 回踏んでいる。今回はスコープが「ディレクトリ」ではなく「ターゲット」だった）。**(6) 既定 PRC 数**: seam も **2** へ戻した（preset `seam-p4-smp` は名前どおり SMP を建てる。1 コアは `-DA1_P4_PRC_NUM=1` で明示）。fail-closed は性質を保ったまま条件を狭めた（seam かつ PRC>=2 かつ**起床コード無し**は今も止まる）。**(7) golden**: 前後で `PRESETS=ALL` が **13 行・MATCH=10／NO_ABSOLUTE_GOLDEN=3・rc=0**、**動いたのは `seam-p4-smp` の sha だけ**（`8a9108d7…`→`d942f715…`。PRC=2 化と起床コードで**ロードされる中身が実際に変わっている**）。`NO_ABSOLUTE_GOLDEN` のまま（**昇格はユーザー判断**）。**昇格の材料**: `rm -rf` からのクリーン再ビルド 2 回と matrix が独立に建てた値の **3 点が同値**（`d942f715…`）。敏感性（コメント 1 行で sha が動く）は段5 の観測どおりで変わらない。cfg 共通部は無改変（`fmp3_core` の差分 0 件）なので QEMU 全件は**実施していない**（明記）。監査 4 本とも rc=0（target 取り込みは §1=22 §2=4 §3=7）。読み取り専用の約束は守った（P4 repo・svn とも作業時間内に触られたファイル 0 件）。**板の最終状態**: seam・`fmp_app`・**PRC=2**・360MHz、app sha256 `d942f715a6eda4a076e4b474af7f8240138932c53f740bf6457ee0fe2e77291e`（bootloader/ptable は段4 と同一・再ビルドせず）。他の板には触れていない。**段7 系への申し送り**: `SIL_DLY_TIM1/TIM2` の実測較正は**M5Stamp ESP32P4 のみ 2026-08-15 C-3段1 で完了**（Unit PoE-P4・Tab5 は未実施のまま。詳細は上記および `非公開作業記録/20260815-c3-smallitems/item1-p4-dlynse-calibration.md`）／`test_ipmmask` はビルド経路は解消したが機能的には依然FAIL（**原因は 2026-08-15 の深部調査で同定済み＝chip 層 `INT_IPM` の下位5ビット1詰め欠落。修正はユーザー判断待ち**。詳細は上記および `非公開作業記録/20260815-p4-ipmmask-deep/RESULT.md`・`非公開作業記録/20260815-c3-smallitems/item2-p4-test-ipmmask.md`）／PIE/HWLP の A/B は2026-08-15 C-3段3で実施済み（差が出ないことの確認に留まる。詳細は上記および`非公開作業記録/20260815-c3-smallitems/item3-p4-pie-hwlp-ab.md`）／**seam・PRC=2 が現実になったので `esp/eth/os/fmp3_eth_pools.h:129-134` の「線17=crosscore」記述と `INTNO1=17` の食い違いはもう先送りできない**（ただし段E の eth シムは方式(a) 専用なので顕在化するのは seam＋eth を作るとき）／`seam-p4-smp` の実 sha 昇格はユーザー判断／実行時 WRONG_APP 検出は **59/61** でしか働かない（`test_hrt1`／`test_spin1` は `test_start()` を呼ばない。段5 が 1 件としていたのは `test_spin1` が当時 BUILD_FAIL で走っていなかったため）／チップ層 `esp32p4.h:169-174` の「要確認」注記は値の一致を本段で確認したが、**その手順だけでは足りない**ことも分かった（上流へ伝えるならこの点も一緒に）。  **C-1（CLIC 版 `esp_intr_alloc` シム）完了（2026-08-15）**——記録 `非公開作業記録/20260815-p4-clic-intr-shim/`（AC は焼く前に固定・`45fb22f`）。seam 版 Ethernet と Tab5 DSI の**共通前提**であり、射程は「アロケータ＋ビルド時衝突監査＋実機実証（合成利用者）」まで（実利用者の載せ替えは後続段・方式(a) には触れていない）。方式は**固定スロット式（cfg 事前宣言）＋プール払い出し**——`ena_int()` が `check_intno_cfg()` を通る以上、`CFG_INT` の無い線は実行時に開けられない（純粋な動的プールは構造的に不可能）。スロット数は BL-H-9 の教訓に従い**利用者の列挙**（EMAC 1／MIPI-DSI 1／GPIO 1／SDMMC 1／明示的な余裕 2 ＝ **NSLOT 6**、線 30..35）から導き、出典つきの表を線表ヘッダに置いた。**実機判定（M5Stamp P4）は I-1〜I-5 すべて PASS**（`TTSP_RESULT: PASS`・pass=9 fail=0 inconclusive=0）——線割付は MAP レジスタの**読み返し**で確認、発火は 128 発ちょうど、free 後は 0 回（MAP=22 の切断先へ）、再確保で復帰、二重確保は `ESP_ERR_INVALID_STATE`、枯渇は `ESP_ERR_NO_MEM`、60 秒で 120/120 一致。**途中で推測が 1 度外れた**（残差 1 発を「無効化中のペンディング」と読んで `clr_int` を入れたが run3 で反証され、run4 で測って **bootloader 引継ぎ時点で `FROM_CPU_1` の BIT(0) が既に立っていた**ことが判明＝257=1+128+128。`clr_int` は IDF 同等の理由で残したがコメントを訂正した）。**golden は 13 preset とも前後でバイト完全一致**（既定 OFF の opt-in＝`A1_P4_CLIC_INTR`。更新プロトコルは発動していない）。取込み層（chip 層・target 層・`esp/eth/`）は `git diff` 0 行。監査は **ヘッダ `#error` 13 通り／台本 7 通り＋既存 5 通りの非退行／新設のソース番号照合 3 通り**をpositive control で実演。**線17 の食い違い（段5/段6 残件）は決着**——両方それぞれの世界で正しい（方式(a)=IDF crosscore／seam=`INTNO1`）ので取込み層は変えず、どちらの世界でも本シムが 17 を使わないことをビルド時に保証した。板は golden `seam-p4-smp` へ復旧済み。  **段 7（C6 経由 Wi-Fi・esp-hosted/SDIO）は 7a-7d まで実施（2026-08-16・Tab5 実機）**——記録は `非公開作業記録/20260816-p4-7a-sdio/` `20260816-p4-7b-hosted/` `20260816-p4-7c-rpc-wifi/` `20260816-p4-7d-datapath/`（各段とも **AC を実機へ焼く前に固定**）。**進捗の正本は `非公開作業記録/20260814-p4-integration-plan/PLAN.md` §11-§14。**到達点: 7a=SDIO トランスポート（C6 の列挙・CMD52/53）／7b=esp-hosted の OS 抽象 vtable **61 スロット**の写像（静的契約検査つき）／7c=**RPC(protobuf) は出荷 C6 ファーム 1.4.1 と互換＝白**（C6 は 1 バイトも焼いていない。scan で自 AP を発見・STA 接続まで）／7d=**受信データパスは端から端まで開通**（実 LAN の 802.3 フレームが lwIP へ入り `pbuf_fail=0`/`input_fail=0`）が、**DHCP は未達**。**7d の主成果は現行バグ 1 件の根治**: `_h_thread_create` がスレッドを起こさなかった真因は「`p4hosted_pools.c` が `kernel_cfg.h` を見ずフォールバック ID を使い、**隣のタスク**を `act_tsk` していた」（`HOSTED_TSK1..8` が +1・`HOSTED_SEM1..16` が +2 ずれ。`-dM -E` でコンパイラの使った値を採って確定）。7c が疑った「戻り値の握り潰し」は**偽**——撃った先は実在の DORMANT タスクなので `act_tsk` は `E_OK` を返す（NC 実測で `act_ok=8 act_fail=0` なのに走ったスレッド 0 本）。根治は CMake の**前置 `-include kernel_cfg.h`**（取込み物に触らない対処）＋新設監査 `cmake/a1_p4_hosted_cfgid_audit.sh`（68 件全数・`-dM -E` 実測）。**ずれたままなら踏んでいた潜在バグ 2 件も消えた**（セマフォ枠 15/16 本目が `SERIAL_RCV/SND_SEM1` を指す＝destroy の drain でシリアル出力が止まる／タスク枠 8 本目が実行中の `HOSTED_TMR_TSK` を指す＝`_h_thread_cancel` が `ter_tsk` で殺す）。**7d の未達（7e へ）**: ホスト -> スレーブの転送は成立している（生 ARP を 10 本撃ち、1 本ごとにクレジットを前後で読んで `avail` 20 一定・`host_txcnt` 19->28＝**スレーブが消費して返している**）のに、PC 側の `tcpdump`（同一 L2・当該 STA MAC で待受）で**当該 MAC のフレームが 1 つも捕まらない**＝**電波に出ていない**。対照として他機の DHCP/ARP は同じ観測系で捕まり、C6 の無線送信自体も scan で生きている。**もう 1 件の現行の欠陥**: 連続実行で **1 回おきに** STA 接続が `reason=202`(AUTH_FAIL) で失敗する（6 回連続で完全に交互。`Req_WifiDisconnect` の先撃ちと待ちの延長では解消せず、どちら側が状態を持つかは**未確認**）。非退行: 7a/7b/7c の判定 23 項目を**同一ビルド**で再実測して同値、golden 13 構成は `preset` 行を全数 diff して差分 0 行（**preset は足していない**）、保護 3 構成の `build.ninja` に本段の記号 0 件（positive control 9 件）。  **段 7e（送信断絶の根本原因特定と DHCP/ping）完了（2026-08-16・Tab5 実機）**——記録 `非公開作業記録/20260816-p4-7e-tx-break/`（AC を焼く前に固定）。**Tab5 が C6（出荷ファーム 1.4.1・1 バイトも焼いていない）を Wi-Fi モデムとして使い、DHCP でアドレスを取り（`192.168.1.104` / lease 14400s）、ping が GW 4/4・PC 4/4・実在しないアドレス 0/4 で通った**（`SUMMARY pass=48 fail=0`。同一ビルドで 2 回再現）。**7d の「電波に出ない」の真因は 1 変数**: `Req_GetMacAddress` の `mode` は `wifi_interface_t`（`WIFI_IF_STA=0` / `WIFI_IF_AP=1`）なのに **1**（＝AP）を渡していたため **SoftAP の MAC** が返り、それを netif の `hwaddr` に入れていた。送信元 MAC が STA のものと違うフレームを AP が中継しないので電波に出ず、受信は同報だけ通り `tome=0` になっていた（実測 `if0=xx:xx:xx:xx:74:64` / `if1=xx:xx:xx:xx:74:65`・`differ=1`）。7d のコメントが根拠にしていた「`set_mode`/`set_config` も同じ 1」は**誤り**（前者は別 enum `wifi_mode_t`、後者は `iface` を送っていない＝proto3 の省略で 0）。**negative control**: `mode` だけ 1 に戻すと netif 由来のフレームは tcpdump で **0 本**（本体は ARP 18＋IPv4 6）。**ついでに潰した現行バグ 2 件**: (a) `SO_RCVTIMEO` は本 port の `LWIP_SO_SNDRCVTIMEO_NONSTANDARD=1` により **`int`（ミリ秒）**なのに `struct timeval` を渡していて**受信待ちが 2ms** になっていた（段E-seam の Ethernet は有線 RTT が 2ms 未満なので顕在化していなかった＝あちらの**潜在バグ**。ただし `esp/eth/app/net_probe_tests.c` は正しく `int` を渡しており直すものは無い。Wi-Fi の実測 RTT は 4.9〜34.9ms）、(b) ping 判定器が `seqno` を見ず `recv` を 1 回しか呼ばないため**1 つ前の応答を数える**偽陽性（7d/`run1` の `rtt_us=115` がその印。同時刻の tcpdump には reply 4 本すべてが写っていた）。**潜在バグ 1 件**: TX バッファ 640B は 501B 以上のフレームを黙って落とす（1600B へ）。**`reason=202` の交互問題は AP 側が状態を持っていた**——C6 も P4 も毎回リセットされる以上交互に変わる状態は残り得ず、**終了前に繋がったまま `Req_WifiDisconnect` を出す**（deauth が電波に出る）だけで **4 回連続すべて接続**（それまでは厳密に交互）。切断理由も `reason=8`(ASSOC_LEAVE) へ変わる。入口は `A1_P4_HOSTED_CLEAN_STOP`（**既定 OFF**＝測っていないものを既定にしない。既定 ON 化は 7f の判断）。**棄却した仮説**（一次資料で）: `host_cap`（上流も 0 を送る・スレーブはログに出すだけ）／TX 後の doorbell（上流にも無い）／checksum（既定無効・有効なら RPC も落ちる）／ヘッダ・番地・切上げの差（全フィールド突合せで同一）／スレーブの `station_connected`（wlan 実データを受信できている＝rxcb 登録済み＝真）／**スレーブ版数**（1.4.1 のまま通った＝**焼き直し不要**）。スレーブの一次資料は esp-hosted-mcu commit `ee11e08cd4f0b8f5f5c4c4138fa890697562d3cf`（Component Registry の v1.4.1 配布 zip とバイト同一を確認。GitHub にタグは無く `release/0.1` から到達）。非退行: 7a/7b/7c/7d の判定を**同一ビルド**で再実測して全 PASS・事故マーカー 0・`n_cmd_err` 1 のまま、golden 13 構成は `preset` 行を全数 diff して差分 0 行（**preset は足していない**）、保護 3 構成の `build.ninja` に本段の記号 0 件（positive control 131 件）。**取込み物には 1 バイトも触っていない**（変更は `esp/p4hosted/app/rpc_probe/rpc_probe.c` と `cmake/a1_p4_stage1.cmake` の 2 本だけ）。  **段 7f（esp-hosted Wi-Fi の仕上げ）完了 ＝ 段 7 系（7a〜7f）完了（2026-08-16・Tab5 実機）**——記録 `非公開作業記録/20260816-p4-7f-consolidation/`（AC を焼く前に固定）。**Tab5 が C6（出荷 1.4.1・1 バイトも焼いていない）経由で TCP まで通した**: TCP 1 往復（送 30B/受 30B・内容一致・21〜45ms）＋ **100 KiB を一方向に流し切る**（4 回とも全量。**1.9〜3.0 Mbit/s**。DUT 側と PC 側の 2 系統が独立に測って 4〜6% 以内で一致）＋ negative control（待ち受けの無いポートは `errno=104` で失敗＝判定器は always-pass でない）。**`A1_P4_HOSTED_CLEAN_STOP` を既定 ON にした**——変える前に「既定 ON でフラグ無しに建てた物の**中身が 7e の実測バイナリとバイト同一**」（ELF から `objcopy -O binary` した `rawbin_sha` が一致。画像の差 65B は `app_elf_sha256` と末尾の画像 sha256 のみで、**同じツリー・同じ値で名前だけ違うビルドディレクトリでも同じ 65B が動く**ことを positive control で実演）を確かめ、さらに最終構成で **連続 4 回すべて STA 接続**（`disc_reason` は毎回 `8`=ASSOC_LEAVE。7d の「1 回おきに `reason=202`」は 1 回も再発せず）。**データパスの実体を probe から括り出した**（7d が指定した順序どおり）: 新設 `esp/p4hosted/net/p4hosted_net.c`（802.3 実体）／`net/p4hosted_netops.{h,c}`（立ち上げ・DHCP・ping・TCP）／`esp/p4hosted/p4hosted_prt.{h,c}`（同期出力）。境界は `net/p4hosted_net.h` 1 枚に**上下 2 契約**（上=netif、下=新設 `struct p4hosted_net_xport`）として揃い、**probe は判定専用の枠へ戻った**（`verdict()` を呼ぶのは probe だけ）。**「移動であって書き直しでない」ことを機械照合**（`logs/60-move-audit.txt`。正規化差分で旧にしか無い行 18+38 は全数が seam・配置・重複除去で、**意味を変えたのは `rp_nf_*` を `static` にした 1 箇所のみ**）。括り出し後の DHCP/ping は **7e と同値**（`192.168.1.104`/lease 14400s・ping GW 4/4・PC 4/4・NC 0/4・`tome` 87〜90）＝**回帰無し**。非退行: 7a/7b/7c/7d/7e を**同一ビルド**で再実測して全 PASS（`SUMMARY pass=51 fail=0`。7e は 48 で、**増えた 3 件は TCP の 3 項目・既存は 1 つも減っていない**）、事故マーカー 0・`rst:` 1 本・`n_cmd_err` 1 のまま、golden 13 構成は `preset` 行を全数 diff して差分 0 行（**preset は足していない**）、保護 3 構成の `build.ninja` に本段の記号 0 件（positive control 141 件）、`fmp3_core` submodule の diff 0 行、**取込み物には 1 バイトも触っていない**。**7 系の既知の穴（正直に列挙）**: (1) 未送信 RPC **234 種**、(2) **スループットの位置づけが無い**（測ったが比較対象を持っていない）、(3) `esp/eth/lwip_port` の引き上げ未実施、(4) **7b の positive control 3 本は未実施**——ただし本段で前提の中身を初めて書いた（迂回 seam は無い＝`cache_sync_range()` が `static`／H3-c の「再現しない」理由は TCP を張った 7f で消えた／欠けているのは `IMPORT_DIFF.txt` の **D-n 単位の粒度と申告表の機械読み**で、それは `a1_p4_chip_pristine_audit.sh` に既に在る仕掛けの**移植**）（**2026-08-18 追記**: 前提整備（机上作業・実装ゼロ）を実施。`esp/p4sdio/IMPORT_DIFF.txt`（実測505行・19ハンク）の全行を `IMPORT_PROVENANCE.md` §3 の D-1〜D-10 へ1行ずつ帰属させた対応表を作成（`dn_mapping.tsv`、+/-/文脈の実マーカーと機械照合し不一致0を確認）。**未申告の乖離 11 行**（ファイル名変更に伴う機械的差分2行・`CACHE_OP_*`マクロの位置移動6行・diffアルゴリズムの境界ずれ3行——いずれも実ソースで意味変化なしと確認済み）と**空申告1件**（D-4=カーネルオブジェクトID改名。正規化器のRENAMESテーブルで両側とも吸収され差分に現れないため0行——設計上の必然であり欠落ではない）を確定。3本の次段設計骨子を起草（コードは書いていない）。記録 `非公開作業記録/20260818-p4-7b-pc-prep/`。3本自体は引き続き**未実施**）、(5) **P4 には golden が無い**（`app_elf_sha256` がビルドディレクトリの綴りに依存）、(6) **判断点 C はユーザー判断待ち**（本段は触れていない）、(7) 40MHz・2 コア未確認、(8) UDP/HTTP/DNS 未実施、(9) 長時間・連続負荷は未測定。**いずれも「今の到達点が偽である」型ではない。** 詳細は `非公開作業記録/20260814-p4-integration-plan/PLAN.md` §16。（2026-08-16 追記: 判断点 C の棚卸し実施。出典 repo `esp32_p4` への参照 216 件を機械分類——(a)取込み済み46/(b)記録のみ166/(c)出典にしか実体が無い4/(?)判定不能0。(c) 4件は全て `cmake/` の取込み監査・抽出スクリプトで、いずれも非既定オプション（golden 13構成はどれも未使用）かつ出典が無くても configure は WARNING止まりで完走（fail-open、実測確認）。golden `seam-p4-smp` の `build.ninja` に出典パス0本。結論案: 技術的には(c)を潰せば廃止可能だが、現時点では(c)が残っているため即時廃止は非推奨——`非公開作業記録/20260816-p4-decision-c-inventory/README.md` 参照。判断はユーザー待ちのまま）（2026-08-16 追記・判断点 C 第2段: 出典 repo 依存の監査4件を**自己完結化して (c)=0 にした**。各監査を「repo 内基準（sha256）との照合＝常に実行」＋「出典突合＝在れば実行・無ければ **skip を明示**」の2段構えへ載せ替え（新設 `cmake/a1_p4_import_baseline.sh`・`cmake/a1_p4_rpc_ids_audit.sh`、基準は `esp/p4sdio/IMPORT_BASELINE.txt` 3件／`esp/p4hosted/IMPORT_BASELINE.txt` 11件／`esp/p4hosted/upstream/proto/IMPORT_BASELINE.txt` 2件）。RPC-ID 抽出は**抽出元 `esp_hosted_rpc.pb-c.{c,h}` をバイト同一で取り込み**、毎 configure で抽出し直して生成物と照合する形にした（生成物の sha だけを基準にする案より強い＝抽出器の生死も測れる。positive control 9 件がどの機械でも走る）。実測: 出典を `/nonexistent/…` へ向けても4監査とも rc=0（skip は出力に明示）、configure は **CMake Warning 0 件**で完走（旧: 3箇所 WARNING）、positive control 4/4 が rc=1 で落ちて原状復帰も sha256 一致、golden 13構成は着手前と**差分0行**（MATCH 11 + NO_ABSOLUTE_GOLDEN 2）、保護3構成の `build.ninja` に本段の新規参照0件。mtrans2 の文書債務は出典 repo の `patches/` 5本をバイト同一取込みして**凍結**（打ち切りはユーザー判断・`非公開作業記録/20260816-p4-decision-c-selfcontain/MTRANS2-FROZEN.md`）。**廃止可宣言は起草のみで、出典 repo の削除・移動はしていない**——`非公開作業記録/20260816-p4-decision-c-selfcontain/{README.md,DECOMMISSION-READINESS.md}`、棚卸しの追補は `非公開作業記録/20260816-p4-decision-c-inventory/INVENTORY-ADDENDUM.tsv`）。**判断点 C 確定（2026-08-16 ユーザー決定）: esp32_p4 repo は「そのまま存置」**——廃止も退避もしない。自己完結化 (c)=0 は完了済みなので本 repo は出典なしでも回るが、この機械では出典突合（追加検査）を引き続き実行できる。BL-I-1 の残ユーザー判断は無くなった。**段 7g（プロトコル拡充スモーク・2026-08-17〜18）**: 7f が TCP まで通した esp-hosted Wi-Fi に、**UDP・HTTP・DNS** の判定器と PC 側台本を足した（`非公開作業記録/20260817-p4-7g-proto-smoke/`）。**最大の成果は DNS の構造問題を解いたこと**——本 port の `LWIP_DNS` は 0 で、その `lwipopts.h` は `esp/eth/IMPORT_PROVENANCE.md` に sha256 登録された**取込み物**なので書き換えると監査が落ちる。**探索路の手前に重ね書きヘッダ**（`esp/p4hosted/net/lwipopts_dns/lwipopts.h`。土台を相対パスで取り込んでから `LWIP_DNS` だけ上書き）を置く形で、**取込み物に 1 バイトも触らずに**有効化した。効いていることは機械照合済み（既定 .a の `dns_*` 定義 **0 個** / DNS 版 **7 個**、`p4hosted_lwip_rand` を未定義参照として持つ）。ビルド台本には `PORT_EXTRA`/`OUT_DIR` を足したが**既定は従来どおりで、既定の liblwip.a は sha256 がバイト不変**（positive control 済）。`A1_P4_HOSTED_DNS` は**既定 OFF の opt-in**（DNS 版 .a を先に建てる前提が増えるため）。**一方、UDP/HTTP/DNS の実測は取れていない**——**7f が使っていた AP が電波を止めた**（DUT 側 3 回・PC 側の独立スキャン 6 回とも自 SSID が出ない。LAN の既定 GW も 192.168.1.1 -> 192.168.1.213 へ変化、資格情報ファイルは 08-13 のまま）。association 前提の判定 8 件が落ち、`SUMMARY pass=45 fail=13`（7f は 51/0。**58 = 51 + 7** で既存判定が 1 つも消えていないことは数で確認）。**AP に繋がることを前提としない判定は全て PASS**（7a 7/7・7b 5/5・7c の RPC/scan 機構・7d 全部・事故マーカー 0・`rst:` 1 本・`n_cmd_err` 1）。**新しい AP の資格情報はユーザーしか持っていない**（`esp/boot/wifi_credentials.sh` に置けば README §9 の 1 コマンドで W1/W2/W3 が埋まる）。**スループットの位置づけも完了**（机上・新規実測なし）: 7f の 1.9〜3.0 Mbit/s の**第一候補の天井は lwIP の送信窓 `TCP_SND_BUF = 4 * TCP_MSS = 5840 B`**（窓/RTT の見積り 3.1〜10.0 Mbit/s が実測レンジに重なる唯一の候補・上流 esp-hosted は同じ場所を 11.2 倍にしている・窓比で割ると実測中央と一致）。SDIO バスは**約 5% しか占有していない**（95% アイドル）ので律速ではない。確かめる実験 E1（窓を上げる）と**E1-nc（窓を半分にして速度も半分になることの対照）**を次段への申し送りにした。golden 13 構成は着手前と**差分 0 行**（MATCH 11 + NO_ABSOLUTE_GOLDEN 2）、保護 3 構成の `build.ninja` に本段の記号 0 件（positive control 135 件）、取込み監査 3 本とも rc=0、submodule diff 0 行。**C6 は出荷 1.4.1 のまま 1 バイトも焼いていない。** **2026-08-18 段P4G（golden の拡充・実機不使用）**: (1) **P4 の `app_xip.bin` がビルドディレクトリの綴りに依存していた問題を解消**——P4 だけ esptool `elf2image` を通すので app_desc の `app_elf_sha256` に **ELF 全体の sha256** が入り、ELF には DWARF（`DW_AT_comp_dir` ほか計 4 文字列）経由で綴りが焼かれていた（綴り違いで 65 バイト差＝app_elf_sha256 32B ＋ 末尾チェックサム 1B ＋ イメージ SHA-256 32B。ロード内容は 0 バイト差）。`cmake/a1_p4_stage1.cmake` に `-fdebug-prefix-map=<binary dir>=/a1-build` を追加し、**綴りの違う 4 通り**（リポジトリ外を含む）で sha 一致を実測、`-DA1_P4_DEBUG_PREFIX_MAP_TO=` で切ると不一致に戻ることも実演（positive control）。Xtensa 12 構成は `CMakeLists.txt` が P4 分岐で `return()` するため**構造的に無影響**（matrix でも 0 行差）。`seam-p4-smp` の golden は `1b427f02…` -> `160c7692…`（差分の帰属: ロード内容 0B・逆アセンブル 0 行・`nm` 0 行）。(2) **P4 の主要 2 構成を preset 化して golden を付与**（`seam-p4-tab5-gfx`＝PSRAM+DSI+M5GFX の Tab5 表示、`seam-p4-hosted-wifi`＝SDIO+RPC+lwIP の hosted Wi-Fi。creds は**ダミー既定**で、実 creds が入っていないことを `redact_secrets.sh --check` で機械確認・`-DA1_LIVE_CREDS=ON` 版が検出されることで判別力も実演）。詳細 `非公開作業記録/20260818-p4-golden-expansion/RESULT.md`。 **2026-08-18 段7b-PC-impl（7b 持ち越し positive control 3 本の実装・実機 7 回）**: (1) **取込み監査を D-n 粒度にした**——7f §7-3 が「録り直しは退行を隠す装置になり得る」と名指しした欠落 (i)(ii) を塞いだ。`IMPORT_PROVENANCE.md` §3-A に**機械可読の申告表**（D-n ごとの変更行数と sha256）、`esp/p4sdio/IMPORT_DN_MAP.tsv` に**差分の行 -> D-n の対応表**を置き、`cmake/a1_p4_sdio_dn_audit.py` が C1..C7（被覆・記号・帰属・一致・**申告の腐り**・**空申告**・非空）を見る。**positive control 8 種**（対応表の帰属/kind/行を壊す・申告を消す・差分に足す・`EXPECT_NONE` に行を付ける・行数だけずらす・申告表を空にする）は `cmake/a1_p4_sdio_dn_selftest.sh` で **ALL PASS**（全部検出）。D-4（正規化の `RENAMES` で吸収されて diff に 1 行も現れない）を `EXPECT_NONE` として申告できるようにしたのが要——これが無いと監査は D-4 で **always-fail** になる（「常に検出」と読み違える型）。**prep が数えた未申告乖離 11 行を申告へ昇格**（D-11=include 差替 2 行 `MECH` / D-12=`CACHE_OP_*` の位置移動 6 行 `MOD` / D-13=diff 境界ずれの見かけ 3 行 **`ARTIFACT`＝改変ではない**）。**効果の実測**: D-14/D-15 を足して `--record`（505 -> 557 行）したとき、**既存 12 個の D-n の sha は不変**・**動いたのは D-7 だけ**で、その理由も 「`-` 行の多重集合が `-}` 2 本だけ減り、新規削除は 0」＝**閉じ括弧が文脈行に変わっただけ**と実測で特定できた（旧来の 1 塊照合では原理的に言えなかったこと）。(2) **CMD52/CMD53 の R5 応答フラグ計数（D-14）を実装**——7a §6-4 が「潜在バグ」として記録した「R5 のエラービットを誰も見ていない」に数字を付けた。**正常運転で 0**（`n_r5=3659` 中 0 件）。**positive control（`-DA1_P4_SDIO_R5_PC=ON`・既定 OFF）で func7 への CMD52 を撃つと `err_or=0x02`＝`FUNCTION_NUMBER` ちょうどが立ち、同時に `p4sdio_read_reg()` が `E_OK` を返すことも実演**——**潜在バグが現行の実測になった**。**直していない**（戻り値を変えると 7a〜7g の全判定の意味が変わる／正常運転では 0 件なので直さないと壊れる証拠が無い）。(3) **H2-d（cache-sync 迂回）は部分的に真**——読み後の invalidate だけを外した一時ビルド（**コミットしていない**。退避 -> 一時申告 -> 復元を sha256 で照合）で `H2-b1` が **FAIL**し、`cmd53=eeeeeeee…`（＝アプリが DMA 前に書いた 0xEE をそのまま読み返した）に対し `cmd52=0103d901…`（本物の CIS）という**独立オラクルつきの食い違い**を実演した。ただし **`H2-d` という判定式そのものは走っていない**——迂回が強すぎてパケットを 1 通も読めず、センチネル検査に到達しないため。**「H2-d が FAIL した」とは書かない。**(4) **H3-c は部分的に真**——`P4SDIO_NO_INT_FASTPATH`（D-15・**既定 OFF**・`#ifdef` のみで既定の生成コードは不変）を入れ、ON/OFF で実機の数字が実際に動いた（`wait_ok` **110 -> 60**・`wait_tmout` 1535 -> 1584・`n_isr_io` 51 -> 60）。**本命の TCP 滞留は測れていない**: 新しい AP が **WEP**（C6 の scan が `auth=1`、この PC の `nmcli` でも 9 文字 SSID・ch4 は WEP 1 件のみと**独立に一致**）で、`reason=211`（`NO_AP_FOUND_IN_AUTHMODE_THRESHOLD`）により association できない。**AP を WPA2/WPA3 にすれば 1 コマンドで撃てる**状態（判定器 `R12-a/b`・PC 側台本・ビルド配線はすべて完成）。**さらに本段で分かった新事実**: 本 repo の hosted 層は待ちを **100ms で頭打ち**にしている（`P4HOSTED_SDIO_WAIT_CAP_MS`・実測 `wait_capped=1646`＝全件）ので、**出典 §31 の「12 秒滞留」は構造的に再現し得ない**——H3-c の閾値（現状 1 秒）は AP 復旧後に置き直すこと。(5) 非退行: AP 非前提の判定は全部 PASS（7a 7/7・7b 5/5・7c/7d 全部）、事故マーカー 0・`rst:` 1 本・`n_cmd_err`=1 不変。判定数は **58（7g）+ 5 = 63** で勘定が合う（`R11-a/b/c`・`R12-a/b`）。golden は **15 構成 rc=0・MATCH 13 ＋ NO_ABSOLUTE_GOLDEN 2**で、**動いたのは `seam-p4-hosted-wifi` の 1 行だけ**（p4sdio と rpc_probe を同時にリンクする唯一の構成。AC に着手前から申告済み）、残り 14 構成はバイト不変。保護 3 構成への非到達は**フラグ記号 0 件・ソース名 0 件**（PC で 64 件/75 件を検出して grep の生存を確認）。詳細 `非公開作業記録/20260818-p4-7b-pc-impl/README.md`（前提整備は `非公開作業記録/20260818-p4-7b-pc-prep/`）。**段7g-H3c-live（2026-08-18・AP 復旧後の実測）完了**——記録 `非公開作業記録/20260818-p4-7g-h3c-live/`（AC は焼く前に固定）。ユーザーが AP を **WPA2/WPA3** へ変更したので、7g（W1/W2/W3）と 7b-PC-impl（H3-c）の**持ち越しを両方とも実機で撃った**。**LAN の実測**: PC=`192.168.1.48`（有線）・GW=**`192.168.1.1`**（7g 当時の `.213` はルータ交換の過渡状態で、**もう成立しない**）・DUT は DHCP で `192.168.1.20`（同一 /24・lease 14400 秒）・DNS は DHCP 配布の `192.168.1.1`。AP は PC 側 `nmcli` の独立走査で **WPA2 WPA3・ch10**（SSID は長さ 12・sha8 で `wifi_credentials.sh` と機械照合。**値は出さない**）。**結果**: (1) **接続は 7e/7f と同値**——`R4a-1/2/4`・`R2-c/d`・`R3-a/b/c`・`R5-a/b/c` 全 PASS、**`reason=211`（WEP 起因）は消え**、7f の CLEAN_STOP も効いていて **`reason=202` の交互は 4 回とも 0 件**（切断は毎回 `reason=8`＝自分から抜けた 1 回だけ）。(2) **W1 UDP**: 往復 PASS・**連射 100/100（`lost=0`・`send_fail=0`）**・NC（待受け無しポート）は `recv=0` で PASS。(3) **W2 DNS**: 実在名を **26ms で解決**（`err=0`・番地は引くたび変わる round-robin）、`.invalid` は `err=6` で失敗（NC）。**本段が外へ出した通信はこの解決クエリだけ**。(4) **W3 HTTP**: `200`・`Content-Length` 4096 == 実読 4096・NC は **404 という具体値**で PASS。(5) **H3-c の positive control が成立**——TCP エコー往復の最大値が fast path **ON=20.1ms / OFF=118.3ms（5.9 倍）**、別ワークロードの HTTP GET も **17ms -> 118ms（＝頭打ち 1 回分 100ms ちょうど）** で 2 回とも再現。**`R12-b` の閾値を 1 秒 -> 50ms へ置き直した**（**AC の期待値変更**。旧根拠「出典の滞留 12 秒」は 7b-PC-impl §4-5 で消えており、1 秒では**壊した版でも通る**＝実測で確認。新値は ON/OFF の実測の幾何平均 `sqrt(20077 x 118269)=48730us` を 10ms 格子へ切り上げ。直値を `RP_H3C_MAX_US` マクロ化し、判定名も `h3c_max_latency_under_1s` -> `h3c_max_latency_under_thr` へ改名——名前に値を書かない）。**新閾値で建て直して撃ち直し**、**ON=PASS・OFF=FAIL（落ちるのは `R12-b` の 1 件だけ）**を実演した。(6) **非退行**: `pass=63 fail=0`（7b-PC-impl は `pass=50 fail=13`）。判定行を全数突き合わせて **63 対 63・差は改名 1 件のみ**、**FAIL -> PASS へ転じた 13 件はすべて「AP がある」ことが前提の判定**（`R4a-4`/`R2-c`/`R2-d`/`R3-a`/`R3-b`/`R5-a`/`R5-b`/`R12-a`/`R7-a`/`R8-a`/`R8-b`/`R8-c`/`R9-a`）＝**7b-PC-impl の 13 fail は退行ではなかった**ことの裏取り。事故マーカー 0・`rst:` 1 本・`n_cmd_err`=1 不変。**golden は 1 本動いた（申告して更新した）**——`seam-p4-hosted-wifi` `b34d6702…` -> **`22df5445…`**。理由は閾値の置き場所が `rpc_probe.c`＝この preset の入力だから。**15 構成の全数 diff で動いたのはこの 1 本だけ**（更新後は **MATCH 13 ＋ NO_ABSOLUTE_GOLDEN 2**・rc=0）。**依頼の受入条件「差分 0 行」からの逸脱であり、`CMakePresets.json` に新旧値と理由を記録した**。**本段で自分が踏んだもの（記録）**: 着手前に固定した分離規則の条件 2（`Moff - Mon >= 100ms`）が**構造的に満たせない条件**だった（頭打ちは「高々 100ms」なので差は必ず 100ms 未満になる。実測 98 192us）。**規則を後から 0.5 x CAP へ緩めた**ので、元の文言・欠陥の理由・修正の向きを README §5-3 に全部書いた（閾値の式そのものは測る前に固定したまま動かしていない）。**新しく見えた未解明**: fast path OFF **かつ実データが流れているとき**だけ `read_regs`/CMD53 が **1600 回以上失敗**する（ON は 0 件、AP に繋がらなかった 7b-PC-impl の OFF 版も 0 件）。既定ビルドには出ないが原因未特定。**（2026-08-18 段H15 で、穴 15 とは『別』であることだけ確定。穴 12 自体は未解明のまま）** 根拠 3 点: (1) 指紋が排他——穴 15 の詰まり 6 本には `cmd53 fail`/`read_regs **fail**` が **0 件**、穴 12 の 2 本には `rx len **out of range**` が **0 件**。(2) **穴 15 を直しても穴 12 は出る**——fast path OFF ＋修正入りの通しで CMD53 失敗 2838 件（同じ回で穴 15 の引き金 `len=5236` は分割読みで乗り切っている）。(3) 引き金の位置が違う——穴 12 の失敗開始点は 2 本とも**最後の clean stop の `wifi_disconnect` の直後**（7g の『H3-c より後』を本段で位置まで詰めた）。詳細 `非公開作業記録/20260818-p4-hole15-rpc-clog/README.md` §6。**もう 1 件**: 新 AP への接続は 7f ほど安定していない（**association 5/6**・**scan の取りこぼし 1/6**。電波強度では説明が付かず原因未特定。判定を採った 4 回はすべて成功）。**板の最終状態**: `build/h3c2-on/xip/app_xip.bin`（既定＝壊していない版・新閾値・実 creds）sha256 `3b439063627ed2a143adfff7a359c64439dc6bdeacc49cbb2c5b94cd022bd667`。**C6 は 1 バイトも焼いていない**（出荷 1.4.1）。**7 系の穴**: 穴 8（UDP/HTTP/DNS 未張り）と穴 10（AP が無い）は**解消**、新たに穴 12（上記 SDIO コマンド失敗）・穴 13（一方向送信の裏取り無し）・穴 14（接続の不安定さ）を追加。詳細 `非公開作業記録/20260818-p4-7g-h3c-live/README.md`。**段H14（2026-08-18・穴14＝接続の不安定さの切り分け）完了**——記録 `非公開作業記録/20260818-p4-hole14-assoc-stability/`（AC は焼く前に固定）。**穴14 の正体は「引き金（まれな接続失敗）」と「本 repo の現行バグ（撃ち直しが発火しない）」の積**だった。バグ: `esp/p4hosted/app/rpc_probe/rpc_probe.c` が `esp_wifi_connect` 後の 10 秒待ちの**後で**切断イベント件数の基準点を取っていたため、**1 回目の接続が失敗する型（`reason=201`/`202` は必ずその窓でイベントが来る）では「切断が来たら撃ち直す」経路が構造的に一度も発火せず、その起動が丸ごと失われていた**（実機 19 回中 11 回の失敗すべてで「再接続を撃つ」0 件・`k=40`＝約 124 秒粘って断念、を実測）。対策は**基準点を connect の直前へ移す 1 点**（＋待ちを `rp_wait_connected()` へ切り出し。**リトライの回数・待ち方は段7d のまま＝積み増していない**）。**前後比較（同条件・同台本・各 N=19）**: association 失敗 **11/19（57.9%・95%CI[33.5,79.7]）-> 0/19（0.0%・95%CI[0.0,17.6]）**、区間が重ならない。直した後は 19/19 で引き金（`reason=202`）が実際に引かれ **19/19 が 10 秒ほどで回復**（`202`->`205`->接続、`k=6`）。通しの 1 本は `SUMMARY pass=63 fail=0`（7g の最良と同じ集合）。**引き金そのものの頻度**（きれいに切る条件・1 起動内で繰り返す実験 22 周＋7g の 6 回＝28 周）は **2/28（7.1%・95%CI[0.9,23.5]）**で、7g の「association 5/6」と矛盾しない。**scan の取りこぼし**は 1/22（PC 側の独立走査でも 1/30 起きる。対象 AP は 1 台で 3 BSSID を出し、自 SSID は代表でない側に載っている）が、**取りこぼしても association は成功する**（走査結果は接続に使っていない）。仮説の棄却: (i) WPA3/PMF＝支持する実測が無い（毎回 `auth=7` で成功、PMF 型の理由コードは 0 件）、(ii) チャネル/帯域＝自 SSID は ch10 の 1 BSSID のみで steering 先が無い、(iv) 起動直後のタイミング＝**同じ起動の 5 周目**に失敗が出た（リセットから 3 分以上）。**golden は `seam-p4-hosted-wifi` の 1 本が動いた（`22df5445…`->`e9bd7068…`）ので申告して更新**、他 14 本は差分 0 行。**P4 は app_desc の `app_elf_sha256` に ELF 全体の sha が入り DWARF の行番号が効くので、`#if` で落ちるコードやコメントを 1 行足しただけでも sha が動く**ことを実測した（S3/LX6 と違い「実験用 `#ifdef` を足しても golden 不変」とは言えない）。**新しい穴 15**: 接続中の受信データを消費しない構成だと RPC の応答が埋もれ、やがて経路ごと詰まる（実験用ビルドで 2 回・既定ビルドでも 1 回観測。既定の通し実行では出ない）。**（2026-08-18 段H15 で解消。原因を特定して直した）** 正体は `esp/p4hosted/app/rpc_probe/rpc_probe.c` の `rp_pump()` の**現行バグ**——スレーブ側の滞留長 `len` が受信バッファ `rp_rx`(4096) より大きいとき、**読まずに `continue`** していた。読まないと `rp_rx_byte_count` が進まないので **`len` は二度と減らず**、スレーブもキューが埋まると積むのをやめる（＝新しい `NEW_PACKET` が来ない）ので、**受信経路が恒久的に停止する**。「応答が埋もれる」という当初の見立ては**外れ**で、実際は受信そのものが止まっていた（7 本のログすべてで `rx len **out of range**` の**直後**から `rx pkt` が 0 本・以後の RPC が全滅、かつその行より前には失敗が 1 件も無い）。皮肉なことに分割読みは `rp_read_avail()` に**元から在った**が、この門のせいで一度も実行されていなかった（上流 `sdio_drv.c:1237-1275` には「入らないから読まない」枝が無い）。**引き金はギャップの長さではなく「1 回の塊が 4096 を超えること」**——受信を消費しない時間は塊を大きくする手段にすぎず、既定ビルドでもバーストが来れば起きる（実測 `len` = 4217/4470/4539/4776/5288/5294/5577）。修正は 2 点: (1) バッファの大きさで読むかどうかを決めるのをやめた、(2) 生き返った分割読みが**塊の境界をまたぐパケットを持ち越す**ようにした（持ち越さないと静かに応答を落とす。実測で 1 判定が FAIL した）。実機 A/B は同じ台本で **NOFIX 3/3 が詰まり・FIX 0/3**（引き金が引かれた 3 回とも `walk_lost=0`）、既定ビルドの通しは `SUMMARY pass=63 fail=0`（判定名の集合が段H14 の最良と完全一致）。golden は `seam-p4-hosted-wifi` 1 本が動き、申告して更新した。詳細 `非公開作業記録/20260818-p4-hole15-rpc-clog/README.md`。**板の最終状態**: `build/h14-fix/xip/app_xip.bin` sha256 `b9146a7c800794647be3201b7603b239c4fd5102ae9a15a91e5ebdcb899afffa`（直した後・実 creds）。**C6 は 1 バイトも焼いていない**（出荷 1.4.1）。**2026-08-18 段 P4-TCPSND（TCP 送信窓の実験。**穴 2「スループットの位置づけが机上」を実測へ昇格**）**: 7g §7 が第一候補と名指しした「天井 = lwIP の送信窓 `TCP_SND_BUF = 4*TCP_MSS = 5840 B`」を実機で真偽判定した。**答えは「窓ではない」。**4 条件（D=既定5840／B=65534＋メモリ3個／H=2920＝positive control／M=メモリ3個のみ・窓は据置き＝negative control）を各 4 run、条件は 1 巡ずつ 4 巡（Tab5 のみ・PC 側の独立測定と突合。全 16 run で PC/DUT の差 0.0〜0.4%）。**PC 側 sink 中央値 kbit/s: D 4008 / B 3709 / H 3029 / M 4185**。⇒ **窓を 11.2 倍にしても速くならない**（B vs M は規則上「差が無い」、実際は B の方が遅い p=0.0416）が、**半分にすると有意に遅くなる**（H<D、p=0.0001＝positive control が生きている）。つまり窓は 5840 のあたりでちょうど律速でなくなり、**すぐ上に別の天井がある**。**その別の天井を実測で特定した**: (a) **受信パケット 1 個あたりの所要時間が、送信区間（60 B の ACK を受ける）と受信区間（1514 B のデータを受ける）でほぼ同じ**（比 0.79〜1.03。バイト律速なら 24 倍のはず）＝**個数律速**、(b) `rpc_probe.c` は**受信パケット 1 個につき 1 行**コンソールへ出し、その出力は `loc_cpu()` 保持中に USB-Serial-JTAG の FIFO（64 B）へ 71 文字を押し込む（段P4TS の待ち）。**`-DA1_P4_FPUT_TXWAIT_SPIN=0`（待たずに捨てる）で建てると 4008 -> 11321 kbit/s＝2.83 倍**（p=0.0000・n=3）。⇒ **これまでの約 4 Mbit/s は probe 自身の計装の費用を測っていた。**lwIP でも SDIO でも Wi-Fi でもない。**次の天井（11.3 Mbit/s ＝ 1 パケット約 1 ms）は未特定**——SDIO バス占有は約 20%・C6 の Wi-Fi は 2.8 倍の余裕があるので、次に撃つのは**C7（CMD53 1 回のホスト側ソフト費用。未測定）**。**既定は 1 バイトも変えていない**（golden 15 構成 rc=0・base との差分 0 行、保護 3 構成＋P4 golden 2 構成への到達 0 件／positive control 64〜136 件、取込み監査 3 本 rc=0、既定 `liblwip.a` はバイト同一）。**提案（実施していない）**: (P-1) `TCP_SND_BUF` の既定は**上げない**——速度が上がらないうえ RAM +150 KB（RAM_HIGH 41.9%->80.2%）で、**バルク転送直後の遅延が悪化する**（`R12 max_us` は B が 31.8〜63.9 ms、D は 18.1〜44.2 ms。B だけ 4 run 中 2 run で `R12-b` が FAIL）。(P-2) `rpc_probe.c` の受信 1 パケット 1 行の出力を **opt-in にする**——それだけで 2.83 倍だが、`rpc_probe.c` を触るので `seam-p4-hosted-wifi` の golden が動く（**ユーザー判断が要る**）。**非退行**: 実験用の口を 1 つも渡していない素のビルドは 3/3 で `SUMMARY pass=63 fail=0`。作った口はすべて opt-in（`A1_P4_HOSTED_TCP_SND` / `A1_P4_NET_TP_BYTES` / `A1_P4_FPUT_TXWAIT_SPIN`、いずれも既定 空）で、**取込み物・`rpc_probe.c`・`p4hosted_netops.c` は1 バイトも触っていない**（lwIP の設定は 7g の重ね書きヘッダ方式で差し替えた）。詳細 `非公開作業記録/20260818-p4-tcp-sndbuf/{AC.md,README.md}`。**板の最終状態**: `build/p4-tput-D0/xip/app_xip.bin` sha256 `09aebb81904e2eb3e21eb1b6553aeab48486bc59abbbc565198a8f93e0522d19`（素のビルド・実 creds）。**C6 は 1 バイトも焼いていない**（出荷 1.4.1）。 | P4 |
| **BL-I-2** | **新規**（2026-08-14）。**M5Stack の ESP32-P4 搭載ボード 2 種（Unit PoE-P4・Tab5）をサポートする**（M5 ライブラリ対応込み） | **段E（PoE-P4）＋段T1/T2（Tab5 ヘッドレス起動・搭載デバイス実測）完了（2026-08-15）**。次は 7a（SDIO ピン可変化）か表示（CLIC 前提の整理） | **確定内容**（PLAN §8）: i-1（Ethernet 射程復活・独立段——P4 統合計画 §10 で §8-3 を改定済み）/ii-1（版据え置き）/iii 推奨（PoE-P4 先行・1 ターゲット+kit.h・SDIO 可変化申し送り）/iv 実機両方接続済み（PoE-P4=ttyACM4・`xx:xx:xx:xx:b6:3e`・**P4 repo の Ethernet 実績個体**・LAN ケーブル接続済み・PoE 給電機材なし＝給電試験のみ保留。Tab5=ttyACM6・`xx:xx:xx:xx:f4:45`・パネル世代は T1 で実測）/v-2（最小表示で一度停止）。計画の正本 `非公開作業記録/20260814-p4-boards-plan/PLAN.md`（Web 一次情報・2026-08-14 取得）。**両ボードとも P4NRW32/16MB flash/32MB Octal PSRAM**。PoE-P4=無線なし・内蔵 EMAC+RMII+**IP101GRI**・PoE はソフト非関与・表示なし（**新変種 PoE-P4X は rev3.x+IDF v6.1 必須＝現行 pin 非互換、調達は無印**）。Tab5=5インチ1280x720 **MIPI-DSI**（2025-10-14 を境にパネルが ILI9881C+GT911→ST7123 に変更＝個体の世代記録必須）・**C6 を SDIO 接続**（esp-hosted＝BL-I-1 の 7a-c が前提。ただし P4 repo は slot1/G43-48 固定で Tab5 は G8-15＝7a でピン可変化の申し送り）。**想定外の朗報: vendored M5GFX 0.2.25/M5Unified 0.2.18 が Tab5・PoE-P4 対応を既に完備**（Bus_DSI/Panel_ST7123/Touch/board 定義/autodetect まで全部入り。本 repo のビルド glob が platforms/esp32p4 を除外しているだけ）＝**版上げ不要・CoreS3/Core Basic の回帰コストと m5 golden 変動はゼロ**。**本当のギャップ**: Tab5=esp_lcd の DSI ドライバ実体（646 行）が **CLIC 版 esp_intr_alloc（現計画で射程外宣言）+PSRAM（1.8MB フレームバッファ・現状 S3 専用 opt-in）** を要求——m5 層の「esp_lcd をリンクしない」方針の真逆で新規サブシステム級。PoE-P4=P4 repo の**実機 PASS 済み** eth_p4_module（DHCP/ping/TCP/HTTP・3060 パケット 0% loss）の載せ替え（seam 化なら --wrap 16 本が強シンボル直結へ簡素化、ただし書き直しであってコピーではない。スループット基準値は未存在・1/30 の boot panic が open）。**推奨: PoE-P4 先行**（そこで作る CLIC 割込み確保層が Tab5 の前提にもなる。Tab5 はヘッドレス＝カーネル+C6 Wi-Fi なら安価に先行可）。**ユーザー判断点 5 件**（PLAN §5）: (i) Ethernet 射程の復活（BL-I-1 PLAN §8-3 の改定） (ii) ライブラリ版=0.2.25/0.2.18 据え置き推奨 (iii) 優先順・1 ターゲット+ボードマクロ（S3 の devkitc/CoreS3 前例）・SDIO ピン可変化 (iv) 実機調達（無印 PoE-P4+PoE インジェクタ。Tab5 は入手時にパネル世代を記録） (v) Tab5 表示の到達目標=まず素の esp_lcd で最小表示に到達して再判断。未調査 14 件（コンソール UART ピン・Tab5 の SDIO 実配線と C6 給電手順・M5GFX の P4 用 lgfx::i2c の有無等）は PLAN §7。 **段E 完了（2026-08-15・実機）**——記録 `非公開作業記録/20260815-poep4-stageE/`（判定基準 `AC.md` は**実機へ焼く前に固定**）。実機は **Unit PoE-P4 rev v1.3・MAC `xx:xx:xx:xx:b6:3e`**＝**P4 repo の Ethernet 実績と同一個体**。**方式は (a)（IDF ローダ殻 fmp_loader＋libfmp3.a）を選定**——P4 repo の PASS が方式(a) で採られていること、eth シムの `--wrap` 16 記号のうち **12 記号が実 FreeRTOS 実装へ委譲する構造**であること（seam へ載せるのは移植ではなく書き直し）、seam 側に未解決 3 件（CPU クロック 90MHz vs `MTIMER_FREQ_MHZ=360`・PRC_NUM=1 固定・seam 用ランナー不在）が残ることが根拠。**preset は足していない（13 のまま）**。**ボード定義**: `fmp3/target/m5stamp_esp32p4_gcc/unit_poe_p4_kit.h` を追加し「1 ターゲット＋ボードマクロ」（判断点 iii-b-1）を実装。`-DA1_P4_BOARD=`（未知の名前は fail-closed）。**既定（m5stamp）の成果物は `--strip-debug` 後バイト同一**（positive control: m5stamp 側 kit.h を 1 行変えると差が出る／negative control: PoE-P4 側 kit.h を変えても既定は不変）。**P4 repo 版 kit.h からの訂正**: `USE_UART0` は ESP32-P4 側でどこからも参照されない死んだマクロ（参照しているのは polarfire だけ）で、P4 のコンソールは chip 層が内蔵 USB-Serial/JTAG を直叩きする＝**ボード計画 §7 未調査 #1「コンソール UART ピン」は P4 については論点ごと消えた**。**カーネル**: 代表 7 件を PoE-P4 実機で PASS 6 / DONE 1 / FAIL 0（`test_mtrans2` は `E_OK=1000`/`E_QOVR=0` を実ログで確認）。バナーが `for M5Stack Unit PoE-P4` になり両コア起動。**Ethernet**: 受け皿 `esp/eth/`（33 本の取り込み・出典と sha256 は `esp/eth/IMPORT_PROVENANCE.md`）。**移植元は eth_p4_module だけでは閉じていない**（lwIP port・esp_event/esp_netif/lwip の override は wifi_p4_module 側）。本 repo 側で書き直したのは 3 つ: ビルド駆動（`_build_eth_common.sh` 598 行は configure.rb+make 前提＝classic 全廃済みのため CMake `A1_P4_ETH` へ）／lwIP 本体の供給元（第三の repo の素の lwIP 2.2.1 ではなく **submodule esp-idf v5.5.4 の components/lwip/lwip**＝ESP-IDF only）／IDF ヘッダ 2,540 行の複製をやめ override の `INCLUDE_DIRS` を submodule の実ヘッダへ。**判定（AC で焼く前に固定）**: E-1 リンクアップ（`driver_install -> 0`・`esp_eth_start -> 0`・**speed=100M/全二重**・`isr_count` 増加＝CLIC 線 46 に実割込み）／E-1n negative control（PHY アドレスを 1→7 にすると `driver_install -> -1`）／E-2 DHCP `192.168.1.102`・gw `192.168.1.1`／E-3 ping は gw・PC(192.168.1.48) とも **4/4**／E-3n 居ない番地(192.168.1.253)へは **0/4**／E-4 UDP・TCP・HTTP の 3 本とも echo 成立／E-5 P4 repo と同じ集合・同じ判定 `[TTSP_RESULT: PASS]`（**同一個体**）＋ PC からの 240 秒 ping **1200 発 0% ロス**（P4 repo の 3060 パケットは**デバイス側から**の値で、向きも本数も違う＝「再現した」とは書かない）／**E-6 PoE 給電試験は機材が無く未実施・保留**。**既知欠陥（起動時 1/30 の panic_abort）は「12 回中 0 回」と数えただけ**（直ったとは言わない）。**新設した fail-closed 検査**: 取り込み監査／**cfg ID 監査**（`-dM -E` でコンパイラが実際に使った ID を取り kernel_cfg.h と 112 件突合。**`-include kernel_cfg.h` を外すとビルドは rc=0 で通るがこの監査は捕まえる**）／libeth.a の nm 検査／焼く前 12 項目のリンク検査。**踏んだ罠 2 件**: IDF の lwip port ヘッダを include 路に入れると `static declaration of lwip_accept follows non-static` で落ちる／**cfg の ID がフォールバック値と食い違う**（`FMP3_LWIP_SEM1` 生成 5 対 21 等。ただし `FMP3_ETH_*` は偶然一致＝一致する群があるのが一番危ない）。**非回帰**: 13 preset の verdict は不変（MATCH=10/NO_ABSOLUTE_GOLDEN=3・rc=0）、golden を持つ 10 構成は sha256 完全一致。`seam-p4-smp` の sha だけ動いたが、**バイト比較で「実際にロードされる中身の差は 0 バイト」と確定**——差の 65 バイトは app_desc の `app_elf_sha256`(32B) と末尾のチェックサム＋イメージ sha256(33B) だけで、esptool が ELF 全体の SHA256 を書き込むため**DWARF のファイル表が 1 行増えただけで動く**（判断点 F-1 で実 sha へ昇格させるなら、この golden はデバッグ情報に敏感である点を承知すること）。**残件**: seam 版 Ethernet（CLIC 版 `esp_intr_alloc` が前提＝Tab5 の DSI とも共通投資）／PoE 給電試験（機材待ち）／1/30 panic の 30 回級反復／PoE-P4 での全 52 件／`esp/eth/lwip_port` は段7a-c でも使える見込みで、その際 `esp/lwip_port/` へ引き上げるのが自然。**Tab5 段への申し送り**: kit.h 方式はそのまま使える（`A1_P4_BOARD` に `tab5` を足すだけ）／Tab5 は書込み台本の**禁止一覧に入れてある**のでトラック T を始めるときは**まず一覧から外す**こと（外し忘れると焼けない＝安全側）。 **段T1/T2 完了（2026-08-15・実機 Tab5）**——記録 `非公開作業記録/20260815-tab5-stageT12/`（判定基準 `AC.md` は**実機へ焼く前に固定**。commit `52720f1`）。実機は **M5Stack Tab5 rev v1.3・MAC `xx:xx:xx:xx:f4:45`（ttyACM6）**で、段E の申し送りどおり**書込み台本の禁止一覧から外す**ところから始めた（fail-closed の negative control 2 本を実演）。**ボード定義**: `tab5_kit.h`（ボードマクロ `M5STACK_TAB5`・`-DA1_P4_BOARD=tab5`）を追加し「1 ターゲット＋ボードマクロ」の**3 枚目**に。既定（m5stamp）の FMP3 ELF は `--strip-debug` 後 `535800a7…`＝**段E の記録値と同一**（positive control `3dadf643…`／negative control で隔離も実演）。**踏んだ罠**: 最初 A-4 が不一致に見えたが原因は測り方——(1) build dir 名が違うと生成物のパスが変わる、(2) **バナーが `__DATE__ __TIME__` を持ち同一ソースの 2 回ビルドでも 2 バイト差が出る**。`SOURCE_DATE_EPOCH=1500000000` 固定＋同一 build dir で一致した（**再現性を先に確かめずに A/B を読まない**）。**T1（ヘッドレス起動）**: バナー `for M5Stack Tab5`・`Processor 1/2 start.`・`fmp_app` 60 秒で **tick が prc1/prc2 とも #0-#119 の欠番ゼロ**・事故マーカー 0・`rst:` 1 本、代表 7 件（段E と同集合）が **PASS 6 / DONE 1 / FAIL 0**（`test_mtrans2` は `E_OK=1000`/`E_QOVR=0` を実ログで確認）。起動 **10 回中 panic 0 回**（1/30 は 10 回では見えない＝直ったとは言わない）。**T2（搭載デバイスの実測・読み取りのみ）**: 新設 `esp/p4probe/i2c_scan`（**FMP3 を起動しない** IDFアプリ。`app_main` から純正 i2c ドライバ＝読み口を既知良品にする）。**安全**: 出す I2C は probe/transmit_receive/receive の 3 つだけで、「書く」API は **`#pragma GCC poison` でコンパイル時に禁止**（positive control: 一時的に呼ぶとビルドが rc=2 で止まる／`nm -u` で呼び出し 0 件）。**IO エキスパンダには 1 バイトも書いていない**。**ACK マップ（内部 SDA=G31/SCL=G32）は 10 個**: `0x10 0x28 0x32 0x36 0x40 0x41 0x43 0x44 0x55 0x68`（positive control=0x43/0x44 両方 ACK、negative control=外部バス G53/G54 は ACK 0 件）。**計画書想定との食い違い 3 点**: **INA226 は 0x40 ではなく 0x41**（Manufacturer `0x5449`/Die `0x2260` で同定）・**BMI270 は 0x69 ではなく 0x68**（CHIP_ID `0x24` で同定）・**想定に無い 0x28/0x36 が ACK**（未同定）。⇒ **M5Unified のクラス既定値を板の実配線として引用しない**という教訓。0x40 は全レジスタ `ff` で未同定（MCLK 不在の ES7210 か、は**推測**）。**パネル世代は判定できた: ST7121 世代**（`0x55` の FW version=1。GT911(0x14/0x5D) は NACK）——**計画書の二択（ILI9881C+GT911 / ST7123）のどちらでもない第 3 の世代**で、M5GFX 0.2.23 以降が既に対応している（判別式を M5GFX の一次資料から作ったので二択に潰れずに済んだ）。**表示段への申し送り: ST7121 は DSI `lane_mbps=900`・`dpi_freq_mhz=70`・porch 24/20/200 と他世代で値が違う。LCD リセットは拡張器 0x43 の bit4＝表示段で初めて拡張器へ書くことになる。** **C6/SDIO は実配線を確かめていない**（給電が拡張器への書込みを要するため未実施。二次情報のピン 7 本は `[二次・未実測]` と明記して kit.h へ。参考の `GPIO_IN` 生読みでは G8-G15 が全部 0＝C6 未給電と整合するが**配線の証明ではない**）。**非回帰**: 13 preset の verdict 不変（MATCH=10/NO_ABSOLUTE_GOLDEN=3・rc=0）、golden を持つ 10 構成はsha256 完全一致。`seam-p4-smp` の sha は**事前に AC で宣言したとおり**動いたが、バイト比較で**差 65 バイトは app_desc の `app_elf_sha256`(32B)＋末尾チェックサム/イメージ sha256(33B) だけ＝ロードされる中身の差 0 バイト**（段E と同一の内訳）。**残件**: 表示（ST7121 前提・CLIC 版 `esp_intr_alloc`・PSRAM が前提）／C6 Wi-Fi（段7a-c の Tab5 適用。まず回路図で SDIO を一次確認）／未同定 I2C 3 件（0x28/0x36/0x40。**同日中に一部解消——下記参照**）／Tab5 での全 52 件（代表 7 件のみ）／`sil_dly_nse` のチューニング値は 3 ボードとも未実測。 **段T2 の続き完了（2026-08-15・実機・同日）**——記録 `非公開作業記録/20260815-tab5-stageT12/`（`AC.md` §8・`IDENT.md`）。未同定 3 件のうち **0x36 は同定**（**SC202CS**。M5Stack は "SC2356" の名で販売する 2MP MIPI-CSI カメラセンサ。実測: reg`0x3107`/`0x3108`＝`0xEB`/`0x52`＝Espressif `esp-video-components`（`esp_cam_sensor/sensors/sc202cs`）の `SC202CS_PID=0xeb52` と完全一致。実測と一次資料の両方が揃って初めて同定と判定した）。**0x40 は推定に留まる**（**ES7210**。名前・アドレスは M5Unified ソース・M5 公式 docs と一致するが、ID レジスタは全て `0xff` のまま——M5Unified の `_microphone_enabled_cb_tab5()` は `reg0x00=0xFF` のソフトリセット後に `RESET_CTL`/`CLK_ON_OFF` を書いて初めて内部クロックが立ち上がる実装で、これは辻褄が合う説明だが確かめるには書込みが要り、読み取りのみの本段では検証できない。**アドレスの一致だけで同定と言わない**という段T2 の教訓をここでも適用）。**0x28 は未同定のまま**（M5 公式 docs・Espressif esp-bsp/esp_cam_sensor・espp・M5Unified/M5GFX 全文検索・IP2326/PI4IOE5V6408 データシート・M5Stack コミュニティフォーラム 2 件・GitHub `M5-Schematic`（Tab5 の回路図は未公開）を Web で当たったが根拠が見つからなかった。名前だけが「0x28」に紐づく既知チップはあるが、Tab5 がその部品を積んでいるという一次資料が無いため候補にも挙げていない）。追加の変更は `esp/p4probe/i2c_scan/main/i2c_scan.c` の読み出し表へ 2 行のみ（`#pragma GCC poison` 無改変・`nm -u` の被参照シンボルは段T2 と同じ 7 本のまま。IO エキスパンダへは今回も書込みゼロ）。positive control（0x41 INA226 Manufacturer/Die ID・0x68 BMI270 CHIP_ID）は両方とも期待どおりで、内部バス ACK 数も 10 個のまま（回帰なし）。**非回帰**: 13 preset の verdict 不変（MATCH=10/NO_ABSOLUTE_GOLDEN=3・rc=0、`p4-smp` の sha も段T1/T2 の値のまま不変——`tab5_kit.h` はコメントのみの変更で `#ifdef M5STACK_TAB5` 配下のため golden に影響しない）。 **0x28 の再調査（2026-08-15・Tab5 再接続後の別セッション）**——C-3 項目7で「Tab5未接続でスキップ」としていた続き。Tab5 再接続（ttyACM4）を実測確認し、公式ファクトリデモ `M5Tab5-UserDemo`（Espressif/M5Stack、未確認だった一次資料）を含め再調査したが、実際にI2Cデバイスを生成するコード（PI4IOE/ES8388/ES7210/ST7123 touch のみ）にも同梱の `esp_cam_sensor` 13センサ分の汎用ドライバ（SCCB_ADDR）にも 0x28 は現れず、M5公式docsの再取得でも0x28はTab5とは別売りのRFIDユニット（MFRC522/WS1850S）の慣習アドレスと確認できただけだった。**判定は未同定のまま変わらず**——正当化できる仮説が無いため実機への新規書込み・再読み出しは行っていない（詳細 `非公開作業記録/20260815-tab5-stageT12/IDENT.md` §7）。 **段E-seam（seam 版 Ethernet）完了（2026-08-16）**: Unit PoE-P4 実機で **seam（FreeRTOS 非リンク・PRC=2・360MHz）のまま Ethernet が動いた**——判定アプリは段E と同じ `fmp_eth_sta`（`pass` の式は 1 文字も変えていない）で E-1（100M/全二重）・E-2（DHCP 192.168.1.102）・E-3（gw と PC へ 4/4）・E-4（UDP/TCP/HTTP の 3 本とも echo）・E-5（最終行 `[TTSP_RESULT: PASS]`）。negative control 2 本（PHY アドレスを外すと `FAIL(driver_install)` / 不在の番地へは 0/4）も実演。**E-6（PoE 給電）は据え置き**（機材無し）。記録 `非公開作業記録/20260815-p4-seam-eth/`。**親タスクの前提が実測で覆った点**: `--wrap` の `__real_*` 12 本は `esp/shim` の写像で埋める想定だったが、`eth_os_fmp3.c` が 12 本すべてに FMP3 ネイティブ実装を既に持っており、`__real_*` 委譲は「IDF 起動中」専用の枝＝seam には存在しない期間だった。⇒ **`esp/shim` は 1 記号も持ち込んでいない**（大きいのではなく要らない）。代わりに要ったのは IDF の**システム層 28 記号**（GPIO/クロック木/キャッシュ同期/eFuse/heap_caps/ログ）で、新設 `esp/p4shim/`（7 本）が IDF の header-only LL 層の上に自前で供給する。**IDF の .c を引く案は却下**——必要記号からの閉包が 187 obj（bootloader・FreeRTOS・spi_flash・panic まで）、hal/soc 等に限っても 42 obj＋未解決 63 に膨らむことを実測。例外は未定義 0 の `emac_periph.c` と 自己完結の `esp_rom_regi2c_esp32p4.c` の 2 本のみ。**C-1 の CLIC シムが初めて実利用者を得た**（I-7）: MAP レジスタの読み返しで `src=92 -> CLIC 線 30`、`n_isr`/`n_call` が 55→160→345 と増え続ける。そのために seam の `--wrap` は **13 本**（方式(a) の 16 本から `esp_intr_*` 3 本を引く）にしてあり、引かないと `libeth.a` の参照が `eth_os_fmp3.c` の `__wrap_esp_intr_alloc`（線 46 直書き）へ行って**リンクは通るのに C-1 シムだけが実利用者を失う**。その帰結として `__wrap_esp_intr_*`/`__real_esp_intr_*`/`esp_intr_reserve` は `--gc-sections` で消え、**「死んだ枝」であることが静的に証明できる**（新設監査の GCED 種別 7 記号）。**実機で 1 度踏んだ罠**: `gpio_func_sel` を戻り値 `void` で書いたが実際は `esp_err_t` で、呼び手が戻り値を見るため a0 のゴミが非 0 と読まれ SMI 初期化が失敗した（**リンクは通り、ビルドも通り、実機でだけ壊れる**型）。対策としてシムの各 .c から IDF 公開ヘッダを include してプロトタイプ照合をコンパイラにさせたところ、その場で 2 件目（`esp_read_mac` の第 2 引数）が出た。**正直な但し書き**: P4 の `ETH_ESP32_EMAC_DEFAULT_CONFIG` は `EMAC_CLK_EXT_IN`（外部 50MHz 発振器）なので `emac_config_pll_clock()` が呼ばれず、**本段の MPLL 3 本と `esp_clk_tree_enable_src` は 1 度も実行されていない**（`mpll_freq_hz=0`）。「MPLL 経由の RMII クロック生成が動く」とは言わない。RMII を内部生成する板が来たらここが最初の容疑者。**メモリ**: `liblwip.a` の `.bss` が 97,664 B あり sram_low（183,248 B）に入らないので sram_high（0x4FF40000・0x60000）へ逃がした（`.bss_high`）。ゼロクリアは新設 `software_init_hook` が行い、**クリア前に 24,424 語中 3,090 語が非ゼロだった＝実際に必要だった**。**空のセクションでも golden が動く**ことを実測（`88b4d8fc…`→`9734e348…`。段E §6-1 と同じ esptool の `app_elf_sha256` 経路）ので、リンカスクリプトの断片を `INCLUDE` で差し替える形にし、**13 preset は base と 13/13 完全一致**（`seam-p4-smp` の golden 更新プロトコルは発動していない）。**preset は足していない**（方式(a) と同じ opt-in ビルド。`-DA1_P4_SEAM_ETH=ON`）。 **段v-2（Tab5: PSRAM ＋ 素の esp_lcd による最小表示）完了（2026-08-16・実機 Tab5）**——記録 `非公開作業記録/20260816-tab5-display-v2/`（判定基準 `AC.md` は**実装着手前・実機へ焼く前**に固定。commit `ad15ecd`）。**判断点 v-2（最小表示まで取って一度立ち止まる）の本体を達成**。**フェーズA（PSRAM）**: `size=33,554,432`（32MB hex/200MHz）を `0x48000000` へ 32MB マップ、MPLL 400MHz・LDO ch2 1800mV。判定は A-5pc（**1 語壊して検査器が落ちること・位置を当てることを先に実演**）→ A-5a（32MB 全域を番地依存値で書読）→ A-5b（先頭と 16MB 先が別実体）→ A-6（`esp_cache_msync` C2M/M2C）→ A-7（**1,843,200 B の連続確保**）で pass=8 fail=1。**bootloader は PSRAM を init しない/LDO を入れない/MPLL を回さない**ことを bootloader.elf の nm（T 105 個）で確定。方式は **IDF の 8 obj（device impl＋mspi timing＋mmu_hal＋cache_hal）だけを引き、`esp_psram.c`(system layer) と `esp_mmu_map.c` は引かない**（外から埋める未定義が 27 対 約70。P4 は flash 窓と PSRAM 窓が重ならず **MMU も外部メモリ種別ごとに別**（`SOC_MMU_PER_EXT_MEM_TARGET`）＝S3 で `_rodata_reserved_*` が要った理由が構造的に無い）。**フェーズB（表示）**: **M5GFX を 1 ファイルもリンクせず**、IDF の esp_lcd(DSI) 10 obj ＋自前 OS 面で ST7121 パネルを起動。`display_init rc=0`／FB は PSRAM の `0x48000000`／**64 秒で 3641 フレーム ≒ 57fps**（計算値 `70MHz/(802x1524)=57.3` と一致）／FB 読み戻し 4 パターン（赤・緑・青・カラーバー）一致／DSI 内蔵テストパターン rc=0／`n_stub_hit=0`。pass=14 fail=1。**拡張器へは 0x43 の bit4（LCD_RST）だけを RMW で 4 回書いた**（回路図 U6 のネット名で確定。実機カウンタ `i2c_n_write=4`）。**0x44 は 8 レジスタとも書込み前後で同値**＝**C6 電源（P0=WLAN_PWR_EN）にも PWROFF_PLUSE（P4）にも触れていない**。**Tab5 の回路図は公開されていた**（docs.m5stack.com からリンクされた PDF・2026-08-16 取得）——段T2 の「未公開」は**誤りだったので訂正**。I2C は **GPIO ビットバン**（IDF の i2c_master は FreeRTOS 依存が重く、`i2c_ll` 直叩きは P4 固有 opcode を初見で当てる必要があるため。選択の記録は `p4disp_i2c.c` 冒頭）。**踏んだ罠 4 件（すべて「起動はするが静かに壊れる」型）**: (1) `.dram1.*` を `__data_start` の**前**に置いたため `__idata_start` と `__data_start` が 0x82 ズレ、start.S の data コピーが `.sbss` 先頭を上書きし**全カウンタが mspi_timing の書式文字列になった**（切り分けは「既知定数を 2 回出す positive control」＋「誰も書いていない .sbss 変数の読み」）／(2) IDF が linker.lf で noflash に置く PSRAM 立ち上げ系の **IRAM 配置**（`.iram1.N` の孤児セクションを拾わないと flash へ流れ、elf2image が 64KB マッピング衝突で止まる）／(3) `p4shim_cache.c` が **L2 を書き戻していなかった**（内蔵 RAM しか使わない Ethernet では正しく動いていたが、PSRAM 上の FB では静かに壊れる）／(4) アプリ cfg が C-1 のスロット cfg を INCLUDE しておらず `ena_int()` が E_OBJ(-41)＝**割込みが 1 本も来ない**（C-1 シムがその場で理由つき 1 行を出したので即断できた）。**AC の期待の方が誤りだった 1 件**: A-4b「core1 停止を CORESTALLED の読み返しで確かめる」は、IDF 自身が `cpu_utility_ll.h:39-42` で「WFI 中の相手には立たないので**どんな検査も信頼できない**」と書いている＝**検査が成立しない**。実装は IDF と同じ「止めるが読み返しを条件にしない」へ直し、**AC の期待値は書き換えず外れたと記録**。**B-8（バックライトの客観証拠）は「差が出なかった」**——INA226 のシャントが点灯前後とも 0xFFFF（≒0）で、この給電（USB-C・電池なし）ではシャントに電流が流れていないと読める。**「点いていない」とは読まない**。⇒ **目視確認はユーザーへ依頼**（README §8）。**割込みは 1 本ではなく 2 本要った**: ブリッジ(src=86) に加え **DW-GDMA(src=24)**。しかも rev v1.3 は VSYNC イベントを持たないので**フレーム完了は DW-GDMA 側から来る**（ブリッジの `n_isr` は 0 のまま）。⇒ C-1 の利用者表へ行を追加（NSLOT 6 のまま・余裕 2→1。**BL-H-9 が戒めた数え落としが実在した**）。**新設**: `esp/p4supply`（焼かない IDF 供給ビルド。PSRAM/DSI の obj を採取する唯一の元）・`esp/boot/build_psram_lib_espidf_esp32p4.sh`・`esp/p4disp/`（I2C・OS 面・板の電源列・パネル初期化列・probe）・opt-in オプション `A1_P4_PSRAM` / `A1_TAB5_DISPLAY`（既定 OFF・前提を欠くと configure で fail-closed）。**採取台本に `WDT_RESET=1` を追加**——Tab5 では RTS ハードリセット後に ROM が `boot:0x204 (DOWNLOAD)` へ入りアプリが 1 行も出ない事象があり、**既知良品でも同じ沈黙になることを確かめて「壊れているのは起こし方」と切り分けた**（`--after watchdog_reset` で正常起動）。**非回帰**: `PRESETS=ALL` rc=0・**base と 13/13 完全一致**（MATCH 11/NO_ABSOLUTE_GOLDEN 2）、保護 3 構成の build.ninja に `p4disp`/`p4shim_psram`/`libdsi` は 0 件。**preset は足していない**。**残件**: 画面の目視確認（向き・色順・左右反転を含む）／UNDERRUN の計数／タッチ（0x55）／M5GFX 統合（T5-T7。入口条件と見積りは README §11）。 **段T5（M5GFX 統合）完了（2026-08-16・実機 Tab5）**——記録 `非公開作業記録/20260816-tab5-t5-m5gfx/`（判定基準 `AC.md` は**実装着手前・実機へ焼く前**に固定。commit `43cbc6a`）。**M5GFX(LovyanGFX) の描画 API で Tab5 の DSI パネルに描けた**（実機 pass=22 fail=1）。**接合点**: 上流 `Panel_DSI : public Panel_FrameBufferBase` であり、その `init()` が`Panel_FrameBufferBase` に対してやっているのは「esp_lcd から貰った FB の番地から`_lines_buffer[y] = fb + y*line_length` を張る」**ただ 1 つ**だと実読で確かめたので、**上流が持つその継ぎ目をそのまま使い**、DSI 初期化・転送は段v-2 の `esp/p4disp` を流用した（新設は `esp/p4gfx/`＝`Panel_FrameBufferBase` の派生 30 行＋C の入口＋C++ ランタイム最小セット）。**M5GFX submodule は 0 行改変**（0.2.25・`ad9b814`）、`esp/p4disp` も **0 行**。上流 `Bus_DSI`+`Panel_ST7121` を丸ごと使う案は却下——`esp_ldo_acquire_channel` で**LDO ch3 を段v-2 と二重に確保**し、`use_dma2d=true` 固定で段v-2 の選択（0）と衝突するため。**上流に合わせた 3 点**（外すと静かに壊れる）: 色深度 `rgb565_nonswapped`（既定の`rgb565_2Byte` はバイト入替を伴い DPI 直読 FB では色が化ける。実機読み返し `272`=`0x0110` で確認）／行ピッチ 4B 切上げ／**キャッシュ書き戻しは上流に任せる**（`Panel_FrameBufferBase.cpp:24-52` が`esp_cache.h` を見つけて `esp_cache_msync(C2M)` する。**AC 初稿はここを取り違えており（`platforms/` と `misc/` だけ grep して `panel/` を見ていなかった）、実機より前に是正**——期待値は書き換えず検査 H1-g を足した。新設 `cmake/a1_p4_gfx_cachewb_audit.sh` が`nm` で毎回 fail-closed に確かめ、positive control（`esp_cache.h` を隠す）でビルドが止まることも実演）。**クラスの選択は実測で決めた**: 採ったのは `lgfx::LGFX_Device`（追加 include 0・未定義 1＝`pinMode` のみ）。`M5GFX` クラスは**使えるが高い**（追加 include **11 個**・未定義 **11 記号**＝nvs 4／lgfx::i2c 3／get_pkg_ver／pthread_mutex 2／Bus_SPI vtable。`M5GFX::init(Panel_Device*)` は autodetect を**実行**しないが `init_impl` が vtable 経由で常に到達可能なので**リンクからは外れない**）。描画 API は両者同一（`fillScreen`/`fillRect`/`drawString` はいずれも `LovyanGFX` が持つ）。切替は `-DA1_P4_GFX_M5GFX_CLASS=ON` で残置。**判定は目視に依存しない**: 描画後の FB を**式で作った参照画像**と CRC32 で突合（M5GFX の出力を写して期待値にしない）。**positive control を先に撃ち**（参照の 1 画素を壊して判定器が落ちること・位置 `559773` を当てることを実演）、fill/rect/線の 4 種で crc_fb==crc_ref、negative control（参照の矩形を 1 画素ずらす）で落ちることも実演。run1 と最終 run の CRC は差分 0 行。文字は**参照が作れない**ので弱い判定にとどめた（前景画素 864/28800・2 回描いて同一・違う文字列では違う・CRC は記録のみ）。**性能**（数字を出すだけ）: 全画面 fill が M5GFX 経由 **28,841us** に対し段v-2 の自前ループ **29,545us**＝**同一実行内で M5GFX の方が 2.4% 速い**（≒64MB/s。PSRAM 帯域律速と読める——推測）。fillRect 100x100=268us／drawString=792us。**AC の期待が誤りだった 1 件**: H1-h「パネルへコマンドを送る系の呼出し 0」は実測 **2** で外れた——カウンタを 3 本に割って内訳を採ると**2 回とも `setInvert`**で、`Panel_FrameBufferBase::init()` と`LGFX_Device::init_impl()` の**正規の初期化経路**だった（sleep/powersave/pinMode は 0）。**期待値は書き換えず不合格のまま記録**し、本来の関心を見る H1-h2 を足した。帰結として `invertDisplay`/`setSleep`/`setPowerSave` は**効かない**（DBI の口を本層へ渡していない）＝現行の制限（初期化列が正しい状態にしているので現行バグではない）。**段v-2 の「水色とカラーバーが交互」を調査し、容疑者 4 つを潰した**: (1) アプリのループ＝**存在しない**（`dsi_probe.c` 全行読み。末尾ループは生存カウンタを出すだけ）／(2) 再起動ループ＝**していない**（**早期終了を切って 240 秒連続採取**し `rst:` 1 本・`begin` 1 回・`refresh_done` 488→13645 単調＝**57.5fps**・事故マーカー 0）／(3) **UNDERRUN**（IDF `esp_lcd_panel_dpi.c:106` が「underrun が起きると LCD は既に**青く**なっている」と書いており「水色」と辻褄が合うので本命だった）＝**230 標本すべて 0**。**段v-2 が見落とした理由も特定**——段v-2 の probe はこのカウンタを**初期化直後に 1 回しか読んでおらず**（描画より前）、後から始まる事象は原理的に見えない。⇒ 1 秒ごとに読む形へ直した。ただし**射程の但し書き**: ブリッジ線が実際に割込みを届けられることの positive control は無い（同じ機構で DW-GDMA が 0→13645 まで増えることまでしか言えない）／(4) **内蔵テストパターンが消えていない**＝**レジスタ直読みで潰した**（段v-2 の残件 4 を埋めた）。`DSI_HOST_VID_MODE_CFG` bit16 `vpg_en` と `DSI_BRG_DPI_MISC_CONFIG` bit0 `dpi_en` を読み、未使用 0/1（フレーム進む）→ pattern=1 で **1/0（フレーム完全停止）**→ pattern=0 で **0/1（57fps で再開）**を実測。**設計どおり入り、設計どおり消える**。⇒ **結論は「アプリのループでも再起動ループでもない」まで。真因は未決着**（観測時点が起動列の途中だった／外部要因の再起動／未列挙の要因、のどれかは決められない）。**決着の道具を板に載せた**——テスト画面が**経過秒を 1 秒ごとに描き続ける**ので、数字が 0 に戻るかどうかでユーザーが再起動の有無を 1 目で判定できる。**非回帰**: `PRESETS=ALL` rc=0・**base と 13/13 完全一致**（MATCH 11／NO_ABSOLUTE_GOLDEN 2、`preset` 行を全数 diff して**差分 0 行**）、保護 3 構成の build.ninja に `p4gfx|M5GFX|lgfx` は **0 件**（positive control: 本段の構成には `p4gfx` 223 件）。**H4-b（既定 OFF の証明）は A/B で実測**——`cmake/a1_p4_stage1.cmake` だけ `git stash` して同じ build dir で建て直し、段v-2 構成の app が **sha256 完全一致**（`467cbb80…`）。**ただし正直に**: その値は段v-2 の記録値 `244f8a27…` と違う（28,504B 差）——**本段より前に起きていたドリフト**で、段v-2 以降の CLIC 修正 D1/D3 本体昇格（`247d397` 他）や段7a-7f が共通入力に触れたため。**P4 の PSRAM/DSI/M5GFX 構成は 1 つも preset に無い**のでこの種のドリフトは検出されずに溜まる（最大の残件）。**踏んだ罠 3 件（すべて「静かに壊れる／遠くで落ちる」型）**: (1) **`enable_language(CXX)` を `add_subdirectory(fmp3/fmp3_core)` より前に呼ばないと、CMake が本体の無いリンク規則 `command = $PRE_LINK && $POST_BUILD` を吐く**——エラーは出ず ninja は「Linking CXX executable」と表示して何もせず、後続の `nm` が「ELF が無い」と言うだけ（原因から遠い場所で落ちる）／(2) `add_custom_command(TARGET fmp ...)` は `fmp` を作ったディレクトリでしか書けず、OBJECT ライブラリには POST_BUILD を付けられない（独立 custom target ＋ `add_dependencies` で解決）／(3) **新設した監査が「枝が生きているのに」不合格を出した**——上流の `Cache_WriteBack_Addr` は`extern "C"` が無く**C++ マングル名**（`_Z20Cache_WriteBack_Addrmm`）だった。**壊れていたのは検査の方**。**preset は足していない**（opt-in `-DA1_P4_M5GFX=ON`）。**板の最終状態**: テスト画面（四隅に色つき正方形＋`TL`/`TR`/`BL`/`BR` の文字、中央に RGB 帯とラベル、経過秒カウンタ）を焼いたまま・バックライト on（app sha256 `03e6504d…`）。**ユーザー目視待ち 5 点**: 文字の可読性・鏡像でないこと／`TL` が左上か（向き・反転）／`R` の帯が赤か（RGB か BGR か）／経過秒が 0 に戻らないか／「2 つの絵が交互」が今も起きるか。**残件**: P4 に golden が無いこと（上記ドリフト）／目視 5 点／「交互」の真因／UNDERRUN の positive control／`M5GFX` クラス本体（11 記号）／`invertDisplay` 等が効かないこと／回転未検証／タッチ（段T6）／M5Unified（段T7）。**目視 5 点の結果（2026-08-17 ユーザー実施）**: 文字可読・鏡像なし・TL は左上・R は赤（＝向き/反転/色順すべて正しく修正不要）・経過秒は増え続ける（＝再起動仮説を棄却）・**「青い画面と交互」は継続中＝未解決**（アプリ連続実行のまま表示だけ交互。次の一手は underrun の positive control。`非公開作業記録/20260816-tab5-t5-m5gfx/VISUAL-CHECK.md`）。 **段BLUE 完了（2026-08-17・実機）——「青と交互」の真因を同定し修正した**（記録 `非公開作業記録/20260817-tab5-blue-alternation/`、判定基準 `AC.md` を実機より先に固定）。**真因は表示系ではなく「観測していないときだけ割込みが秒単位で止まっていた」こと**——3 つの事実の合成: (F1) IDF の DPI パネルは `num_fbs=1` でも **1 フレームごとに DW-GDMA 完了 ISR がソフトで DMA を貼り直す**（`esp_lcd_panel_dpi.c:70-90`・link list は SINGLY/`is_last=true`）ので**割込みを止めるとフレーム送出が止まる**／(F2) `p4shim_put_kv` が **1 行まるごと `loc_cpu()`** で囲っていた／(F3) `polafire_soc_kit_uart_fput` は USJ の TX FIFO が空くまで**最大 100,000 回 x `sil_dly_nse(100)`**粘る（実測 **1 文字 24.8ms**）——**ホストが drain していないとき、すなわちユーザーが画面を見ているとき**、FIFO は永久に埋まったまま。⇒ 生存ループの「1 秒ごとに 4 行」が **1 回あたり 2.2 秒の割込み禁止区間**になり、その間 1 フレームも送られない。**実測（板を焼き直さず・リセットせずに 300 秒放置して内部カウンタの差を壁時計で割る）**: 未修正 **3.62 s/iter・実効 16.7fps（映像が流れていたのは 29% の時間だけ）**、健全時の対照は 1.0037 s/iter・57.24fps。**周期が構成で違うことが機構の証明**——`GFXPROBE` と `BLUE` で 1 反復あたり 16 文字違い、周期差 0.397 秒 ⇒ **24.8ms/文字**（F3 と一致）。**機構の直接実証**: `loc_cpu()` を 50ms/500ms/2000ms 保持しても**完了フレームは 1 枚のまま**（割込みが生きていれば 2/28/114 枚）。**段T5 の 240 秒採取が何も捉えられなかった理由も判明**——採取中はホストが drain するので現象が起きない（**測っている間だけ消える**）。段T5 が並べた rst 1 本・57.5fps・underrun 0 は全部本当で、全部**現象が起きていない条件**の数字だった。**修正**: `esp/p4shim/p4shim_misc.c` の同期出力を「**CPU ロック中にスピンしない**」形へ（空きは `USJ_EP1_CONF` の `SERIAL_IN_EP_DATA_FREE` を読むだけで分かる。待つのは割込み許可のまま。一度上限に達したら「ホスト不在」をラッチして以後は待たずに捨て、空きが戻ったら忘れる）。**A/B 実測: 16.69fps -> 57.25fps（健全値）・周期 3.223 -> 1.001 s/iter**。採取中の出力は 1 文字も落ちていない（修正前後で行の並びが完全一致）。`esp/p4disp`・`esp/p4gfx`・DSI 設定は 1 バイトも触っていない。**golden 13 構成は不変**（rc=0・preset 行 13・MATCH 11+NO_ABSOLUTE_GOLDEN 2・base と 0 行差）、保護 3 構成への到達 0 件（positive control 772 件）。**棄却した仮説**: underrun（ISR を迂回する `INT_RAW` 直読でも 0。割込みマスク `discard_vcnt` を 0 にしても 0）／PSRAM 帯域競合／DSI PHY／パネル側タイムアウト／電源瞬断（いずれも「ホストが drain しているか否かで 57.25 と 16.69 に完全に分かれる」ことを説明できない）。**残件**: (1) **target 層の 10ms スピンは直していない**（`target_kernel_impl.c:232-247`。`seam-p4-smp` の golden が動くのでユーザー判断が要る。`gfx_probe.c` の `gp_puts` 等、1 行を `loc_cpu()` で囲う自前出力も同型）／(2) underrun の positive control は**作れなかった**（3 通り試して全部外した＝カウンタ 0 を根拠に使わない）／(3) 「フレームが来ない間パネルが青を出す」ことは機械で見ていない（IDF のコメントと外形が一致するのみ）／(4) P4 に golden が無いこと。**板の最終状態**: app sha256 `76dbae66…`（`blue_probe`・段T5 と同じテスト画面）。**ユーザー目視待ち 3 点**: 青と交互がもう起きないこと／経過秒が 1 秒に 1 ずつ増えること／四隅・RGB 帯・文字が段T5 と同じこと。**⇒ 目視 3 点すべて OK（2026-08-17 ユーザー確認）——「青と交互」は機械観測と目視の両方で解消確定**（`非公開作業記録/20260817-tab5-blue-alternation/VISUAL-CHECK.md`）。target 層の同型 10ms スピンは同日ユーザー承認で修正へ（golden 更新を伴う・別段）。 **⇒ 段P4TS（2026-08-17）で残件(1) を解消**（`非公開作業記録/20260817-p4-target-uart-spin/`。判定基準 `AC.md` を実機に触れる前に固定）: `fmp3/target/m5stamp_esp32p4_gcc/target_kernel_impl.c` の `polafire_soc_kit_uart_fput()` を「上限 100,000 回 x `sil_dly_nse(100)`（＝1 文字 24.8 ms）」から「上限 `TARGET_FPUT_TXWAIT_SPIN`＝20,000（実測 4.5 ms）＋**ホスト不在のラッチ**＋落とし文字カウンタ `target_fput_n_dropped`」へ。**呼ばれる側を直したので、1 行を `loc_cpu()` で囲う呼び手 14 ファイル（`gp_puts` 型を含む全数census）が呼び手無改変で一括有界化された**（14 件は 1 件ずつ「改変しない」判断を記録。probe 専用で golden 非リンク、または `esp_log` の static buf 保護を壊す方が高くつく、が理由）。**実機 Tab5 A/B**（同じ probe `esp/p4gfx/app/tspin_probe/`・違いは target 層だけ。旧実装は `-DTARGET_FPUT_LEGACY_SPIN=1` で再現できる口を残置＝既定ビルドの生成コードは無影響）: ホスト不在時の**最悪 CPU ロック区間 2,510 ms -> 4.5 ms（562 分の 1）**、その区間の完了フレーム 1 枚（割込みが生きていれば 143 枚）、**実効ループ周期 3.4426 -> 1.0000 s/iter・実効 16.69 -> 57.30fps**。**negative control**: 修正前でも**ホストが drain していれば 1.0000 s/iter・57.83fps**（＝観測者効果の直接の実演。計算式も採取手順も健全なら健全な値を返す）。ホスト drain 中の採取ログは鍵の並びが 517/517 行で完全一致・落とし文字 0（比較器の判別力も 1 行削除で実演）。`rst:` 0 本・生存カウンタ単調増加。**P4 seam 実機テスト 12 件（Tab5・修正前後の両方を実走）は完全一致**（PASS=11/DONE=1/FAIL=0。全 61 件ではない点は射程として明記）。**golden `seam-p4-smp` は `9fa84e5f…` -> `1b427f02…`（ユーザー承認済み）**、他 12 構成は**0 行差**、`NC=1` で 13/13 発火。差分の帰属は逆アセンブル比較で確定——**命令の並びが変わった関数は `target_fput_log` ただ 1 本**（162 本中）、残りは PC 相対即値の再計算とリンカ緩和のみ。取り込み監査 `IMPORT_PROVENANCE.md` §2 も申告更新（fail-closed が実際に止めた）。**S3/LX6 の同型は見たが直していない**（S3=上限 5,000 で桁が 1/20・DSI 非搭載、LX6=上限無しだが実 UART で必ず掃ける。どちらも潜在・低・射程外）。 **2026-08-18 段P4G**: 段T5 の残件「**P4 の表示構成に golden が無い**（段v-2 の生成物が誰にも気付かれず 28,504 B 変わっていた）」を解消——`seam-p4-tab5-gfx` preset（`A1_P4_PSRAM`/`A1_P4_CLIC_INTR`/`A1_TAB5_DISPLAY`/`A1_P4_M5GFX`/`A1_P4_APP=gfx_probe`）を新設し sha256 を記録した。**ただし本 sha の板は焼いていない**（実機不使用の段。段T5 が目視確認したのは `03e6504d…` の方で、間に段BLUE の `target_fput_log` 修正と段P4G のデバッグパス畳み込みが入っている）。 **2026-08-18 段T6（Tab5 タッチのブリングアップ・記録`非公開作業記録/20260818-tab5-t6-touch/`、判定基準は着手前に固定）**: まず段P4G の宿題「`seam-p4-tab5-gfx` golden 物を実機で焼いていない」を解消——sha `fb973fc4…` を Tab5 へ焼き、**段T5/段BLUE と同じ板の状態を再現**（`GFXPROBE pass=22/fail=1`＝fail の1件は既知の`H1-h`・underrun 0・**57.5fps**・`rst:`は起動の1本のみ）。**タッチは Sitronix Touch IC（M5GFX の呼称で ST7121）と同定**——一次資料は**M5Stack 自身が配布する** Sitronix `ST7123 Interface Protocol A` V01.11（回路図と同じ OSS バケット`1132/`・sha256`40db033c…`・**再配布禁止条項つきなので repo には取り込まず URL と sha だけ記録**）。実測: FW version=1／Status=0x00(Normal/NoError)／**Max X=720・Max Y=1280＝パネル寸法と一致**（アドレスとは独立な裏づけ）／Max Touches=10／FW rev=`01 50 01 10`。**ST712x にはチップ ID レジスタが無い**ので「型番をシリコンから読んだ」とは言わない（言えるのは「既定アドレス 0x55 に居て doc §6 のレジスタ地図がそのとおり読める」まで）。**無タッチ 200 回で 0 点が安定**（読み失敗0・非ゼロ点0・化け0・NACK0・走査カウンタは 4->135 と進行＝チップは生きている）、**復号器の positive control**（合成した Valid 1 点を同じ復号器に通すと 1 点と数え座標も合成値どおり）つき。**INT=GPIO23** は無タッチ中 **High で一定・変化 0 回**（回路図の R92=5.1K 外部プルアップと整合。極性は doc に明記が無いので断定しない）。**GPIO 割込みのイベント駆動化はしていない**——指が無いと「上がらない ISR」と「登録されていない ISR」が区別できず positive control が作れないため（レベル観測なら別ピンで判別力を実演できる）。**0x28（段T2 からの持ち越し）は居場所が確定**: (a) 回路図 PDF の Altium ネットリスト（しおり 4862 件・部品リンク 431 件）を抽出して内部 I2C の**全 16+16 ピンを閉じて数え上げ**、全 38 個の U 番号と突合して**基板上に 0x28 になり得る IC が無い**ことを示し、(b) **`TP_RST`（U6-5 と J3-7 だけの網＝J3 の先だけを殺す）を assert すると 0x28 は 0x55 と一緒に消え、解除で一緒に戻る**（基板上の 7 個は生存。positive control Z-1 つき）⇒ **0x28 は J3（LCD+タッチ FPC）の先に居る。型番は依然として未同定**（Sitronix doc に第2アドレスの記述が無いので「ST7121 の第2アドレス」とは言わない）。**事故 1 件（自分で作って自分で直した）**: `esp/p4disp/p4disp_i2c.h` の**途中**に `#ifdef` で囲った宣言を挿しただけで `seam-p4-tab5-gfx`/`seam-p4-hosted-wifi` の 2 構成が **DIFF** になった（P4 は `elf2image` が **ELF 全体の sha256** を app_desc へ書くので **DWARF の decl_line がずれると機械語同一でも golden が動く**）。**末尾へ移して解消**し、`p4disp_i2c.h` と `tab5_kit.h` の両方に「ここから下は末尾に足すこと」を実測つきで残した。**外れた判定 1 件（Z-2）は期待値を書き換えず不合格のまま記録**——原因は **0x36(カメラ)がビットバン I2C から見えない**こと（TP_RST の効果ではなく**拡張器へ 1 バイトも書く前から**見えない。段T2 は**ESP-IDF のハードウェア I2C マスタ**で見えていた。0x36 は唯一 TXS0102 の向こう側なので相性が疑わしいが**未確認**＝カメラ段のブロッカー候補）。CMake は **opt-in `A1_P4_TOUCH`（既定 OFF）＋ `A1_P4_APPDIR=touch`**、**preset は増やしていない**（golden 15 構成を 15 のまま保つ）。**golden 15 構成 rc=0・MATCH 13 + NO_ABSOLUTE_GOLDEN 2・段P4G との差分 0 行**（比較器の positive control つき）、**到達測定 15/15 で `p4touch` 0 件**（positive control 73 件。※この機械の `grep` は `.gitignore` を見る ugrep 委譲関数なので `/usr/bin/grep` で採った）。板には touch probe（sha `649299ec…`）が待機ループで残っており、**指が要る確認 5 件はユーザー確認待ち**（座標の向き・鏡像・マルチタッチ等）。**⇒ ユーザー確認 4 点すべて OK（2026-08-18）: 1 本指・四隅（向き/鏡像/回転ずれなし）・2 本指・非接触**——タッチのブリングアップは機械判定＋ユーザー確認の両方で完了（`非公開作業記録/20260818-tab5-t6-touch/VISUAL-CHECK.md`）。　**段T7 完了（2026-08-18・実機。記録 `非公開作業記録/20260818-tab5-t7-m5unified/`、判定基準は着手前に固定）**: **M5Unified の API（`M5.begin()`→`M5.Display`→`M5.Touch`）が Tab5 で動く**（実機 `M5UPROBE pass=22/fail=2`・3 回の run で同一）。**着手前の調査で 2 つの事実を確定した**: (1) **上流 `M5Unified::begin()` は Tab5 で IO エキスパンダ 0x44 へ 5 レジスタ書く**（`Power_Class.cpp` の `reg_array_0x44`。`IO_DIR` の bit4＝**PWROFF_PLUSE を出力に設定**する。`_begin()` が無条件に呼び config で切れない）。`M5GFX` クラスの Tab5 autodetect も同じ 0x44 へ書く（`reg_data_io2`）⇒ **「上流の `M5.begin()` を呼ぶ」ことと「0x44 に書かない」ことは構造的に両立しない**（段T5 が `lgfx::LGFX_Device` を採った判断はこの観点からも正しかった——当時は挙げていなかった理由）。(2) **リンクの費用を実測**（基準線＝段T5 の `p4gfx_objs`・増分の未定義記号）: `utility/Touch_Class.cpp` **+0 記号**（追加 -I 1 本）／`M5GFX.cpp` +11 記号（段T5 の実測を独立に再現）／**M5Unified 全 35 TU +77 記号**（i2s 11・rmt 11・`lgfx::i2c` 12・nvs 6・esp_sleep 7 等）。⇒ **採った形は段T5 と同型**——上流が持つ継ぎ目 `lgfx::ITouch`（純粋仮想 4 本）へ段T6 の実証済みドライバを橋渡しし、**`M5.Touch` の実体は上流 `m5::Touch_Class` を無改変・バイト同一で使う**（タップ/ホールド/フリック/ドラッグ/連続クリック数の状態機械そのもの）。`M5.begin/update/Display` の facade だけを本 repo が持つ。**座標変換の式は 1 行も書いていない**（`Panel_Device::setTouch`→`setCalibrate`→`convertRawXY` が上流のアフィン）。**スタブは 1 つも提供していない**——段T5 が測った 11 記号（nvs 4/`lgfx::i2c` 3/`get_pkg_ver`/vtable 2/`__throw_length_error`）は**測った結果 1 つも要らなかった**（`Bus_SPI.cpp`+`Light_PWM.cpp` を建てて vtable を埋める案も測ったが、vtable 2 個が消える代わりに 11 個増える＝悪化）。**実測**: `M5.begin()` rc=0/stage=7、`M5.Display` の読み返し 720x1280・`color_depth_raw=272`(rgb565_nonswapped)、`M5.getBoard()`=22(board_M5Tab5)、**`M5.Display` 経由の描画 CRC が段T5 と 4 種すべて同値**（283611203/1066049017/3343664947/2058341494。参照画像は式・positive control と negative control つき）、**無タッチ 200 回で `M5.Touch.getCount()` が全部 0**（読み失敗 0・化け 0・NACK 0・DSI underrun 0）。**注入 positive control**（合成 1 点を `ITouch` の口へ）で `ITouch`→`Panel_Device`→`LGFX_Device`→`Touch_Class`→`M5.Touch.getCount()==1`・`wasPressed()`・座標が恒等（291/1110）まで鎖が繋がっていることを実演。**0x44 に触れないことの実証は 2 系統**: (i) 実機で `M5.begin()` の前後に 0x44 の 8 レジスタを読み比べて全同値、(ii) 新設 `cmake/a1_p4_m5u_exp44_audit.py` が**ビルドのたびに fail-closed で**「上流 `M5Unified`/`Power_Class`/`M5GFX` の TU が 0 個」「`lgfx::v1::i2c` 記号 0 件」「書きの入口 12 件の第 1 引数を全数列挙して 0x44 が無い・未登録の変数渡しが無い」を確認（**判別力の実演 4 種 ALL PASS**）。静的監査の射程は正直に限定した（間接的に 0x44 が変わる経路は捕まえられない＝(i) の実機読み比べが担当）。**negative control（実機）**: `-DA1_P4_M5U_NC_NOTOUCH=ON` で `M5.begin()` が rc=-5/stage=5 で落ちる＝黙って成功しない。**外れた判定 2 件（U7-3f=199/200・U7-3pc4）は期待値を書き換えず不合格のまま記録**し、**上流の実装から導いた**正しい下限を別判定として追加（U7-3f2/U7-3pc5＝どちらも PASS。理由: `Touch_Class::update()` の 4ms 間引きで落ちるのは 1 回目だけ／`update_detail` の 2 引数版は `touch_end` の点を「state を none にして true を返す」ので 0 に戻るのは 2 回目）。CMake は **opt-in `A1_P4_M5UNIFIED`（既定 OFF）＋ `A1_P4_APPDIR=m5u`**、**preset は増やしていない**。**golden 15 構成 rc=0・MATCH 13 + NO_ABSOLUTE_GOLDEN 2・base との差分 0 行**（比較器の positive control つき。base は本段で採り直した——段T6 の記録とは穴14 が正当に更新した `seam-p4-hosted-wifi` の 1 行だけ違う）、**到達測定 15/15 で `p4m5u` 0 件**（positive control 117 件）。**到達測定で正直な訂正 1 件**: AC は `Touch_Class` も指標に挙げていたが、**S3/LX6 の m5 構成 5 本は以前から M5Unified を「全体」（`M5Unified.cpp`・`Power_Class.cpp` 含む 30 TU 超）リンクしている**ので、そこで `Touch_Class` が出るのは段T7 と無関係な既存の事実である（不変であることは golden のバイト一致が示す）。その 5 構成に Tab5 の 0x44 書込みが焼かれていないことも機械確認済み（Tab5 の枝は `#if defined(CONFIG_IDF_TARGET_ESP32P4)` の中。`seam-s3-m5-factory` の `Power_Class.cpp.obj` に `reg_array_0x44` のバイト列が存在しない）。板には m5u probe（sha `a3d9276d…`）が待機ループで残り、180 秒連続採取で `rst:` 1 本・事故 0・`alive_sec` 1→167 欠番なし・underrun 167 標本すべて 0・`alive_refresh` 331→10254 単調増加。**指が要る確認 7 件はユーザー確認待ち**（`VISUAL-CHECK.md`。特に hold/flick/drag/連続クリック数は段T6 では確かめられなかった項目——本段で上流の状態機械が初めて載った）。**⇒ ユーザー確認 7 点すべて OK（2026-08-18）**——hold＝黄・flick/drag＝赤・連続クリック 2 を含め、上流タッチ状態機械の実指動作を初実証。**段T7 は機械判定＋ユーザー確認の両方で完了**。 **段T8 完了（2026-08-18・実機）**——記録 `非公開作業記録/20260818-tab5-m5-consolidation/`（判定基準 `AC.md` を着手前に固定）。(a) **タッチをイベント駆動化**した（GPIO23＝`ETS_GPIO_INTR0_SOURCE`=74 の割込みを C-1 の CLIC シム `esp_intr_alloc` 経由で確保。CLIC 線 32・MAP レジスタの読み返しで確認）。**無タッチ時の I2C 読みが同一 run の A/B で 200 回 -> 0 回**、待機ループ 189 秒（約 4450 回の `M5.update()`）でも `alive_i2c_reads` が 1006 のまま 1 も増えない。ポーリング版は `-DA1_P4_TOUCH_IRQ=OFF` で残置（既定 ON）。**段T6 が「positive control が作れない」として見送った判別力の問題は、割込み種別を変える**ことで解いた——GPIO23 は無タッチ中 High で一定なので `HIGH_LEVEL` にすれば上がり `LOW_LEVEL` にすれば上がらない（両方を撃って対で実演。**ピンを 1 本も出力にしていない**）。storm 対策は ISR 側の一発モードで構造的に封じ、189 標本すべて `alive_irq_n_isr=2` を実測。(b) **0x44 制約付き機能の仕分け表を確定**（README §4-3）。Tab5 の `M5.Power` で 0x44 への**書き**が要るのは `powerOff`/`setBatteryCharge`/`setChargeCurrent`/`setExtOutput(USB)` の **4 つだけ**、電池電圧・電流・残量は **INA226 @0x41 だけで完結**（0x44 は読みすら不要）、`M5.Imu`(BMI270 @0x68)/`M5.Rtc`(RX8130CE @0x32) は **0x44 完全非依存**、Speaker/Mic の障害は **0x44 ではなく I2S**（P4 用 `libi2s.a` も生成台本も無い）、`M5.BtnA` は Tab5 では**物理ボタンではなくタッチ仮想ボタンで既定無効**。読みだけで済む 1 件として **INA226 の Bus/Shunt 読み（書込み 0 バイト・較正レジスタも書かない）を `M5.Power` として実装**し、Manufacturer 0x5449 / Die 0x2260 の読み返しと居ないアドレス 0x42 の NC で判別力を実演。**`getBatteryVoltage` とは名乗らない**（電池なしの個体で Bus が 1776 mV＝2S Li-Po に見えず、「電池電圧である」ことは未確認）。`isCharging()`（0x44 bit6 の読み）は**プルダウン状態での判別力が未確認**なので条件付き。**0x44 へは 1 バイトも書いていない**（8 レジスタ読み比べ実証）。**前提の訂正**: 本 repo は既に `esp/p4sdio/p4sdio_board.c` が 0x44 bit0(`WLAN_PWR_EN`) を fail-closed ガードつきで書いており（`seam-p4-hosted-wifi` が使用）、「0x44 へ書かない」は表示/タッチ/M5U 系の規律であって repo 全体の絶対規律ではなかった。(c) **preset 化**: **`seam-p4-tab5-m5u`** 新設（golden `b0b5c43d…`。綴りの違う 4 ディレクトリ——1 つはリポジトリ外——で同値、creds は構造的に焼かれない `creds_embedded=no`、検査器の PC は同じ P4 の hosted 構成を `-DA1_LIVE_CREDS=ON` で建てて実演）。**golden 全数照合 rc=0・DIFF 0・base との差分は新 preset の 1 行だけ**（比較器の PC つき）、**到達測定は新 preset 以外の全構成で `p4touch_irq`/`P4TOUCH_IRQ` 0 件**（build.ninja と ELF の両方。PC は 3/89/14/1 件）、submodule diff 0 行。**自分で作って自分で直した欠陥 3 件を記録**: (i) `p4gfx_objs` が `FMP3_COMPILE_DEFS` を受け取らないため `P4TOUCH_IRQ` が C++ 側で**黙って落ち**、警告 0 でビルドが通って実機で割込みが立たなかった（リンク時の相互参照で fail-closed 化。**その証人を 2 回外した**——`--gc-sections` に落とされる置き方をしていた。PC を撃たなければ気付かなかった）、(ii) 割込み種別の書換えが状態ビットを 1 回立てて ISR が 1 回余分に入場していた（種別設定を「許可を落とす -> 種別を書く -> 状態を掃除 -> 許可」の 3 段にして解消。機序は未確認）、(iii) 判定器が**同じ量を 2 回測って一致を要求**していた（シャントが LSB 単位で揺れるため別標本になり偽 FAIL。換算を純関数に切り出して 1 標本で閉じ、合成生値 5 通りで符号の枝まで実演）。**実機 pass=38/fail=2**（fail 2 件は段T7 が不合格のまま記録している既知の 2 件で、本段が新たに壊したものは無い。期待値は書き換えていない）。**指が要る確認はユーザー確認待ち**（`VISUAL-CHECK.md`。とくに「触ると即応するか」「連続タッチで取りこぼさないか」＝イベント駆動化の中核は機械では一切確かめていない。取りこぼし対策の「INT が Low のままなら保留を立て直す」経路も無タッチでは実演できず**机上のまま**）。**⇒ ユーザー確認 3 点すべて OK（2026-08-19）: 即応・連打で固着なし・T7 の 7 点回帰**——段T8 は機械判定＋実指確認の両方で完了（`非公開作業記録/20260818-tab5-m5-consolidation/VISUAL-CHECK.md`）。 | P4 |
（判定基準 `AC.md` は**実機を焼く前に固定**）。**対象集合はQEMU集合(`test_list.sh`)61件と
svn実績52件の機械的差集合＝10件**（`comm -23`。取りこぼし無し検算あり）。うち**RUN 8件・
SKIP 2件**を根拠つきで判定してから実機実行した。**SKIP 2件はいずれもbuild-onlyの実演で
裏付け済み**: `test_dcre5`は`target_test.h`が`INTNO1`しか定義せず要求する`INTNO2`/`INTNO3`が
未定義のため`'INTNO3' undeclared here`等6件のエラーでBUILD_FAIL（段1で見つかった`sample1`の
PRC数不足と同型の欠品）。`test_ipmmask`は(1)`fmp3/test_ovr/`配下にあり`A1_P4_APPDIR`が
`test`/`tools`の2値しか受けずconfigure段階で`Cannot find source file`、(2)たとえ経路を
新設しても`target_test.h:62`の`INTNO1_INTPRI(-4)`がXtensa版の意図的一致（`TMAX_INTPRI`=-1）
と異なるレベルで、CLICのinclusiveマスク仕様（`idf_riscv_intr_impl.md:95`）から`chg_ipm(-1)`は
INTNO1をマスクしない読みになり、実行すればカーネル欠陥ではなくtarget層の前提不整合でFAILする
見込みが高い、の二重の根拠。**この(2)の読みは 2026-08-15 に実測で否定された**——`INTNO1_INTPRI`を`TMAX_INTPRI`へ揃えても同じ箇所でFAILし、真因は**chip層`INT_IPM`の下位5ビット1詰め欠落**（`非公開作業記録/20260815-p4-ipmmask-deep/RESULT.md`）。「target層の前提不整合」ではなく**カーネル/chip層の欠陥**だった。**RUN 8件は実機で全件PASS**（`test_dcre1/2/3/4/6`・
`test_dcre_mix`・`test_dcre_mix_ma`・`test_int2`、`PASS=8 DONE=0 SKIP=0 FAIL=0`）。
マーカーだけでなくビルド時刻の単調進行と`TTSP_RESULT: PASS`の実ログ・app一致検査
（WRONG_APP検出）で裏付け済み。**QEMU(Xtensa S3)分類との突合**: RUN 8件は
QEMUでも全件PASSで一致、SKIP 2件はQEMUでは走る（target層の充実度の差であって
カーネルの退行ではない）ため「対象集合の判定差」として扱う。**不一致0件**。
**golden影響ゼロ**（`git diff --stat`は`非公開作業記録/`新設2ファイルのみ、CMake/cfgは無改変。
preset追加も無し）。読み取り専用の約束は継続して合格。**次は段4（seam化＝新規設計）**。
前提リスクは`assert(rom_index == 2)`が実ブートローダで生きているかが依然**未確認**
（段2・段3とも方式(a)なのでこのassertを一度も通っていない）こと、加えて段3で新たに
判明した**P4の`target_test.h`が`INTNO1`一本しか用意していない**制約が、段4/5で
複数割込みを要求するテストや`test_ovr/`系テストを走らせる際に効いてくる可能性 |
計画は `非公開作業記録/20260814-p4-integration-plan/PLAN.md`。**推奨形態＝「カーネル層は本 repo へ完全統合／接続層（Wi-Fi・Ethernet）は当面 P4 repo に凍結して参照専用」**。統合の方向は**既にユーザーが決めている**（`fmp3/fmp3_core/DIVERGENCE_MAP.md:10`「`fmp3_esp_idf`が chip 依存部・ターゲット依存部の両方を管理する方針にユーザが決定したため（2026-07-19）」）。**分水嶺（カーネル本体への改変）は既に解消済み**——P4 が要求する汎用フック2点は本 repo の `fmp3_core` に既に在り（`kernel/task.c:521`・`kernel/task_manage.c:544`）、Xtensa 側も空マクロで追随済み（`fmp3/arch/xtensa_gcc/common/core_kernel_impl.h:876-877`）。さらに **P4 チップ層 `arch/riscv_gcc/esp32p4/` は `fmp3_core` に同梱済みで svn live とバイト同一**（`diff -rq ... --exclude=.svn` が rc=0）、RISC-V 共通部も差分行ゼロ（増えているのは `arch.cmake` と `.py` 4本だけ）。**欠けているのはターゲット層**（`target/m5stamp_esp32p4_gcc/`、svn のみ・直下1,289行）**と CMake 三点セットと cfg_py テンプレート5本（約176行）**。**最大リスク3件**: (1)**起動方式の非対称**——P4 は「方式(a)」＝FreeRTOS がリンク済みの実 IDF アプリの `app_main` から `toppers_start()` を呼ぶ（svn `target/m5stamp_esp32p4_gcc/tools/fmp_loader/main/fmp_loader.c:22-53`、`sdkconfig.defaults` の `CONFIG_FREERTOS_UNICORE=y`）のに対し本 repo は seam（FreeRTOS 非リンク）。しかも **`assert(rom_index == 2)` は `SOC_MMU_DI_VADDR_SHARED` チップにしか無く、それは esp32p4 だけ**（`bootloader_utility.c:804,843` と `soc/esp32p4/.../soc_caps.h:420`。S3/LX6 は assert の無い `#else` 枝を通る）＝**S3/LX6 の seam はこの制約を一度も通っていない**。P4 の現行 ld は全 text を IRAM に置く＝flash マップ segment 0 本なので seam 化は新規設計。(2)**`fmp3_core` が svn 3.4 より進んでいる（dcre）**——`kernel/` 41本差分。P4 コードは dcre 版カーネル上で一度も動いていない。(3)**QEMU に esp32p4 マシンが無い**（ローカル実測: Espressif QEMU の RISC-V 側は `esp32c3` のみ）＝本 repo の QEMU 61件体系に P4 は載らない。**判断点7件**（版 pin／chip 層の置き場／P4 repo の処遇／PIE・HWLP の扱い／テスト運用／golden 編入時期／CLAUDE.md ドリフト2件）は PLAN.md §4。**必ず守ること**: 新規 preset は名前を `seam-` で始め、description に golden sha か `GOLDEN_STATUS=NO_ABSOLUTE_GOLDEN` の**ちょうど一方**を持たせる——どちらも無いと `scripts/preset-matrix-run.sh:197-200` が**既存12構成ごと `exit 1` で止まる**（`goldens()` は `seam-` で絞るが `buildable()` は名前で絞らない、という非対称のため）。**副産物の訂正2件**: CLAUDE.md の「計10 preset」は実際は **12**（`python3 scripts/golden_from_presets.py --names \| wc -l`）、「HWクリプト検証構成・BT Classic SPP(W3) は現状 preset 化されておらず」も現状と食い違う（`seam-s3-wifi-hwcrypto`・`seam-lx6-btclassic-spp` として preset 化済み） | 両方（段2 以降は実機 M5Stamp ESP32P4 が要る） |

### 既知の制限（旧 limitations-inventory）

分類は移設元を踏襲: **W**＝回避策が定着（根本未特定）／**N**＝失敗をノイズ床として除外
（検出器として死んでいる）／**C**＝能力の制限／**D**＝意図して打ち切り（蒸し返さない）。

| ID | 種 | 事項 | 状態 | どこで |
|---|---|---|---|---|
| **LM-W-1** | W | CPU クロックが稼働中に落ちる（`esp_wifi_clock_init_pll()` 再アサートで回避） | **確定済み**（`f795625`）。独立 2 法一致で **160MHz**、`TCYC_PER_HRT=160` と整合。**2026-08-07 夜に A/B を実施した（p17）**——回避策を外すと **S3 では Wi-Fi の立ち上げがその行の直後で止まる**（85 行・2 回とも同数。アーム B の後にアーム A を撃ち直して再到達させ、板・AP の劣化を排除した）。⇒ **「回避策を外す A/B 未実施」は解消**。ただし**回避策が書かれた当の仮説（「再アサートが稼働中のクロック低下を防いでいる」）は依然として未検証である**——アーム B は低下が起きる領域へ到達する前に止まり、アーム A では低下が一度も観測されなかった。⇒ A/B が示したのは「**この呼出しは立ち上げに必須**」までで、「低下を防いでいる」ことではない。止まる理由がクロック低下なのか PHY/BBPLL 初期化欠落なのかも**分離していない**。アーム A の 3 観測点はすべて 159MHz で、**低下は一度も観測していない**。記録 `非公開作業記録/20260807-p17-realhw-batch/RESULT.md` §6。**2026-08-11 にこの「分離していない」を解消した**（`非公開作業記録/20260811-lmw1-armC/`）——`esp_wifi_clock_init_pll()` は独立な2つの仕事、(1)BBPLL/CPUクロック源の切替 と (2)`WIFI_CLK_EN(0x60026014)|=0x00FB9FCF`（MACクロック。この直上のコメント自身が「欠けるとMAC HAL初期化のready待ちで永久ハング」と明記）を**まとめて**行っている。そこで**(2)だけを行う**アームC（`A1_LMW1_CLKEN_ONLY`・既定OFF・アームBとはCMakeレベルで排他）を新設して実機比較した結果、**アームA(回避策あり)とアームC(CPU切替を外す)は区別がつかない**（ともに`esp_wifi_init`/`start`/`connect`を通過、130対131行）のに対し**アームBは`esp_wifi_init`に到達すらしない**(85行)。⇒ **立ち上げに必須なのは(2)であって(1)ではない。2026-08-07の「外すと止まる」はクロック低下の証拠ではなかった。**（本runはAP不在で両アームとも`reason=201`だが、判定は「立ち上げが止まるか」でありアームBの停止は`esp_wifi_init`より前＝AP有無と無関係な地点、かつAP不在は両アーム共通条件なので影響しない。）**なお「クロック低下は起きない」とは言っていない**——判定に使う`esp_clk_cpu_freq()`は設定値を返すので落下を検出できず、本アームは低下の有無を測っていない。**回避策を外す判断もまだできない**（(1)不要の根拠は「立ち上げは通る」までで、稼働中の挙動は別測定）。**残るもの**: (a)`A1_LMW1_PROBE`の二源で長時間回して実クロックの低下を測る、(b)**そもそも「稼働中に落ちる」が現在も再現するのかが未確認**（元の観測は2026-07のBT-4調査時のもので、以後p17でも本日でも低下は0回）。私見では(b)が先——再現しないなら回避策の要否より台帳の記述自体を実測で更新すべきである。**2026-08-11に(b)を実施（`非公開作業記録/20260811-lmw1-realclk/`）: 現在は再現しない。**本行の「稼働中に落ちる」の出所は2026-07-09のBT-4調査（JTAG直読み+CCOUNT実測で`SYSCLK_CONF`=XTAL・実効20.6MHz）であり、**その文書自身が「`esp_clk_cpu_freq()`の申告値は信用できない」と明記している**のに、以後のBLE周期ループはその申告値だけを見ていた（＝p17も本日のアームB/Dも「低下0件」だが、それは**低下を検出できない計器で0件**という意味しか持たない）。そこで**CCOUNTと`get_tim()`の二源で実クロックを測る**計装（`A1_LMW1_REAL_CLK`）と**周期再アサートを外す**装置（`A1_LMW1_NO_PERIODIC_REASSERT`、前者との併用をCMakeが強制）を新設し、BLE advertising継続で90秒計測: **90/90回すべて159MHz、20MHz級への低下は0件**。計器のpositive controlも実施済み——実ハードを80MHzで走らせると（`A1_S3_CPU_FREQ_MHZ=80`、新設。sha256も160版と別物であることを確認）**probeは79MHzを報告**＝定数ではなく実クロックに追従している。**言えないこと**: 「二度と起きない」とは言えない（90秒1回・**advertisingのみでピア接続なし**＝元の観測はBT-4の接続試行を繰り返す文脈であり負荷条件が違う）。**回避策を外してよいとも言えない**（外して安全と言うにはピア接続あり・長時間・複数個体での再測が要る）。なぜ当時落ちて今は落ちないかも不明（間にCPUクロック既定の80->160MHz変更・IDF pin更新・シム多数修正が入っており、どれが効いたかは未特定）。**現時点で最も正確な記述は「2026-07-09時点の観測。2026-08-11の実測では再現せず」の両論併記**であり、回避策は当面残す（コストは1秒1回のレジスタ再設定のみ） | 実機 |
| **LM-W-2** | W | 合成構成で LOGTASK が起動バナー以降ずっと無音 | **残る**。ただし `logtask.c` は**直さないと決定済み**（下の「既知の制限（直さないと決めた）」節）。**未解決リストへ戻さない** | 実機 |
| **LM-W-3** | W | `printf` がクラッシュするので自前定義で置換 | 残る。再発条件は「newlib stdio を使う第三者コード」。未再測 | 両方 |
| **LM-W-4** | W | `flash_xip_map` が仕様外シーケンス | 残る。再発条件は「IDF 版更新」。未再測 | 両方 |
| **LM-W-5** | W | GCC 15 は実機ブートハング → esp-14.2.0 に PATH 固定 | 残る（原因未特定のまま固定）。未再測 | 両方 |
| **LM-W-6** | W | QEMU テストビルドがパスの綴りに依存 | **BL-C-1 と同一事象**。2026-08-07 夜に**実測で覆り、対処済み**（上記参照）。残るのは DWARF のみ | 両方 |
| **LM-N-1** | N | CoreS3 が起動採取から「消える」。母数外として除外し続けている | 残る。2 コア化で頻度が上がりうるという移設元の懸念は、段3-4a〜4h の実機 run では**顕在化しなかった**（脱落 0）。ただし**数える計装は入っていない**。 **2026-08-14: 数える計装として実施した**（`非公開作業記録/20260814-lmn1-quantify/README.md`）——Arduino T1〜T5 全 probe ON 構成（`非公開作業記録/20260814-arduino-s3-regress/`・`非公開作業記録/20260814-t5-dhcp-variance/`、CoreS3 個体A・m5+wifi 合成・1コア）で書込み1回＋リセットのみ8回＝**計9 boot** を実施し、**脱落 0/9**（判定基準は `非公開作業記録/20260731-cores3-vanish/run-alt-boots.sh` と同じ操作的定義: by-id 消失・指紋4値の崩れ・書込み失敗・採取中のシリアルopen/read失敗のいずれか）。うち1 boot はWiFi接続自体がFAILしたが指紋・by-idは健全で脱落には数えない（L2未達の別事象、詳細は上記DHCP分散README）。運用（母数外として除外）は変えていない（発生数0のため変える理由が無い）。 | 実機 |
| **LM-N-2** | N | 段5 の `test_spin1`/`test_sysman1` INCOMPLETE | **BL-D-1 と同一事象**。**2026-08-14 に「未再測」を解消した**——各 53 回撃って再現 0、当時の原因は採取系に診断情報が無いため事後追跡不能。詳細は `BL-D-1` の行と `非公開作業記録/20260814-bld1-qemu-incomplete/` | 両方 |
| **LM-N-3** | N | `libbt_hal.a` の `run_cpu` が届かない | **BL-B-1 と同一事象**。**2026-08-07 夜に再測した**——判定は `STALE` から進み、**要求は割付けまで届き受理された**（`ref_tsk prcid=1`）。詳細は `BL-B-1` の行 | 両方 |
| **LM-N-4** | N | `spksig=FAIL_DOUT_STATIC` | **BL-B-2 と同一事象**。**2026-08-13 に解決**——S3 では診断コードの観測窓の産物（同一 run の `spkwave` 6/6 と `audiopc` PASS が反証）、LX6 では DAC 出力のため原理的に適用外（NA）。詳細は `BL-B-2` の行と `非公開作業記録/20260813-blb2-spksig/` | 実機 |
| **LM-N-6** | N | **LX6(Core Basic) の音声が動かない**（`Speaker.begin()` は成功するのに再生が進まず `Speaker.end()` から復帰しない） | **解決（2026-08-13・真因特定・修正済み）**。真因は**「音声有効時の LX6 で、I2S 割込みの CPU 線（線4）が cfg に登録されていない」**こと（`非公開作業記録/20260813-lmn6-lx6-audio/` が正本）。机上で候補を絞り——`seam-lx6-m5-wifi` の生成物 `kernel_cfg.c` に `esp_shim_intr_isr` への参照が **0 件**、`m5_wifi_smoke.cfg` がスロット登録を `#ifndef TOPPERS_ESP32_LX6` で除外しており（理由コメントは「wifi 構成は SD-SPI を使わないから不要」＝**音声が来る前の判断**）——同期計装（`m5_log_now_u32` で `esp_shim_intr` の帳簿 5 つを読む。前回採取で syslog の同種行が非同期落ちしていたため）で**予想どおりの実測**を得た: 修正前 **alloc=1・ena_fail=2・isr[0]=0**（確保は成功するが `ena_int(4)` が失敗し割込みが 1 度も配送されない）。修正は `m5_wifi_smoke.cfg` に `#elif defined(M5_SHIM_AUDIO)` 枝を追加して線4 を登録（`M5_SHIM_AUDIO` は `M5U_WITH_AUDIO=ON` のときだけ立つ＝**音声 OFF の golden では cfg 従来どおり**。線4 は dynISR 対象線 0-3/5/7/8 と重ならない）。修正後の実測: **ena_fail=0・isr[0]=113**・`isPlaying()` が正しく下りる・`spkwrite=PASS_NONZERO_PAYLOAD`・**`Speaker.end()` から復帰**・後続段走行・heartbeat 継続・クラッシュ 0。候補 (b)（DAC 設定経路）は**原因ではなかった**（線4 を通しただけで全て回復）。golden: `PRESETS=ALL` で 10/10 MATCH。**言えないこと**: 音がスピーカから出たかは未確認（人が聞いていない。Core Basic に内蔵マイクが無く機械で確かめる手段が無い）——`PASS_NONZERO_PAYLOAD` は「非ゼロデータが I2S ドライバに入り DMA が回った」まで | 実機（Core Basic 板 A `xx:xx:xx:xx:5c:64`） |
| **LM-C-1** | C | CoreS3 に UART ブリッジが無い ⇒ 観測できる preset が限られる | **射程が縮んだ**（2026-08-07 実測・p17）。UART ブリッジが無いのは事実だが、**`-DA1_CONSOLE_USJ=ON` で建てれば USJ から採れる**（`seam-s3-smp`／`seam-s3-ble`／`seam-s3-wifi` の 3 構成で実演）。`非公開作業記録/20260807-p10-realhw-wifi/RESULT.md` §3 の「建て直せば見えるはず（未実施）」という予測は**確認された**。⇒ 残るのは「golden そのもの（UART0 構成）は CoreS3 で観測できない」という点だけ | 実機 |
| **LM-C-2** | C | wifi 系 6 構成の golden が PC 依存で照合できない（creds がバイナリに焼かれる） | **解決**（2026-08-07・golden方針(b)）。既定ビルドは実 creds を読まず、コミット済みダミー値（`esp/boot/wifi_credentials.golden.sh`）を使う。10 構成すべてが再現可能な golden を持つ（`非公開作業記録/20260807-p23-golden-policy-b/RESULT.md`）。帰結: 既定でビルドした wifi/ble 系は実 AP に繋がらない（実機疎通確認には `-DA1_LIVE_CREDS=ON` が必要） | 両方 |
| **LM-C-3** | C | テスト件数が 3 系統（当時 52・53・52） | **対処済み**（2026-08-07・Q2 条件4）。`scripts/test_list.sh` が対象一覧の唯一の定義になり、`run_tests_cmake.sh` も同じ定義を読む。文書は数を書かず `bash scripts/test_list.sh \| wc -l` を指す。以下は対処前の記述: **数値が stale**（2026-08-07 実測: `fmp3_core/test/test_*.c`=**61**、`test_dlynse` 除き 60、`test_ovr`=1 ⇒ **61**）。件数を**生成物にする**のが対処（Q2 条件4） | 両方 |
| **LM-C-4** | C | ROM 関数経路のバグを構造的に検出できない | 残る。未再測 | — |
| **LM-H-1** | C | M5QUE/ATOMIC64（`m5/shim/m5_kernel_shim.c`）が2コアで安全な実装を持たない | **2026-08-14（A-3）に解消した**（`非公開作業記録/20260814-m5que-atomic64-xcore/`）。両者とも `esp/shim/esp_shim_xcore_crit.h`（per-core nest/saved ＋ CAS ベースの再入可能スピンロック）へ載せ替え、**mux を実際に渡す**形にした。**M5CRIT（2026-08-08）とは保証の範囲が違う**——あちらは mux=NULL で B-3 型（割込み禁止状態の退避・復元のコア間破損）だけを直し、相互排他は「M5 タスクはコア0固定」規約依存のままだったが、M5QUE が守る `head`/`tail`/`count`/`waiter`/`used` と ATOMIC64 の 64bit read-modify-write は**本当に共有された可変状態**なので規約ではなく実際の相互排他が要る。**ATOMIC64 の原子性の担保方式**: Xtensa の CAS は 32bit 幅しかなく 64bit を 2 語 CAS で組むと ABA と語間の裂けが入るため、「32bit CAS(`s32c1i`) で作った再入可能スピンロック＋自コア割込み禁止(`rsil 15`)」で 64bit の RMW を囲む（ESP-IDF の `spinlock_acquire()` と同型）。解放側は `memw` を撃ってから owner を落とし、`xtensa_core_cas()` は `"memory"` clobber を持つ。カーネル起動前に呼ばれ得る性質（`esp_psram_impl_enable` 経由）はサービスコールを使わないので保たれる。**ネスト状態は 1 実体・mux は資源ごとに 2 本**（状態を分けると内側の exit で PS が復元されて外側の区間が割込み禁止でなくなる）。**1 コアはバイト無改変**——`#else` を `SIL_PRE_LOC`/`SIL_LOC_INT()`/`SIL_UNL_INT()` へそのまま展開する書き方にしてプリプロセス後のトークン列を従来と同一に保ち、`PRESETS=ALL` で **10/10 MATCH**（golden 値は 1 つも動かしていない）。**2 コア**: LX6 の m5+factory（SDSPI 有無の 2 通り）と S3 の m5+factory が `ESP_SHIM_ALLOW_XCORE_UNSAFE` **無し**でビルドでき、nm と逆アセンブルで新実装が実際にリンクされていること（`m5_shim_xcore_state`/`m5_que_mux`/`m5_at64_mux` の実体、`wsr.scompare1`+`s32c1i` の 2 段 CAS、`memw`）を確認した。**positive control**: 旧 `a1_xcore_notlinked.conf` をこれらの 2 コア ELF に当てると**FAIL する**（`m5_que_*` が 5〜6 記号、S3 では `__atomic_fetch_{and,or}_8` も ELF に実在）——つまり「この構成ではリンクされないから安全」という旧来の主張は factory 系では**成り立っておらず**、旧設計ではこれらの構成は建たなかった（`非公開作業記録/20260806-phase3-1-smp-m5wifi/` が非リンクを実測したのは m5+wifi 合成であり、測った構成でしか言えないことの実例）。`cmake/a1_xcore_notlinked.conf` から両項目を削除した結果**表は空**になったので、監査（`a1_xcore_notlinked_audit.sh`）に `EMPTY|<根拠>` 宣言を新設した——「意図して空」と「conf が壊れて空」を同じ 0 にしないためで、宣言行を外すと従来どおり exit 2 で止まる（negative control 実施済み）。`ESP_SHIM_XCORE_NOTLINKED` のマクロと配線は残す（仕組みごと残す判断）。**実機**: LX6 2 コア m5+factory+SDSPI を主検証機（Core Basic `xx:xx:xx:xx:5c:64`）で起動し、`Processor 2 start.` まで到達・表示 init 完了・`M5Unified::update` ループが採取窓の最後まで継続・例外 0・`queue pool exhausted` 0。**同じアプリの 1 コア対照（golden `seam-lx6-m5-factory`）と VERDICT 行が完全一致**（`sdspidev=FAIL` は 1 コアでも同じ＝SD カード未挿入の既知の姿であり本変更に帰属しない）。**言えないこと（正直に）**: この実機確認は「コア間の相互排他が効いている」ことの実演ではない——現構成では M5 タスクがコア0 に居り 2 コアから同時に `m5_que_*` へ入る経路が無い。実演には `m5_xcore_crit_probe.c` と同型のクロスコアプローブが要る（残件）。その他の残件: **M5CRIT のmux=NULLは2026-08-15 C-3段5で解消した**（`非公開作業記録/20260815-c3-smallitems/item5-m5crit-mux.md`）。残るは`m5_heap.c` の `M5_HEAP_XCORE_LOCK`、`crit_nest_test.c` の QEMU ハーネス、`q->waiter` が 1 本しか無いこと（1 コア時代からの制限）。 | 両方 |
| **LM-D-1** | D | dcre の残りを打ち切り | 打ち切り。**蒸し返さない** | — |
| **LM-D-2** | D | `.bss` をヒープへ移す案を棄却 | 棄却（構造的理由）。**覆らない** | — |
| **LM-D-3** | D | BT-5 の iOS 暗号化再接続 MIC failure | **【結論・2026-08-11 ユーザー決定】既知の制限としてクローズ（優先度を下げる）。**所在は**コントローラ blob 内部の 180ms 窓**まで確定した——ホストが LTK-Reply を渡し `CmdComplete status=0x00` で受理された後、**ホストが HCI コマンドを 1 本も出さず ACL も 1 つも届かない 180ms** の内側で失敗する（この窓の中身は成功例と失敗例で完全に同一の 3 行のみ）。**FMP3 側に手を入れる余地は全方向で潰し切った**（設定値=コントローラ cfg 46 中 1・NimBLE ホスト設定 413 中 13 で暗号化経路 0／初期化順序=純正と同一／純正に無い呼出し=実機 A/B で否定）。**再開の条件**: BLE スニファで LTK-Reply 後 180ms の LL レベル（`LL_ENC_REQ`/`LL_ENC_RSP`/`LL_START_ENC_REQ`/`LL_START_ENC_RSP` の往復）を観測できるようになったとき。射程は絞れているので7 月時点より安い。**回避策**: central 側で再接続毎に再ペアリング（未検証）。**影響範囲**: central=iOS/iPadOS のときの暗号化再接続のみ。Android/BlueZ は初回・再接続とも完動。以下は調査の経緯（当時の判断過程として残す）。帰属は 2026-07-17 に変わった（blob 単独説は否定→「FMP3 の LX7 対応 と blob の相互作用」）。**2026-08-08 に大きく前進した**（判定 `LMD3_FAILS_INSIDE_CONTROLLER_AFTER_CORRECT_LTK`、詳細 `非公開作業記録/20260808-lmd3-rx-diag/README.md`）。**(1) RX 方向（コントローラ→ホスト）を初めて観測した**——VHCI 診断は 2 系統あり、CMake の `A1_BT_VHCI_DIAG` で有効になるのは TX 側だけ、RX 側は `libbt_hal.a` の建て直しが要るため p16 の全 5 ログで 0 件だった。さらに `Encryption Change`(0x08) は汎用 else 枝に落ちて status がデコードされていなかった（両方を `16ea86c` で解消）。**(2) ホスト側は完全に白**——再接続で返す LTK は初回と全16バイト同一（`ltkfp` 一致、保存値とも一致、`ediv=0/rand=0/ks=16/sc=1/auth=0`）で、その鍵は初回に実際に暗号化を成立させている。コントローラも `CmdComplete op=201a status=0x00` で受理する。**(3) 失敗はコントローラの暗号化開始手順の内側**——iOS 再接続では `Encryption Change` が**そもそも上がらない**まま `reason=0x3d` になる（成立しなかったのではなく開始途中で落ちている）。**(4) 同一バイナリ・同一起動・同一観測点で Android の再接続は成功**（253-260ms で `Encryption Change status=0x00`）＝起動時に一回決まる初期化は原因になりえないことを直接実演、かつ計装の判別力の positive control にもなった。**(5) 候補 R（`esp_random()` のレート制限欠落。S3 純正は 1778 APB サイクル待つが本ポートは待ち無しの生読み）は清潔な A/B で否定**（`A1_RNG_RATELIMIT`、診断版 .a をバイト同一で再生成し変数を 1 つに限定、レート制限のコード生成も逆アセンブルで確認。挙動に差なし）。**(6) 「死亡時刻が supervision timeout 直後に固まる」という手がかりは見かけ倒しの公算大**——失敗する再接続の全 HCI イベントを並べたところ、788ms の大半は iOS の接続後手続き（feature 交換・PHY 更新・データ長拡張）で、暗号化は最後に始まって即座に失敗していた。同日中に「因果の可能性は上がった」を下方修正した。**残った謎（正確な言い方）**: 同一 iOS・同一手続き順序・同一 LL 状態・**同一の LTK** で、初回は暗号化が成立し再接続では成立しない。**次に疑う候補（起票済み・未検証）**: 再接続時の RPA 解決の状態——初回接続の**後**に `AddRL`/`SetPrivMode` を発行しており、再接続では iOS が新しい RPA で来るため、**RPA 解決の要否が初回と再接続で唯一構造的に違う**。AddRL/Privacy Mode は過去に否定済みとされているが、それは RX 計装が無い時代の判定であり「`Encryption Change` が来ない」という今日の観測とは突き合わされていない。なお `A1_BLE_EXT_SUPTO`（timeout 延長実験）は `LE-Meta 0x03 status=0x2A`(Different Transaction Collision) で要求が拒否され timeout が変わらなかったため**判定不能**（反証にならなかった。「無関係」ではない）。**2026-08-11 追記（`非公開作業記録/20260811-lmd3-cfg-diff/`）: 上記の「次に疑う候補（RPA 解決）」は否定された**——既存ログを読み直すと再接続時の `peer-id` は iOS・Android とも identity(type=0) へ解決済みで、**必要なデータは前回時点で手元にあった**（実機を使う前に机上で潰せた）。また PHY 更新(0x0c)との近接説も否定（iOS の成功する初回接続も 0x0c を経る＝成功と失敗の差ではない）。同日、三元マトリクスを満たす差分として**コントローラ cfg が手書きなのは S3 だけ**である点に着目し、純正 `BT_CONTROLLER_INIT_CONFIG_DEFAULT()` と `gcc -E` で機械照合したところ**46 フィールド中 `dtm_en` 1 つだけ**が相違（比較器の positive control 3/3 PASS）。実機アーム D（`A1_BLE_DTM_STOCK=ON`・既定 OFF）で純正値へ倒したが**外れ**——`[ARMCHK] dtm=1` でアーム成立を確認した上で iOS 再接続は `reason=0x3d` のまま（790/797ms、従来帯と同じ）、同走行で Android 再接続は成功(280ms)＝positive control 成立。**帰結: 「純正と違う cfg 設定値」という筋は尽きた**（値は白）。次は cfg 以外＝NimBLE ホスト設定を同じ手法で機械照合する。**同日実施し、これも白**——pin 済み esp-idf 同梱 `bleprph` を `idf.py reconfigure` して生成させた純正 `sdkconfig.h` を参照側とし（自作 Kconfig パーサは条件つき default 58 件を落としてありえない値を出したため棄却）、`MYNEWT_VAL_*` 413 件を全展開比較したところ相違 13 件、**うち暗号化・ボンド経路(`ble_sm*.c`/`ble_hs_pvcy.c`/`ble_store*.c`)に現れるのは 2 件だけで、その 2 件も「静的配列かヒープか」「署名カウンタ API の有無」＝振る舞いではない**。セキュリティ中核ノブ(SM_SC/LEGACY/BONDING/MITM/KEY_DIST/MAX_BONDS/RPA_TIMEOUT/LE_ENCRYPTION)は全一致。比較器の positive control 4/4 PASS。**帰結: 「設定値の差」という筋はコントローラ cfg・ホスト設定の両方で尽きた。**次は設定値ではなく初期化シーケンスを見る。**同日実施し、この「本命」自体が外れ**——純正 `nimble_port_init` の順序は controller_init/enable/esp_nimble_init で**本ポートと同一**（ホスト側の並びも純正 `bleprph` と一致）。順序が違うという説明は成り立たない。ただし順序ではない実差分が3つ出た: (A) `store_status_cb` 未設定＝**否定**（overflow/full 専用で本 run は write 4回とも rc=0＝呼ばれる局面に達しない）、(B) **`controller_enable` 直後の `esp_wifi_clock_init_pll()`（純正には無い呼出し・S3限定＝交差条件を満たす唯一の残り候補）**、(C) NVS 握り潰しによる毎回フル較正（FMP3側のみ＝交差条件を満たさない）。Bの**周期再アサート**は否定（LTK-Req から結末までの間の tick は全接続で0）、残るのは**enable 直後の1回**。既存A/B装置 `A1_LMW1_NO_PLL_REASSERT` は `wifi_sta.c` にしか効かずBLE構成を覆っていないので装置の新設が要る。副産物: 初回接続の6.8-7.0秒は iOS が遅いのではなく**本ポート自身の5秒タイマ**(`bt5_security_tick`)であり、**初回=本機のSecReq契機／再接続=central自発** と暗号化の起動者が違うことが判明（ただし Android 再接続も SecReq 無しで成功するので単独の原因ではない）。**2026-08-11 実機アームB（`A1_BLE_NO_PLL_AFTER_ENABLE`・既定OFF）も外れ**——`[ARMCHK2] pll_after_enable=SKIPPED` でアーム成立を確認の上、iOS再接続は799/802msで`reason=0x3d`のまま（Android再接続は253msで成功＝positive control）。**帰結: 交差条件（FMP3かつS3）を満たす「純正との既知の差分」で未検証のまま残るものは無くなった**＝差分の総当たりという方針が尽きた。次は型を変え、(1)まだ一度も見ていない「iOS再接続の800msの中身」をホスト側の密なタイムスタンプで割る（機材不要・推奨）、(2)LLレベルの観測（BLEスニファ・機材要否はユーザー判断）。**同日(1)を実施し、800msの中身が割れた**——`bt.c`のRX計装は従来イベント(0x04)しか見ておらず時刻を持つ行が接続確立と切断の2つだけだったので、全HCIコマンド・LE-Meta・汎用イベント・**ACL受信**に時刻を足した。結果: **iOS再接続795msのうち615msは暗号化が始まる前**（feature交換->PHY更新->データ長拡張＝iOS側の手続き）で、**「iOSだけ800ms待たされている」という長年の見立ては誤りだった**。決定的なのは**LTK-Reply送出から結末までが成功も失敗も同じ180ms**であること（iOS初回=180ms成功／iOS再接続=180ms失敗／Android=120ms成功)＝**時間の問題ではない**。その180msの間にホストはHCIコマンドを1本も出さず、ACLも1つも届かない（間にある3行は成功・失敗で完全に同一）＝**まるごとコントローラ内部**。また初回接続の5.7-6.3秒は本ポート自身の5秒タイマ(`bt5_security_tick`)であってiOS/Androidが遅いのではない。**帰結: HCIから見える範囲での調査は原理的に終わり**（上のホストに手がかりが無く、下のLL/無線はblob内部で見えない）。残る選択肢は(a)BLEスニファでLTK-Reply後180msのLLレベルを見る（見るべき対象は`LL_ENC_REQ`/`LL_ENC_RSP`/`LL_START_ENC_REQ`/`LL_START_ENC_RSP`の往復＝7月時点より射程が絞れている・機材要否はユーザー判断）、(b)既知の制限として記録し優先度を下げる（2026-07-10に一度この判断が下され「FMP3側に手を入れる余地がある」として再開した経緯があるが、**今回その余地を設定値・初期化順序・呼出し差分の全方向で潰し切った**ので当時と違い根拠を持って戻れる）。詳細`非公開作業記録/20260811-lmd3-cfg-diff/README.md`§10。なお同アームで`CPUFREQ-DROP`は0件だったが、判定に使う`esp_clk_cpu_freq()`は**設定値を返すので落下を検出できない**（`CMakeLists.txt:334`に既記）ため「クロックが落ちなかった」証拠にはならない——言えるのは「この1回を外しても起動・advertising・接続・Androidの暗号化再接続は成立した」までである | 実機（iPhone・Android とも有り。DUT は S3 DevKitC-1 `xx:xx:xx:xx:4a:58`） |
| **LM-D-4** | D | HW クリプト構成・BT Classic SPP(W3) が preset 化されず archive のみ | **ユーザー決定: 両方CMakeへ正式移植。規模が非対称と判明**（HWクリプト=小規模、BT Classic SPP=第二のBluetoothホストスタック107+ファイル・専用blob・専用ldを丸ごと持ち込む大規模作業）**につき分割**。**2026-08-08 HWクリプト部分は完了**——新規preset`seam-s3-wifi-hwcrypto`（`A1_WPA_HWCRYPTO=ON`、golden 10構成には既定OFFで無影響・`NO_ABSOLUTE_GOLDEN`）。実機（CoreS3個体A）でSHA256ハードウェア39,011 KB/sを実測（AES/MPIとの相対比較で一桁高速、ただしソフトウェアSHAとの直接A/B比較はAP接続失敗により未完了）。**BT Classic SPP(W3)は別タスクとして切り出し・2026-08-08夜に第一段（静的検証のみ）着手**——archiveから`build_bt_hal_lib_classic_espidf_esp32.sh`／`probe_bluedroid_classic_espidf_esp32.sh`をパス規約のみ書き換えて復元し、CMakeを介さず単体実行：(1)コントローラ層`libbt_hal.a`（BR/EDRパッチ適用済み、`config_bt_funcs_reset`参照1件で確認）ビルド成功、(2)Bluedroidホスト**107/107ファイルが現行esp-idf(v5.5.4)ピンに対しクリーンコンパイル**（archive時点のコメントが「136ファイル版」と書いていたのは古い記述——実ファイルは107件で確認済み、実害なし）、(3)ホストオブジェクト群109個（107+glue+ringbuf）に対する`nm`ベースの重複強シンボル(T)検査で**重複0件**。静的検証の後、**同日中にCMake配線も完了**——新variant`A1_VARIANT=btclassic`・
blob配線（`libbtdm_app.a`＋`libbt_hal.a`classic＋phy/coex）・`esp32_xip_btc.ld`統合・
新preset`seam-lx6-btclassic-spp`（`NO_ABSOLUTE_GOLDEN`）を追加し、
`cmake --preset seam-lx6-btclassic-spp && cmake --build`でapp_xip.binの生成に
成功した（sha256=`f4ae5ccb9e2a43a70b9d6d53c02448f73cb0b4d7dbb817d43438be2967645f64`、
クリーン再ビルド2回で決定的一致・重複定義監査等の各種監査すべてPASS）。
配線中に5件の実測バグ（file(STRINGS)のUTF-8誤区切り・picolibc/includeの
scope漏れ2件・CMakeのsource-level include優先順位・`_ctype_b`未定義参照）と
basename衝突3件（`fmp3_core/kernel/{alarm,mutex,semaphore}.c`とBluedroidの
`common/osi/`側、薄いラッパで解決）を発見・対処した。事前に懸念していた
`--allow-multiple-definition`の要否判断は**不要と判明**——このフラグは
既に全variant共通で無条件に付いており（`cmake/a1_xip_build.cmake`）、
既存の名指しallowlist機構（`a1_dupsym_allow.txt`）がそのまま機能した
（重複1件・許容1件、既存の`esp_random`エントリと同一理由で再該当）。
golden保護5構成（依存ライブラリが揃っている全数）を`rm -rf`から
再ビルドしバイト不変を実測確認済み。**実機検証（Core Basic、
`xx:xx:xx:xx:5c:64`）・SDP advertising・RFCOMM実データ転送は未実施**——
次段。詳細`非公開作業記録/20260808-lm-d4-hwcrypto-cmake/README.md`（HWクリプト前半）・
`非公開作業記録/20260808-lm-d4-btclassic-probe/README.md`（BT Classic静的検証）・
`非公開作業記録/20260808-lm-d4-btclassic-cmake/README.md`（BT Classic CMake配線）。
**同日中に実機第一段も実施**——Core Basic（`xx:xx:xx:xx:5c:64`、read_macで
事前照合済み）へ書込み、UARTキャプチャ35秒。**BTコントローラの
init/enableまでは実機到達を確認**（`esp_bt_controller_init`→
`esp_bt_controller_enable`→`<<K3 ctrl_enable ret>>`、この機能がここまで
実機到達した初めての記録）。**ただし`esp_bluedroid_init()`直後に
Bluedroidホストの汎用リストユーティリティで`assert(list != NULL)`が発火**
（`esp-idf/components/bt/common/osi/list.c:262`）。**2026-08-08 続報（原因
の経路まで確定）**: `list.c:262`は`list_foreach`ではなく`list_begin()`
内（当初の推測は誤り、`nl -ba`での再読で訂正）。`--wrap`による実機計装
（`esp/bt/classic/btc_init_wrap_diag.c`、`A1_BTCLASSIC_INIT_DIAG`）で
以下を確定した: `osi_thread_create("BTU_TASK", ...)`が`NULL`を返す→
`BTU_StartUp()`のerror_exit→`BTU_ShutDown()`→`btu_task_shut_down()`→
`btu_free_core()`→`l2c_free()`→`l2c_free_p_lcb_pool()`が`l2c_init()`
未実行のまま`list_begin(l2cb.p_lcb_pool=NULL)`を呼ぶ（呼び出し元アドレスを
`addr2line`で`l2c_main.c:925`と確認）。`osi_thread_create`の戻り値観測
では`BTC_TASK`/`hciT`は成功・`BTU_TASK`のみ失敗。`esp_shim.c`側のタスク
生成の全失敗経路（スタックサイズ拒否／スロット枯渇／`acre_tsk`失敗／
`mact_tsk`失敗、いずれも同期マーカ追加済み）はどれも発火せず、
`osi_thread_create()`自身の中（タスク生成より前のsem/calloc/queue確保の
いずれか）で止まっていると絞り込んだ。**「assert発火後もログが続く」旧
記述は誤りだった**——`dbg_mark()`（同期・direct UART）以外の`syslog()`は
logtask経由の非同期キューを通るため、`esp_bluedroid_init()`エントリ等
複数のログが**assert前に発生していたのにドレインが遅れて assert 後の
位置に見えていただけ**（実機で`__assert_func`に2秒のドレイン猶予
`ESP_SHIM_ASSERT_DRAIN_DELAY`を追加して再現・確認）。**有力仮説（未確認）**:
`esp_shim.cfg`の`AID_SEM(28)`（動的セマフォプール）がClassic BTでは
過去に別事象（`esp_spp_start_srv()`到達時点で32枠枯渇）が既知——
`osi_thread_create`内の`osi_sem_new()`（work_sem/stop_sem/start_sem）が
同種の理由で本地点でも失敗している可能性が高いが、**`esp_shim_sem_acre_fail`
カウンタの直読みによる実測確認は、Core BasicのUSBリンク不安定化
（`esptool flash_id`が`Manufacturer: ff`）で一時中断したが、
**ユーザーによる物理接続の再確認・再接続後に実機で確定した**:
`sem_acre_fail=1`・`sem_last_ercd=-34`（`E_NOID`＝ID番号不足）。
`AID_SEM(96)`（Classic限定・golden 5構成は無改変）を正式な修正として
確定し、診断ビルド・本番相当ビルド（`seam-lx6-btclassic-spp`）の両方で
実機再検証——**assertは一切発火せず**、`esp_bluedroid_init()`→
`esp_bluedroid_enable()`→`esp_spp_enhanced_init()`→`esp_spp_start_srv()`
まで成功し、`W3 (4) SERVER STARTED - discoverable/connectable, waiting
for RFCOMM connection`（W3④マイルストーン）に到達、heartbeatループも
安定動作を確認した。golden 5構成は`AID_SEM(96)`確定後も`rm -rf`からの
クリーン再ビルドで全数MATCH再確認済み。**同日中に対向デバイスからの
実RFCOMM接続確立・SPPデータ送受信も達成**——対向は作業用PC内蔵の
Bluetoothアダプタ（BlueZ）。`sdptool browse`でSDPレコード
（Service Name "FMP3-SPP"、RFCOMM Channel 1）を確認、
`bluetoothctl connect`はLinux側のSPPプロファイルハンドラ不足で失敗
（ESP32側の問題ではない）したため`rfcomm connect`（低レベルツール）で
接続——ESP32側ログで`spp_handle`が`0`→`385`（接続確立）、
`SPP_DATA_IND_EVT handle=385 len=10`→`echo esp_spp_write(len=10) -> 0`
（echo送受信）を確認した。**LM-D-4のW3主要マイルストーンを実機で
全達成**（コントローラ起動・Bluedroidホスト初期化・SDP advertising・
discoverable/connectable・RFCOMM接続確立・SPPデータ送受信）。
**さらに同日、残作業のうちPC対向で可能な分を実施（§8）**——(1)**SSP
ペアリング経路を達成**: `bluetoothctl pair`（NoInputNoOutput agent）で
`Pairing successful`/`Bonded: yes`、ESP32側で`GAP AUTH_CMPL stat=0`
（SSP認証成功）と`ENC_CHG`（リンク暗号化）を確認。中断時は`stat=9`が
返りnegative controlも成立。ただし**アプリの`CFM_REQ`ハンドラは依然
未実行**——ESP32側IOCAP=NONEのJust WorksではBluedroidが内部処理し
上位へ上げないため（数値比較を求められるのは対向PC側のみ）。
(2)**安定性**: アイドル150秒クラッシュ0・連続リセット5回クラッシュ0。
(3)**計測手法の重要な訂正**: 本機はpyserialの`open`がDTR/RTSを叩き
**UARTを覗くだけで再起動する**（`dtr=False`指定でも回避不可）。
このため「放置後にクラッシュしていた」と一度誤読した（実際は覗いた
瞬間のリセット直後の事象）。(4)**BTコントローラblobのassertを1回だけ
観測**（`ASSERT_PARAM(0xF2F2F2F2,0) @ arch_main.c:374`）——`r_assert`が
`ill`を実行するのは上流ESP-IDFの意図的実装（`bt.c:2103`）で**症状**、
真因はblob内部で追跡不能。クリーンな状態からは**再現せず**、引き金は
未特定（RFCOMM接続・切断を経た後のリセットが疑わしいが未検証）。
残作業: 実スマホでの確認・ボンディング済みリンク上のRFCOMMデータ往復
（`sudo`要）・blob assertの引き金特定・時間単位の長時間保持。詳細
`非公開作業記録/20260808-lm-d4-btclassic-cmake/hw-verify-README.md`（§7-§8）、
`非公開作業記録/20260808-lm-d4-btclassic-cmake/logs/coreBasic-diag5〜7-capture.txt`、
`coreBasic-diag-semcount-capture.txt`、`coreBasic-diag-sem96-capture.txt`、
`coreBasic-fix-prod-capture.txt`、`coreBasic-rfcomm-peer-capture.txt`、
`coreBasic-rfcomm-peer2-capture.txt`、
`coreBasic-rfcomm-data-echo-capture.txt`、
`coreBasic-idle-stability-150s.txt`、`coreBasic-ssp-pairing-capture.txt`、
`coreBasic-reset-repeat-summary.txt`。
**さらに同日（§9）**——(5)**ESP32リセット後に対向が接続できなくなる罠を
特定**: btclassicのNVSは揮発スタブ（`esp_shim_blobglue.c:256`、設計判断）
のため**リセットでESP32側リンク鍵だけが消え**、鍵を保持したままの対向が
認証失敗して`Can't connect RFCOMM socket: Permission denied`(EACCES)になる。
`Can't open RFCOMM device`（ファイル権限）とは層が違う点が手がかり。対処は
対向側での`bluetoothctl remove`。**運用上、ESP32をリセットするたびに対向で
ペアリング解除が必要**（ボンド永続化には実NVS導入が要る＝未実装）。
(6)**長いペイロードのバイト厳密往復を達成**: 16/64/256/512/900B すべて
byte-identical（計1,780B、`cong=0`）。**positive control付き**（1バイト違いを
検出できることを実演）で「全部一致」が比較器故障ではないことを担保
（`logs/spp_echo_test.py`）。(7)**切断挙動はクリーン**: `SPP_CLOSE_EVT`→
`spp_handle=0`へ復帰しクラッシュ0——**§8-4のblob assert引き金仮説
（RFCOMM接続・切断を経た状態）は否定された**。引き金は依然未特定で、
以後アイドル150秒・連続リセット5回・ペアリング2回・接続/往復/切断1巡の
いずれでも再現していない。**(8) 2026-08-08 同日中に実Android端末での
確認も達成**——実機書込み直後（ボンド無し・新規ペアリング）のCore Basicに
対し、Android端末（SPPターミナルアプリ）から接続。ESP32側ログで
`GAP AUTH_CMPL stat=0`（SSPペアリング成功）→`SPP_SRV_OPEN_EVT status=0`
（RFCOMM接続確立、`W3 (4) MILESTONE REACHED`）→2往復のデータ送受信
（`SPP_DATA_IND_EVT`→`echo esp_spp_write`成功、`W3 (4) MILESTONE REACHED -
bidirectional RFCOMM data confirmed`）→以後heartbeatで接続維持、を確認
（`非公開作業記録/20260808-lm-d4-btclassic-cmake/logs/
coreBasic-android-spp-capture.txt`）。**§9-4に残っていた「実スマホでの
確認」はこれで解消**。残作業: blob assert引き金特定（依然未再現）・
時間単位の長時間保持・ボンド永続化（実NVS、実装すれば§9-1の罠自体が
消える）。**2026-08-13追記**: 割込みハンドラを静的DEF_INHから動的ISR
(acre_isr)へ既定統一した新golden（`seam-lx6-btclassic-spp`
sha256=`087ae77368835f5631c5714e64418b6e119e03a9374e60f057f6e103a0351d97`）で
RFCOMM実データ転送（PC対向、AF_BLUETOOTHソケット直結・16〜900B・
positive control付き）を再実証し、非回帰を確認した
（`非公開作業記録/20260813-btclassic-rfcomm-dynisr/README.md`）。 | LX6実機（Core Basic、`xx:xx:xx:xx:5c:64`）— controller層〜RFCOMM接続・バイト厳密データ往復（最大900B）・SSPペアリング（認証+暗号化）・切断からの正常復帰・実Android端末での接続確立とデータ往復まで確認済み、動的ISR既定ビルドでも再実証済み。blob assert引き金特定とボンド永続化が次段 |
| **LM-N-5** | N | **新規**（2026-08-07）。**ISR からセマフォを取れない**——`esp/bt/hal/bt.c:979` の `semphr_take_from_isr_wrapper` → `esp/bt/stub/include/freertos/semphr.h:113` → `esp/shim/esp_shim_isr_ctx.c` の `esp_shim_sem_take_from_isr()` が `esp_shim_isr_ctx_forbidden()`（＝`sns_ctx() \|\| sns_loc()`）で **ISR からは必ず `ESP_SHIM_ISR_ECTX`** ⇒ **必ず `pdFALSE`** | **現行の非対称（呼び手は coex／NimBLE。BT blob ではない）。ただし 2026-08-07 の実機測定で Wi-Fi 単独ワークロードでは発生 0 件**（`seam-lx6-wifi`・起動→接続→DHCP→ping 50 回・約 60 秒。診断シンボルはリンク済み。`非公開作業記録/20260807-p10-realhw-wifi/RESULT.md`）。**2026-08-07 夜に合成構成 `A1_BLE_WIFI` を新設し、coex を有効化して BLE advertising＋Wi-Fi associate の同時稼働でも測ったが、やはり 0 件**（実機 5 通りすべて 0。`非公開作業記録/20260807-p14-ble-wifi-composite/`）。**それでも「弊害が無い」ことの証明ではない**——次に測るべきは Wi-Fi＋BLE 同時。2026-08-07 実測: 3 記号とも golden `seam-s3-ble` の ELF に実在（`nm`）、`osi_funcs` の `._semphr_take_from_isr` に登録済み（`bt.c:470`）。**ただし『登録済み＝blob から呼ばれる』は推論であり、実測は逆だった**（2026-08-07 夜に訂正）: BT コントローラ blob `libbtdm_app.a`(esp32s3) の逆アセンブル機械列挙で `_semphr_take_from_isr` は **0 件**（`非公開作業記録/20260803-t3-osi-ectx/blob-osi-usage.txt:62`。blob の sha256 は当時と同一）。⇒ **`bt.c` 経路は死んでいる。生きている呼び手は coex blob**（`libcoexist.a` の `coex_core_lock` が 1 箇所。S3・LX6 とも）**と NimBLE ホスト源**（`npl_os_freertos.c:693`）である。give 側は `esp_shim_isr_ctx_lock_forbidden()`（`sns_loc()` のみ）なので**ISR から通る**——**take だけが通らない**。queue 側が直った今、**対称性が崩れたまま残る唯一の口**。**2026-08-11 に既知の制限としてクローズ（`非公開作業記録/20260811-lmn5-close/`）**——**この非対称はシムの選択ではなく TOPPERS 仕様そのもの**である。`semaphore.c` の文脈検査を機械列挙すると、**取る側は全て非タスク文脈から呼べない**（`pol_sem`=`CHECK_TSKCTX_UNL`［NGKI1513/1514］、`wai_sem`/`twai_sem`=`CHECK_DISPATCH_MYSTATE`）のに対し、**渡す側の`sig_sem`だけが`CHECK_UNL_MYSTATE`［NGKI1501］で非タスク文脈を許す**。⇒ シムの述語を緩めても下位の`pol_sem`が`E_CTX`を返すので**結果は変わらず診断だけが消える（悪化する）**。`fmp3_core`は改変しない方針（`logtask.c`と同じ理由）なので**直す選択肢が存在しない**。実害も無い: 生きている2呼び手とも戻り値を失敗として正しく扱う（NimBLEは`BLE_NPL_TIMEOUT`に落とすだけ、coexは逆アセンブルで`1以外はすべて-1`＝取得失敗扱いを確認済み＝`非公開作業記録/20260804-coex-ectx/`）。実機発生も0件（Wi-Fi単独／BLE+Wi-Fi同時の5通り。台帳が「次に測るべき」としていたWi-Fi+BLE同時は**既に測ってある**）。診断は沈黙しない（カウンタは常に進み、最初の4回とその後1024回ごとに`syslog(LOG_ERROR)`）。**再開条件**: (a)`sem_take_from_isr from forbidden ctx`が実機ログに出たとき（特に**新しい呼び手が増えたとき**が危険）、(b)pin更新で`pol_sem`の文脈検査が変わったとき、(c)ISRからの取得が必要な新コンポーネントを載せるとき。**なお本日の作業中、私は`nm`で`libcoexist.a`に記号が0件なのを見て一度「coexも呼ばない」と読みかけたが誤り**——blobは`osi_funcs`表のオフセット経由で間接呼出しするので記号名は`.a`に現れない。**`nm`でシンボルが無いことを「呼ばれない」の根拠にしてはならない** | 両方 |
| **LM-C-5** | C | **新規**（2026-08-07）。**段Y（カメラ）は `INSUFFICIENT_POWER` で中断・M3 は棄却も昇格もされていない** | **未決**。`非公開作業記録/20260804-stageY-position-B/CLOSING.md` が自ら「**この文書を読まずに段Y を『済み』として扱わないこと**」（`:35`）と警告し、「M3 は棄却も昇格もされていない。**未決のまま残る**」（`:27`）と明記。2026-08-07 実測: `docs/status.md` からの参照は **0 件**、台帳 2 本は「段Y」に言及するが **`CLOSING.md` へのリンクは無い**（指すのは handoff-12 と main-review 3 本のみ＝作業記録側だけ）。**旧計画の阻害要因「主 DUT は個体 B でこの PC に居ない」は CLOSING が R-3 で撤回した前提**なので、`BL-F-1` の「機材無し」を鵜呑みにしないこと。**M3 棄却（2026-08-14 ユーザー決定に基づく。新ハブでの1回試行も失敗——失敗モード: `INSUFFICIENT_POWER`（判定2 `pc_synth=EXACT`・判定3 `pc_colorbar` で `\|S\|>=24` の測定 0/4。2026-08-04 の3ラウンド計31 bootと同一の失敗モード）。CoreS3個体A・`esp/boot/flash_and_capture_m5_cores3_usj.sh`・`A1_M5_CAM_REGDUMP=ON A1_M5_CAM_FRAMEDUMP=ON`。`fd_analyze.py`（無改変）の判定は依然 `INSUFFICIENT_POWER`＝技術的には未決のままだが、運用上「1回試してだめなら棄却」というユーザー判断でクローズする。詳細 `非公開作業記録/20260814-camera-m3-retry/README.md`）** | 機材（要確認） |

### この節を使うときの注意

- **「未再測」と書いた行を、状態が確認済みであるかのように読まないこと。**
  移設元（2026-08-05 作成）の記述をそのまま引き継いだだけである。
- **同一事象が 2 つの ID を持つ**ものがある（`BL-B-1`/`LM-N-3`、`BL-D-1`/`LM-N-2`、
  `BL-B-2`/`LM-N-4`、`BL-C-1`/`LM-W-6`、`BL-D-3`/`LM-C-2`、`BL-F-2`/`LM-N-1`、
  `BL-F-5`/`LM-D-3`、**`BL-F-1`/`LM-C-5`**）。移設元が別々の視点で立てた項目なので
  **統合せず両方残し、相互参照だけ張った**（片方だけ見て「無い」と読むのを防ぐ）。
  **2026-08-08 追記: `BL-F-1`/`LM-C-5` はこの一覧から漏れていた**（7 組しか挙げていなかった）。
  しかも `BL-F-1` の相互参照先が `LM-N-5`（無関係な別項目）と誤記されていたため、
  **どちらの経路からも相方へ辿り着けない状態だった**。両方直した。
  この一覧自体が「片方だけ見て無いと読む」のを防ぐ装置なので、
  **新しい重複組を作ったらここに足すこと**。
- **この節は公開される**（`docs/` は公開対象から除外していない）。
  既知バグ・未測定が外から見える。**ユーザーが帰結を確認したうえでの決定**であり、
  Q2＝案B（参考公開・穴を明記する）と整合する。

---

## このリポジトリで開発を続けるための要点（2026-07-20 現状）

- arch/target 実体は本リポジトリ（git）の `fmp3/arch/xtensa_gcc/`・`fmp3/target/…` にあり、
  FMP3 カーネル本体は submodule `fmp3/fmp3_core`。**symlink 連携（`setup_fmp3_links.sh`）は
  廃止・削除済み**（CMake がこれらのパスを直接参照する）。
- 実ファイル編集 → QEMU検証（`scripts/run_tests_cmake.sh`）→ 本リポジトリの git commit。
  ビルドは `cmake --preset <NAME> && cmake --build --preset <NAME>`
  （`seam-s3-smp`/`seam-s3-wifi`/`seam-s3-ble`/`seam-lx6-smp`/`seam-lx6-wifi`）。
  実機機能テストは `scripts/run_tests_seam_realhw_cmake_s3_4a58.sh`。
- 非自明な実装知見はClaude Codeのメモリ（`s3-cpuexc-dispatch`, `s3-interrupt-management`,
  `s3-data-init-rom-loads-vma`, `s3-qemu-test-runner`）にも記録済み。

---

## ESP32-C6（M5NanoC6・RISC-V 単一コア）移植（2026-09-15 追記）

本節は ESP32-C6 移植（`非公開作業記録/20260913-c6-stage0/` - `非公開作業記録/20260913-c6-stage5/`、
計画は `非公開作業記録/20260913-c6-fmp3-wifi-plan/PLAN.md`）の到達点を記す。上の各節は S3/LX6
（Xtensa）の記録であり、C6（RISC-V RV32IMAC・単一コア）はここに分けて書く。

### 到達点（実機実測）

- **hello**: seam（実 ESP-IDF v5.5.4 2nd-stage bootloader -> FMP3 自前エントリ直行）で
  banner + 周期 tick 出力（`seam-c6-min` preset、`fmp3/target/m5nanoc6_gcc/app/fmp_app`）。
  真cold（電源断 -> 投入）5/5（3+2）で起動を確認済み（段2）。
- **機能テスト**: 対象一覧は `bash scripts/test_list.sh | wc -l`（件数は都度この式で
  数え直すこと。文書に固定値を書かない）が正本。分類は PASS/DONE/SKIP/FAIL/BUILD_FAIL
  の 5 クラス（`非公開作業記録/20260913-c6-stage3/README.md` 7-1 節が基準、
  `非公開作業記録/20260913-c6-stage5/README.md` 2-4 節で実機再実行し**個別テスト単位で差分
  0 件**を確認）。BUILD_FAIL の大半は `CLS_PRC2`/`CLS_ALL_PRC2`/`PRC2` 未宣言（単一コア
  ゆえ 2 コア前提のテストがビルドできない、想定内）。
- **Wi-Fi STA -> DHCP -> ping**: 実 AP で真cold 3/3 達成（段4 Task 6）。scan（W1）も
  実機確認済み（段4 Task 5）。段5 では `seam-c6-wifi` preset（ダミー creds）で
  warm・真cold とも `wifi_sta: DISCONNECTED reason=201` -> `接続失敗（タイムアウト）`
  （＝ダミー SSID で正しく動いている証跡、`NO_AP_FOUND` 相当）を確認、
  `## Unexpected`/`mcause=` は 0 件（`非公開作業記録/20260913-c6-stage5/README.md` 2-5 節）。

### 実測の要点

- **CPU クロック**: `seam-c6-min`（Wi-Fi 無し）は **80 MHz**（段2/3 の実測条件をそのまま
  凍結）、`seam-c6-wifi` は **160 MHz**（段4 の既定＝ESP-IDF の既定）。どちらも
  preset の `A1_C6_CPU_FREQ_MHZ` で明示（`CMakePresets.json`）。80 MHz でも scan は
  通る（10 AP、段4 Task 5 flash6）。接続は 160 MHz でのみ実測（段4 Task 6・fix wave 2、
  実 AP への CONNECTED/GOT IP/ping はすべて 160 MHz。flash6 はダミー creds での
  scan-only 実測で、`reason=201` の再試行止まり）。
- **HRT（systimer）**: 16 MHz 較正。`fmp3/arch/riscv_gcc/esp32c6/esp32c6.h` コメント記載の
  16.024 ticks/us・16 との差 0.15% 以内は**asp3 実測を継承**したもので
  FMP3 側で独立に再測定してはいない（同ファイルは asp3_core からの vendored 出典。
  出典記録は `fmp3/arch/riscv_gcc/esp32c6/IMPORT_PROVENANCE.md`）。**FMP3 側は tick 間隔 +0.006%
  （段4 1-3 節、80MHz実測 +0.0057%・160MHz実測 +0.0034%、いずれも +/-1% 基準内）で
  整合**することを確認済み。HRTCNT（us）はカウント値の 1/16。
- **コンソール**: USB Serial/JTAG（M5NanoC6 は UART ブリッジを持たないため。段2-段4）。
- **像サイズ vs factory 1 MiB パーティション**（2026-09-15 実測、`cmake --build --preset` の
  `[c6-seam-image]` ログ）: `seam-c6-min` は 83184/1048576 バイト（空き 965392）、
  `seam-c6-wifi` は 653856/1048576 バイト（空き 394720）。

### 既知事項

- **USJ（USB Serial/JTAG）ドライバの修正は 3 件**、いずれも C6 固有の現行バグとして
  発見・修正済み:
  1. 段2: バスリセット後の出力停止欠陥（USB3 インスタンスの電源断で VBUS が実際に
     切れることを発見する過程で判明。2 段階で修正、修正後 真cold 5/5）
     （`非公開作業記録/20260913-c6-stage2/README.md` 7 節）。
  2. 段3: 1 文字落ち（IN_EMPTY writable-guard 欠落。`isr_sndfail` カウンタで ISR 競合を
     確証し `esp32c6_usbjtag_hal.c` を修正、positive control・非回帰とも成立）
     （`非公開作業記録/20260913-c6-stage3/README.md` 1 節・4 節）。
  3. 段4: 真cold で ROM/bootloader が host 不在のまま WR_DONE したパケットが残り、
     以後の出力が host に届かない欠陥（8 回無音を確認 -> ドライバに IN トークン監視を
     追加）（`非公開作業記録/20260913-c6-stage4/README.md` 4-4 節）。
- **APM（Access Permission Management）解除の置き場所は未整理のまま残っている**:
  現状は Wi-Fi adapter 側（`A1_C6_WIFI` 構成にしか届かない）。IDF の意味では
  system 起動時の処理なので、**BLE 等で modem を使う構成を足す前に seam/target 側へ
  寄せる必要がある**（段4 完了節「残っている課題」1）。
- **`.iram1` 相当のコード（Wi-Fi blob の IRAM 関数群）は ELF `.data` の中にそのまま
  RAM 常駐**させている（別出力セクションを作らず、esptool の RAM セグメントへ
  そのまま詰める方式）。方式自体は段4 Task 3 AC-3d で確認（当時の RAM 合計
  290,216 < 452,112）。**最終値**（段4 Task 6 6-4 節、`.data` 63,176 + `.bss` 239,680）は
  **RAM 合計 302,856 < 452,112 B（`LENGTH`）、余裕 149,256 B**（Task 3 からの +12,640 は
  Task 4 の `syslog_buffer` 256 本化・C6 `esp_log` 静的リング分）。
- **golden（app_xip.bin の sha256）は toolchain の設置場所の綴りに依存したまま残る**:
  ソースツリーの綴り非依存化は段5 Task 1 で解消した（`-fdebug-prefix-map` 2 本、
  `非公開作業記録/20260913-c6-stage5/README.md` 1-2 節から 1-4 節）が、ELF の DWARF
  （`.debug_line_str`）に riscv32-esp-elf toolchain の設置場所
  （`$HOME/.espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/.../include/{machine,sys}`
  等）が残ることは**未対処**（`CMakePresets.json` の `seam-c6-min`/`seam-c6-wifi`
  description に明記。S3/LX6 の `.a` 絶対パス依存と同種の既知事項として記録するのみ）。
- toolchain は riscv32-esp-elf **esp-14.2.0_20260121**（ESP32-P4 の esp-14.2.0_20241119
  とは別版。`cmake/toolchain-riscv-esp32c6.cmake` が fail-closed で固定）。
- **未着手・既知事項の正本一覧**は `非公開作業記録/20260913-c6-stage4/README.md`「段4 完了」の
  「残っている課題」10 件（本節はその一部を要約・再掲したもの、全件はそちらを見ること）。
  うち項目 3（160/80 MHz どちらを既定にするか）は段5 判断 G2（`seam-c6-min`=80 MHz・
  `seam-c6-wifi`=160 MHz）で決着、項目 10（採取ログの LAN 私用 IPv4 残存）は段5 で
  「受け入れる」で決着（`非公開作業記録/20260913-c6-stage5/README.md`「5. 段5 完了」）。

### 未着手

- **BLE**（C6 の Wi-Fi 疎通確認までで段4/段5 は止まっている。intmtx の帳簿
  （`esp/shim/esp_shim_intr_intmtx.c`）がスロットごとに最後の source しか記録せず
  `esp_intr_free` で stale が残る問題も BLE 前提として未対応のまま、
  段4 完了節「残っている課題」6）。
- **ESP32-C3 / ESP32-C5**（`非公開作業記録/20260913-c6-fmp3-wifi-plan/PLAN.md` の射程は
  「C6 のみ・Wi-Fi まで」で、C3/C5 は明示的に射程外）。**C5 は 2026-09-16 に別計画
  （計画 3、`非公開作業記録/20260915-c5-plan/`）で Wi-Fi まで到達した**（下の「ESP32-C5」節）。
  C3 は引き続き未着手。
- **arduino_esp32（toppers/arduino_esp32）への取り込み**（PLAN.md が挙げる上位目的だが、
  本計画（本リポジトリ側の C6 移植）の範囲には含まれない）。
- 長時間保持・スループット・light-sleep・BLE 共存（段4 完了節「残っている課題」5）。

### 各段への参照

- `非公開作業記録/20260913-c6-stage0/`: 作業ツリー確定・submodule/toolchain 検査・golden 基準記録。
- `非公開作業記録/20260913-c6-stage1/`: 受け皿の骨格（arch/target 層、実行なし）。
- `非公開作業記録/20260913-c6-stage2/`: seam hello（hard_reset・真cold）、USJ 出力停止欠陥の発見・修正。
- `非公開作業記録/20260913-c6-stage3/`: USJ 1 文字落ちの計測・修正・対照、機能テスト。
- `非公開作業記録/20260913-c6-stage4/`: Wi-Fi（CPU 160MHz 昇圧・依存ライブラリ・リンク・初期化・scan・STA/DHCP/ping）。
- `非公開作業記録/20260913-c6-stage5/`: preset（`seam-c6-min`/`seam-c6-wifi`）・golden・matrix 全走・文書反映。
- `非公開作業記録/20260915-c6-arduino-plan/`: **arduino_esp32（toppers/arduino_esp32）への取り込み**（上記
  「範囲外」の項目は別計画として実施済み）。段0-5（X-check・minimal stage・M5NanoC6 Blink 実機・
  wifi-connect stage・WiFiScan/WiFiConnect 実機・4 板 verify/CI/文書）と段6（`pinMode` 系 GPIO API、
  `attachInterrupt` の自己駆動実機試験 5/5/10/0、RGB LED の RMT 駆動（色の目視は未確認）、採取台本の
  JTAG 生存確認（正対照 alive、無音 cold の本番経路は未発火）、`.journal.txt` の真cold 実証、
  `TOPPERS_C6_NET_DIAG=ON` の実機 warm）まで完了。arduino_esp32 main は `90872e9`（2026-09-15。Codex/Fable レビュー 5 件是正（ESP32 RTC パッド pull 等）、GpioInterrupt を 4 板すべて実機確認（StickS3 G9 含む）、ESP32 m5-unified の _exit スタブ修正、段6 後に RGB 目視、Xtensa wifi-connect の attachInterrupt リンク修正、Xtensa 3 板への pinMode 群追加（GpioInterrupt 実機 3 板）を追加）。
  各段の AC・ログ・報告は `stage0/`..`stage6/`。公開・tag・版上げはユーザー判断で未実施。

## ESP32-C5（M5Stamp-C5・RISC-V 単一コア + LP core、CLIC）移植（2026-09-16 追記）

本節は ESP32-C5 移植（計画 3、`非公開作業記録/20260915-c5-plan/PLAN.md`、段0 から段5 =
`非公開作業記録/20260915-c5-plan/stage0/` から `stage5/`）の到達点を記す。型は上の C6 節。C5 は
C6 と同じ RV32IMAC 単一コアだが割込みコントローラが **CLIC**（C6 は intmtx + INTPRI）で、
chip 層は **P4 の CLIC 層を単一コア化し、C6 の USB Serial/JTAG・systimer・target 層を写した**
（PLAN.md D3。asp3_esp_idf の C5 層は「値と罠の正本」として読み、実装は持ち込んでいない）。

### 到達点（実機実測。DUT は M5Stamp-C5 1 枚、BASE MAC `xx:xx:xx:xx:ed:20`、rev v1.0、XTAL 48 MHz）

- **hello**（段2）: seam（実 ESP-IDF v5.5.4 2nd-stage bootloader **@0x2000** -> FMP3 自前エントリ直行）で
  バナー + 500 ms tick。hard_reset 8/8、**真cold（`uhubctl -l 2-3.3 -p 4` で電源断 -> 投入）6/6**、
  USJ 3 修正を外した負対照は真cold で 30 s 無音（C6 段2 の欠陥が C5 でも再現し、修正が効く）。
  PCR の読み戻しで bootloader が渡す CPU クロックは 80 MHz（PLL_F240M/3）。
- **機能テスト**（段3、80 MHz）: `bash scripts/test_list.sh` の全件を `scripts/run_tests_c5_seam_realhw.sh`
  で一括実行し、**分類は C6 段3 の表と個別テスト単位で完全一致**（PASS 41 / DONE 1 / SKIP 1 /
  FAIL 2 / BUILD_FAIL 16。件数は都度 `bash scripts/test_list.sh | wc -l` で数え直すこと）。FAIL 2
  （`test_dcre1`/`test_dcre2`、REPEAT=3 で決定的）と BUILD_FAIL 16 は全部「PRC 数依存（構造）」で、
  **C5 のチップ/target 層の実欠陥は 0 件**。`test_ipmmask` PASS = **CLIC の閾値は CSR `mintthresh`
  （0x347）が効き、メモリマップド `CLIC_INT_THRESH_REG` は効かない**（既定 CSR。
  `-DA1_C5_CLIC_THRESH_MMIO=ON` は「起動は壊さないが閾値として効かない」経路の記録用）。
  INTNO1（線 18）の software raise（P4 方式）は C5 の CLIC で効く（`test_int1`/`test_ipmmask`）。
- **Wi-Fi**（段4、240 MHz）: W1 scan **24 AP（2.4 GHz 17 + 5 GHz 7、ch 36/44/48/52/116）** 9.66 s。
  W2（`-DA1_LIVE_CREDS=ON` の像）**warm 4/4 + 真cold 3/3 とも CONNECTED -> DHCP bound -> GOT IP ->
  ping OK**（`reason=` 0 件、`## Unexpected` 0）。関連付けは **2.4 GHz ch 10**（AP 側の選択。5 GHz での
  接続は言わない = PLAN.md D8）。CONNECTED 12.1 s（W1 scan 込み）、GOT IP 20.4-21.9 s（DHCP 再試行
  1 回の 2 本は 31.1-31.3 s）。段5 では `seam-c5-wifi` preset（ダミー creds）で `DISCONNECTED reason=201`
  x2 -> `接続失敗（タイムアウト）` -> `[C5-W2] connect-timeout`、`<IPv4>`/`## Unexpected`/`mcause=` 0 件
  （`非公開作業記録/20260915-c5-plan/stage5/README.md` 2-2 節）。

### 実測の要点

- **CPU クロック**: `seam-c5-min`（Wi-Fi 無し）は **80 MHz**（bootloader のまま。段2/3 の条件を凍結）、
  `seam-c5-wifi` は **240 MHz**（seam の entry `seam_c5_entry_boost` -> `seam_c5_clk_set()` が PCR
  `CPU_DIV_NUM` 2->0 + `bus_clk_update` の 1 パルスだけを書く。**ソース切替はしない**
  = rev v1.0 の ICG erratum IDF-11064 回避、PLAN.md D5）。どちらも preset の `A1_C5_CPU_FREQ_MHZ` で
  明示（cmake 側の既定は `auto` = wifi なら 240、それ以外 80）。80 MHz の像は 240 用のコードを
  1 バイトも含まない（段4 AC-1a/1e）。
- **`SIL_DLY_TIM1/2`**: 80 MHz で **40/32**（段3。C5 の `sil_dly_nse` は C6 の線形 25 ns/loop ではなく
  「2 ループごと 75 ns の階段」で、C6 転記値 60/24 はマージン 2-3 ns しか無かった。17/17 OK、倍の
  positive control で NG 14）、240 MHz で **13/10**（段4 Task 1。asp3 机上値 17/17 は NG 13。
  OVER=26/20 で NG 15）。
- **HRT（systimer）**: 16 MHz（XTAL 48 / 3）。tick 間隔は板側 delta 500.026-500.045 ms（= 500,026-500,045 us）。
- **RAM**: seam で静的に使えるのは bootloader の `iram_loader_seg` 手前まで = **320,928 B**（`0x4084E5A0`、
  C6 の 452,112 B の 71%）。Wi-Fi 像の最終値（段4 Task 6）`.data` 43,544 + `.bss` 245,312 =
  **288,856 / 320,928（余裕 32,072 B）**、shim ヒープ peak 72,512-74,384 / 98,304。IRAM 群
  （Wi-Fi blob の IRAM 関数 34.9 KB）は C6 と同じく ELF `.data` 内に RAM 常駐。D10 の退避
  （IRAM 群を FLASH へ）は不要だった。
- **APM/TEE**（段4 Task 5）: C5 は controller が 4 つ（HP_APM / LP_APM0 / LP_APM / **CPU_APM**）+ TEE 昇格。
  既定 `A1_C5_APM_UNBLOCK=ON` は IDF アプリ起動と同じ「4 controller の FUNC_CTRL=0 + 全 32 master の
  TEE 昇格」の両方。1 軸対照（真cold）で **「FUNC_CTRL x4」単独でも「TEE」単独でも scan は通り、
  両方外すと 0 AP + `HP_APM M1 MODEM/REE2` ラッチ**。CPU_APM 単独の要否は未分離。
- **像サイズ vs factory 1 MiB パーティション**（`[c5-seam-image]` C-8）: `seam-c5-min` 83,232 / 1,048,576 B、
  `seam-c5-wifi` 609,568 / 1,048,576 B。
- **コンソール**: USB Serial/JTAG（GPIO 13/14。板の USB は 1 本）。C6 の hal 版ドライバ（3 修正込み）を写した。
  段3 の hard_reset 4 回で 1 文字落ち drops=0。asp3 が C5 で記録した「CDC open で `rst:0x15` コアリセット」
  「download latch」のうち、download latch は段2 の 8 回 + 真cold 6 回で 0 回。`rst:0x15` は esptool/monitor が
  意図してかける USB-JTAG リセットの理由コードとして毎回 1 行出るため、asp3 の「CDC open だけで起きる」型は
  本台本の運用では区別できず**未確認**（段2 README 参照）。

### 既知事項

- **flash 0x0 の Direct Boot magic**（段0 で発見）: 本 DUT は asp3_esp_idf の 2026-08-21 ブリングアップで
  Direct Boot 像を 0x0 に焼かれており、ROM は 0x0 の magic `0xaedb041d` x2 を見ると Direct Boot を選ぶ
  ので **0x0-0x1FFF を消さない限り 0x2000 の bootloader は起動しない**。`flash_and_capture_c5_usj.sh` は
  毎回 `erase-region 0x0 0x2000` を行い読み戻して全 0xFF を確かめる（`DIRECTBOOT_ERASE=0` で省ける）。
  工場イメージ（4 MB、`build/c5-backup/`、gitignore 配下）からの復元手順は
  `非公開作業記録/20260915-c5-plan/stage2/README.md` 4 節。同じ板を asp3 側で使う予定があるなら注意。
- **DHCP 再試行 2/7**（段4 Task 6）: 7 本中 2 本（warm 1 + 真cold 1）で 1 回目の DHCP が 10 s で取れず
  `wifi_sta: DHCP再試行 #1（link down/up）`（S3 由来の既存機構）を経て 31 s で GOT IP。C6 段4 の 5 本では
  0 回。原因は未分解（推測: 起動直後のトラフィックで OFFER/ACK が落ちる間欠タイムアウト）。
- **golden は DWARF（行番号）に敏感**（P4/C6 と同じ）: esptool elf2image が ELF 全体の sha256 を app_desc の
  `app_elf_sha256` に入れるので、共通ファイルへコメント 1 行を挿入しただけで C6/P4/C5 の golden が動く
  （段4 dispatch A で実測: `esp_wifi_adapter.c` に空行 1 本で `seam-c6-wifi` DIFF、EOF 追記と空行の
  `#include` 置換なら MATCH）。段4 はそのため共通 shim への C5 分岐を「同行数編集 + `.inc` include +
  末尾追記」の 3 形に限った（`esp/shim/esp_wifi_adapter_c5.inc`、`esp_shim_blobglue_c5.inc`、
  `esp/app/wifi_sta_c5.inc`）。**提案（未実施、ユーザー判断）**: arduino_esp32 の driver 4 と同じく
  **strip-debug した ELF を elf2image に渡す**と行番号非依存になり、この技巧は不要になる。採るなら
  C6/P4/C5 の golden を一斉に採り直す（ロード内容は 0 バイト差であることを strip-debug 比較で示せる）。
  段5 では採らず、ソースツリー / ビルド dir の綴り非依存（`-fdebug-prefix-map` 2 本、positive control で
  65 B の窓だけ動く）までを実測した（`非公開作業記録/20260915-c5-plan/stage5/README.md` 1 節）。
- **`seam-c5-wifi` の golden の `esp/lib/*_esp32c5_espidf/*.a` への依存**（S3/LX6 と同じ性質として記録。絶対パスが `.a` に焼かれているかは C5 では**未測定**: 段5 最終レビューの `strings` では 4 本の `.a` と wifi ELF に `~` は 0 件 = 少なくとも現状の `.a` はパス非依存の可能性がある。`.a` を別の場所で作り直したときに golden が動くかは要実測）
  （S3/LX6/C6 の wifi と同じ性質。`.a` を別の場所で作り直すと golden は動く。記録のみ = 段5 判断 G3）。
  toolchain の設置場所の綴りが DWARF に残る点も C6 と同じ（未対処）。
- **APM 解除の置き場所**は C6 と同じく Wi-Fi adapter 側（`A1_C5_WIFI` 構成にしか届かない）。BLE 等で
  modem を使う構成を足す前に seam/target 側へ寄せる必要がある（C6 節の同項目と同じ）。
- 段3 で C6 版 `usj_probe` の 6 引数 `syslog` が 6 番目を `%u` のまま出す欠陥を発見（`TNUM_LOGPAR=6` のうち
  引数は 5 個まで）。C5 版は直したが C6 側は不変ディレクトリなので記録のみ
  （`非公開作業記録/20260915-c5-plan/stage3/README.md` 1-2 節）。
- eco3 ROM ld は使わない（rev v1.0 = 100 < 102、asp3 実施08 の store fault。PLAN.md D14）。
- toolchain は C6 と同じ riscv32-esp-elf **esp-14.2.0_20260121**（`cmake/toolchain-riscv-esp32c5.cmake` が
  fail-closed で固定）。

### 未着手

- **BLE**（射程外。PLAN.md D8）。
- **5 GHz での関連付け**（scan では見えるが AP 側が 2.4 GHz を選んだ。言わない）。長時間保持・スループット・
  省電力・BLE 共存・rev >= 1.02 の板。
- **arduino_esp32（toppers/arduino_esp32）への取り込み = 計画 4**（`非公開作業記録/20260915-c5-plan/PLAN.md` 2 節。
  `ports/m5stack_riscv/runtime` が C6 決め打ちなので表に行を足すだけでは済まない、INVESTIGATION.md E 節）。
- **ESP32-C3**（2026-09-23 に着手可否だけ調べて**保留**。測った前提は次のとおり）。
  - 実機はこの機械に在る（`xx:xx:xx:xx:c2:60`、rev v0.3、内蔵 4MB。ローカルの機材台帳に記録）。
  - M5Stack core 3.3.9 に板（`m5stack_stamp_c3` = M5StampC3）と SDK（`esp32c3-libs`）が同梱。
    ツールチェーンは C6/C5 と同じ `riscv32-esp-elf`。
  - **arch は流用できない部分がある**——C6/C5/P4 は CLIC 前提だが **C3 に CLIC は無い**
    （旧来の INTC + 割込みマトリクス）。ここが見積もりの最大の不確実性で、
    C5 のときの `INVESTIGATION.md` 相当を先に 1 段置くのが妥当。
  - 利点: **Espressif QEMU の RISC-V 側は esp32c3 のみ対応**なので、
    機能テスト一式を実機なしで回せる唯一の RISC-V チップになる。
- 段3 の機能テスト一式の段5 での再実行（段4 7-2 節が段5 へ回した項目。段5 は matrix と実機 2 回に限った。
  min 像が段3 とバイト同一であることが fmp_app 経路についての代替根拠）。

### 各段への参照

- `非公開作業記録/20260915-c5-plan/INVESTIGATION.md`: 読取りのみの事前調査（C6 の型との差、5 つのリスク）。
- `非公開作業記録/20260915-c5-plan/PLAN.md`: 仮決定 D1-D14、計画 3（dev、段0-5）/ 計画 4（arduino）。
- `非公開作業記録/20260915-c5-plan/stage0/`: 作業ツリー確定・golden 基準・toolchain・DUT 同定・工場イメージ退避、
  Direct Boot magic の発見。
- `非公開作業記録/20260915-c5-plan/stage1/`: `fmp3/arch/riscv_gcc/esp32c5/`、`fmp3/target/m5stampc5_gcc/`、
  `cmake/a1_c5_stage1.cmake`（実行なし）。
- `非公開作業記録/20260915-c5-plan/stage2/`: seam hello（bootloader @0x2000、hard_reset 8/8・真cold 6/6）、
  閾値 CSR/MMIO の 1 軸実験、USJ 3 修正の対照。
- `非公開作業記録/20260915-c5-plan/stage3/`: 機能テスト一式、閾値 CSR 確定、`SIL_DLY_TIM` 較正（40/32）。
- `非公開作業記録/20260915-c5-plan/stage4/`: 240 MHz、依存ライブラリ、`esp/config/esp32c5`、shim の C5 分岐、
  APM 対照、W1/W2（真cold 3/3）、RAM 実測。
- `非公開作業記録/20260915-c5-plan/stage5/`: preset（`seam-c5-min`/`seam-c5-wifi`）・golden・matrix 全走・文書。

## ESP32-C3（M5Stamp-C3・RISC-V 単一コア、**A 拡張なし**）移植（2026-09-23 追記）

本節は ESP32-C3 移植（`非公開作業記録/20260923-c3-plan/`、段0 から段5）の到達点を記す。
型は上の C6/C5 節。**C3 は「新規チップの移植」ではなく「ASP3 の C3 層を FMP3 へ移す」
作業**だった（asp3_core に chip 層 22 本、asp3_esp_idf に target 層 26 本が既にあった）。

### C3 が他の RISC-V 3 チップ（C6/C5/P4）と違う 4 点

1. **ISA が RV32IMC＝A 拡張が無い**（他は RV32IMAC）。FMP3 共通部のロックは
   `amoswap`/`lr-sc` を要求するので、`fmp3_core` の
   `arch/riscv_gcc/common/{riscv_insn.h,core_sil.h}` に非アトミック経路
   （`#if !defined(__riscv_atomic)`、mstatus.MIE を落とした read-modify-write）を足した。
   単一コアでのみ正しいので `TNUM_PRCID >= 2` は `#error`。DIVERGENCE_MAP.md に申告済み。
2. **mie/mip CSR を実装しておらず、触ると不正命令例外**になる（実機実測:
   `PC=0x42000104` の `csrwi mie,0` で `MCAUSE=2`）。出典 asp3 の共通 `start.S` は
   `#ifndef TOPPERS_OMIT_MIE_INIT` で囲っていたが、複製元にした `fmp3_core` の
   共通 `start.S` にはそのガードが無い（C6/C5/P4 は mie/mip を持つ）。
3. **IROM 0x42000000 と DROM 0x3C000000 が別空間**（C6/C5 は同一窓、P4 も同一）。
   seam の ld は MEMORY を 2 本に割り、`.flash_rodata_dummy` で DROM 側に `.text` の
   分を空読みさせる（esp-idf `sections.ld.in` と同じ形）。
4. bootloader の `unpack_load_app` は `SOC_MMU_DI_VADDR_SHARED` で 2 実装に分かれ、
   **C3 は `assert(rom_index==2)` を持たない方**を通る。正しい条件は「DROM 窓・IROM 窓
   ちょうど 1 本ずつ」。bootloader ビルダが報告する assert 文字列の **ABSENT は C3 では正常**。

bootloader offset は **0x0**（C6 と同じ。C5/P4 の 0x2000 とは違う）。
esptool は **`--no-stub` 必須**（この個体では stub が Guru Meditation で落ちる）。

### 到達点（実機実測。DUT は M5Stamp-C3 1 枚、MAC `xx:xx:xx:xx:c2:60`、rev v0.3、内蔵 4MB XMC）

- **Direct Boot**（段3）: ROM がフラッシュ先頭のマジックを見て直接起動する経路で
  banner -> 500 ms tick。40 秒で 81 tick 連続、誤差 0.006%、Guru/panic 0 件。
  seam より先にこちらを通したのは、「FMP3 が C3 実機で動くか」と「新造した seam 配線が
  正しいか」を同時に変えないため（C3 の seam は asp3 にも無かった）。
- **seam**（段3b）: 実 ESP-IDF v5.5.4 の 2nd-stage bootloader **@0x0** が factory(0x10000)
  から FMP3 の esp_image を起動。30 秒で 60 tick 連続、誤差 0.003%。
  entry スタブの 1 バイト（`S`）が bootloader の最終ログと FMP3 banner の間に出ることで
  「bootloader が飛んだ」ことを直接示す。
- **機能テスト**（段4）: `bash scripts/test_list.sh` の全件を
  `scripts/run_tests_c3_realhw.sh` で一括実行。**分類は C6/C5 の表と個別テスト単位で一致**
  （PASS 41 / DONE 1 / SKIP 1 / FAIL 2 / 2 コア前提でビルド不可 16）。FAIL 2
  （`test_dcre1`/`test_dcre2`）は本文が `mact_tsk(.,2)`/`msta_cyc(.,2)` と PRC2 を名指しし、
  `TMAX_PRCID=TNUM_PRCID=1` では必ず `E_ID` になるもの＝**チップ非依存**。
  ⇒ **C3 のチップ/target 層の実欠陥は 0 件。**
- **QEMU**（段4）: **C3 は Espressif QEMU が対応する唯一の RISC-V チップ**
  （`idf_tools.py install qemu-riscv32` -> `esp32c3` マシン）。渡すのは seam ではなく
  Direct Boot 像。ただし **FROM_CPU ソフトウェア割込みが配送されない穴**があり、
  `ras_int()` を使う 4 本（`test_int1`/`int2`/`tmevt1`/`ipmmask`）は QEMU だけで落ちる
  （実機は 4/4 PASS）。**QEMU と実機が割れたら実機が正。**
  ⇒ 計画の見込み「機能テスト一式を実機なしで回せる」は 42 本中 38 本まで。
- **preset・golden**（段5）: `seam-c3-min`（`fmp_app`、Wi-Fi 無し、依存ライブラリ不要）。
  golden は再現性を先に実測してから記録した（クリーン再ビルド一致・ビルド dir の綴り
  非依存・畳みを切ると動く positive control つき）。

### 実機テストの回転（段4 で 40 倍にした）

当初は Direct Boot の 4MB 全面（0xff 埋め）を焼いていて **1 本 2 分・61 本で 2 時間**
かかった。`--pad-to` を付けない像（`fmp_flash_min.bin` = 18,448 バイト）を別に出して
そちらを焼くようにして **1 本 3 秒**。末尾 0xff を機械的に削る手は取っていない
（実データの末尾がたまたま 0xff だと消えるため、区間は objcopy に決めさせる）。

### 未了・持ち越し

- **Wi-Fi は別計画**（`INVESTIGATION.md` §5）。blob・supplicant・lwIP の供給が要る。
- **arduino パッケージ統合**（段5 の後半）。C6/C5 と同じく dev 側とは別の作業。
- `app/usj_probe` は**意図的にビルドできない**（前提の計器 `esp32c3_usj_cnt[]` が
  C3 の HAL に無い）。C6 段3 の計器を移すときに HAL・option・アプリの 3 点セットで揃えること。
- 段1 の `esp32c3.ld`（Direct Boot 用）の RAM は 320k で、seam の上限
  0x3FCCE710 をわずかに超えている。Direct Boot には 2 段目が居ないので問題にならないが、
  この ld を seam 用途へ流用しないこと。

### 記録の在処

- `非公開作業記録/20260923-c3-plan/INVESTIGATION.md`: 着手前の調査（移植差の実測）。
- `非公開作業記録/20260923-c3-plan/stage0/` 〜 `stage2/`: DUT 同定・工場イメージ退避、chip 層、target 層。
- `非公開作業記録/20260923-c3-plan/stage3/`: 実機 minimal 起動（Direct Boot）。mie/mip と
  Direct Boot ヘッダの 2 欠陥。
- `非公開作業記録/20260923-c3-plan/stage3b/`: seam。IROM/DROM 分離・bootloader の別実装・
  診断が黙って無効化されていた件。
- `非公開作業記録/20260923-c3-plan/stage4/`: 機能テスト一式（QEMU と実機）と QEMU の穴。
- `非公開作業記録/20260923-c3-plan/stage5/`: preset・golden・再現性の実測。

## sample1 の展示デモ（Tab5・Cardputer ADV、2026-11-16〜17 追記）

PC をつながずに来場者が触れる sample1 のデモを 2 本作った。共通部は `esp/console/`
（シリアルポート 2 を液晶とキーボードにつなぐ仮想 SIO・振り分け層・端末モデル）。
いずれも `Q`/`Z` でカーネルが終了したり表示タスクが止まったりしたら、RTC/LP の WDT で自動再起動する。

- **Tab5（ESP32-P4）**: preset `seam-p4-tab5-demo`（1 コア）／`seam-p4-tab5-demo-smp`（2 コア）。
  縦置き 720x1280、上部 800px に端末（44x24）、下部 480px にタッチ QWERTY。
  記録 `非公開作業記録/20261116-tab5-sample1-demo/`。
- **Cardputer ADV（ESP32-S3）**: preset `seam-s3-cardputer-demo`（2 コア）。全面 240x135 の端末（40x10）、
  物理キーボード（TCA8418、キー表は実機で採取）。m5 シムに SPI3 対応（`M5_SPI3`）、S3 の USJ に
  ホスト不在のラッチ（`TOPPERS_S3_USJ_HOST_LATCH`）を opt-in で追加（既存構成の golden は不変）。
  bootloader は `FLASH_SIZE=8MB bash esp/boot/build_seam_s3_bootloader_esp32s3.sh`。
  記録 `非公開作業記録/20261117-cardputer-sample1-demo/`。
- 実機の罠: ESP32-S3/P4 の USB-Serial/JTAG は、Linux でポートを開くだけでチップがリセットされる
  （RTS/DTR）。pyserial で `dtr=False; rts=False` を先に設定しないと、リセット状態のまま保持されて
  「出力 0 バイト・画面が黒い」に見える。USB ハブ 1-1.3 では両機とも enumerate に失敗した（PC 直結で安定）。

