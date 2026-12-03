/*
 *  M5GFX 構成の「.data へ追加で置くもの」（段T5・2026-08-16）
 *  ============================================================================
 *  `esp32p4_xip.ld` の `.data` から `INCLUDE p4_dram_extra.ld` で読まれる。
 *  既定（コメントだけ）は `fmp3/target/m5stamp_esp32p4_gcc/p4_dram_extra.ld`。
 *
 *  本ファイルは `esp/p4shim/p4_dram_extra.ld`（段v-2）の内容に、
 *  **C++ グローバル/静的コンストラクタ表の集約**を足したものである。
 *  `esp/p4shim/` 側を書き換えないのは、段v-2 の表示構成・段E-seam の
 *  Ethernet 構成が現に使っており、そこへ C++ 専用の記号を足す理由が無いから。
 *  （7d が `esp/p4hosted/net/ldfrag/` を別に置いたのと同じ作法。）
 */

/*
 *  段v-2 から引き継ぐ分:
 *  IDF の `DRAM_ATTR` / `ESP_DRAM_LOGx` が作る**孤児セクション** `.dram1.N`。
 *  意図は「キャッシュが止まっている間でも読める場所に置く」ことなので
 *  flash（XIP）へ流してはいけない。RAM 側（.data）で受ける。
 */
*(.dram1 .dram1.*)

/*
 *  ---- C++ グローバル/静的コンストラクタ表（.init_array + .ctors）----
 *
 *  走査は `esp/p4gfx/p4gfx_cxx_runtime.cpp` の `p4gfx_run_init_array()`
 *  （.init_array=前方／.ctors=後方）。**空（start==end）なら何もしない。**
 *
 *  なぜ両方を集めるか: S3 側（`m5/compat/cxx_runtime.cpp:93-99`）の実測で
 *  「xtensa-esp-elf esp-14.2.0 は `--enable-initfini-array` 無効＝`.ctors` に
 *  出る」ことが分かっている。**riscv32-esp-elf が同じとは限らない**ので
 *  どちらでも取りこぼさない形にしておく（どちらが空かは段T5 で数える）。
 *
 *  KEEP が要るのは `--gc-sections` に落とされないため。集めないと
 *  **孤児セクションとして ld が勝手な場所へ置く**（黙って動くが、
 *  走査できないので初期化されないまま使うことになる）。
 */
. = ALIGN(4);
__init_array_start = .;
KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
KEEP(*(.init_array))
__init_array_end = .;
__ctors_start = .;
KEEP(*(SORT_BY_INIT_PRIORITY(.ctors.*)))
KEEP(*(.ctors))
__ctors_end = .;
