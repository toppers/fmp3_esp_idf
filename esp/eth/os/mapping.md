# esp_eth × FMP3 OS 依存の対応表・設計判断（実機レス・link 実測ベース）

日付: 2026-07-13。`docs/unit_poe_p4_ethernet_plan.md` §4 の続き。実際に
`~/TOPPERS/fmp3_3.4/target/m5stamp_esp32p4_gcc/tools/fmp_loader`（Ethernet/Wi-Fi
無しのプレーンな FMP3 ローダ殻）を `idf.py build` し、生成された `.map`/`.elf` を
`objdump`/`grep` で実測して確定した内容。**推測ではなく実測**である点が
`unit_poe_p4_ethernet_plan.md` §4 執筆時点からの最大の進展。

## 0. 背景（前提の再確認）

`docs/unit_poe_p4_ethernet_plan.md` §4 で確定済みのとおり、この IDF ビルドは
`app_main()` が real FreeRTOS の "main_task" として起動され、そこから
`toppers_start()` を呼んで FMP3 が CPU を恒久的に奪う（戻らない）構成。
esp_eth（`esp_eth.c`/`esp_eth_mac_esp.c`/`esp_eth_phy_802_3.c`、無改変で流用する
方針）が要求する FreeRTOS/esp_timer/esp_intr_alloc API が、**real 実装への
「提供(provide)」で済むのか、「上書き(interpose)」が要るのか**を実測で切り分けた。

## 1. 重要な訂正：マクロ展開後の「本当にリンクされるシンボル名」

`esp_eth.c`/`esp_eth_mac_esp.c` のソースには `xSemaphoreCreateMutex`/
`xSemaphoreTake`/`xSemaphoreGive`/`vTaskNotifyGiveFromISR`/`ulTaskNotifyTake` が
登場するが、**これらは全て `freertos/semphr.h`/`task.h` の関数マクロであり、
リンク時に実在するシンボルではない**。プリプロセッサ展開後、実際にリンクされる
のは以下:

| ソースコード上の呼び出し（マクロ） | 展開後の実シンボル（リンク対象） |
|---|---|
| `xSemaphoreCreateMutex()` | `xQueueCreateMutex(queueQUEUE_TYPE_MUTEX)` |
| `xSemaphoreTake(sem, timeout)` | `xQueueSemaphoreTake(sem, timeout)` |
| `xSemaphoreGive(sem)` | `xQueueGenericSend((QueueHandle_t)sem, NULL, semGIVE_BLOCK_TIME, queueSEND_TO_BACK)` |
| `vTaskNotifyGiveFromISR(task, pxWoken)` | `vTaskGenericNotifyGiveFromISR(task, tskDEFAULT_INDEX_TO_NOTIFY, pxWoken)` |
| `ulTaskNotifyTake(clear, ticks)` | `ulTaskGenericNotifyTake(tskDEFAULT_INDEX_TO_NOTIFY, clear, ticks)` |

`xTaskCreatePinnedToCore`・`vTaskDelay`・`vTaskDelete` は素の関数（マクロではない）。
**この表の右列（実シンボル名）で shim/wrap を設計しないと、シンボル名の
勘違いでリンクが素通りしてしまう**（左列の名前はどこにもリンクされない）。

## 2. 実測方法（再現手順）

```sh
export IDF_TOOLS_PATH=$HOME/tools/espressif IDF_PATH=$HOME/tools/esp-idf
source $IDF_PATH/export.sh
cd ~/TOPPERS/fmp3_3.4/target/m5stamp_esp32p4_gcc/tools/fmp_loader
idf.py build   # Ethernet/Wi-Fi 一切無しのプレーンな FMP3 ローダ殻
MAP=build/fmp_loader.map
grep -n "<シンボル名> " "$MAP"                       # どのオブジェクトから解決されたか
riscv32-esp-elf-objdump -d build/fmp_loader.elf \
  | grep -B2 "call.*<シンボル名>>$\|jal.*<シンボル名>>$"   # 実際の呼び出し元
```

## 3. 分類A：real 実装が既にリンク済み・呼び出し済み（`--wrap` 必須）

以下は **Ethernet/Wi-Fi を一切足していないプレーンな FMP3 ローダ殻の時点で
既に real `libfreertos.a`/`libesp_hw_support.a` から解決されている**。
esp_eth を足して同名シンボルを「提供」しようとすると、real 実装（既にリンク
済み）と多重定義でリンクエラーになる。**`--wrap=<symbol>` による割込み
（interpose）が必須**。

| 実シンボル | 実測結果 | 呼び出し元（実測） |
|---|---|---|
| `xTaskCreatePinnedToCore` | `libfreertos.a(tasks.c.obj)` から解決 | **IDF 自身の起動処理**（`main_task` 生成。`app_main()` を FreeRTOS タスクとして起こす箇所。`objdump` で `400119ca <main_task>` からの `jal` を実機バイナリで確認済み） |
| `xQueueCreateMutex` | `libfreertos.a(queue.c.obj)` から解決 | 未特定（tasks.c.obj 内部処理の可能性。要個別 objdump 追跡） |
| `xQueueGenericSend` | 同上 | 同上 |
| `xQueueSemaphoreTake` | 同上 | 同上 |
| `esp_intr_alloc` | `libesp_hw_support.a(intr_alloc.c.obj)` から解決 | 未特定（IDF 起動時の周辺割込み初期化と推測。要個別追跡） |
| `vTaskDelay` | `tasks.c.obj` 内に実体あり（同一オブジェクトが上記理由で既にリンク済みのため道連れで存在） | 未特定 |
| `vTaskDelete` | 同上 | 未特定 |
| `vTaskGenericNotifyGiveFromISR` | 同上 | 未特定 |
| `ulTaskGenericNotifyTake` | 同上 | 未特定 |
| `esp_timer_create` / `esp_timer_start_periodic` / `esp_timer_stop` / `esp_timer_delete` | `libeth.a` を最終リンクへ入れると `libesp_timer.a(esp_timer.c.obj)` が `libfmp3.a` より前に引き込まれ、強シンボル提供が multiple definition になると実測（2026-07-14、build_eth_probe.sh 最終リンク時） | esp_eth の `check_link_timer`（`esp_eth_start()` の autoneg 完了検出）。当初は分類Bとしていたが実測で昇格（§4 末尾に訂正あり） |

**重要な帰結**: `xTaskCreatePinnedToCore` は **IDF 自身の起動（`main_task`
生成、`app_main()`→`toppers_start()` に至る経路そのもの）で実際に使われている**。
つまり `--wrap` は**グローバル**（そのシンボルへの全呼び出し元を書き換える。
呼び出し元ごとの選択不可）であるため、**単純に FMP3 実装へ丸ごと差し替えると
IDF 自身の起動シーケンス（`main_task` 生成）を壊す**。

### 解決方針（設計・実装は次工程）: 条件分岐デリゲート wrapper

`--wrap=<symbol>` は real 実装を消さず `__real_<symbol>` として温存する
（GNU ld の仕様）。よって `__wrap_<symbol>` 側でグローバルフラグ
（例: `g_fmp3_active`。`toppers_start()` 突入直後 or `chip_initialize()` 等で
1度だけ立てる）を見て:
- **フラグ未設定（IDF 起動中、real スケジューラ動作中）**: `__real_<symbol>(...)`
  へそのまま委譲（real FreeRTOS が正常に動いている間は real 実装を使う）。
- **フラグ設定済み（FMP3 が CPU を掌握済み）**: FMP3 プリミティブ実装
  （静的プール払い出し。`os_adapter`/`ble_port` と同じ設計思想）を実行。

この方式なら **esp_eth.c/esp_eth_mac_esp.c/esp_eth_phy_802_3.c を無改変のまま**
（設計方針どおり）、かつ **IDF 自身の起動シーケンスも無傷**で共存できる。
他の7シンボルも同じ wrapper 方式で統一する（呼び出し元がIDF起動時のみか
FMP3タスク文脈のみかは未特定だが、条件分岐デリゲートなら呼び出し元を
特定できていなくても安全側に倒せる）。

## 4. 分類B：real 実装が未リンク（クリーンな「提供」で済む・`--wrap` 不要）

以下は **プレーンな FMP3 ローダ殻の時点でオブジェクトファイル自体がリンクに
一切現れない**（`grep -c` で 0 件を確認）。esp_eth を足しても、これらの
シンボルを我々の実装で「提供」するだけで済み、real 実装（`esp_timer.c.obj`/
`pm_locks.c.obj`）は最後まで一度もアーカイブから引き込まれない
（他に誰もそれらのオブジェクトの他のシンボルを要求しないため）。
**`--wrap` 不要、通常の強シンボル提供でよい**。

| 実シンボル | 実測結果 |
|---|---|
| `esp_pm_lock_create` | `pm_locks.c.obj` 自体が未リンク |
| `esp_pm_lock_acquire` | 同上 |
| `esp_pm_lock_release` | 同上 |
| `esp_pm_lock_delete` | 同上 |

**【2026-07-14 訂正】`esp_timer_create`/`esp_timer_start_periodic`/
`esp_timer_stop`/`esp_timer_delete` は当初この表に分類Bとして載せていたが、
これはプレーンな `fmp_loader` 殻での実測に基づく。実際に `libeth.a` を
最終リンクへ入れると `libesp_timer.a`（`esp_timer.c.obj`）が `libfmp3.a` より
前にリンクへ引き込まれ、強シンボル提供が multiple definition になることが
実測で判明した。よって `esp_timer_create`/`start_periodic`/`stop`/`delete` は
**分類A（`--wrap` 必須）へ昇格済み**（`eth_os_fmp3.c`
`__wrap_esp_timer_*`、両ビルドスクリプトの `WRAP_SYMS` 参照）。上の表からは
削除済み。`esp_timer_get_time`（別オブジェクト・`esp_timer_impl_systimer.c.obj`。
レジスタ直読みでスケジューラ非依存）だけは対象外のまま。

**注意**: `esp_timer_get_time`（`esp_timer_impl_systimer.c.obj`側、
別オブジェクト）は既にリンク済み・real 実装で問題ない（レジスタ直読みで
スケジューラに依存しないため）。**`esp_timer_create` 等と同一ファイルでは
ない**ため、こちらには一切手を入れないこと。

## 5. 未確定・次工程で詰めるべきこと（2026-07-14 追記: 以下はいずれも解決済み。
詳細は `eth_os_fmp3.c` / `fmp3_eth_pools.c` 参照）

- 分類Aの7シンボル（`xTaskCreatePinnedToCore`以外）について、実際の
  呼び出し元をIDF起動シーケンス中に個別特定できていない（`objdump -d`で
  `call/jal <symbol>`を1つずつ追う。§2の手順を流用）。呼び出し元が
  「IDF起動中のみ」であることを確認できれば、条件分岐デリゲートの
  正しさがより強く裏付けられる。
  → **解決済み**。条件分岐デリゲート方式（`g_fmp3_active`）で実機動作確認済み
  （個別の呼び出し元特定は最終的に不要だった。デリゲートが安全側に倒れる
  設計のため）。
- `g_fmp3_active`フラグをどこで立てるか（`toppers_start()`直後のC初期化コード、
  もしくは`chip_initialize()`）は未決定。ISR文脈からも参照されるため
  `volatile`かつ単純な読み書きで済む設計にすること。
  → **解決済み**。`fmp3_eth_os_mark_active()`（`eth_os_fmp3.c`）をアプリの
  probe/sta タスク冒頭（`esp_eth_driver_install()` より前）で呼ぶ方式に確定
  （`chip_initialize` には埋めない。Ethernet 非使用ビルドでは無害なままリンク
  される）。`volatile bool_t g_fmp3_active` で実装。
- `esp_intr_alloc`の`__wrap`実装は「FMP3の静的CLIC割込み登録」へどう
  委譲するかがSDIOドライバの`esp_intr_reserve`方式と設計思想が異なる
  （SDIOはFMP3側が最初から静的にオーナーだったが、esp_ethは無改変ソースが
  動的に`esp_intr_alloc`を呼ぶ側）。`docs/unit_poe_p4_ethernet_plan.md`§8の
  EMAC割込み注記と合わせて設計すること。
  → **解決済み**。「capture-and-forward トランポリン」方式で実装・実機確認済み
  （下記§7参照）。
- 静的プール方式（FMP3側実装）のタスク/ミューテックスID表は、
  `os_adapter/fmp3_hosted_pools.c`の教訓（手打ちIDと`configure.rb`生成IDの
  不一致で実バグを踏んだ、2026-07-10）のとおり、**実際に`configure.rb`を
  通した`kernel_cfg.h`で値を確認するまで暫定**として扱うこと。
  → **解決済み**。`fmp3_eth_pools.c`冒頭の「cfg ID 照合結果」コメント（2026-07-14）
  に実採番を記録済み。`build_eth_probe.sh`/`build_eth_sta.sh`のステップ1が
  configure.rb 実行のたびに機械照合する。

## 6. 実 EMAC 割込み（capture-and-forward トランポリン方式。2026-07-14 実機確認済み）

`__wrap_esp_intr_alloc`（`eth_os_fmp3.c`）は、`source == ETS_ETH_MAC_INTR_SOURCE`
の場合のみ esp_eth 渡しの実 ISR ハンドラ/引数（`emac_isr_default_handler`、
無改変流用）を静的変数（`s_emac_captured_handler`/`s_emac_captured_arg`）へ
捕捉し、割込みマトリクス（ソース92→CLIC線46=`INTNO_EMAC`、core0）を配線する。
`fmp3_eth_pools.cfg` 側で `INTNO_EMAC` に `CFG_INT(TA_ENAINT)` +
`CRE_ISR(fmp3_emac_isr_trampoline)` を静的登録しておき、トランポリン
（`eth_os_fmp3.c` 下部）が実行時に捕捉済みハンドラを呼び出すことで、無改変の
IDF 実装と FMP3 静的割込みを橋渡しする。捕捉前にトランポリンが発火しても
`s_emac_captured_handler == NULL` で安全に no-op 化される。

`fmp3_eth_os_mark_active()` は probe/sta タスク冒頭、
`esp_eth_driver_install()` より前に呼ばれる（§5参照）。RX ポーリング
（`fmp3_eth_rxpoll_task`、~2ms 周期）は割込み配線後も無効化せず、フォール
バックとして常設する（割込みは「追加」であり「置換」ではない。実機で
「割込みだけで RX が正常動作」を確認済みだが、二重の notify_give は
バイナリセマフォの飽和特性上無害）。

## 7. 参照

- `docs/unit_poe_p4_ethernet_plan.md` §4（本ファイルの前段の設計）。
- `wifi_p4_module/os_adapter/mapping.md`（静的プール方式の先例）。
- `wifi_p4_module/ble_port/mapping.md`（vtable対応表の書き方の先例）。
- 実測に使ったビルド: `~/TOPPERS/fmp3_3.4/target/m5stamp_esp32p4_gcc/tools/fmp_loader`
  （2026-07-13、Ethernet/Wi-Fi無しのプレーン構成、IDF v5.5.4）。
