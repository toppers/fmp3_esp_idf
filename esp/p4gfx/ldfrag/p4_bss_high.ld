/*
 *  seam-eth 構成の「追加出力セクション」（段 E-seam・2026-08-15）
 *  ============================================================================
 *  `esp32p4_xip.ld` の SECTIONS から `INCLUDE p4_bss_high.ld` で読まれる。
 *  既定（コメントだけ）は `fmp3/target/m5stamp_esp32p4_gcc/p4_bss_high.ld`。
 *
 *  **入れるものをアーカイブ名で限定している**のが要点である。
 *  `*(.bss.foo)` のような**名前**で書くと、他構成にも同名が現れた瞬間に
 *  黙って移動して golden が動く。だから名前ではなくアーカイブで切る。
 *  （そもそも本ファイル自体が seam-eth 構成でしか読まれないが、
 *   二重に安全側へ倒しておく。）
 *
 *  **ゼロクリアは start.S ではなく `software_init_hook` が行う**
 *  （`esp/p4shim/p4shim_misc.c`）。start.S がクリアするのは
 *  `__sbss_start..__sbss_end` と `__bss_start..__bss_end` だけで、
 *  ここはその外だからである。lwIP は memp/netif の静的変数がゼロで始まることを
 *  前提にしているので、**忘れると「起動はするが通信だけおかしい」形で壊れる**。
 */
.bss_high (NOLOAD) : ALIGN(16)
{
    __bss_high_start = ABSOLUTE(.);
    *liblwip.a:*(.bss .bss.* .sbss .sbss.* .scommon COMMON)
    *libeth.a:*(.bss .bss.* .sbss .sbss.* .scommon COMMON)
    . = ALIGN(16);
    __bss_high_end = ABSOLUTE(.);
} > RAM_HIGH
