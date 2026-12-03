/*
 *  seam-C3: イメージのエントリ（bootloader から最初に制御を受け取る場所）
 *
 *  型: esp/boot/seam_c6_entry.S。bootloader は set_cache_and_start_app の
 *  末尾で `(*entry)()` を呼ぶ。その entry を FMP3 の toppers_start ではなく
 *  本スタブに向ける（esp32c3_xip.ld の ENTRY(seam_c3_entry)）。やることは 2 つ:
 *
 *    1. 内蔵 USB-Serial/JTAG へ 1 文字出す（`-DSEAM_C3_ENTRY_MARK=<値>` 指定時のみ）。
 *       「bootloader は jump したが FMP3 が黙っている」ときに、どちらが黙って
 *       いるのかを切り分けるための最小の証拠。ここが出れば制御は FMP3 の
 *       イメージへ渡っている（syslog もカーネル初期化も通らない生の書込み）。
 *    2. toppers_start へ飛ぶ。
 *
 *  ---- C6 との違い ----
 *  (a) USJ のレジスタ番地が違う。C3 は 0x60043000（esp-idf
 *      components/soc/esp32c3/register/soc/reg_base.h の
 *      DR_REG_USB_SERIAL_JTAG_BASE。EP1=+0x0 / EP1_CONF=+0x4 は
 *      usb_serial_jtag_reg.h で確認）。C6 は 0x6000F000。
 *  (b) **C3 は IROM(0x42000000) と DROM(0x3C000000) が別空間**（C6/C5 は
 *      SOC_DROM_LOW==SOC_IROM_LOW、P4 は両方 0x40000000）。本スタブは
 *      esp32c3_xip.ld の `.text` 側（IROM）に置かれる。`.iram_text` という
 *      名前は P4 から引き継いだ「エントリ専用セクション」の目印で、実体が
 *      RAM か flash かは ld の配置で決まる（C6 の同ファイルの注記と同じ）。
 *  (c) **クロック昇圧スタブは持たない**。C6 は bootloader が 80MHz で渡して
 *      くるため昇圧が要ったが、C3 は段3 の実測で SOC_CLK_SEL=PLL /
 *      CPUPERIOD_SEL=160MHz だった（esp32c3.h の CORE_CLK_MHZ=160 と一致）。
 *      seam でも bootloader が同じ設定を残すかは段3b の実測で確かめること
 *      ——食い違えば C6 と同じ形で seam_c3_clk.c を足す。
 *
 *  toppers_start への飛び先は la+jr（auipc+jalr、+/-2GB）で書く。同一 flash
 *  領域内なら `j`（+/-1MB）でも届くはずだが、C6/P4 と同じ安全側に揃える。
 */

#define USJ_EP1                  0x60043000
#define USJ_EP1_CONF             0x60043004
#define USJ_WR_DONE              0x1
#define USJ_SERIAL_IN_DATA_FREE  0x2

	.section .iram_text,"ax",@progbits
	.align 4
	.global seam_c3_entry
	.type   seam_c3_entry, @function
seam_c3_entry:
#ifdef SEAM_C3_ENTRY_MARK
	/* USJ に 1 バイト出す（空き待ちは上限つき。出せなくても先へ進む） */
	li      t0, USJ_EP1_CONF
	li      t3, 0x00100000          /* 空きを待つ上限（永久ループにしない） */
1:	lw      t1, 0(t0)
	andi    t1, t1, USJ_SERIAL_IN_DATA_FREE
	bnez    t1, 2f
	addi    t3, t3, -1
	bnez    t3, 1b
	j       3f                      /* 待てなかった: 出力を諦めて先へ進む */
2:	li      t2, USJ_EP1
	li      t1, SEAM_C3_ENTRY_MARK
	sw      t1, 0(t2)
	li      t1, USJ_WR_DONE
	sw      t1, 0(t0)
3:
#endif /* SEAM_C3_ENTRY_MARK */
	la      t0, toppers_start
	jr      t0
	.size   seam_c3_entry, . - seam_c3_entry
