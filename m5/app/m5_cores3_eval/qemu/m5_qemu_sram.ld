/*
 *  リンカスクリプト（M5 表示スモーク QEMU ハーネス専用 / ESP32-S3 SRAM plain ELF）
 *
 *  S3（2026-07-21）に追加。存在理由：
 *    M5Unified（33 TU）を QEMU ハーネスへ足したところ、既定の
 *    `fmp3/target/esp32s3_devkitc_gcc/esp32s3_devkitc.ld`（IRAM 160k / DRAM 140k）
 *    では `.text` が **35,480 バイト溢れた**（実測）。
 *
 *  既定スクリプトを書き換えなかった理由（重要）:
 *    `esp32s3_devkitc.ld` は QEMU 機能テスト 51 件（scripts/run_tests_cmake.sh）が
 *    使う共有資産である。ここを触ると本作業単位と無関係なテストの配置が変わる。
 *    ⇒ **本ハーネス専用のコピー**を置き、既定スクリプトは無改変とする。
 *
 *  既定と違うのは MEMORY の 1 ブロックだけ（SECTIONS は完全に同一）。
 *    既定は「実機の 2nd stage bootloader が使う領域を避ける」ため
 *    IRAM ビュー上限を 0x403B9000 に、DRAM 下端を 0x3FC90000 に取って
 *    保守的に 160k+140k=300k しか使っていない。
 *    **本ハーネスは QEMU 専用（実機へ焼かない・ESP-IDF bootloader を経由しない）**
 *    なので、ESP-IDF の memory.ld.in が定義する物理 SRAM の全域
 *      SRAM_DRAM_START=0x3FC88000 〜 SRAM_IRAM_END=0x403CB700(=phys 0x3FCDB700)
 *      ＝ 0x53700 = 341,760 バイト
 *    を IRAM/DRAM で**非重複に**分割してよい。
 *    非重複の要件（iram_addr = dram_addr + 0x6F0000）は既定スクリプトの
 *    コメントどおり厳守する：
 *      IRAM 0x31700(=197.75k) = phys 0x3FC88000〜0x3FCB9700
 *                               （IRAM ビュー 0x40378000〜0x403A9700）
 *      DRAM 0x22000(=136k)    = phys 0x3FCB9700〜0x3FCDB700
 *    合計 341,760 = 物理 SRAM 全域ちょうど。重なりは無い。
 *
 *  S5（2026-07-21）に配分を微調整した。S3 時点は 197k+136k=340,992 で
 *    **768 バイトを使い残していた**うえ、S5 の一括採取ブロック（ヒープ
 *    high-water・I2C 走査・型判定）を足すと IRAM 余裕が 396B まで落ちた
 *    （実測 .text=201,332B）。使い残しを回収し、IRAM/DRAM の余裕を
 *    揃え直した。**S5 時点の実測**:
 *      .text 201,332B → IRAM 202,496B に 1,164B 余裕
 *      DRAM  138,020B → DRAM 139,264B に 1,244B 余裕
 *    余裕はなお薄い。ここへ何かを足すときは必ず
 *      xtensa-esp-elf-size -A build/m5_qemu/fmp
 *    で測り直し、この実測値を更新すること（推測で足さない）。
 *    S3-qemu-reachability.md §9-4 が予告していた制約が S5 で実際に発火した。
 *
 *  この配置は実機（seam XIP）には**一切影響しない**。seam は
 *    `fmp3/target/esp32s3_devkitc_gcc/esp32s3_xip.ld` を使う別系統である。
 */

OUTPUT_ARCH(xtensa)

MEMORY
{
    IRAM(rx)  : ORIGIN = 0x40378000, LENGTH = 0x33700
    DRAM(rw)  : ORIGIN = 0x3FCBB700, LENGTH = 0x20000
}

ENTRY(_start)

/*  以下 ROM シンボル束縛と SECTIONS は esp32s3_devkitc.ld と同一。 */
_xtos_ints_on                    = 0x40001bfc;
_xtos_set_interrupt_handler      = 0x40001c20;
_xtos_set_interrupt_handler_arg  = 0x40001c2c;
_xtos_set_exception_handler      = 0x40001c14;
_xtos_l1int_handler               = 0x40034eb8;
xtos_exc_handler_table            = 0x3fcedf68;
xthal_window_spill_nw             = 0x40053d60;

SECTIONS
{
    .kernel_vectors : ALIGN(1024)
    {
        KEEP(*(.kernel_vectors))
        . = ALIGN(4);
    } > IRAM

    .text : ALIGN(4)
    {
        *(.entry.text)
        *(.init.literal)
        *(.init)
        *(.literal .text .literal.* .text.*)
        . = ALIGN(4);
    } > IRAM

    .rodata : ALIGN(4)
    {
        *(.rodata .rodata.* .constdata .constdata.*)

        __init_array_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
        __ctors_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.ctors.*)))
        KEEP(*(.ctors))
        __ctors_end = .;

        . = ALIGN(4);
    } > DRAM

    __idata_start = .;
    .data : ALIGN(4)
    {
        __data_start = .;
        *(.data*)
        . = ALIGN(4);
    } > DRAM
    __idata_end = __idata_start + SIZEOF(.data);

    .bss : ALIGN(4)
    {
        __bss_start = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > DRAM

    .noinit (NOLOAD) : ALIGN(4)
    {
        __noinit_start = .;
        *(.noinit*)
        . = ALIGN(4);
        __noinit_end = .;
    } > DRAM
}
