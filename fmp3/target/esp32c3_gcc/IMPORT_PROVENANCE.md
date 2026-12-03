# `target/esp32c3_gcc/`（C3 ターゲット依存部）の出典と改変

- 出典 A: asp3_esp_idf `6471444`（`~/TOPPERS/asp3_esp_idf`）の
  `asp3/target/esp32c3_espidf/`（26 ファイル）。取込み 2026-09-23（段2）。
- 出典 B: 本 repo の `fmp3/target/m5nanoc6_gcc/`（C6 の FMP3 ターゲット層）。
  ASP3 側に存在しない FMP3 固有のファイルはこちらから複製した。
- 監査: 本段では pristine 監査を置かず、下表で改変を申告する。
- 出典側との照合コマンド:
  `diff -u ~/TOPPERS/asp3_esp_idf/asp3/target/esp32c3_espidf/<f> fmp3/target/esp32c3_gcc/<f>`
  `diff -u fmp3/target/m5nanoc6_gcc/<f> fmp3/target/esp32c3_gcc/<f>`（出典 B）

## 出典 A（asp3 の C3 ターゲット層）からの改変

| ファイル | 出典との差 | 理由 |
|---|---|---|
| target_kernel_impl.c | `target_initialize(void)` → `target_initialize(PCB *p_my_pcb)`、`target_mprc_initialize` を追加 | FMP3 は自プロセッサの PCB を受け取る（ASP3 は引数なし）。**C6 からの機械パッチはこの関数シグネチャに当たらず、本体の `chip_initialize(p_my_pcb)` だけが書き換わっていた**（ビルドが `'p_my_pcb' undeclared` で教えてくれた） |
| target_kernel_impl.h / target_kernel.h | FMP3 界面へ。`target_kernel.h` は `m5stamp_esp32p4_gcc/target_kernel.h` を単一コア向けに縮めたもの | — |
| target_rename.def / target_rename.h / target_unrename.h | `target_mprc_initialize` と `target_hrt_{initialize,terminate,handler}` を rename 対象へ追加 | FMP3 の cfg が `kernel_unrename.h` 経由で解決するため（`target_timer.cfg` の注も参照） |
| target_timer.cfg | `#ifdef USE_TIM_AS_HRT` ガードを外し `CLASS(CLS_PRC1)` 形へ。`DEF_INH` の第2要素は rename 後の `_kernel_target_hrt_handler` を直書き | FMP3 はクラスを要求する。rename 後名を書く理由はファイル冒頭コメント |
| target_timer.h | `target_hrt_{set,raise,clear}_event` に `prcid` 引数、`INHNO_TIMER_PRC1` を `((PRC1 << 16) | 16)` へ。`target_hrt_get_current64()`（実体 target_hrt64.c）を追加。**`hal/systimer_ll.h` の include 直後に TOPPERS の `assert()` を復旧** | 前2つは FMP3 界面。assert 復旧は C3 固有の実測欠陥: **C3 の `hal/systimer_ll.h` だけが `soc/system_struct.h` → `soc/soc.h` → `esp_assert.h` → newlib `<assert.h>` を引き込む**（C6 は `soc/pcr_struct.h` なのでこの連鎖が無い）。newlib の `<assert.h>` はマクロガードを持たず毎回 `assert` を再定義するため、本ヘッダを読むカーネル全 TU の `assert()` が newlib 版へ化け、`__assert_func` → `__getreent`/`_exit` が 7 TU から未定義参照になってリンクできなかった |
| target_timer.c | 出典の診断用カウンタ等を整理、FMP3 名義へ | — |
| target_test.h | `INTNO1/2/3` = 18/20/21（`ESP32C3_SYSTEM_CPU_INTR_FROM_CPU_n`）、`INTNO1_INTPRI` は `TMAX_INTPRI` | FMP3 の `core_test.h` が 3 本要求する。**レジスタ名は C6 の `ESP32C6_INTPRI_*` ではなく C3 の `ESP32C3_SYSTEM_*`**（C6 の差分をそのまま当てると存在しない名前になる） |
| target_syssvc.h | `TARGET_NAME` を `"M5StampC3 (ESP32-C3)"` へ。`CLS_SERIAL`（= `CLS_PRC1`）・`ISR_SIO`（= 1）を追加 | `chip_serial.cfg` / `target_serial.cfg` の `CLASS(CLS_SERIAL)`/`CRE_ISR(ISR_SIO,…)` が要求する（`m5stamp_esp32p4_gcc` と同型） |
| esp32c3.ld | (1) `__sbss_start`/`__sbss_end` を追加、(2) `.data` へ `*(.kernel_data_CLS_*)`・`.bss` へ `*(.stack_CLS_*)`、(3) `.rodata` へ `KEEP(*(.rodata._kernel_* .srodata._kernel_*))`、(4) `ENTRY` を `_flash_entry` → `toppers_start` | いずれも C6 の `esp32c6.ld` が踏んだものと同型。(2) は**初期値が一度もコピーされない**欠陥（実測: `.kernel_data_CLS_PRC1` が 0x3fc80010 に 0x150 バイトで orphan 化し、`_kernel_pcb_prc1`=0x3fc800ac がコピー範囲 0x3c003bb0..0x3c003bc0 の外にあった。是正後 `__idata` は 0x10 → 0x160、orphan 0 本）。(3) が無いと `--gc-sections` で落ちて cfg パス3 が `E_SYS: symbol '_kernel_p_inh_table' not found`。(4) の `_flash_entry` は `flash_header.S`（Direct Boot ヘッダ）の記号で本構成ではリンクしていない＝実体が無かった |
| target.cmake | 書き直し（92 行）。`m5nanoc6_gcc/target.cmake`（88 行）の形 | C6 と同じ分担にそろえた。出典の 590 行版から Wi-Fi/BT/PMU/cold-boot の option は持ち込まない |
| esp32c3_usbjtag_hal.c / flash_header.S / run.cmake / target_asm.inc / target_cfg1_out.h / target_check.py / target_kernel.cfg / target_kernel.py / target_os_awareness.py / target_serial.cfg / target_serial.h / target_sil.h / target_stddef.h（計13本） | **バイト同一**（`cmp` で確認済み） | `target_stddef.h` は一度 **C6 からの機械パッチが システム略称を `TOPPERS_M5NANOC6_GCC` に書き換えていた**のを 2026-09-23 に戻した結果、出典とバイト同一に復帰したもの（参照箇所が無く動作影響は無かったが、C6 と同名を名乗る状態だった） |

## 出典 B（C6 の FMP3 ターゲット層）からの複製

| ファイル | 出典 B との差 | 備考 |
|---|---|---|
| target_class.py | 名前のみ（2 行） | 単一コアのクラス定義 |
| target_ipi.h | 名前のみ（2 行） | — |
| diag_recorder.c / diag_recorder.h | 名前のみ（6 行 / 4 行） | **段2 ではまだリンクしていない**（C6 は Wi-Fi 構成でのみリンク）。コメント中の `a1_c6_stage1.cmake` 参照は未整理 |
| target_hrt64.c | 名前ほか（12 行） | `target_hrt_get_current64()` の実体。段2 ではまだリンクしていない |
| esp32c3_xip.ld | 名前ほか（14 行） | **段3（seam）用で未完成**。`ENTRY(seam_c6_entry)` や `.appdesc` の説明が C6 のままで、C3 の seam entry を作るときに直す。段1/段2 が使うのは `esp32c3.ld` の方 |
| app/fmp_app/{fmp_app.c,cfg,h} | クロックレジスタを `ESP32C3_PCR_*` → `ESP32C3_SYSTEM_{SYSCLK_CONF,CPU_PER_CONF}` へ、seam ガードを `A1_C6_SEAM` → `A1_C3_SEAM` へ（2026-09-23） | **C3 にクロック制御の PCR は無い**（PCR は C6 で導入されたブロック）。C6 版のまま持ってくると存在しない名前になり、実際にコンパイルエラーで発覚した |
| app/usj_probe/{usj_probe.c,cfg,h} | 同上のレジスタ是正のみ | **現状ビルドできない（意図的に fail-closed）**。前提の計器 `esp32c3_usj_cnt[]` が `esp32c3_usbjtag_hal.c`（出典 A とバイト同一）に無く、`A1_C3_USJ_PROBE` option も無い。C6 の段3 Task 1 の計器を移すときに HAL・option・アプリの 3 点セットで揃えること。足場として残してある |
