/*
 *  ESP32-C3用リンカスクリプト（Direct Boot・XIP実行）
 *
 *  pico2_riscv（rpi_pico2.ld）のメモリマップをESP32-C3のDirect Boot
 *  流に変更したもの（espressif/esp32c3-direct-boot-exampleのld参照）：
 *    - フラッシュはROMブートローダのMMU設定により先頭から線形に
 *      二重マップされる（命令バス=IROM 0x42000000／データバス=DROM
 *      0x3C000000）．このため全フラッシュ常駐セクションで
 *      「VMAオフセット＝フラッシュオフセット（LMAオフセット）」を
 *      維持する必要がある．
 *    - LMAはDROM基準（0x3C000000起点）とする．cfgのpass1がシンボルの
 *      VMAでsrec（LMA）を引くため，.rodataはVMA==LMAが必須．
 *    - .textはDirect Bootマジック（.flash_header）・エントリ
 *      （.text.entry＝フラッシュ先頭+8）・コード本体を単一セクションに
 *      まとめる（セクション内ではVMA/LMAオフセットが常に一致するため，
 *      trap_vector_tableの256byteアラインが入ってもXIPが破綻しない）．
 *    - .dataはDROM側のロードアドレス（__idata_*）からRAMへstart.Sが
 *      コピーする．
 *
 *  RAMはROMブートローダの作業領域（SRAM後方）を避けて320KBに制限
 *  （direct-boot-exampleと同じ）．
 */

OUTPUT_ARCH(riscv)

/* esp-halのペリフェラル構造体インスタンス（SYSTIMER等．-Lで検索） */
INCLUDE esp32c3.peripherals.ld

MEMORY
{
    IROM(rx)  : ORIGIN = 0x42000000, LENGTH = 4096k
    DROM(r)   : ORIGIN = 0x3C000000, LENGTH = 4096k
    RAM(rwx)  : ORIGIN = 0x3FC80000, LENGTH = 320k
}

/*
 *  FMP3 の入口（chip_start.S の toppers_start）。出典 asp3 の
 *  `_flash_entry`（flash_header.S＝Direct Boot ヘッダ）は本構成では
 *  リンクしておらず、実体が無いため ld が
 *  `cannot find entry symbol _flash_entry` と警告して番地を捏造していた。
 *  C6 の esp32c6.ld も同じ変更を入れている（IMPORT_PROVENANCE.md）。
 *  Direct Boot ヘッダを要する配置は段3（実機）で作り直す。
 */
ENTRY(toppers_start)

SECTIONS
{
    /*
     *  Direct Bootマジック（+0）・エントリ（+8）・コード（IROMで
     *  XIP実行）．LMA＝DROMの先頭（フラッシュオフセット0）
     */
    .text : AT(ORIGIN(DROM)) {
        KEEP(*(.flash_header))     /* +0：マジックナンバー（8バイト） */
        KEEP(*(.text.entry))       /* +8：エントリ（j start） */
        . = ALIGN(256);            /* trap_vector_tableのアライン */
        *(.text*)
        /*
         *  IRAM_ATTR系関数（.iram1.N＝esp_hw_support/periph_ctrl.c等
         *  Wi-Fi統合ソース，.coexiram.N／.wifi0iram.N／.wifiextrairam.N／
         *  .wifiorslpiram.N／.wifirxiram.N／.wifislpiram.N／
         *  .wifislprxiram.N＝libcoexist.a/libnet80211.a/libpp.a等の
         *  blobが要求する高速実行用セクション．esp_wifi.cmakeでリンク
         *  対象になった.aファイルをobjdump -hで全数走査して確認した
         *  一覧．本ldは独立したIRAM領域を持たないDirect Boot XIP構成の
         *  ため，通常コードと同じくIROMへ収容する＝実行速度上の
         *  最適化は失うが機能上は問題ない）
         */
        *(.iram1 .iram1.*)
        *(.coexiram .coexiram.*)
        *(.wifi0iram .wifi0iram.*)
        *(.wifiextrairam .wifiextrairam.*)
        *(.wifiorslpiram .wifiorslpiram.*)
        *(.wifirxiram .wifirxiram.*)
        *(.wifislpiram .wifislpiram.*)
        *(.wifislprxiram .wifislprxiram.*)
        . = ALIGN(16);
    } > IROM
    _irom_size = SIZEOF(.text);

    /*
     *  .rodataはDROM（データバス側のフラッシュマッピング）に置く．
     *  VMA＝ORIGIN(DROM)＋フラッシュオフセット＝LMA（VMA==LMA）
     */
    .rodata ORIGIN(DROM) + _irom_size : AT(ORIGIN(DROM) + _irom_size) {
        /*
         *  cfg が生成する `_kernel_*` の読み取り専用データを丸ごと守る
         *  （C6 の esp32c6_xip.ld と同じ理由・同じ規則）。
         *  `-ffunction-sections -fdata-sections` かつ `--gc-sections`
         *  （target.cmake）の下では、参照する者がいなくなったセクションが
         *  gc で落ちる。`--undefined=_kernel_*_table` は名前を先に知って
         *  いる 4 本にしか効かず、`_kernel_p_inh_table` やアプリ依存の名前
         *  （ALM3 等）は列挙できないので KEEP で防ぐ。
         *  実測（2026-09-23）: これが無いと cfg パス3 が
         *  `E_SYS: symbol '_kernel_p_inh_table' not found` で落ちる。
         */
        KEEP(*(.rodata._kernel_* .srodata._kernel_*))
        *(.rodata .rodata.*)
        *(.srodata .srodata.*)
        /*
         *  .rodata_wlog_{debug,error,info,verbose,warning}.N（Wi-Fi
         *  blob／esp-halのログ文字列圧縮用セクション．ESP_LOGx系
         *  マクロがフォーマット文字列を専用セクションへ切り出す
         *  最適化．内容は定数文字列のため.rodata同様DROMへ収容する．
         *  接尾辞はobjdump -hでの全数走査により確認済み）
         */
        *(.rodata_wlog_*)
        . = ALIGN(16);
    } > DROM

    /*
     *  Main DATA section (RAM)
     *
     *  LMAは.rodataの直後（DROM基準）を明示する（.dataが空のときに
     *  LMAがVMA（RAM）へ落ちてフラッシュイメージが巨大化するのを
     *  防ぐ）．
     */
    .data : AT(LOADADDR(.rodata) + SIZEOF(.rodata)) ALIGN(8) {
        __data_start = .;
        LONG(0)     /* 番兵（.dataが空だとldがAT指定を無視しLMAがRAMに落ちるため） */
        *(.data*)
        /*
         *  FMP3 のクラス別データ（PCB/TCB/SEMCB 等，初期値つき）。
         *  入力規則が無いと orphan になり，`.data` の直後へ独立した
         *  PROGBITS として置かれる一方，起動時のコピー範囲
         *  `__idata_start..__idata_end`（= LOADADDR(.data)+SIZEOF(.data)）
         *  にも `.bss` のゼロ初期化にも入らず，**初期値が一度もコピー
         *  されないまま実行される**。C6 の esp32c6.ld が最終レビューで
         *  同型の欠陥を是正しており（IMPORT_PROVENANCE.md），C3 でも
         *  実測で再現した（2026-09-23: `.kernel_data_CLS_PRC1` が
         *  0x3fc80010 に 0x150 バイトで独立し，`_kernel_pcb_prc1`
         *  = 0x3fc800ac がコピー範囲 0x3c003bb0..0x3c003bc0 の外にあった）。
         */
        *(.kernel_data_CLS_*)
        /*
         *  .dram1.N（DRAM_ATTR変数．IRAM_ATTR関数と対の初期化済み
         *  データ．本ldは独立したDRAM専用領域を持たないため通常の
         *  .dataと同じくRAMへ収容する）
         */
        *(.dram1 .dram1.*)
        . = ALIGN(8);
        __global_pointer$ = . + 0x800;
        *(.sdata .sdata.*)
        /*
         *  TLS(スレッドローカルストレージ)初期化イメージ．
         *  init_additional_regs_start_r（asp3_coreのarch/riscv_gcc/
         *  esp32c3/chip_asm.inc）がタスク実行開始時にここから読み出し，
         *  タスクスタック最下位へコピーする．本ldは.dataと同じ
         *  DROM→RAMコピー機構（__idata_*）をそのまま使うため，.data
         *  出力セクションの一部として同時にコピーされる（独立したロード
         *  処理は追加しない）．
         */
        . = ALIGN(8);
        _thread_local_data_start = .;
        *(.tdata .tdata.*)
        _thread_local_data_end = .;
        . = ALIGN(4);
    } > RAM
    /*
     *  ROM化コピー元はDROM側のアドレスで取る（start.Sはデータバス
     *  経由で読み出すため）．LMAをDROM基準にしているため，LOADADDRが
     *  そのままDROM側アドレスになる．
     */
    __idata_start = LOADADDR(.data);
    __idata_end = __idata_start + SIZEOF(.data);

    /* MAIN BSS SECTION */
    .bss (NOLOAD) : ALIGN(4) {
        __bss_start = .;
        /*
         *  __sbss_start/__sbss_end（C6 と同じ欠落。fmp3_core 共通の
         *  chip_start.S が sbss と bss を別々にゼロクリアするため両
         *  シンボルが要る。本 ld は sbss を独立領域に分けず .bss の
         *  先頭にまとめて置くだけなので、境界を __bss_start と同じ
         *  位置に取る＝sbss 範囲は空とし、実体は後続の bss クリアで
         *  一緒にゼロ化される。出典 asp3 の crt0 は sbss/bss を分けて
         *  クリアしないため、これらのシンボル自体が出典側に無かった。
         *  同じ対処は esp32c3_xip.ld と m5nanoc6_gcc/esp32c6.ld に既にある）
         */
        __sbss_start = .;
        __sbss_end = .;
        *(.sbss .sbss.*)
        *(.bss*)
        *(COMMON)
        /*
         *  FMP3 のクラス別スタック．入力規則が無いと orphan になり，
         *  .data の直後（PROGBITS）として配置されてロードイメージに
         *  無駄に含まれる上，コピーもゼロ初期化も対象にならない．
         *  スタック初期値は不要なので .bss（NOLOAD）側へ入れる．
         */
        *(.stack_CLS_*)
        . = ALIGN(4);
        __bss_end = .;
    } > RAM

    /*
     *  TLS(スレッドローカルストレージ)テンプレートのBSS部分の境界
     *  シンボル（サイズ計算専用．NOLOADのため内容は読まない．
     *  init_additional_regs_start_rはこのサイズ分だけタスクスタック
     *  最下位をゼロ埋めする）．
     */
    .tbss (NOLOAD) : ALIGN(8) {
        _thread_local_bss_start = .;
        *(.tbss .tbss.*)
        *(.tcommon)
        _thread_local_bss_end = .;
    } > RAM
}
