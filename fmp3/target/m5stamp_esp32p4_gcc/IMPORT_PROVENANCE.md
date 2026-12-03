# `target/m5stamp_esp32p4_gcc/` 直下の出典と乖離（ESP32-P4 統合）

本ディレクトリ直下は **TOPPERS/FMP3 svn 作業コピーからの取り込み**（段1・2026-08-14）と、
**本 repo で新規に書いたもの**の混在である。`tools/` 配下は別表
（`tools/IMPORT_PROVENANCE.md`・段2）が担当する。

- 出典ツリー: `~/TOPPERS/fmp3_3.4`
  （svn `https://dev.toppers.jp/svn/fmp3/branches/3.4` r593、実体は `~/TOPPERS/FMP3/work/fmp3_3.4`）
- 出典ディレクトリ: `target/m5stamp_esp32p4_gcc/`
- 取り込み日: 2026-08-14（段1。26 本を `cp -p` の一方向で複製し `cmp` で全数バイト一致を確認）
- **出典は読み取り専用**。svn 側は 1 バイトも変更していない。
- 本表を検査するのは `cmake/a1_p4_target_import_audit.sh`（configure 時 fail-closed）。

**なぜ svn ツリーと直接比べないか**: svn 作業コピーは**この機械にしか無い**。
それを検査の前提にすると、他の機械では「対象なし＝成功」に化ける（always-pass）。
よって `tools/IMPORT_PROVENANCE.md` と同じく、**repo に追跡された sha256 の表**と突き合わせる。
表を書き換える改変はコミットに現れる。

---

## 1. svn 由来・**無改変**（sha256 は svn の値と同じ）

編集してはならない。上流へ追随するときは本表の sha256 も同時に更新し、理由をここへ書く。

| ファイル | sha256 |
|---|---|
| `esp32p4_fmp.ld` | `ab20635b55b164167e08f62102b8d16c931bbd47d50e54027b646c4482324a50` |
| `idf_image_integration.md` | `17ba52125700015d707cdbfbeb311a593d6279f88e2bc38b93d9644bbf0f88f3` |
| `target_asm.inc` | `4ea33109ab2b3aaf3e1ec0c940fd08fd95d183f5476218841d0d1b9e2dfdec0d` |
| `target_cfg1_out.h` | `5253560d243bd99704e5b3f14f200067e9cf97c726f294640861b4bedbe3b80c` |
| `target_check.trb` | `7ad81f03ab063e62510b92eba2b6927359e9c9e165906ee307f553ae79b98fda` |
| `target_class.trb` | `99dd68f9abf51e24909677788bf3db065b708f13c12ba0064d430f519e4d074c` |
| `target_ipi.h` | `59028a74b95d2889cd8950214c2a594e7ca2ae6c617d2d86ac07a7df4f3b459a` |
| `target_kernel.cfg` | `80df31563ee9757df95d921a7787726e9ffa7dfdba65137f936361cad1a52b63` |
| `target_kernel.h` | `ec5d34951c611a962dd17fd645fbce3f82d206e8da559613a27a8425587a3dc2` |
| `target_kernel.trb` | `b98af726148dc4985b103fc6d5873c98975109ec03ffd57391f37eb291935650` |
| `target_rename.def` | `0708b753ccd551f806f4733ebfdf513e0e69883e420dc2f13ad5a32aa65ba405` |
| `target_rename.h` | `7551fd665e9b9df9364b17d319e09f050d6601c24e078439adfdd85cbc504e83` |
| `target_serial.cfg` | `9d4cffb458e804ae881999eea5b649d302b7c80db3c009f9b1b82df9859d97e1` |
| `target_serial.h` | `8b88eca3c5100126c1fd22bcd27833c02ccd511dd07ec9356aa235100f607c14` |
| `target_sil.h` | `3242c3fe97a449a436ae580c6a0f01e039806b909857f51f11a1d987a077b46a` |
| `target_stddef.h` | `621aa0a98ae8fd61f3316b076faad419601e1cd89b717d2b3b0f63170a1597f6` |
| `target_timer.h` | `972925ce8c94e88926240a1047b367bfdc93cd554d985d328bbaf07a04591623` |
| `target_unrename.h` | `4c0089c84c690eea91100b195ea7379b77bc4967832b3e9b4456ccd6c11bc4c2` |
## 2. svn 由来・**意図的な乖離**（申告つき）

監査は「乖離後 sha256」と突き合わせる。**さらに手を入れたら止まる**。
乖離を増やすときは、(a) ファイル内に出典コメントを置き、(b) 本表に 2 つの sha256 と
理由を書き、(c) 監査が通ることを確かめること。

| ファイル | svn の sha256（乖離前） | 現在の sha256（乖離後） | 乖離の内容・時期・理由 |
|---|---|---|---|
| `target_kernel_impl.h` | `262fcb3265202559ef8af8211d64c45817a1fe5a860f321f4795bb2334f87630` | `9e9d23e35a47634c6f5228882101cd948f7cf433cc2cdd73ab197f201f68bafc` | **段E/段T1（2026-08-15）**: ボード差を `<board>_kit.h` の並置で吸収するため `unit_poe_p4_kit.h` と `tab5_kit.h` の `#include` を追加（3 行＋コメント）。各 kit.h は自分のボードマクロで全体を `#ifdef` しているので、既定（M5Stamp）の前処理結果は不変。**段5 で本表へ遡って記録した**（当時は表が無かった） |
| `target_syssvc.h` | `f2f43c1d324a7ab190de625ae30d0329830fa7a34265c4a2d45fff5247298b04` | `feb14325db4b2758d657fb6a41925743855a4675673d98b35019e7131b47739f` | **段E/段T1（2026-08-15）**: 同上（`#ifdef TOPPERS_OMIT_TECS` 側の kit.h 並置）。**段5 で本表へ遡って記録した**。**Tab5 sample1 デモ（2026-11-16）**: ファイル末尾（インクルードガードの `#endif` の直前）に `A1_TNUM_PORT_OVERRIDE` による `TNUM_PORT` の上書き口を追記（旧 sha `4662bf48…`）。既存構成は未定義なので無効果 |
| `target_test.h` | `33d67835ec841d2373b4cc553f31088f07120b72234f2b2f044cab87fdebc02d` | `2a1210f2bccec66bb05c9db1bae808bb50f8abb42719effbc03ab8232c9b1254` | **段5（2026-08-15）**: `INTNO2`(=45) / `INTNO3`(=19) とその属性・`intnoN_clear()` を追加。上流は `INTNO1` しか持たず、複数の割込み番号を要求するテスト（`test_dcre5`）が建たない（段3 §2-1 で `'INTNO3' undeclared` を実演）。番号の選定根拠はファイル内コメント、衝突の機械照合は `cmake/a1_p4_intno_audit.sh`。**追記（C-3 項目2・2026-08-15）**: `INTNO1_INTPRI` を `(-4)` から `TMAX_INTPRI(-1)` へ変更（S3/LX6 と同じ値に統一。理由・実測は本ファイル §2 直下の注記および `非公開作業記録/20260815-c3-smallitems/item2-p4-test-ipmmask.md`）。段5 時点の AC-4f（「INTNO1 の値・属性・優先度は変えない」）は段5 固有の AC であり、本変更はそれを踏まえた上での段5 後の新たな決定である |
| `target_kernel_impl.c` | `f76c502022578241d88623056f40e15519449fe2053443c1f605b71f9c414c04` | `95a92d36850592065db04c305ea5064d0fac833e8d3ad49b8ec3c9a8b602e320` | **段6（2026-08-15）**: `target_mprc_initialize()` に `#ifdef TOPPERS_SEAM_P4_CORE1` のブロック（seam で core1 を起こす呼出し・コメント込み 26 行）を追加。上流の実装は `chip_mprc_initialize()` を呼ぶだけで、**seam には core1 を起こす主体が無い**（方式(a) では IDF アプリ `fmp_loader.c:38-41` が担っていた）。実体は本 repo 産の `esp/boot/seam_p4_core1.c`。**この位置なのは `.bss`／`.data` 初期化の後・master のみ・`start_sync` へ MAGIC を書く直前だから**（ESP32-S3 seam の同名関数と同じ作法）。`TOPPERS_SEAM_P4_CORE1` は seam かつ `A1_P4_SEAM_CORE1=ON` かつ PRC>=2 のときだけ定義されるので、**方式(a) の前処理結果・生成バイト列は不変**（機械照合: 方式(a) の `build.ninja` に `seam_p4_core1` / `TOPPERS_SEAM_P4_CORE1` が 0 件） **＋段P4TS（2026-08-17）**: 低レベル出力 `polafire_soc_kit_uart_fput()` の「上限つきスピン」を作り直した（旧乖離後 sha256 `b542d93a5263f09f9724d31b7c233ea6d96a469a7954d27a193d2bffc83fa63b`）。旧: 上限 100,000 回 x `sil_dly_nse(100)` ＝ **1 文字あたり実測 24.8 ms**。本関数を `loc_cpu()` 保持中に呼ぶ経路が多数あるため（P4 側だけで 14 ファイル）、ホストが USB CDC を drain していないときに**1 行が数百 ms〜1 秒の割込み禁止区間**になり、Tab5 の DSI（フレーム毎に完了 ISR が DMA を貼り直す）が止まっていた——段BLUE `非公開作業記録/20260817-tab5-blue-alternation/` で実測した「青い画面と交互」の真因。新: 上限を `TARGET_FPUT_TXWAIT_SPIN`(既定 20,000 ≒ 5 ms) へ下げ、**ホスト不在のラッチ**（`target_fput_host_gone`）と落とし文字カウンタ（`target_fput_n_dropped`）を追加。negative control 用に旧実装を `TARGET_FPUT_LEGACY_SPIN` の `#if` で残置（既定では 1 行もコンパイルされない）。根拠・実測は `非公開作業記録/20260817-p4-target-uart-spin/`。 |
| `m5stamp_esp32p4_kit.h` | `643a8b8f84c2d781de80e53c7623007c7bcfda1109d41adca236728425b995ea` | `cb5f0272b5e20578a96de2e1ef07723684f838a0785c6e664458fba8132ad68a` | **C-3 段1（2026-08-15）**: `SIL_DLY_TIM1/TIM2` を上流の未較正仮値 `14/8`（ファイル自身が `TODO: 実測で調整` と明記）から実機較正値 `8/6` へ変更。実機 M5Stamp ESP32P4（`xx:xx:xx:xx:98:86`・seam・360MHz）で `test_dlynse` を旧値のまま実行し、`sil_dly_nse` の実測オーバヘッド（13ns、k=0）とループ単価（8.1〜8.5ns/loop、k=10/50 の傾き）を求め、両方に安全側マージンを持たせた整数値を選定。詳細・実測ログ・A/B結果は `非公開作業記録/20260815-c3-smallitems/item1-p4-dlynse-calibration.md` **公開前の個体識別子除去（2026-11-19）**: 実機の MAC（USB-JTAG の by-id シリアル）を `xx:xx:xx:xx:hh:hh` に伏せた（行数不変・コメントのみ。乖離前の sha は C-3 段1 のときの svn 値のまま）。実値はローカル台帳 `esp/boot/dut_macs.local` に移した。 |
| `esp32p4_openocd_jtag.md` | `e95addcea965937c3f7b481c1e784c53ba5b67adf4dabdfa61b07b2466cc1da3` | `db958794d985f46d8f04570658b897d584f4525676761540e5597ed774bc945a` | **公開前の個体識別子除去（2026-11-19）**: 実機の MAC（USB-JTAG の by-id シリアル）を `xx:xx:xx:xx:hh:hh` に伏せた（行数不変・コメント／手順の例のみ）。実値はローカル台帳 `esp/boot/dut_macs.local` に移した。 |
| `gdb.ini` | `142a66afe90eb20203d7fedfd124887b874a4d8dec57473ed07b9d988493c3ce` | `756438674cc3932f73a95d60ee10f3ffbd90ebd746d3412437310b7c1ace70dd` | **公開前の個体識別子除去（2026-11-19）**: 実機の MAC（USB-JTAG の by-id シリアル）を `xx:xx:xx:xx:hh:hh` に伏せた（行数不変・コメント／手順の例のみ）。実値はローカル台帳 `esp/boot/dut_macs.local` に移した。 |
| `target_user.md` | `140a328591bf18d48f0244b7b6ace26e0c01665b75b2521e1e2e159a02f34d6e` | `3ee8cc67d1fc89c4c48151ae1923493112491c19fee78049f6531e76d62c5bc8` | **公開前の個体識別子除去（2026-11-19）**: 実機の MAC（USB-JTAG の by-id シリアル）を `xx:xx:xx:xx:hh:hh` に伏せた（行数不変・コメント／手順の例のみ）。実値はローカル台帳 `esp/boot/dut_macs.local` に移した。 |
## 3. 本 repo 産（取り込みではない・監査は存在のみ）

上流に対応物が無いか、上流の別形式（Makefile / `.trb`）を本 repo の正準（CMake / cfg_py）へ
置き換えたもの。**普通に編集してよい**ので sha256 は固定しない。

| ファイル | 何か |
|---|---|
| `target.cmake` | svn `Makefile.target` の CMake 版（段1。本 repo の正準ビルドは CMake） |
| `target_kernel.py` | 同名 `.trb` の cfg_py 版（段1。`.trb` も参考として残してある） |
| `target_class.py` | 同上 |
| `target_check.py` | 同上 |
| `esp32p4_xip.ld` | seam 用の flash XIP リンカスクリプト（段4）。`esp32p4_fmp.ld`（方式(a) 用）は無改変で残る。**段 E-seam（2026-08-15）**で MEMORY と SECTIONS に `INCLUDE p4_mem_high.ld` / `INCLUDE p4_bss_high.ld` の 2 行（＋コメント）を追加した。既定では空の断片が読まれるので**生成物は不変**（実測で確認: `seam-p4-smp` は `88b4d8fc…` のまま）。**段v-2（2026-08-16）**で `.iram_text` の中に `INCLUDE p4_iram_extra.ld` の 1 行（＋コメント）を追加した（同じく既定は空・生成物不変であることを実測する） |
| `unit_poe_p4_kit.h` | Unit PoE-P4 のボード定義（段E） |
| `p4_mem_high.ld` | **段 E-seam（2026-08-15）**: `esp32p4_xip.ld` の MEMORY が `INCLUDE` する断片の**既定（空）版**。中身はコメントだけ。seam-eth 構成のときだけ `esp/p4shim/p4_mem_high.ld`（sram_high の宣言つき）が `-L` の探索順で先に見つかる。**空の MEMORY 領域や空の出力セクションを常時置くと、それだけで ELF のセクション表・シンボル表が変わり、esptool が `app_desc.app_elf_sha256` へ書く 32 バイトが動いて `seam-p4-smp` の golden が変わる**（実測: `88b4d8fc…` → `9734e348…`）ため、この差し替え方式にした |
| `p4_bss_high.ld` | 同上（SECTIONS 側の既定・空版）。実体は `esp/p4shim/p4_bss_high.ld` |
| `p4_dram_extra.ld` | **段v-2（2026-08-16）**: `esp32p4_xip.ld` の `.data` が `INCLUDE` する断片の**既定（空）版**。IDF の `DRAM_ATTR`（`ESP_DRAM_LOGx` の文字列等）は `.dram1.N` という孤児セクションを作り、seam の ld が拾わないと **flash 側へ流れる**。キャッシュ停止中に読めなくなるので RAM 側で受ける。既定は空なので既存構成の生成物は不変 |
| `p4_iram_extra.ld` | **段v-2（2026-08-16）**: `esp32p4_xip.ld` の `.iram_text` が `INCLUDE` する断片の**既定（空）版**。中身はコメントだけ。PSRAM 構成（`A1_P4_PSRAM=ON`）のときだけ `esp/p4shim/p4_iram_extra.ld`（実体）が読まれる。**要る理由**: ESP-IDF は PSRAM 立ち上げ系（`esp_psram_impl_ap_hex` / `mspi_timing_*` / `mmu_hal` / `cache_hal`）を linker.lf で noflash＝内蔵 RAM 常駐に置いており、タイミング校正が外部メモリのキャッシュを freeze するため、flash 常駐のままだと**その瞬間に自分を読めなくなって固まる**。`p4_mem_high.ld`／`p4_bss_high.ld` と同じ「既定は空・差し替えは変数 1 個」方式なので、既存構成の生成物は不変（実測は `非公開作業記録/20260816-tab5-display-v2/`） |
| `tab5_kit.h` | M5Stack Tab5 のボード定義（段T1） |

## 4. 取り込まなかったもの（段1 の判断・再掲）

`Makefile.target`（CMake が正準）、`MANIFEST`・`E_PACKAGE`（svn パッケージング用で、
取り込まないファイルを含む＝そのまま持つと嘘の一覧になる）。
