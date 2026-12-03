/*
 *  TOPPERS/FMP3 ESP32-S3 移植 — LCD_CAM + GDMA で画素を運ぶ（G-3c）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  ============================================================================
 *  設計メモ（2026-07-22）— AC は 非公開作業記録/20260722-g3-camera/AC-G3c.md
 *  ============================================================================
 *
 *  【ここまでで確定していること】
 *   - GDMA は動く（G-1: M2M・連鎖ディスクリプタ・EOF 割込みとも PASS）
 *   - 割込みシムは動く（`esp_intr_alloc_intrstatus`）
 *   - `ESP_INTR_FLAG_IRAM` は不要（m5 構成に cache 無効期間が無いことを ELF で実測）
 *   - センサは PCLK を出す（G-3b: `0x25=0x0f` ＋ `0x1a` bit0=0、可逆性まで確認）
 *   - ピン表は回路図で一次確認済。`pin_pwdn=-1`、XCLK は外部 20MHz 固定
 *
 *  【意図的な限定：フレーム全体を取らない】
 *  GC0308 の**既定の出力サイズが分かっていない**。VGA なら 640×480×2 = 614,400 B で
 *  **内蔵 DRAM の空き 187,800 B に入らない**。解像度を落とすにはレジスタ表が要る。
 *  ⇒ **先頭 N(=4096) バイトだけ取る。** ディスクリプタを N バイト分しか張らなければ
 *  GDMA はそこで止まる。**データ経路が本当にバイトを運ぶか**が確かめられればよい。
 *  **「フレームが取れた」とは書かない。「画像として正しい」とも書かない。**
 *
 *  【何をもって「運んだ」と言うか】
 *  バッファを既知パターン(0xA5)で埋めてから取得し、**変化したか**を見る。さらに:
 *   - **negative control を先に**: CAM を start せずに待ち、**変化しないこと**
 *   - **可逆性**: ストリームを OFF に戻すと**再び変化しないこと**
 *   - 変化したバイトが**全部同じ値ではない**こと（固定電位を「取れた」と言わないため）
 *  G-3b で「戻して止まる」まで見て因果を確定させた論法をここでも使う。
 *
 *  【レジスタ（一次情報。推測しない）】
 *    reg_base.h:58     DR_REG_LCD_CAM_BASE = 0x60041000
 *    lcd_cam_reg.h:92  CAM_CTRL = +0x04 / :178 CAM_CTRL1 = +0x08
 *      CAM_STOP_EN=BIT(0) CAM_UPDATE=BIT(4) CAM_BYTE_ORDER=BIT(5) CAM_BIT_ORDER=BIT(6)
 *      CAM_VS_EOF_EN=BIT(8) CAM_CLK_SEL=[1:0] CAM_VSYNC_FILTER_EN=BIT(23)
 *      CAM_2BYTE_EN=BIT(24) CAM_HSYNC_INV=BIT(26) CAM_VSYNC_INV=BIT(27)
 *      CAM_VH_DE_MODE_EN=BIT(28) CAM_START=BIT(29) CAM_RESET=BIT(30)
 *      CAM_REC_DATA_BYTELEN=[15:0]
 *    system_reg.h:314/576  SYSTEM_LCD_CAM_CLK_EN / _RST = BIT(8)
 *    gdma_channel.h:16     SOC_GDMA_TRIG_PERIPH_LCD0 = 5  ← GDMA peri_sel の値
 *
 *  GDMA チャネルは M2M と同じ ch0 を使い回す（M2M 試験の**後**に再設定する）。
 */

#include <kernel.h>
#include <sil.h>

#include <stdint.h>
#include <string.h>
#include <esp_rom_sys.h>		/* esp_rom_delay_us（自己検査の摂動に使う） */

#include "m5_gdma_guard.h"		/* m5_gdma_ch0_snapshot（2026-08-01 に本ファイルと同じ m5/drivers/ へ） */

extern void m5_log_now(const char *msg);
/*  [HB] の UART 出力回数（m5_diag.c）。2.5ms の余裕を食う最有力候補なので、
 *  ストリーミング区間中に何回出たかを数える（実機 p12b の指摘 2 の仮説検証）。 */
extern unsigned int m5_hb_prints_get(void);
extern void m5_log_now_u32(const char *msg, unsigned int v);

/*  GC0308 SCCB（m5/shim/m5_gc0308.cpp）。ストリームの ON/OFF に使う。 */
extern bool_t m5_gc0308_write_reg(unsigned int addr, unsigned int reg, unsigned int val);

/*  G-3d: 320×240 RGB565 の初期化レジスタ列を適用する（vendored 表）。
 *  戻り値 false は途中で SCCB 書込みが失敗したこと（fail-closed）。 */
extern bool_t m5_gc0308_apply_320x240_rgb565(unsigned int addr,
					unsigned int *n_written, unsigned int *n_delay);

/*  G-4d: カラーバー positive control でレジスタを read-modify-write する。 */
extern bool_t m5_gc0308_read_reg(unsigned int addr, unsigned int reg, unsigned int *out);

/*
 *  §38（2026-07-27）追補: 診断が借りる **GDMA ch0** の「触る前」値を撮る
 *  （実体・冪等性とも `m5/drivers/m5_gdma_guard.c m5_gdma_ch0_snapshot`。
 *  2026-08-01 に `m5_gdma_m2m.c` から分離——本ファイルの `m5_cam_capture_try()`
 *  からも呼ぶ必要があるため。宣言は上の `m5_gdma_guard.h` 経由）。
 *  【なぜここにも置くか】既存の呼び出しは `m5_gdma_m2m_bringup()` 入口（M2M 試験が
 *  ch0 の最初の利用者である前提）だけだった＝**実行順序依存**。カメラ診断が
 *  先に走る構成でも撮れるよう、本関数（ch0 のもう一つの利用者）の入口でも呼ぶ。
 *  2 度目の呼び出しは無視される（`gdma_ch0_have` フラグで冪等・上書きしない）ので、
 *  M2M が先でもカメラが先でも安全。
 *  宣言だけならコード生成は無い＝既定 m5 ビルド（`M5_SDSPI` 無し）はバイト不変。
 */

#define GC0308_ADDR			0x21U
#define GC_REG_OUTPUT_EN	0x25U		/* 出典は m5_sensors.cpp の G-3b コメント */
/*  GC0308 の 0x2e。bit0 = カラーバー test pattern。
 *  出典: esp32-camera sensors/private_include/gc0308_regs.h:64,134-135
 *        （`OUT_CTRL` / `COLORBAR_ENABLE`）、sensors/gc0308.c:344-353。
 *  本ポートの vendored ヘッダでは `GC0308_REG_DEBUG_MODE`（m5/shim/vendor/gc0308/
 *  gc0308_regs.h:21）と同じレジスタ。 */
#define GC_REG_DEBUG_MODE	0x2EU

/*
 *  ---- GPIO マトリクス入力選択（信号 n → GPIO_FUNC_IN_SEL[n]）----
 *  gpio_reg.h:2669  GPIO_FUNC0_IN_SEL_CFG_REG = 0x60004000 + 0x154（信号 n → +n*4）
 *    [5:0] = GPIO 番号 / bit6 = FUNC_IN_INV_SEL（反転）/ bit7 = SIG_IN_SEL（マトリクス経由）
 */
#define GPIO_FUNC_IN_SEL	((volatile uint32_t *)(uintptr_t)0x60004154U)
#define IN_SEL_USE_MATRIX	(1U << 7)
#define IN_SEL_INVERT		(1U << 6)	/* gpio_reg.h:2676 GPIO_FUNC0_IN_INV_SEL */
#define VSYNC_PIN			46U

/*  ---- GDMA（G-1 と同じ定義。ch0 を使い回す） ---- */
#define GDMA_BASE			0x6003F000U
#define GDMA_CH_STRIDE		0xC0U
#define GDMA_R(ch, off)		((uint32_t *)(uintptr_t)(GDMA_BASE + (ch) * GDMA_CH_STRIDE + (off)))
#define GDMA_MISC_CONF		((uint32_t *)(uintptr_t)(GDMA_BASE + 0x3C8U))
#define OFF_IN_CONF0		0x00U
#define OFF_IN_CONF1		0x04U		/* gdma_reg.h:49 */
#define OFF_IN_INT_RAW		0x08U
#define OFF_IN_INT_ENA		0x10U
#define OFF_IN_INT_CLR		0x14U
#define OFF_IN_LINK			0x20U
#define OFF_IN_STATE		0x24U		/* gdma_reg.h:475（dscr_addr[17:0]/状態） */
#define OFF_IN_SUC_EOF_DES	0x28U		/* gdma_reg.h:495（EOF を打った desc の番地） */
#define OFF_IN_PERI_SEL		0x48U
#define BIT_IN_RST			(1U << 0)
#define BIT_INDSCR_BURST	(1U << 2)	/* gdma_reg.h:32  INDSCR_BURST_EN_CH0 */
#define BIT_IN_DATA_BURST	(1U << 3)	/* gdma_reg.h:25  IN_DATA_BURST_EN_CH0 */
#define BIT_MEM_TRANS_EN	(1U << 4)
#define BIT_IN_CHECK_OWNER	(1U << 12)	/* gdma_reg.h:59  IN_CHECK_OWNER_CH0（CONF1） */
#define BIT_IN_SUC_EOF		(1U << 1)
#define BIT_INLINK_STOP		(1U << 21)	/* gdma_reg.h:456 */
#define BIT_INLINK_START	(1U << 22)
#define BIT_GDMA_CLK_EN		(1U << 4)
#define LINK_ADDR_MASK		0x000FFFFFU

#define GDMA_PERI_LCD0		5U			/* SOC_GDMA_TRIG_PERIPH_LCD0 */
#define CAM_CH				0U

/*  ---- LCD_CAM ---- */
#define LCDCAM_BASE			0x60041000U
#define LCDCAM_CAM_CTRL		((uint32_t *)(uintptr_t)(LCDCAM_BASE + 0x04U))
#define LCDCAM_CAM_CTRL1	((uint32_t *)(uintptr_t)(LCDCAM_BASE + 0x08U))
/*
 *  2026-07-22 修正: ビットの**帰属レジスタ**を取り違えていた。
 *  ヘッダの `CAM_CTRL_REG`(:92) と `CAM_CTRL1_REG`(:178) の境界で仕分けると:
 *    CAM_CTRL (+0x04): STOP_EN(0) VSYNC_FILTER_THRES[3:1] UPDATE(4) BYTE_ORDER(5)
 *                      BIT_ORDER(6) LINE_INT_EN(7) VS_EOF_EN(8)
 *                      CLKM_DIV_NUM[16:9] ... **CLK_SEL[30:29]**
 *    CAM_CTRL1(+0x08): REC_DATA_BYTELEN[15:0] VSYNC_FILTER_EN(23) 2BYTE_EN(24)
 *                      HSYNC_INV(26) VSYNC_INV(27) VH_DE_MODE_EN(28)
 *                      START(29) RESET(30) AFIFO_RESET(31)
 *  初版は `VSYNC_FILTER_EN` を **CAM_CTRL 側**へ書いてしまい、その結果
 *  **`CAM_CLK_SEL` が 0 のまま**だった。ヘッダ自身が
 *  「**0: Clock source is disabled**」と書いており、モジュールのクロックが
 *  止まっていた（実測 `CAM_CTRL=0x00800010`）。
 */
/*  CAM_CTRL 側  */
#define CAM_STOP_EN			(1U << 0)
#define CAM_UPDATE			(1U << 4)
#define CAM_BYTE_ORDER		(1U << 5)
/*  VS_EOF_EN=0 が正しい: 「1=CAM_VSYNC が in_suc_eof を作る／
 *  0=in_suc_eof は REC_DATA_BYTELEN で決まる」（ヘッダ :138-139）。
 *  本試験は「先頭 N バイト取得」なので **0（既定）のまま**にする。 */
#define CAM_VS_EOF_EN		(1U << 8)
#define CAM_CLKM_DIV_NUM_S	9			/* [16:9] */
#define CAM_CLK_SEL_S		29			/* [30:29] 0=disabled/1=XTAL/2=PLL_D2/3=PLL_F160M */
/*  CAM_CTRL1 側  */
#define CAM_VSYNC_FILTER_EN	(1U << 23)
#define CAM_2BYTE_EN		(1U << 24)
#define CAM_HSYNC_INV		(1U << 26)
#define CAM_VSYNC_INV		(1U << 27)
#define CAM_VH_DE_MODE_EN	(1U << 28)
#define CAM_START			(1U << 29)
#define CAM_RESET			(1U << 30)
#define CAM_AFIFO_RESET		(1U << 31)
/*  G-4d 追加（すべて lcd_cam_reg.h の現物で確認） */
#define CAM_VSYNC_FILTER_THRES_S	1	/* :107 CAM_CTRL[3:1] */
#define CAM_BIT_ORDER		(1U << 6)	/* :125 CAM_CTRL */
#define CAM_LINE_INT_EN		(1U << 7)	/* :133 CAM_CTRL */
#define CAM_CLK_INV			(1U << 22)	/* :198 CAM_CTRL1 */
#define CAM_DE_INV			(1U << 25)	/* :219 CAM_CTRL1 */
#define LCDCAM_CAM_RGB_YUV	((uint32_t *)(uintptr_t)(LCDCAM_BASE + 0x0CU))	/* :271 */
#define LCDCAM_LC_INT_RAW	((uint32_t *)(uintptr_t)(LCDCAM_BASE + 0x68U))	/* :944 */
#define LCDCAM_LC_INT_ENA	((uint32_t *)(uintptr_t)(LCDCAM_BASE + 0x64U))	/* :911 */
#define LCDCAM_LC_INT_CLR	((uint32_t *)(uintptr_t)(LCDCAM_BASE + 0x70U))	/* :1010 */
#define LC_CAM_VSYNC_INT	(1U << 2)	/* :962 CAM_VSYNC_INT_RAW */

/*  IO_MUX（io_mux_reg.h:200 の GPIO0=+0x04 から 4 バイト刻み。実測で :378/:414/:418 と一致） */
#define IOMUX_REG(pin)		((uint32_t *)(uintptr_t)(0x60009000U + 0x04U + (uint32_t)(pin) * 4U))
#define IOMUX_FUN_PD		(1U << 7)	/* io_mux_reg.h FUN_PD  */
#define IOMUX_FUN_PU		(1U << 8)	/* io_mux_reg.h FUN_PU  */
#define IOMUX_FUN_IE		(1U << 9)	/* io_mux_reg.h FUN_IE  */
#define IOMUX_MCU_SEL_S		12			/* io_mux_reg.h MCU_SEL_S */
#define IOMUX_MCU_SEL_M		(7U << 12)
#define PIN_FUNC_GPIO		1U			/* io_mux_reg.h:140 */

#define SYS_PERIP_CLK_EN1	((uint32_t *)(uintptr_t)0x600C001CU)
#define SYS_PERIP_RST_EN1	((uint32_t *)(uintptr_t)0x600C0024U)
#define SYS_LCDCAM_BIT		(1U << 8)

/*
 *  取得長。フレーム全体ではない（設計メモ参照）。内蔵 SRAM に置く。
 *
 *  2026-07-22 修正: 初版は 4096 にしたが、**ディスクリプタの size フィールドは
 *  12bit（最大 4095）**なので `4096 & 0xFFF = 0` となり、DMA が「長さ 0」を受け取って
 *  何もしなかった（実測 `rx_desc.dw0=0xc0000000`＝size=0・owner=1 のまま。
 *  `build/g3c/s6c-run1.log`）。**2048 へ下げる。**
 *  G-1 の M2M は 256 だったので露出しなかった。
 */
#define CAP_LEN				2048U
#define CAP_FILL			0xA5U

struct cap_desc {
	uint32_t	dw0;
	void		*buffer;
	void		*next;
} __attribute__((aligned(4)));

static struct cap_desc	cap_rx_desc __attribute__((aligned(4)));
static uint8_t			cap_buf[CAP_LEN] __attribute__((aligned(4)));

/*
 *  ============================================================================
 *  G-4d（2026-07-24）: フルフレーム捕捉 — esp32-camera `ll_cam.c` の忠実移植
 *  ============================================================================
 *  AC は `非公開作業記録/20260724-camera-fullframe/AC.md`（実装前に commit 済 79e77a3）
 *
 *  出所（一次情報。行番号は現物で確認した）:
 *    espressif/esp32-camera @ 202df95d7b1dc72e9303ad78f47b8dc9f339e6a1
 *      target/esp32s3/ll_cam.c   … dma_reset(73-96) / start(152-181) /
 *                                   config(315-372) / set_pin(384-418) /
 *                                   calc_rgb_dma(460-534) / do_vsync(448-453)
 *      driver/cam_hal.c          … allocate_dma_descriptors(437-454) /
 *                                   cam_dma_config(456-534) / cam_task(266-435)
 *  逐語のコード移植ではなく**手順の移植**なので、本ファイルは TOPPERS ライセンスの
 *    ままとする（Apache-2.0 のコード断片は持ち込んでいない）。上流の**手順と定数**を
 *    参照した箇所には行番号を残す。逐語で持ち込む必要が出たら
 *    `m5/shim/vendor/gc0308/` と同じく SPDX ヘッダ＋出所を明記した別ファイルにすること。
 *
 *  【G-4a/G-4c の壁がなぜ解けるか（レビュー §B）】
 *   (1) desc を**循環リング**にする（`empty`=次・NULL 終端なし・全 desc eof=0/owner=1）
 *   (2) `conf1.in_check_owner = 0`（DMA が owner を見ない＝2 周目以降も前進する）
 *   (3) **EOF を必ず desc 境界に一致**させる（`rec_data_bytelen+1` を node の整数倍に）
 *   (4) **自傷をやめる**。G-4a は最初のチャンク EOF で break して即 CAM_START を
 *       落としていた（`m5_cam_capture.c:297-303`）。inlink desc の eof ビットは
 *       **HW が書く出力**であって終端指定ではない（上流は全 desc eof=0 で確保）。
 *   (5) フレーム終端は **VSYNC** で判定する（チャンク EOF では判定しない）
 *
 *  【サイズ（`ll_cam_calc_rgb_dma` を 320×240 RGB565 で手計算）】
 *    line_width = 640、node_max = 4092（`ll_cam.h:76`）
 *    → node_size = 3840（640 で割り切れる最大値。6 ライン/本、240%6=0）
 *  上流既定の `CONFIG_CAMERA_DMA_BUFFER_SIZE_MAX` = 32768 だと
 *    half=15360・desc 8 本・作業バッファ **30,720B** になるが、**本ポートの内蔵 DRAM
 *    空きは 30,200B しかない**（`esp32s3_xip_m5.ld:36` の 0x43700 と現在の
 *    `_diag_noinit_end` から実測）。⇒ **16384**（Kconfig の range 8192..32768 内）を
 *    採り、上流の式をそのまま適用する:
 *      half_buffer_max = 8192 → half = (8192/3840)*3840 = 7680（12 ライン・240%12=0）
 *      dma_buffer      = (16384/7680)*7680 = 15360 → desc 4 本・half は 2 面
 *      rec_data_bytelen = 7679、1 フレーム = 153600/7680 = **20 チャンク**
 *    「EOF が desc 境界に落ちる」という核心条件は保たれる（7680 = 3840 × 2）。
 *    20fps なら EOF 間隔 2.5ms・リングは 2 面＝5ms 分。コピーは 7,680B（数十 µs）。
 */
#define FRAME_W			320U
#define FRAME_H			240U
#define FRAME_LINE		(FRAME_W * 2U)					/* 640（RGB565） */
#define FRAME_BYTES		(FRAME_W * FRAME_H * 2U)		/* 153600 */

#define CAM_NODE_SIZE	3840U							/* node_size（6 ライン） */
#define CAM_NDESC		4U								/* dma_node_cnt */
#define CAM_DMA_BUFSZ	(CAM_NODE_SIZE * CAM_NDESC)		/* dma_buffer_size = 15360 */
#define CAM_HALF_SIZE	7680U							/* dma_half_buffer_size */
#define CAM_HALF_CNT	(CAM_DMA_BUFSZ / CAM_HALF_SIZE)	/* dma_half_buffer_cnt = 2 */
#define CAM_CHUNKS		(FRAME_BYTES / CAM_HALF_SIZE)	/* 20 チャンク/フレーム */
#define CAM_REC_LEN		(CAM_HALF_SIZE - 1U)			/* rec_data_bytelen = 7679 */

/*  NC 用: desc 境界に合わない値（G-4c の壁と同じ設定）。 */
#define CAM_REC_NC		2047U

#ifdef M5_CAM_FB_PSRAM
/*
 *  ============================================================================
 *  段Y（2026-07-28）: `frame_buf` を **PSRAM へ置く**
 *  ============================================================================
 *  【なぜ】カメラの静的バッファは合計 172,520 B（リンカ実測: カメラ ON で
 *  `region 'DRAM' overflowed by 124232 bytes`）。内蔵 DRAM の空きは 48,288 B しかない。
 *  `frame_buf`(153,600) **だけ**を PSRAM へ出せば残りは 18,920 B で収まる
 *  （実測に基づく計算: 153,600 − 124,232 = **29,368 B の余裕**）。
 *  `cam_dma_buf` は **内蔵 DRAM に残す**——そちらを動かすと GDMA の ext-mem 制約
 *  （未知2）を持ち込むことになり、**1 因子でなくなる**。
 *
 *  【番地を焼き込まない】map 先は rodata 次第で動く（段階1→2b-1 で実際に
 *  `0x3c120000`→`0x3c130000` へ動いた）。⇒ `m5_psram_window()` から**実行時に取る**。
 *
 *  【束縛を取りこぼさない構造】`frame_buf` を**マクロ**にして、
 *  **すべての参照（21 箇所）が必ず `cam_fb()` を通る**ようにした。
 *  ⇒ 「ここで束縛し忘れた」という経路が**原理的に作れない**。
 *  21 箇所を書き換えないので、既存コードの読み方も変わらない。
 *
 *  【束縛できなかったとき】**黙って代替バッファを使わない**。
 *  代替を DRAM に置けば、そもそも PSRAM へ出した意味が消える（DRAM が足りない）。
 *  ⇒ `NULL` を返して**大きな音で落ちる**（`CPU EXCEPTION` + `EXCVADDR=0`）。
 *  併せて `psfb` 判定を出すので、**落ちる前にログで分かる**。
 */
extern int	m5_psram_window(uint32_t *base, uint32_t *len);

static uint8_t	*cam_fb_p;
static int		cam_fb_state;		/* 0=未束縛 1=PSRAM へ束縛 2=失敗 */
static uint32_t	cam_fb_addr;		/* 束縛した番地（判定で出す） */

static uint8_t *
cam_fb(void)
{
	if (cam_fb_state == 0) {
		uint32_t	base = 0U, len = 0U;

		if ((m5_psram_window(&base, &len) != 0) && (len >= (uint32_t) FRAME_BYTES)) {
			cam_fb_p     = (uint8_t *)(uintptr_t) base;	/* 窓の先頭 */
			cam_fb_addr  = base;
			cam_fb_state = 1;
		}
		else {
			cam_fb_state = 2;		/* NULL のまま返す＝落ちる（黙らせない） */
		}
	}
	return(cam_fb_p);
}

/*  束縛の結果を外から判定する口（`m5_sensors.cpp` から呼ぶ）。 */
int			m5_cam_fb_verdict(uint32_t *addr);
int
m5_cam_fb_verdict(uint32_t *addr)
{
	(void) cam_fb();			/* 問われた時点で束縛を試みる */
	if (addr != NULL) { *addr = cam_fb_addr; }
	return(cam_fb_state);
}

/*  前方宣言（定義は getter の直後。呼出しは m5_cam_capture_try の先頭）。 */
void		m5_cam_fb_wb_check(void);

#define frame_buf	(cam_fb())
#else
static uint8_t			frame_buf[FRAME_BYTES] __attribute__((aligned(4)));
#endif /* M5_CAM_FB_PSRAM */
/*  DMA 作業バッファ。フレームバッファへ**直接** desc を張らない（上流 cam_hal.c:521-531）。 */
static uint8_t			cam_dma_buf[CAM_DMA_BUFSZ] __attribute__((aligned(4)));
static struct cap_desc	cam_desc[CAM_NDESC] __attribute__((aligned(4)));

#define DESC_DW0(size, len, eof, owner)	\
	(((uint32_t)(size) & 0xFFFU) | (((uint32_t)(len) & 0xFFFU) << 12) \
	 | ((uint32_t)(eof) << 30) | ((uint32_t)(owner) << 31))

/*
 *  バッファを既知パターンで埋め、GDMA を張って一定時間待つ。
 *  戻り値: 初期パターンから**変化したバイト数**。
 *  `start_cam` が false のときは CAM を起動しない（negative control 用）。
 */
static unsigned int
cap_once(bool_t start_cam, unsigned int *n_distinct)
{
	unsigned int	i, nchg = 0U, spin;
	uint8_t			seen0;
	bool_t			differ = false;

	memset(cap_buf, CAP_FILL, CAP_LEN);

	/*  GDMA RX を LCD_CAM(peri 5) へ繋ぐ。M2M ではないので mem_trans_en は落とす。 */
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_CONF0),
				sil_rew_mem(GDMA_R(CAM_CH, OFF_IN_CONF0)) | BIT_IN_RST);
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_CONF0),
				sil_rew_mem(GDMA_R(CAM_CH, OFF_IN_CONF0)) & ~(BIT_IN_RST | BIT_MEM_TRANS_EN));
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_PERI_SEL), GDMA_PERI_LCD0);

	/*  ディスクリプタは CAP_LEN バイト 1 本だけ。GDMA はここで止まる。 */
	cap_rx_desc.dw0    = DESC_DW0(CAP_LEN, 0U, 1U, 1U);
	cap_rx_desc.buffer = cap_buf;
	cap_rx_desc.next   = NULL;

	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_INT_CLR), 0xFFFFFFFFU);
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_LINK),
				(((uint32_t)(uintptr_t)&cap_rx_desc) & LINK_ADDR_MASK) | BIT_INLINK_START);

	if (start_cam) {
		uint32_t	c = sil_rew_mem(LCDCAM_CAM_CTRL1);

		c |= CAM_START;
		sil_wrw_mem(LCDCAM_CAM_CTRL1, c);
		sil_wrw_mem(LCDCAM_CAM_CTRL, sil_rew_mem(LCDCAM_CAM_CTRL) | CAM_UPDATE);
	}

	/*  上限を切って待つ（無限ループにしない）。 */
	for (spin = 0U; spin < 3000000U; spin++) {
		if ((sil_rew_mem(GDMA_R(CAM_CH, OFF_IN_INT_RAW)) & BIT_IN_SUC_EOF) != 0U) {
			break;
		}
	}

	if (start_cam) {
		sil_wrw_mem(LCDCAM_CAM_CTRL1,
					sil_rew_mem(LCDCAM_CAM_CTRL1) & ~CAM_START);
		sil_wrw_mem(LCDCAM_CAM_CTRL, sil_rew_mem(LCDCAM_CAM_CTRL) | CAM_UPDATE);
	}

	/*  変化したバイト数と、「全部同じ値ではないか」を数える。 */
	seen0 = cap_buf[0];
	for (i = 0U; i < CAP_LEN; i++) {
		if (cap_buf[i] != (uint8_t) CAP_FILL) {
			nchg++;
		}
		if (cap_buf[i] != seen0) {
			differ = true;
		}
	}
	if (n_distinct != NULL) {
		*n_distinct = differ ? 2U : 1U;	/* 2 以上あるか／1 種類しかないか */
	}
	return(nchg);
}

/*
 *  ============================================================================
 *  G-4d: `ll_cam.c` 忠実移植によるフルフレーム捕捉（ISR 不要・ポーリング）
 *  ============================================================================
 *  G-4a の版（連鎖 40 本・最終 desc だけ eof=1・最初の EOF で break して
 *  CAM_START を落とす）は削除した。あれは**自傷**を含んでいた（上記 (4)）。
 */

/*  1 フレーム捕捉の結果（観測事実だけを持つ。解釈は判定側で書く）。 */
struct cam_frame_stat {
	uint32_t	len;			/* フレームバッファへコピーしたバイト数 */
	uint32_t	neof;			/* チャンク EOF の回数                  */
	uint32_t	novf;			/* フレームバッファ超過で打ち切った回数  */
	uint32_t	end_vsync;		/* 1 = VSYNC で終わった / 0 = 上限で抜けた */
	uint32_t	start_vsync;	/* 1 = 開始時に VSYNC を掴めた             */
	uint32_t	vsync_spin;		/* 開始 VSYNC 待ちに費やした spin 回数
								 *  （上限 20,000,000 に達していたら待ちが
								 *   効いていない＝旧欠陥。P3/P4 の検証用）  */
	uint32_t	gpio_edges;		/* 捕捉中に見えた GPIO46 の遷移回数（診断） */
	uint32_t	neofaddr;		/* eofaddr に記録した件数                  */
	uint32_t	eofaddr[8];		/* 先頭 8 回の「EOF を打った desc」の番地   */
};

/*
 *  IO_MUX を「GPIO 機能・入力有効・プルなし」にする（上流 `ll_cam_set_pin`
 *  の `PIN_FUNC_SELECT` + `gpio_set_direction(INPUT)` + `gpio_set_pull_mode(FLOATING)`
 *  に対応、`ll_cam.c:386-409`）。
 *  これまで本ファイルはここを `M5.begin()` の副作用に頼っていた。レビューが
 *  「過去 4 件のスタブ欠落と同型の潜在依存」と指摘したので明示化する。
 */
static void
cam_pin_input(unsigned int pin)
{
	uint32_t	v = sil_rew_mem(IOMUX_REG(pin));

	v &= ~(IOMUX_MCU_SEL_M | IOMUX_FUN_PU | IOMUX_FUN_PD);
	v |= (PIN_FUNC_GPIO << IOMUX_MCU_SEL_S) | IOMUX_FUN_IE;
	sil_wrw_mem(IOMUX_REG(pin), v);
}

/*  CAM_V_SYNC(152) の入力元と**反転の有無**を張り替える（`ll_cam.c:394`）。 */
static void
cam_vsync_route(bool_t invert)
{
	GPIO_FUNC_IN_SEL[152] = (uint32_t) VSYNC_PIN | IN_SEL_USE_MATRIX
							| (invert ? IN_SEL_INVERT : 0U);
}

/*
 *  `ll_cam_do_vsync`（`ll_cam.c:448-453`）: 反転を一瞬だけ逆にして
 *  **合成の VSYNC エッジ**を LCD_CAM へ入れる。上流は `ll_cam_start` の直後に
 *  必ずこれを打つ（`cam_hal.c:238-240`）。これが無いと CAM はフレーム先頭を
 *  掴めない。
 */
static void
cam_do_vsync(void)
{
	cam_vsync_route(false);
	sil_dly_nse(10000U);			/* 上流 ets_delay_us(10) */
	cam_vsync_route(true);
}

/*  `ll_cam_dma_reset`（`ll_cam.c:73-96`）をその順序どおりに。 */
static void
cam_dma_reset(void)
{
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_INT_CLR), 0xFFFFFFFFU);
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_INT_ENA), 0U);

	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_CONF0), 0U);
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_CONF0), BIT_IN_RST);
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_CONF0), 0U);

	/*  内蔵 SRAM のみ（psram_mode でない）なので burst を 2 種とも立てる。 */
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_CONF0),
				BIT_INDSCR_BURST | BIT_IN_DATA_BURST);

	/*  これが G-4c の壁の鍵の 1 つ。owner を見ないので 2 周目以降も前進する。 */
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_CONF1),
				sil_rew_mem(GDMA_R(CAM_CH, OFF_IN_CONF1)) & ~BIT_IN_CHECK_OWNER);

	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_PERI_SEL), GDMA_PERI_LCD0);
	/*  autoret は触らない（上流も触らない。`ll_cam.c` 全体に言及 0 件）。 */
}

/*
 *  ディスクリプタを**循環リング**として張る（`cam_hal.c:437-454`
 *  `allocate_dma_descriptors`）。全 desc `eof=0, owner=1`、`empty` は
 *  `&dma[(x+1) % count]`＝**NULL 終端しない**。
 */
static void
cam_build_ring(void)
{
	unsigned int	i;

	for (i = 0U; i < CAM_NDESC; i++) {
		cam_desc[i].dw0    = DESC_DW0(CAM_NODE_SIZE, 0U, 0U, 1U);
		cam_desc[i].buffer = &cam_dma_buf[i * CAM_NODE_SIZE];
		cam_desc[i].next   = &cam_desc[(i + 1U) % CAM_NDESC];
	}
}

/*
 *  `ll_cam_start`（`ll_cam.c:152-181`）を**その順序のまま**。
 *  G-4a は start → update の順だった（シャドウ未反映で走らせていた）。
 *  `cam_reset` / `cam_afifo_reset` のパルスも G-4a には無かった。
 */
static void
cam_ll_start(uint32_t rec_bytelen)
{
	uint32_t	c1;

	/*  (1) cam_start = 0  */
	c1 = sil_rew_mem(LCDCAM_CAM_CTRL1) & ~CAM_START;
	sil_wrw_mem(LCDCAM_CAM_CTRL1, c1);

	/*  (2) EOF 要因をクリア（ISR は使わないので int_ena は開けない）  */
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_INT_CLR), BIT_IN_SUC_EOF);
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_INT_ENA), 0U);

	/*  (3) cam_reset / cam_afifo_reset のパルス  */
	sil_wrw_mem(LCDCAM_CAM_CTRL1, c1 | CAM_RESET);
	sil_wrw_mem(LCDCAM_CAM_CTRL1, c1);
	sil_wrw_mem(LCDCAM_CAM_CTRL1, c1 | CAM_AFIFO_RESET);
	sil_wrw_mem(LCDCAM_CAM_CTRL1, c1);

	/*  (4) GDMA in_rst のパルス  */
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_CONF0),
				sil_rew_mem(GDMA_R(CAM_CH, OFF_IN_CONF0)) | BIT_IN_RST);
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_CONF0),
				sil_rew_mem(GDMA_R(CAM_CH, OFF_IN_CONF0)) & ~BIT_IN_RST);

	/*  (5) rec_data_bytelen（EOF がこの長さごとに desc 境界へ落ちる）  */
	c1 = (c1 & ~0xFFFFU) | (rec_bytelen & 0xFFFFU);
	sil_wrw_mem(LCDCAM_CAM_CTRL1, c1);

	/*  (6) link.addr → link.start  */
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_LINK),
				((uint32_t)(uintptr_t)&cam_desc[0]) & LINK_ADDR_MASK);
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_LINK),
				(((uint32_t)(uintptr_t)&cam_desc[0]) & LINK_ADDR_MASK) | BIT_INLINK_START);

	/*  (7) cam_update → cam_start の順（G-4a はここが逆だった）  */
	sil_wrw_mem(LCDCAM_CAM_CTRL, sil_rew_mem(LCDCAM_CAM_CTRL) | CAM_UPDATE);
	sil_wrw_mem(LCDCAM_CAM_CTRL1, c1 | CAM_START);
}

/*  `ll_cam_stop`（`ll_cam.c:142-150`）＋ CAM 停止。 */
static void
cam_ll_stop(void)
{
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_INT_ENA), 0U);
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_INT_CLR), BIT_IN_SUC_EOF);
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_LINK),
				sil_rew_mem(GDMA_R(CAM_CH, OFF_IN_LINK)) | BIT_INLINK_STOP);
	sil_wrw_mem(LCDCAM_CAM_CTRL1, sil_rew_mem(LCDCAM_CAM_CTRL1) & ~CAM_START);
	sil_wrw_mem(LCDCAM_CAM_CTRL, sil_rew_mem(LCDCAM_CAM_CTRL) | CAM_UPDATE);
}

/*
 *  `ll_cam_config`（`ll_cam.c:315-372`）の忠実移植。
 *
 *  G-4a との差:
 *    - `cam_vh_de_mode_en` を **0**（VSYNC/DE モード）へ戻す。1 は VSYNC が
 *      死んでいた時代の回避策で、G-3d（GPIO46 の出力上書き）を直した今は不要。
 *    - `cam_vsync_filter_en = 1` / `cam_vsync_filter_thres = 4` を復活。
 *    - `cam_vs_eof_en = 0`（EOF は rec_data_bytelen が決める）は G-4a と同じ。
 *  クロックは現行のまま（PLL_F160M ÷2 = 80MHz）。XCLK は CoreS3 の外部
 *    20MHz 発振器なので上流の `cam_clkm_div_num = 160e6/xclk` は使わない。
 */
static void
cam_ll_config(void)
{
	uint32_t	c;

	sil_wrw_mem(LCDCAM_CAM_CTRL, 0U);

	c  = (3U << CAM_CLK_SEL_S) | (2U << CAM_CLKM_DIV_NUM_S);	/* PLL_F160M ÷2 */
	c |= (4U << CAM_VSYNC_FILTER_THRES_S);						/* thres = 4 */
	/*  cam_stop_en=0 / cam_update=0 / cam_byte_order=0 / cam_bit_order=0 /
	 *  cam_line_int_en=0 / cam_vs_eof_en=0 はすべて 0（明示のため書かない）。 */
	sil_wrw_mem(LCDCAM_CAM_CTRL, c);

	/*  CAM_CTRL1: rec_data_bytelen は cam_ll_start が入れ直す。
	 *  vsync_filter_en=1 / 2byte_en=0 / de_inv=0 / hsync_inv=0 / vsync_inv=0 /
	 *  vh_de_mode_en=0 / clk_inv=0 / line_int_num=0  */
	sil_wrw_mem(LCDCAM_CAM_CTRL1,
				((CAM_NODE_SIZE - 1U) & 0xFFFFU) | CAM_VSYNC_FILTER_EN);

	sil_wrw_mem(LCDCAM_CAM_RGB_YUV, 0U);

	sil_wrw_mem(LCDCAM_CAM_CTRL, sil_rew_mem(LCDCAM_CAM_CTRL) | CAM_UPDATE);
	sil_wrw_mem(LCDCAM_CAM_CTRL1,
				sil_rew_mem(LCDCAM_CAM_CTRL1) | CAM_START);
}

/*
 *  1 フレーム捕捉（`cam_hal.c:266-435` の cam_task を、生 RGB・非 PSRAM 経路
 *  についてポーリングへ書き直したもの）。
 *
 *   1. VSYNC を待つ（フレーム境界に合わせる）
 *   2. `ll_cam_start` → `ll_cam_do_vsync`
 *   3. チャンク EOF ごとに half_buffer をフレームバッファへコピー
 *   4. **次の VSYNC** で打ち切り、長さを見る
 *
 *  フレーム終端の検出は `LCD_CAM.lc_dma_int_raw.cam_vsync`（ラッチされる）で行う。
 *    GPIO46 のレベルをポーリングするとコピー中のエッジを取りこぼす。
 *    上流の `ll_cam_vsync_isr` が見ているのと同じビット。
 *  ログはループの中で出さない（EOF 間隔 2.5ms を守れなくなる）。
 */
static void
cam_capture_frame_ex(uint32_t rec_bytelen, struct cam_frame_stat *st,
					 bool_t skip_vsync_wait)
{
	volatile uint32_t *const in1 = (volatile uint32_t *)(uintptr_t)0x60004040U; /* GPIO_IN1 */
	uint32_t		spin, prev_gpio;
	uint32_t		cnt = 0U;

	st->len = 0U; st->neof = 0U; st->novf = 0U;
	st->end_vsync = 0U; st->start_vsync = 0U; st->vsync_spin = 0U;
	st->gpio_edges = 0U; st->neofaddr = 0U;

	memset(frame_buf, CAP_FILL, FRAME_BYTES);
	cam_build_ring();
	cam_dma_reset();

	/*
	 *  ---- 1. VSYNC を待つ（上限つき） ----
	 *
	 *  2026-07-25 実測で判明したこと（実機 p12。**修正はしない**）:
	 *  本関数は**直前の呼出しの `cam_ll_stop()` で CAM_START が落ちた状態**で呼ばれる。
	 *  CAM が停止していると `lc_dma_int_raw.cam_vsync` はラッチされないので、
	 *  **2 回目以降の呼出しでは常に spin 上限（20,000,000 回）まで空回りする**。
	 *  実測: 1 フレームあたり約 2.6 秒（うち約 2.5 秒がこの空回り）。
	 *  ⇒ P-1-1 の `[CAMDRAW]` が 1 枚 3.5 秒かかっていたのも、P-1-2 の対照 (B) が
	 *    0.39 fps になったのも**これが主因**（AC-p12 §0(a) の「12 fps」予測が外れた理由）。
	 *
	 *  【以下は 2026-07-25 に撤回した旧判断。歴史として残す。**現在は直っている**
	 *  ——直下のブロックを読むこと。単独で読んで「直っていない」と誤解しないため明示する】
	 *  ~~あえて直さない~~: この待ちは G-4d の「フレーム先頭に合わせる」という
	 *  意図を持ち、初回（CAM 稼働中）には実際に機能している。ここを変えると
	 *  `capframe`/`capeof`/`camring` 等の既存 9 判定の前提（フレーム整合）に触る。
	 *  （実際に直したら 9 判定は**全て不変**だった＝この懸念は外れた。）
	 *  連続取得が要るなら `m5_cam_stream_chunks()`（CAM を止めない）を使うこと。
	 *  高速な単発が要るなら `m5_cam_grab_fast()`（下記）を使う。
	 */
	/*
	 *  2026-07-25 **直した**（上のコメントの「あえて直さない」を撤回する）。
	 *
	 *  【なぜ撤回したか】判定設計をやり直した結果、**カメラ経路で回帰ゲートに
	 *  使える判定が 1 件しか残らなかった**（`非公開作業記録/20260725-verdict-redesign/
	 *  RESULT-step5.md`）。残りが失格した主因がこの欠陥だった:
	 *   - 捕捉開始位相が「固定 spin 時間 mod VSYNC 周期」で決まる
	 *     ⇒ **意味のない 25ms の遅延で `camdraw` が PARTIAL↔PASS に振れた**
	 *   - 位置 2（`capture_try` 直後の最初の scene 捕捉）が **6/18 run＝33%** で短くなる
	 *   - 1 捕捉に約 2.6 秒（うち **約 2.5 秒が空回り**）
	 *
	 *  【直し方】**VSYNC は GPIO46 からも読める。GPIO は CAM の停止状態に依存しない。**
	 *  同じ関数のステップ 3 が既に `GPIO_IN1` で VSYNC を直読みしている。
	 *  ⇒ ラッチ監視をやめ、**GPIO の立下りエッジ**を待つ。
	 *
	 *  極性は**実測で確定**した（`cam_observe_long()`）:
	 *    2,000,000 サンプル中 High が 1,967,544（**98.4%**）・遷移 16 回
	 *    ⇒ **平常 High・同期パルスが Low** ⇒ フレーム先頭は **High→Low の立下り**。
	 *
	 *  **起動列（下の `cam_ll_start` → `cam_do_vsync` → 割込みクリア）には触らない。**
	 *  既存 9 判定の前提はその順序にあるので、順序を変えないことでリスクを抑える。
	 *  `A1_M5_CAM_VSYNC_GPIO=OFF` で旧実装へ戻せる（A/B 用。既定は ON）。
	 */
	sil_wrw_mem(LCDCAM_LC_INT_CLR, 0xFFFFFFFFU);
#if !defined(M5_CAM_VSYNC_GPIO_OFF)
	{
		uint32_t	prev_v = (*in1 >> (VSYNC_PIN - 32U)) & 1U;

		for (spin = 0U; spin < (skip_vsync_wait ? 1U : 20000000U); spin++) {
			const uint32_t	now_v = (*in1 >> (VSYNC_PIN - 32U)) & 1U;

			/*  立下り（1→0）＝同期パルスの開始＝フレーム先頭  */
			if ((prev_v == 1U) && (now_v == 0U)) {
				st->start_vsync = 1U;
				break;
			}
			prev_v = now_v;
		}
	}
#else
	/*  旧実装（対照用）。2 回目以降は必ず spin 上限まで空回りする。 */
	for (spin = 0U; spin < (skip_vsync_wait ? 1U : 20000000U); spin++) {
		if ((sil_rew_mem(LCDCAM_LC_INT_RAW) & LC_CAM_VSYNC_INT) != 0U) {
			st->start_vsync = 1U;
			break;
		}
	}
#endif
	/*  待ちに費やした spin 回数を残す（P3/P4 の検証に使う。上限到達なら直っていない）。 */
	st->vsync_spin = spin;

	/*  ---- 2. 起動列（この順序が忠実移植の本体） ---- */
	cam_ll_start(rec_bytelen);
	cam_do_vsync();
	/*  合成 VSYNC 自身がラッチしたぶんを落としてから本番の窓に入る。 */
	sil_wrw_mem(LCDCAM_LC_INT_CLR, 0xFFFFFFFFU);
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_INT_CLR), BIT_IN_SUC_EOF);

	/*  ---- 3. チャンク EOF を拾ってコピー、VSYNC で打ち切り ---- */
	prev_gpio = (*in1 >> (VSYNC_PIN - 32U)) & 1U;
	for (spin = 0U; spin < 20000000U; spin++) {
		const uint32_t	g = (*in1 >> (VSYNC_PIN - 32U)) & 1U;

		if (g != prev_gpio) { st->gpio_edges++; prev_gpio = g; }

		if ((sil_rew_mem(GDMA_R(CAM_CH, OFF_IN_INT_RAW)) & BIT_IN_SUC_EOF) != 0U) {
			/*  要因クリアを**先に**（クリア忘れは次の EOF を見逃す）。 */
			sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_INT_CLR), BIT_IN_SUC_EOF);

			if (st->neofaddr < 8U) {
				st->eofaddr[st->neofaddr] =
					(uint32_t) sil_rew_mem(GDMA_R(CAM_CH, OFF_IN_SUC_EOF_DES));
				st->neofaddr++;
			}
			st->neof++;

			/*  上流の FB-OVF ガード（`cam_hal.c:298-302`）。 */
			if (FRAME_BYTES < (st->len + CAM_HALF_SIZE)) {
				st->novf++;
			}
			else {
				memcpy(&frame_buf[st->len],
					   &cam_dma_buf[(cnt % CAM_HALF_CNT) * CAM_HALF_SIZE],
					   CAM_HALF_SIZE);
				st->len += CAM_HALF_SIZE;
			}
			cnt++;
		}

		if ((sil_rew_mem(LCDCAM_LC_INT_RAW) & LC_CAM_VSYNC_INT) != 0U) {
			st->end_vsync = 1U;
			break;
		}
	}

	cam_ll_stop();
}

/*  従来の呼出し形（VSYNC 待ちあり）。既存 AC の経路を 1 バイトも変えない。 */
static void
cam_capture_frame(uint32_t rec_bytelen, struct cam_frame_stat *st)
{
	cam_capture_frame_ex(rec_bytelen, st, false);
}

/*  AXP2101 の die 温度を read-only で出す（m5_sensors.cpp・2026-07-30）。 */
extern void	m5_axp_tdie_log(const char *tag);

/*  行 r0 と行 r1（各 FRAME_LINE バイト）で異なるバイト数を数える。 */
static unsigned int
cam_row_diff(unsigned int r0, unsigned int r1)
{
	unsigned int	i, n = 0U;

	for (i = 0U; i < FRAME_LINE; i++) {
		if (frame_buf[r0 * FRAME_LINE + i] != frame_buf[r1 * FRAME_LINE + i]) {
			n++;
		}
	}
	return(n);
}

/*
 *  ============================================================================
 *  run2 の追加計装（AC は `非公開作業記録/20260724-camera-fullframe/AC-run2.md`）
 *  ============================================================================
 *  run1 で positive control（カラーバーの行同一性）が不合格になった。
 *  **推測でレジスタを触らない。**残る 3 つの可能性を**ソフト計測だけ**で分離する。
 *
 *  run1 のデータから導ける算術（RESULT-run1 §5）: 真のフレームが行周期 640 なら、
 *  捕捉が巡回シフト B[i]=F[(i+k) mod 153600] であっても 120*640 は 640 の倍数なので
 *  `rowdiff(0,120)` は k に依らず 0 になる。⇒ **開始位相のずれでは説明できない。**
 */

/*
 *  ============================================================================
 *  異常の「形」を測る（2026-07-30 追加。OBSERVE のみ・判定式は作らない）
 *  ============================================================================
 *  【なぜ要るか】`SAD(行0,行1)` が 0 と 762〜2035 を行き来する現象は未説明のまま
 *  残っている。候補は 3 つ落ちた（`非公開作業記録/20260730-stageY-wifi-runtime-ab/DESIGN.md`）:
 *    - Wi-Fi の実行時活動 … 捕捉は Wi-Fi 起動の 500 行前に終わっている
 *    - 合成構成にだけ在る周期タスク … 捕捉中はセマフォでブロックしている
 *    - リンク時レイアウト単独 … **同一バイナリで両方の層が出る**（焼き直していない 9 run）
 *  ⇒ 残るのは「合成構成という前提の下で、**ブートごとに変わる何か**」である。
 *  ⇒ **それを絞るには「壊れ方の形」が要る。**
 *
 *  【何を分けたいのか】`SAD` の総和だけでは
 *    (a) 広く薄い（多数のバイトが少しずつ違う）… バス・キャッシュ・電気的な劣化に寄る
 *    (b) 狭く深い（少数のバイトが大きく違う）… 位相・ストライド・境界の取り違えに寄る
 *  を区別できない。**同じ SAD=1572 が両方から出る。**
 *
 *  【判定式にしない理由】段 Y の GATE は `camstride_cb`・`camstride_fund` の 2 本とも
 *  構造的に縮退して棄却された（引き継ぎ 6 §6）。**3 本目は「通るまで作り直す」型への
 *  入口である。**⇒ 本節は**数値を出すだけ**。合否を名乗らない。
 *
 *  【出す値】どれも「行 0 と行 1」の 640 バイト同士の比較である。
 *    n     … 違ったバイトの個数（/640）
 *    max   … |差| の最大値（0〜255）
 *    blk32 … 違ったバイトを含む 32B ブロックの個数（/20）S3 の DCache 行長の候補
 *    blk16 … 同 16B（/40）
 *    run   … 連続して違ったバイトの最長長さ
 *    first / last … 最初／最後に違ったバイトのオフセット
 *  `n` と `blk32` の比が「広く薄い／狭く深い」を分ける:
 *    n≒blk32*32 なら塗り潰し（広い）、n≒blk32 なら 1 ブロックに 1 バイト（点在）。
 */
struct cam_row_shape {
	unsigned int	n;
	unsigned int	max;
	unsigned int	blk32;
	unsigned int	blk16;
	unsigned int	runmax;
	unsigned int	first;
	unsigned int	last;
};

static void
cam_row_shape_get(unsigned int r0, unsigned int r1, struct cam_row_shape *o)
{
	unsigned int	i;
	unsigned int	cur = 0U;
	int				prev_blk32 = -1;
	int				prev_blk16 = -1;

	o->n = 0U; o->max = 0U; o->blk32 = 0U; o->blk16 = 0U;
	o->runmax = 0U;
	o->first = FRAME_LINE;			/*  1 つも違わなければ 640 のまま（＝「無い」と読める） */
	o->last  = FRAME_LINE;
	for (i = 0U; i < FRAME_LINE; i++) {
		const int	d = (int) frame_buf[r0 * FRAME_LINE + i]
					  - (int) frame_buf[r1 * FRAME_LINE + i];
		const unsigned int	a = (unsigned int)((d < 0) ? -d : d);

		if (a != 0U) {
			o->n++;
			if (a > o->max) {
				o->max = a;
			}
			if (o->first == FRAME_LINE) {
				o->first = i;
			}
			o->last = i;
			if ((int)(i / 32U) != prev_blk32) {
				o->blk32++;
				prev_blk32 = (int)(i / 32U);
			}
			if ((int)(i / 16U) != prev_blk16) {
				o->blk16++;
				prev_blk16 = (int)(i / 16U);
			}
			cur++;
			if (cur > o->runmax) {
				o->runmax = cur;
			}
		}
		else {
			cur = 0U;
		}
	}
}

/*  出力（`tag` で colorbar ON / OFF を分ける。OFF は `[実景]` を付ける）。 */
static void
cam_row_shape_log(const char *tag_is_scene, unsigned int r0, unsigned int r1)
{
	struct cam_row_shape	s;

	cam_row_shape_get(r0, r1, &s);
	if (tag_is_scene != NULL) {
		m5_log_now_u32("[CAPTURE] [実景] 形 n(違ったバイト数/640)=", s.n);
		m5_log_now_u32("[CAPTURE] [実景] 形 max(|差|の最大)=",       s.max);
		m5_log_now_u32("[CAPTURE] [実景] 形 blk32(/20)=",            s.blk32);
		m5_log_now_u32("[CAPTURE] [実景] 形 blk16(/40)=",            s.blk16);
		m5_log_now_u32("[CAPTURE] [実景] 形 run(最長連続)=",         s.runmax);
		m5_log_now_u32("[CAPTURE] [実景] 形 first=",                 s.first);
		m5_log_now_u32("[CAPTURE] [実景] 形 last=",                  s.last);
	}
	else {
		m5_log_now_u32("[CAPTURE] 形 n(違ったバイト数/640)=", s.n);
		m5_log_now_u32("[CAPTURE] 形 max(|差|の最大)=",       s.max);
		m5_log_now_u32("[CAPTURE] 形 blk32(/20)=",            s.blk32);
		m5_log_now_u32("[CAPTURE] 形 blk16(/40)=",            s.blk16);
		m5_log_now_u32("[CAPTURE] 形 run(最長連続)=",         s.runmax);
		m5_log_now_u32("[CAPTURE] 形 first=",                 s.first);
		m5_log_now_u32("[CAPTURE] 形 last=",                  s.last);
	}
}

/*  先頭行 B[0..640) と、オフセット off から 640B の**絶対差の総和**。 */
static uint32_t
cam_sad_at(uint32_t off)
{
	uint32_t		s = 0U;
	unsigned int	i;

	for (i = 0U; i < FRAME_LINE; i++) {
		const int	d = (int) frame_buf[i] - (int) frame_buf[off + i];

		s += (uint32_t)((d < 0) ? -d : d);
	}
	return(s);
}

/*  フレーム全体の 32bit チェックサム（暗号強度は不要。同一性の粗い指標）。 */
static uint32_t
cam_frame_sum(void)
{
	uint32_t	s = 0U;
	unsigned int	i;

	for (i = 0U; i < FRAME_BYTES; i++) {
		s = (s * 33U) + (uint32_t) frame_buf[i];
	}
	return(s);
}

/*
 *  2026-07-31（AC = 非公開作業記録/20260731-stageY-harm/AC.md）: 段 Y の異常層の**型**を測る。
 *
 *  【なぜ要るか】`cam_sad_at()` は**絶対差の総和**なので、
 *    「640 B の多くが ±1（広く薄い＝ノイズ相当）」と
 *    「数バイトが ±100 級（狭く深い＝画素の化け）」を**区別しない**。
 *  ⇒ **個数・最大値・分布**を別に出す。**判定式は書かない**（OBSERVE のみ）。
 *
 *  2026-07-31 夜（AC = 非公開作業記録/20260731-stageY-colpos/AC.md）: **任意の 2 行**を
 *  比べられるように一般化した。旧実装は基準を**行 0 に固定**していたため、
 *  「行 1 対 行 2」が測れず、**壊れているのが行 0 かどうか**を分けられなかった。
 *  同時に **diff の位置リスト（先頭 16 件）** を出す——M3（GDMA 記述子）と
 *  M4（センサ側）の判別は「**カラム固定かオフセット固定か**」で決まり、
 *  **集計量（個数・最大・分布）では原理的に不能**である。
 *
 *  `offA` / `offB` は `frame_buf` 先頭からのバイトオフセット（行 r なら `r*FRAME_LINE`）。
 */
static void
cam_diff_shape(uint32_t offA, uint32_t offB, const char *tag)
{
	unsigned int	i;
	unsigned int	ndiff = 0U;
	unsigned int	maxabs = 0U;
	unsigned int	h1 = 0U, h2 = 0U, h4 = 0U, h16 = 0U;
	unsigned int	firstoff = FRAME_LINE;
	unsigned int	lastoff  = FRAME_LINE;
	unsigned int	npos = 0U;
	unsigned int	pos[16];

	for (i = 0U; i < FRAME_LINE; i++) {
		const int		d = (int) frame_buf[offA + i] - (int) frame_buf[offB + i];
		const unsigned int	a = (unsigned int) ((d < 0) ? -d : d);

		if (a != 0U) {
			ndiff++;
			if (firstoff == FRAME_LINE) { firstoff = i; }
			lastoff = i;
			if (a > maxabs) { maxabs = a; }
			if (a == 1U)                { h1++; }
			else if (a <= 3U)           { h2++; }
			else if (a <= 15U)          { h4++; }
			else                        { h16++; }
			/*  先頭 16 件だけ。「16 で打切った」ことは ndiff と突き合わせれば分かる。 */
			if (npos < 16U) { pos[npos] = i; npos++; }
		}
	}
	m5_log_now(tag);
	m5_log_now_u32("[SHAPE]   ndiff（違ったバイトの個数 /640）=", ndiff);
	m5_log_now_u32("[SHAPE]   maxabs（絶対差の最大）=", maxabs);
	m5_log_now_u32("[SHAPE]   hist |d|=1        =", h1);
	m5_log_now_u32("[SHAPE]   hist |d|=2..3     =", h2);
	m5_log_now_u32("[SHAPE]   hist |d|=4..15    =", h4);
	m5_log_now_u32("[SHAPE]   hist |d|>=16      =", h16);
	m5_log_now_u32("[SHAPE]   firstoff（最初の不一致位置。640=無し）=", firstoff);
	m5_log_now_u32("[SHAPE]   lastoff（最後の不一致位置。640=無し）=", lastoff);
	/*
	 *  位置リスト（行内カラム番号 0..639）。これが M3/M4 の判別子である。
	 *  出力は**捕捉停止後**なので EOF 2.5ms 制約には触れない（既存 dump と同経路）。
	 */
	m5_log_now_u32("[SHAPE]   位置リストの件数（16 で打切り）=", npos);
	for (i = 0U; i < npos; i++) {
		m5_log_now_u32("[SHAPE]     diff位置=", pos[i]);
	}
}

/*
 *  2026-07-31 夜: 行 0〜3 の **バイト 600-639** をそのまま出す。
 *
 *  【なぜ要るか】常在成分は **618-623** に在るが、既存の生ダンプは **32 B 刻みで 608 止まり**
 *    であり、**618-623 が一度も見えていなかった**（実測で確認済み）。
 *  4 バイトを 1 語に詰めて出す（行数を 1/4 にする）。並び順は先頭から。
 *  これは OBSERVE であって判定式ではない。
 */
static void
cam_rows_tail_dump(void)
{
	unsigned int	r, i;

	m5_log_now("[RAWTAIL] 行 0-3 × バイト 600-639（4 バイト/語・先頭から順）");
	for (r = 0U; r < 4U; r++) {
		m5_log_now_u32("[RAWTAIL] ---- 行=", r);
		for (i = 600U; i < FRAME_LINE; i += 4U) {
			const uint8_t	*p = &frame_buf[r * FRAME_LINE + i];
			const unsigned int	w = ((unsigned int) p[0] << 24) | ((unsigned int) p[1] << 16)
								  | ((unsigned int) p[2] <<  8) | ((unsigned int) p[3]);

			m5_log_now_u32("[RAWTAIL]   =", w);
		}
	}
}

#ifdef M5_CAM_FRAMEDUMP
/*
 *  2026-08-04（AC = 非公開作業記録/20260804-t4-stageY-position/AC.md・T-4）:
 *  **フレーム全体を USJ コンソールへ 16 進で持ち出す**。
 *
 *  【なぜ要るか】段Y の化けの位置は **行 0/1/2 の中でしか測られたことが無い**。
 *  「カラム固定（mod 640）」か「オフセット固定（mod 3840 = GDMA 記述子 1 個分）」かは
 *  **行の位相**でしか判別できず、それにはフレーム全域の位置が要る。
 *  集計量（SAD・maxabs・ndiff）では原理的に判別できない。
 *
 *  【なぜ DUT 側で判定しないか】`20260803-stageY-harm-scene/AC.md` 7 節の 3
 *  「DUT の自己申告だけを信じない」。PC が生データから独立に計算する。
 *  加えて、既存の位置リストは **16 件打切り**であり、その打切り表を分布として
 *  読んだ誤りが実際に起きている（`20260803-t6-record-corrections/README.md` §2-1）。
 *  ⇒ **打ち切らない形式で出す**。
 *
 *  【取りこぼしの扱い】USJ の `esp32s3_usj_putc` は FIFO 満杯が 500µs 続くと
 *  1 文字を黙って捨てる（`chip_serial.c`。UART 経路の `m5_uart_stall` に相当する
 *  カウンタが**無い**）。⇒ **PC 側 CRC が欠落を知る唯一の手段**である。
 *    ・1 行 = 64 バイト。行 CRC32 は **fid と行番号を含めて**計算する
 *      （含めないと桁化けが「行落ち＋重複」に見えて分類できない）。
 *    ・フレーム末尾に全体 CRC32・総行数・CCOUNT。
 *
 *  出力は捕捉停止後に行う（キャプチャとコンソール出力を同時に走らせない）。
 */
#define CAM_FD_LINE_B	64U							/* 1 行が運ぶバイト数 */
#define CAM_FD_NLINE	(FRAME_BYTES / CAM_FD_LINE_B)	/* 2400 行/フレーム */

/*  合成フレーム（positive control）に植える化け。PC 側と同じ値を書く。 */
#define CAM_FD_SYN_COL_C	601U		/* カラム固定成分の列 */
#define CAM_FD_SYN_COL_M	5U			/* r mod 5 == 0 の行（48 本・位相は一様） */
#define CAM_FD_SYN_COL_X	0x40U
#define CAM_FD_SYN_OFF_C	300U		/* オフセット固定成分の列 */
#define CAM_FD_SYN_OFF_M	6U			/* r mod 6 == 3 の行（40 本・位相は 1 つ） */
#define CAM_FD_SYN_OFF_R	3U
#define CAM_FD_SYN_OFF_X	0x21U

/*  有界な 1 文字出力（USJ 構成では target_fput_log＝5000 回で bounded）。
 *  宣言の正本は m5/shim/m5_stub_trace.h。本 TU は同ヘッダを引いていないので extern する。 */
extern void	m5_putc_now_ext(char c);

static const char	cam_fd_hexd[] = "0123456789abcdef";

/*  CCOUNT の生読み（この段専用。単位変換は PC 側で行う）。 */
static inline uint32_t
cam_fd_ccount(void)
{
	uint32_t	v;

	Asm("rsr.ccount %0" : "=a"(v));
	return(v);
}

/*  CRC32（IEEE・反転多項式 0xEDB88320）。表を持たない（.rodata を増やさない）。 */
static uint32_t
cam_fd_crc32(uint32_t crc, const uint8_t *p, unsigned int n)
{
	unsigned int	i, b;

	for (i = 0U; i < n; i++) {
		crc ^= (uint32_t) p[i];
		for (b = 0U; b < 8U; b++) {
			crc = (crc >> 1) ^ (0xEDB88320U & (uint32_t) (-(int32_t) (crc & 1U)));
		}
	}
	return(crc);
}

static void
cam_fd_puthex(unsigned int v, unsigned int ndig)
{
	int		i;

	for (i = (int) (ndig * 4U) - 4; i >= 0; i -= 4) {
		m5_putc_now_ext(cam_fd_hexd[(v >> i) & 0xFU]);
	}
}

/*
 *  1 フレームを出す。`fid` は 0xff=合成 / 0x00-0x02=colorbar / 0x10-0x11=実景。
 *  行形式: "FD <fid:2> <idx:4> <128 hex> <crc32:8>"
 *  行 CRC の入力は {fid, idx>>8, idx&0xff, データ 64 B} の 67 バイト。
 */
static void
cam_fd_emit(unsigned int fid, const char *tag)
{
	unsigned int	idx;
	uint32_t		whole = 0xFFFFFFFFU;
	uint32_t		c0, c1;

	m5_log_now_u32("[FD] ---- FDBEG fid=", fid);
	m5_log_now(tag);
	m5_log_now_u32("[FD] FDBEG nline=", CAM_FD_NLINE);
	m5_log_now_u32("[FD] FDBEG bytes=", FRAME_BYTES);
	m5_log_now_u32("[FD] FDBEG line_bytes=", CAM_FD_LINE_B);
	c0 = cam_fd_ccount();
	m5_log_now_u32("[FD] FDBEG ccount=", (unsigned int) c0);

	for (idx = 0U; idx < CAM_FD_NLINE; idx++) {
		const uint8_t	*p = &frame_buf[idx * CAM_FD_LINE_B];
		uint8_t			hdr[3];
		uint32_t		crc;
		unsigned int	i;

		hdr[0] = (uint8_t) fid;
		hdr[1] = (uint8_t) (idx >> 8);
		hdr[2] = (uint8_t) (idx & 0xFFU);
		crc = cam_fd_crc32(0xFFFFFFFFU, hdr, 3U);
		crc = cam_fd_crc32(crc, p, CAM_FD_LINE_B) ^ 0xFFFFFFFFU;
		whole = cam_fd_crc32(whole, p, CAM_FD_LINE_B);

		m5_putc_now_ext('F'); m5_putc_now_ext('D'); m5_putc_now_ext(' ');
		cam_fd_puthex(fid, 2U);
		m5_putc_now_ext(' ');
		cam_fd_puthex(idx, 4U);
		m5_putc_now_ext(' ');
		for (i = 0U; i < CAM_FD_LINE_B; i++) {
			m5_putc_now_ext(cam_fd_hexd[(p[i] >> 4) & 0xFU]);
			m5_putc_now_ext(cam_fd_hexd[p[i] & 0xFU]);
		}
		m5_putc_now_ext(' ');
		cam_fd_puthex((unsigned int) crc, 8U);
		m5_putc_now_ext('\r');
		m5_putc_now_ext('\n');
	}

	c1 = cam_fd_ccount();
	whole ^= 0xFFFFFFFFU;
	m5_log_now_u32("[FD] FDEND fid=", fid);
	m5_log_now_u32("[FD] FDEND crc32=", (unsigned int) whole);
	m5_log_now_u32("[FD] FDEND ccount=", (unsigned int) c1);
	m5_log_now_u32("[FD] FDEND ccount_delta=", (unsigned int) (c1 - c0));
}

/*
 *  合成フレームを `frame_buf` に作る（撮らない）。
 *  地の模様は列だけの関数＝全 240 行が同一なので、PC 側の「列モード参照」が
 *  そのまま効く。植える化けは**どちらの成分もその列の少数派**にしてある
 *  （多数派にすると列モードが化けた値になり、検出器が 0 件を返す——
 *  この設計上の穴は本 positive control を書いている途中に自分で踏んだ）。
 */
static void
cam_fd_make_synth(void)
{
	unsigned int	r, c;

	for (r = 0U; r < FRAME_H; r++) {
		for (c = 0U; c < FRAME_LINE; c++) {
			frame_buf[(r * FRAME_LINE) + c] = (uint8_t) (((c * 37U) + 11U) & 0xFFU);
		}
	}
	for (r = 0U; r < FRAME_H; r++) {
		if ((r % CAM_FD_SYN_COL_M) == 0U) {
			frame_buf[(r * FRAME_LINE) + CAM_FD_SYN_COL_C] ^= (uint8_t) CAM_FD_SYN_COL_X;
		}
		if ((r % CAM_FD_SYN_OFF_M) == CAM_FD_SYN_OFF_R) {
			frame_buf[(r * FRAME_LINE) + CAM_FD_SYN_OFF_C] ^= (uint8_t) CAM_FD_SYN_OFF_X;
		}
	}
}

#endif /* M5_CAM_FRAMEDUMP */

#ifdef M5_CAM_REGDUMP
/*
 *  2026-08-01（AC = 非公開作業記録/20260801-stageY-regdump/AC.md）: GC0308 のレジスタを
 *  read-only で 251 本ダンプする（段Y の個体差 A/B をセンサレジスタで切り分ける材料）。
 *
 *  書き込むのは `0xFE=0x00`（ページ 0 選択）1 か所だけ——`cam_set_colorbar_rb()` が
 *  既に本番コードで行っている操作と同一であり、新しいリスクではない。
 *  対象は `0x00`〜`0xFA`（本ポートの初期化テーブルが実際に触れている最大アドレス。
 *  それより先は本ポートが一度も使っていない未知の領域なので対象に含めない）。
 *  意味は解釈しない——値をそのまま出すだけ。
 */
static void
cam_gc0308_regdump(void)
{
	unsigned int	reg, v, hash = 0U;

	m5_log_now("[REGDUMP] ==== GC0308 レジスタダンプ（0x00-0xFA・read-only）====");
	if (!m5_gc0308_write_reg(GC0308_ADDR, 0xFEU, 0x00U)) {
		m5_log_now("[REGDUMP] ページ選択(0xFE=0x00)の書込みが失敗した。ダンプ中止");
		return;
	}
	for (reg = 0x00U; reg <= 0xFAU; reg++) {
		if (!m5_gc0308_read_reg(GC0308_ADDR, reg, &v)) {
			m5_log_now_u32("[REGDUMP] 読み出し失敗 reg=", reg);
			continue;
		}
		m5_log_now_u32("[REGDUMP] reg=", reg);
		m5_log_now_u32("[REGDUMP]   val=", v);
		hash = (hash * 33U) + v;
	}
	m5_log_now_u32("[REGDUMP] 走行ハッシュ(全251本・式は s=s*33+val)=", hash);
	m5_log_now("[REGDUMP] ==== 完了 ====");
}
#endif /* M5_CAM_REGDUMP */

/*
 *  2026-07-31（AC-camsave.md）: フレームを**外へ渡す**アクセサ。
 *  `frame_buf` は PSRAM 版ではマクロ経由なので、**ポインタを外で組み立てさせない**。
 *  ハッシュも同じ式（`cam_frame_sum`）を使わせる——**保存側で式を書き直さない**
 *    （書き直すと「保存が壊れた」のか「式が違う」のかを分けられなくなる）。
 */
const void	*m5_cam_frame_ptr(void);
const void *
m5_cam_frame_ptr(void)
{
	return (const void *) frame_buf;
}

unsigned int	m5_cam_frame_bytes(void);
unsigned int
m5_cam_frame_bytes(void)
{
	return (unsigned int) FRAME_BYTES;
}

unsigned int	m5_cam_frame_hash(void);
unsigned int
m5_cam_frame_hash(void)
{
	return (unsigned int) cam_frame_sum();
}

/*  先頭行 640B の控え（フレーム 2 枚ぶんの DRAM は無い。空きは約 14KB）。 */
static uint8_t	cam_row0_saved[FRAME_LINE] __attribute__((aligned(4)));

static void
cam_save_row0(void)
{
	memcpy(cam_row0_saved, frame_buf, FRAME_LINE);
}

static unsigned int
cam_row0_vs_saved(void)
{
	unsigned int	i, n = 0U;

	for (i = 0U; i < FRAME_LINE; i++) {
		if (frame_buf[i] != cam_row0_saved[i]) { n++; }
	}
	return(n);
}

/*
 *  ============================================================================
 *  run3 の追加計装（AC は `非公開作業記録/20260724-camera-fullframe/AC-run3.md`）
 *  ============================================================================
 *  run2 で自分の計装に欠陥が 1 件見つかった（RESULT-run2 §5-3）:
 *  `camstatic` の判定名が測定を超えていた（先頭行 640B ＝ フレームの 0.4% だけで
 *  「フレームが静止している」と名乗っていた）。CONTINUATION-2 §3 が記録する
 *  「判定名に結論を書き込むと実測がその言葉に引きずられる」型そのもの。
 *
 *  ⇒ **行ごとの署名を 240 行ぶん採り、フレーム全体で比べる。**
 *    ついでに「模様が縦棒か横帯か」も事実として確定させる（run2 §3 の推測を潰す）。
 */
static uint8_t	cam_row_sig[FRAME_H];		/* 240 B */
static uint8_t	cam_row_sig_saved[FRAME_H];

/*  行 r の 640B から 8bit 署名を作る（暗号強度は不要。同一性の粗い指標）。 */
static uint8_t
cam_row_sig_of(unsigned int r)
{
	uint32_t		s = 0U;
	unsigned int	i;
	const uint8_t	*p = &frame_buf[r * FRAME_LINE];

	for (i = 0U; i < FRAME_LINE; i++) {
		s = (s * 31U) + (uint32_t) p[i];
	}
	return((uint8_t)(s ^ (s >> 8) ^ (s >> 16) ^ (s >> 24)));
}

static void
cam_build_row_sig(void)
{
	unsigned int	r;

	for (r = 0U; r < FRAME_H; r++) {
		cam_row_sig[r] = cam_row_sig_of(r);
	}
}

static void
cam_save_row_sig(void)
{
	memcpy(cam_row_sig_saved, cam_row_sig, FRAME_H);
}

/*  2 枚のフレームで署名が違う行の本数（0〜240）。 */
static unsigned int
cam_row_sig_diff(void)
{
	unsigned int	r, n = 0U;

	for (r = 0U; r < FRAME_H; r++) {
		if (cam_row_sig[r] != cam_row_sig_saved[r]) { n++; }
	}
	return(n);
}

/*
 *  実効ライン長の探索。**カラーバーに依存しない幾何の測定**。
 *  予測: 320 画素 × 2B = 640 バイト周期で並んでいるなら SAD は d=640 で最小。
 *  d は 320〜1600 の偶数（RGB565 は 2B/画素）。
 *
 *  2026-07-29 追加: `sub_min` / `sub_arg`＝**640 未満**の帯 [320,638] における
 *  SAD の最小値とその argmin。これは新 GATE `camstride_fund` のためにある。
 *
 *  なぜ要るのか（旧 GATE `camstride_cb` の構造的欠陥）:
 *  **周期 640 の信号は、必ず周期 1280 でもある。** 走査範囲 [320,1600] には 1280 が
 *  含まれるので、d=1280 は d=640 と**構造的に同程度に良い**候補であり、
 *  どちらが argmin を取るかは**ノイズが決める**。
 *  ⇒ 「argmin == 640」を GATE にすると、**画像が綺麗なとき（＝ 640 も 1280 も
 *  SAD がほぼ 0 に潰れるとき）ほど FAIL しやすい**。検出したいものと**逆相関**する。
 *
 *  実測（2026-07-29 に既存ログから確定）:
 *      PASS 例(stageY-freq-run6): best_d=640  SAD(640)=1572  SAD(1280)=1708  平均=72320
 *          → 640 が 1280 に勝つ余裕は **わずか 9%**
 *      唯一の FAIL(stageY-run2): best_d=1280  SAD(640)=41  平均=76032
 *          → **SAD(640) は平均の 0.05%＝フレームは完璧に 640 周期だった。**
 *            640 と 1280 が両方ほぼ 0 に潰れ、順位が入れ替わっただけである。
 *
 *  旧コメント（1262-1265 行）の「余裕が桁違いだから GATE にできる」という根拠は
 *  **比較相手を間違えていた**——全 d 平均に対する余裕は桁違いでも、**倍数 1280 に
 *  対する余裕は 9%** しかない。記録として残すため、旧コメントは消さずに訂正を併記する。
 *
 *  ⇒ 正しい問いは「argmin が 640 か」ではなく **「640 が*基本*周期か」**である。
 *    すなわち **640 未満に競合する周期が無い**こと。倍数（1280,1920,…）は
 *    **構造的に同点なので競争相手から外す**。
 */
static void
cam_stride_scan(uint32_t *best_d, uint32_t *best_sad,
				uint32_t *sad640, uint32_t *mean_sad,
				uint32_t *sub_min, uint32_t *sub_arg)
{
	uint32_t	d, s, sum = 0U, n = 0U;

	*best_d = 0U;
	*best_sad = 0xFFFFFFFFU;
	*sub_arg = 0U;
	*sub_min = 0xFFFFFFFFU;
	for (d = 320U; d <= 1600U; d += 2U) {
		s = cam_sad_at(d);
		sum += s / 64U;			/* 桁溢れ回避のため 1/64 に落として平均を採る */
		n++;
		if (s < *best_sad) { *best_sad = s; *best_d = d; }
		/*  [320,638]＝**640 未満**の帯。640 とその倍数は入らない。 */
		if ((d < FRAME_LINE) && (s < *sub_min)) { *sub_min = s; *sub_arg = d; }
	}
	*sad640   = cam_sad_at(FRAME_LINE);
	*mean_sad = (n != 0U) ? ((sum / n) * 64U) : 0U;
}

/*
 *  新 GATE `camstride_fund`＝「640 が**基本**周期である」の判定。
 *
 *  条件を **2 本**課す。2 本目が無いと negative control が通ってしまう:
 *    (1) `sub_min >= 8 * sad640`   … 640 未満に競合周期が無い（比の条件）
 *    (2) `sub_min >= mean_sad / 8` … **縮退の除外**（絶対床）
 *
 *  (2) が要る理由（実装中に見つけた穴）: `M5_NC_STRIDE`（320B 周期の合成縞）では
 *  `sad640 == 0` **かつ** `sub_min == 0`（320 も 640 もその周期の倍数だから）になる。
 *  このとき (1) は `0 >= 0` で**成立してしまい、NC が PASS する**——検出器が死ぬ。
 *  (2) は `0 >= mean/8` が**成り立たない**ので NC を正しく落とす。
 *  すなわち (2) は「SAD が全部 0 に潰れた状態を PASS と呼ばない」ための歯止めである。
 *
 *    (3) `mean_sad >= 4096`      … **フレームに中身が在る**こと
 *
 *  (3) が要る理由（ホスト側の検算で見つけた穴。実機に焼く前に潰した）:
 *  **フレームが 1 バイトも書かれなかった**場合（DMA が動かなかった・バッファが 0 のまま）、
 *  全 d で SAD=0 ⇒ `sad640=0`・`sub_min=0`・`mean_sad=0` となり、
 *  (1)(2) は**どちらも成立して PASS してしまう**。
 *  旧 GATE `camstride_cb` はこの場合 argmin=320（最初に走査する d）となって
 *  **偶然 FAIL していた**ので、(3) が無いと **最も重要な故障モードで退行する**。
 *  4096 は実測に基づく: 10 run の `mean_sad` は 72320〜76032 だったので **17 倍以上の余裕**がある。
 *
 *  閾値 8 は **実データを見る前に決めた値**である（AC-camstride-fund.md）。
 *  初回 run の `sub_min` 実測を見て確定する。**動かすなら理由と新しい予測を先に書く**こと
 *  （後から都合よく緩めると、この GATE も旧 GATE と同じ道をたどる）。
 */
#define CAMSTRIDE_FUND_RATIO		8U
#define CAMSTRIDE_FUND_MEAN_DIV		64U
#define CAMSTRIDE_FUND_MEAN_FLOOR	4096U

/*
 *  条件は 3 本。**3 本とも独立に効く**ことを実演済み（AC §2-1・ホスト検算）:
 *    F1 `sub_min >= (sad640+1)*8`  … 640 未満に競合周期が無い
 *        **`+1` が要る**: 実測 13 本のうち **6 本で `sad640 == 0`**（行が完全に周期 640）。
 *          `+1` が無いと `0*8 <= sub_min` が**恒真**になり、F1 が半数の run で死ぬ。
 *          これは **フレーム未書込み（全 SAD=0）も PASS させる**——最重要の故障モードで
 *          旧 GATE より退行する（旧は argmin=320 で偶然落ちていた）。
 *    F2 `sub_min >= mean/64`       … フレーム自身のコントラストに対して十分大きい
 *        平均から導くので露出・被写体が変わっても意味が保たれる。
 *    F3 `mean >= 4096`             … **フレームに中身が在る**
 *        F1∧F2 だけでは「ほぼ一様なフレーム」を通す（実例 mean=100・sad640=0・sub_min=50
 *          → F1: 8<=50 成立、F2: 50>=1 成立 ⇒ **PASS してしまう**）。F3 が止める。
 *        4096 は実測に基づく: 13 本の `mean` は約 66,000〜76,000 ⇒ **16 倍以上の余裕**。
 *
 *  比 8 は **実データを見る前に決めた値**であり、**通るとも落ちるとも言えない範囲**にある
 *  （AC §2-2 の見積り: `sub_min` は d≈638 が支配し 5,972〜70,000、比は 3.8〜45）。
 *  ⇒ **初回 run は `CAMSTRIDE_FUND_CALIB` を立てて OBSERVE として出し**、`sub_min` の実測を
 *    見てから比を確定する。**動かすなら理由と新しい予測を先に書く**こと
 *    （後から都合よく緩めると、この GATE も旧 GATE と同じ道をたどる）。
 */
#define CAMSTRIDE_FUND_CALIB		1	/* 較正 run。実測後に 0 にして GATE 化する */

static bool_t
camstride_fund_pass(uint32_t sad640, uint32_t mean_sad, uint32_t sub_min)
{
	return((bool_t)((sub_min >= ((sad640 + 1U) * CAMSTRIDE_FUND_RATIO))
					&& (sub_min >= (mean_sad / CAMSTRIDE_FUND_MEAN_DIV))
					&& (mean_sad >= CAMSTRIDE_FUND_MEAN_FLOOR)));
}

/*
 *  AC-3 の positive control: GC0308 のカラーバー test pattern。
 *  一次情報 `esp32-camera/sensors/private_include/gc0308_regs.h:134-135`
 *  （`OUT_CTRL = 0x2e` の bit0 = COLORBAR_ENABLE）、`sensors/gc0308.c:344-353`
 *  （`0xfe = 0x00` でページ 0 を選んでから bit0 を操作する）。
 *  縦棒なので**全ての行が同一**になる ⇒「バイトが変わった」では得られない、
 *    画素の並び（幾何）まで正しいことの証拠になる。
 */
/*
 *  run2: 「書けた」と「効いた」を分ける。設定の**直後に読み返す**。
 *  戻り値は SCCB の成否。`*readback` に読み返した 0x2e の値を返す
 *  （読めなかったときは 0x100 以上を入れて「読めていない」ことを表す）。
 */
static bool_t
cam_set_colorbar_rb(bool_t on, unsigned int *readback)
{
	unsigned int	v = 0U;
	bool_t			ok;

	*readback = 0x1FFU;					/* 「読めていない」を表す番兵 */
	if (!m5_gc0308_write_reg(GC0308_ADDR, 0xFEU, 0x00U)) {
		return(false);
	}
	if (!m5_gc0308_read_reg(GC0308_ADDR, GC_REG_DEBUG_MODE, &v)) {
		return(false);
	}
	v = on ? (v | 0x01U) : (v & ~0x01U);
	ok = m5_gc0308_write_reg(GC0308_ADDR, GC_REG_DEBUG_MODE, v);
	if (!ok) {
		return(false);
	}
	/*  読み返し。ここが run1 に欠けていた。 */
	v = 0U;
	if (!m5_gc0308_read_reg(GC0308_ADDR, GC_REG_DEBUG_MODE, &v)) {
		return(false);
	}
	*readback = v;
	return(true);
}

/*  1 フレームぶんの観測事実をログへ出す（判定はしない）。 */
static void
cam_log_stat(const char *tag, const struct cam_frame_stat *st)
{
	unsigned int	i;

	m5_log_now(tag);
	m5_log_now_u32("[CAPTURE]   capframe_len=", (unsigned int) st->len);
	m5_log_now_u32("[CAPTURE]   eof 回数=", (unsigned int) st->neof);
	m5_log_now_u32("[CAPTURE]   FB 超過打切り回数=", (unsigned int) st->novf);
	m5_log_now_u32("[CAPTURE]   開始 VSYNC を掴めた(1)=", (unsigned int) st->start_vsync);
	/*  上限 20,000,000 に達していたら待ちが効いていない（旧欠陥の指紋）。 */
	m5_log_now_u32("[CAPTURE]   開始 VSYNC 待ちの spin 回数（上限 20000000）=",
				   (unsigned int) st->vsync_spin);
	m5_log_now_u32("[CAPTURE]   VSYNC で終了(1)=", (unsigned int) st->end_vsync);
	m5_log_now_u32("[CAPTURE]   GPIO46 遷移回数（診断）=", (unsigned int) st->gpio_edges);
	for (i = 0U; i < st->neofaddr; i++) {
		m5_log_now_u32("[CAPTURE]   eof desc 番地=", (unsigned int) st->eofaddr[i]);
	}
}

#ifdef M5_CAM_FRAMEDUMP
/*
 *  段: 合成 1 枚 → colorbar 3 枚 → 実景 2 枚。
 *  合成を先に出すのは、**採取が途中で切れても伝送の positive control だけは残す**ため
 *  （切れたときに「検出器が動いていない」と「信号が無い」を分けられなくなるのを避ける）。
 */
static void
cam_framedump_phase(void)
{
	struct cam_frame_stat	s;
	unsigned int			rb = 0x1FFU;
	unsigned int			i;

	m5_log_now("==== [FD] フレーム持ち出し段 START（AC=非公開作業記録/20260804-t4-stageY-position）====");

	cam_fd_make_synth();
	cam_fd_emit(0xFFU, "[FD] tag=synth（撮っていない合成フレーム＝伝送と検出器の positive control）");

	(void) cam_set_colorbar_rb(true, &rb);
	m5_log_now_u32("[FD] colorbar ON 読み返し(bit0=1 期待)=", rb);
	for (i = 0U; i < 3U; i++) {
		cam_capture_frame(CAM_REC_LEN, &s);
		cam_log_stat("[FD] （colorbar フレーム）", &s);
		cam_fd_emit(i, "[FD] tag=colorbar");
	}

	(void) cam_set_colorbar_rb(false, &rb);
	m5_log_now_u32("[FD] colorbar OFF 読み返し(bit0=0 期待)=", rb);
	for (i = 0U; i < 2U; i++) {
		cam_capture_frame(CAM_REC_LEN, &s);
		cam_log_stat("[FD] （実景フレーム）", &s);
		cam_fd_emit(0x10U + i, "[FD] tag=scene");
	}

	m5_log_now("==== [FD] フレーム持ち出し段 END ====");
}
#endif /* M5_CAM_FRAMEDUMP */

/*
 *  G-4d 本体。AC-1/2/3、NC、チェックポイント（リング循環）を一度に採る。
 */
static void
cam_fullframe_try(void)
{
	static struct cam_frame_stat	st[5];
	struct cam_frame_stat			nc_st;
	unsigned int					i, nfull = 0U, neof_ok = 0U;
	unsigned int					rowdiff_on = 0U, rowdiff_off = 0U;
	unsigned int					nz = 0U, nff = 0U;
	bool_t							cb_on_ok, cb_off_ok;

	m5_log_now("[CAPTURE] ---- G-4d フルフレーム捕捉（ll_cam.c 忠実移植）----");
	m5_log_now_u32("[CAPTURE] node_size=", CAM_NODE_SIZE);
	m5_log_now_u32("[CAPTURE] desc 本数(循環リング)=", CAM_NDESC);
	m5_log_now_u32("[CAPTURE] half_buffer=", CAM_HALF_SIZE);
	m5_log_now_u32("[CAPTURE] rec_data_bytelen=", CAM_REC_LEN);
	m5_log_now_u32("[CAPTURE] 期待 EOF 回数/フレーム=", CAM_CHUNKS);
	m5_log_now_u32("[CAPTURE] 期待 capframe_len=", FRAME_BYTES);

	/*  LCD_CAM を上流どおりに構成し直す（vh_de_mode_en=0 へ戻す）。 */
	cam_ll_config();
	cam_vsync_route(true);			/* 上流は vsync_invert = true 固定 */
	m5_log_now_u32("[CAPTURE] CAM_CTRL（再構成後）=",
				   (unsigned int) sil_rew_mem(LCDCAM_CAM_CTRL));
	m5_log_now_u32("[CAPTURE] CAM_CTRL1（再構成後）=",
				   (unsigned int) sil_rew_mem(LCDCAM_CAM_CTRL1));
	m5_log_now_u32("[CAPTURE] IN_SEL[CAM_V_SYNC=152]（期待 0xee=46|0x80|0x40）=",
				   (unsigned int) GPIO_FUNC_IN_SEL[152]);

	/*  ---- AC-1 / AC-2 / CP: 5 フレーム連続捕捉 ---- */
	for (i = 0U; i < 5U; i++) {
		cam_capture_frame(CAM_REC_LEN, &st[i]);
	}
	for (i = 0U; i < 5U; i++) {
		m5_log_now_u32("[CAPTURE] ---- フレーム # ----", i);
		cam_log_stat("[CAPTURE]   （観測事実）", &st[i]);
		if (st[i].len == FRAME_BYTES) {
			nfull++;
			if (st[i].neof == CAM_CHUNKS) { neof_ok++; }
		}
	}

	/*  CP（自走停止点 1）: リングが循環しているか。
	 *  desc 4 本・EOF は 2 本ごと ⇒ EOF の desc 番地は 2 値の交替。
	 *  すなわち #3 の番地 == #1 の番地。 */
	{
		const struct cam_frame_stat	*s = &st[0];

		if ((s->neofaddr >= 3U) && (s->eofaddr[2] == s->eofaddr[0])
			&& (s->eofaddr[1] != s->eofaddr[0])) {
			m5_log_now("[CAPTURE] VERDICT camring=PASS_WRAPPED "
					   "(EOF 3 回目の desc 番地が 1 回目と一致・2 回目とは不一致)");
		}
		else if (s->neofaddr >= 3U) {
			m5_log_now("[CAPTURE] VERDICT camring=NO_WRAP "
					   "(EOF は 3 回以上あるが desc 番地が交替していない)");
		}
		else {
			m5_log_now("[CAPTURE] VERDICT camring=NO_WRAP "
					   "(EOF が 3 回に満たない)");
		}
	}

	/*  AC-1  */
	m5_log_now_u32("[CAPTURE] 完全長フレーム数(/5, 期待≧3)=", nfull);
	if (nfull >= 3U) {
		m5_log_now("[CAPTURE] VERDICT capframe=PASS_FULL_LEN_3_OR_MORE");
	}
	else if (nfull > 0U) {
		m5_log_now("[CAPTURE] VERDICT capframe=FULL_LEN_1_OR_2");
	}
	else if ((st[0].len > 0U) || (st[1].len > 0U)) {
		m5_log_now("[CAPTURE] VERDICT capframe=SHORT");
	}
	else {
		m5_log_now("[CAPTURE] VERDICT capframe=NO_DATA");
	}

	/*  AC-2  */
	m5_log_now_u32("[CAPTURE] うち EOF=20 だったフレーム数=", neof_ok);
	if ((nfull > 0U) && (neof_ok == nfull)) {
		m5_log_now("[CAPTURE] VERDICT capeof=PASS_20_PER_FRAME");
	}
	else if (nfull > 0U) {
		m5_log_now("[CAPTURE] VERDICT capeof=FAIL_COUNT");
	}
	else {
		m5_log_now("[CAPTURE] VERDICT capeof=NO_FULL_FRAME");
	}

	/*
	 *  ---- AC-3（run2）: positive control を**測って切り分ける** ----
	 *  AC は `非公開作業記録/20260724-camera-fullframe/AC-run2.md`。
	 *  run1 は「カラーバー ON なら行が同一になる」だけを見て不合格になり、
	 *  「実装の失敗／試験の不成立／指標の不成立」を分離できなかった。
	 */
	{
		unsigned int	rb_on = 0x1FFU, rb_off = 0x1FFU;
		unsigned int	static_on = 0U, static_off = 0U;
		unsigned int	rowsig_on = 0U, rowsig_off = 0U;
		uint32_t		sum1, sum2;
		uint32_t		bd = 0U, bs = 0U, s640 = 0U, ms = 0U;
		/*  新 GATE `camstride_fund` 用（640 未満の帯の最小値とその argmin）。 */
		uint32_t		submin = 0U, subarg = 0U;
		uint32_t		submin_off = 0U, subarg_off = 0U;
		/*  run3: 実景（colorbar OFF）側の同じ測定。留保 1 を閉じるため。 */
		uint32_t		bd_off = 0U, bs_off = 0U, s640_off = 0U, ms_off = 0U;
		uint32_t		sad1_off = 0U, sad120_off = 0U;
		/*  ON 側の SAD は frame_buf が上書きされる前に控えておく。 */
		uint32_t		sad1_on = 0U, sad120_on = 0U;
		struct cam_frame_stat	s;

		/*  (a) ON にして**読み返す**  */
		cb_on_ok = cam_set_colorbar_rb(true, &rb_on);
		m5_log_now_u32("[CAPTURE] colorbar ON の SCCB 成否(1=OK)=", cb_on_ok ? 1U : 0U);
		m5_log_now_u32("[CAPTURE] colorbar ON 直後の 0x2e 読み返し(bit0=1 期待)=", rb_on);

		/*  (d) ON で 2 枚続けて捕り、**再現するか**を見る  */
		cam_capture_frame(CAM_REC_LEN, &s);
		cam_log_stat("[CAPTURE] （colorbar ON のフレーム 1 枚目）", &s);
		cam_save_row0();
		sum1 = cam_frame_sum();

		/*  1 枚目のうちに幾何を測る（カラーバーに依存しない）  */
		rowdiff_on = cam_row_diff(0U, 120U);
		for (i = 0U; i < FRAME_LINE; i++) {
			if (frame_buf[i] != 0x00U) { nz++; }
			if (frame_buf[i] != 0xFFU) { nff++; }
		}
		m5_log_now_u32("[CAPTURE] colorbar ON  rowdiff(行0 vs 行120, /640)=", rowdiff_on);
		m5_log_now_u32("[CAPTURE] colorbar ON  先頭行の非 0x00 バイト数=", nz);
		m5_log_now_u32("[CAPTURE] colorbar ON  先頭行の非 0xFF バイト数=", nff);

		/*
		 *  AC-V4 の negative control（opt-in・既定 OFF・golden 中立）。
		 *  `camstride_cb` が **GATE として本当に落ちるか**を実演するために、
		 *  解析対象のバッファを**既知の「間違った stride」の合成画像で上書き**する
		 *  （320 バイト周期の縞）。⇒ SAD の argmin は 640 でなく 320 付近へ動き、
		 *  判定は `FAIL_MIN_NOT_640` へ落ちるはず。
		 *
		 *  この PC が**実演すること／しないこと**を明確にする:
		 *   実演する : 「stride が 640 でなくなったら検出器は落ちる」＝**判定側は生きている**
		 *   実演しない: 「実機で本当に stride が崩れたら捕まえられる」
		 *     （合成入力なので、センサ・DMA・ピン経路の実際の壊れ方は再現していない）
		 *  **できることを過大に書かない。**
		 */
#if defined(M5_NC_STRIDE)
		m5_log_now("[CAPTURE] NC: stride 解析バッファを 320B 周期の合成縞で上書きする"
				   "（AC-V4 の negative control。合成入力なので実機の壊れ方は再現しない）");
		for (i = 0U; i < FRAME_BYTES; i++) {
			frame_buf[i] = (uint8_t)(((i % 320U) < 160U) ? 0x10U : 0xE0U);
		}
#endif

		/*  (b) 実効ライン長の探索。予測: SAD は d=640 で最小  */
		cam_stride_scan(&bd, &bs, &s640, &ms, &submin, &subarg);
		m5_log_now_u32("[CAPTURE] SAD 最小を与える d（期待 640）=", (unsigned int) bd);
		m5_log_now_u32("[CAPTURE] その SAD=", (unsigned int) bs);
		m5_log_now_u32("[CAPTURE] SAD(d=640)=", (unsigned int) s640);
		m5_log_now_u32("[CAPTURE] SAD の全 d 平均（比較用）=", (unsigned int) ms);
		/*
		 *  2026-07-31（AC = 20260731-stageY-harm）: SAD の**型**を出す。
		 *  SAD は総和なので「広く薄い」と「狭く深い」を区別しない ⇒ 個数・最大・分布を別に出す。
		 *  行 0 対 行 1（640）と 行 0 対 行 2（1280）の 2 つ。判定式は書かない（OBSERVE）。
		 */
		/*
		 *  2026-07-31 夜（AC = 非公開作業記録/20260731-stageY-colpos/AC.md）:
		 *  **同一フレームで 3 ペア**を採る。旧実装は行 0 を基準に固定していたため
		 *  「行 1 対 行 2」が測れず、**壊れているのが行 0 か**を分けられなかった。
		 *  **`ndiff(r1,r2)=0` を期待値に置かない**——既に採れている全 boot の
		 *  `SAD(行0,行1)` と `SAD(行0,行2)` の照合で、**行1≠行2 は反証済み**である
		 *  （`非公開作業記録/20260731-stageY-harm/RESULT.md` の 6-2）。
		 */
		cam_diff_shape(0U,              FRAME_LINE,      "[SHAPE] [1枚目] 行 0 対 行 1");
		cam_diff_shape(0U,              FRAME_LINE * 2U, "[SHAPE] [1枚目] 行 0 対 行 2");
		cam_diff_shape(FRAME_LINE,      FRAME_LINE * 2U, "[SHAPE] [1枚目] 行 1 対 行 2");
		cam_rows_tail_dump();
#ifdef M5_CAM_REGDUMP
		/*  1 枚目側でのみ 1 回（AC = 非公開作業記録/20260801-stageY-regdump/AC.md §1）。 */
		cam_gc0308_regdump();
#endif
		/*  新 GATE `camstride_fund` の材料。OBSERVE として毎 run 必ず出す
		 *  （閾値 8 が妥当かを**同じ run の中で**検証できるようにするため）。 */
		m5_log_now_u32("[CAPTURE] [fund] 640 未満[320,638]の SAD 最小=", (unsigned int) submin);
		m5_log_now_u32("[CAPTURE] [fund] その d（argmin）=", (unsigned int) subarg);
		/*
		 *  2026-07-29 修正（現行バグだった）: 旧実装はこの 2 行が
		 *  **どちらも `CAMSTRIDE_FUND_RATIO` を使っていた**ため、
		 *  F2 の閾を `平均/8`(=8984) と表示していた。**実際に使われるのは `平均/64`(=1123)。**
		 *  ⇒ ログだけ読むと「F2 も落ちた（4148 < 8984）」と読めるが、
		 *    **実際に落ちたのは F1 だけ**（F2 は 4148 >= 1123 で通っていた）。
		 *  AC §4 では「競合周期が在る(B-2)」と「測れなかった(B-3)」で意味がまるで違うので、
		 *    この表示は**読み違えを生む**。VERDICT 自体は正しい関数から出ており判定は不変。
		 *  原因は「判定式を 1 条件から 3 条件へ変えたとき、表示側を直し忘れた」こと。
		 *
		 *  ⇒ **各条件の左辺・右辺・成否をそのまま出す**ことにした（読み手に計算させない）。
		 */
		m5_log_now_u32("[CAPTURE] [fund] F1 左辺 sub_min=", (unsigned int) submin);
		m5_log_now_u32("[CAPTURE] [fund] F1 右辺 (SAD640+1)*8=",
					   (unsigned int)((s640 + 1U) * CAMSTRIDE_FUND_RATIO));
		m5_log_now((submin >= ((s640 + 1U) * CAMSTRIDE_FUND_RATIO))
				   ? "[CAPTURE] [fund] F1=OK" : "[CAPTURE] [fund] F1=NG");
		m5_log_now_u32("[CAPTURE] [fund] F2 右辺 平均/64=",
					   (unsigned int)(ms / CAMSTRIDE_FUND_MEAN_DIV));
		m5_log_now((submin >= (ms / CAMSTRIDE_FUND_MEAN_DIV))
				   ? "[CAPTURE] [fund] F2=OK" : "[CAPTURE] [fund] F2=NG");
		m5_log_now_u32("[CAPTURE] [fund] F3 左辺 平均=", (unsigned int) ms);
		m5_log_now_u32("[CAPTURE] [fund] F3 右辺 床=",
					   (unsigned int) CAMSTRIDE_FUND_MEAN_FLOOR);
		m5_log_now((ms >= CAMSTRIDE_FUND_MEAN_FLOOR)
				   ? "[CAPTURE] [fund] F3=OK" : "[CAPTURE] [fund] F3=NG");

		/*  (c) 行距離に対する SAD の並び（自然画像なら近い行ほど似る）  */
		sad1_on   = cam_sad_at(1U * FRAME_LINE);
		sad120_on = cam_sad_at(120U * FRAME_LINE);
		m5_log_now_u32("[CAPTURE] SAD(行0,行1)=",   (unsigned int) sad1_on);
		m5_log_now_u32("[CAPTURE] SAD(行0,行2)=",   (unsigned int) cam_sad_at(2U * FRAME_LINE));
		m5_log_now_u32("[CAPTURE] SAD(行0,行4)=",   (unsigned int) cam_sad_at(4U * FRAME_LINE));
		m5_log_now_u32("[CAPTURE] SAD(行0,行8)=",   (unsigned int) cam_sad_at(8U * FRAME_LINE));
		m5_log_now_u32("[CAPTURE] SAD(行0,行16)=",  (unsigned int) cam_sad_at(16U * FRAME_LINE));
		m5_log_now_u32("[CAPTURE] SAD(行0,行120)=", (unsigned int) sad120_on);
		m5_log_now_u32("[CAPTURE] SAD(行0,行239)=", (unsigned int) cam_sad_at(239U * FRAME_LINE));

		/*  異常の「形」（2026-07-30・OBSERVE。行 0 と行 1 のみ）  */
		cam_row_shape_log(NULL, 0U, 1U);
		/*
		 *  温度（2026-07-30・OBSERVE・read-only）。
		 *  層はブートごとに変わり、既存ログの数値フィールドには層を分けるものが
		 *  無かった（RESULT.md §12）⇒ ログに**無い**条件を疑う。最も安いのが温度。
		 *  AXP2101 へは**書込みをしない**（TDIE の ADC が無効なら「無効」と出すだけ）。
		 */
		m5_axp_tdie_log("==== [AXPT] die 温度（捕捉の直後・read-only）====");

		/*  (e) 目視用の生バイト（判定には使わない）  */
		for (i = 0U; i < FRAME_LINE; i += 32U) {
			m5_log_now_u32("[CAPTURE] row0 dump=", (unsigned int) frame_buf[i]);
		}

		/*
		 *  run3 (3): 模様そのものを特徴づける（run2 §3 の推測を事実にする）。
		 *  縦棒なら 240 行すべてが同一署名になるはず。横帯なら複数の署名が出る。
		 */
		cam_build_row_sig();
		{
			unsigned int	same0 = 0U, ndist = 0U, nedge = 0U;
			unsigned int	r, k;
			uint8_t			seen[16];

			for (r = 0U; r < FRAME_H; r++) {
				bool_t	found = false;

				if (cam_row_sig[r] == cam_row_sig[0]) { same0++; }
				for (k = 0U; k < ndist; k++) {
					if (seen[k] == cam_row_sig[r]) { found = true; break; }
				}
				if (!found && (ndist < 16U)) { seen[ndist] = cam_row_sig[r]; ndist++; }
				if ((r > 0U) && (cam_row_sig[r] != cam_row_sig[r - 1U])) {
					if (nedge < 8U) {
						m5_log_now_u32("[CAPTURE] 帯の境界となる行番号=", r);
					}
					nedge++;
				}
			}
			m5_log_now_u32("[CAPTURE] 行0 と同じ署名を持つ行の本数(/240)=", same0);
			m5_log_now_u32("[CAPTURE] 相異なる署名の個数(16 で打切り)=", ndist);
			m5_log_now_u32("[CAPTURE] 署名が変化した回数=", nedge);
			if (ndist == 1U) {
				m5_log_now("[CAPTURE] VERDICT camband=UNIFORM_ALL_ROWS "
						   "(240 行すべて同一署名)");
			}
			else {
				m5_log_now("[CAPTURE] VERDICT camband=BANDED_N "
						   "(相異なる署名が 2 個以上。本数は上のログ)");
			}
		}
		cam_save_row_sig();

		/*  ON の 2 枚目  */
		cam_capture_frame(CAM_REC_LEN, &s);
		cam_log_stat("[CAPTURE] （colorbar ON のフレーム 2 枚目）", &s);
		sum2 = cam_frame_sum();
		static_on = cam_row0_vs_saved();
		cam_build_row_sig();
		rowsig_on = cam_row_sig_diff();
		m5_log_now_u32("[CAPTURE] colorbar ON  2 枚間の先頭行 不一致バイト数=", static_on);
		m5_log_now_u32("[CAPTURE] colorbar ON  チェックサム一致(1=一致)=",
					   (sum1 == sum2) ? 1U : 0U);
		m5_log_now_u32("[CAPTURE] colorbar ON  2 枚間で署名が違う行の本数(/240)=", rowsig_on);
		/*
		 *  2026-07-31 夜: **2 枚目でも同じ 3 ペアを採る**。
		 *  【なぜ要るか】型の判定はこれまで **boot あたり 1 フレーム（n=1）** でやっていた。
		 *  colorbar はフレーム間でも非定常である（正常 boot でも ON 2 枚で行 0 が
		 *  68-128 バイト違う——既存ログに在る）。**フレーム間の非定常を型判定に混ぜない**
		 *  ためには、同じ boot の 2 枚目を並べて見るのが最も安い。
		 */
		cam_diff_shape(0U,              FRAME_LINE,      "[SHAPE] [2枚目] 行 0 対 行 1");
		cam_diff_shape(0U,              FRAME_LINE * 2U, "[SHAPE] [2枚目] 行 0 対 行 2");
		cam_diff_shape(FRAME_LINE,      FRAME_LINE * 2U, "[SHAPE] [2枚目] 行 1 対 行 2");
		cam_rows_tail_dump();

		/*  OFF で同じことをする  */
		cb_off_ok = cam_set_colorbar_rb(false, &rb_off);
		m5_log_now_u32("[CAPTURE] colorbar OFF の SCCB 成否(1=OK)=", cb_off_ok ? 1U : 0U);
		m5_log_now_u32("[CAPTURE] colorbar OFF 直後の 0x2e 読み返し(bit0=0 期待)=", rb_off);

		cam_capture_frame(CAM_REC_LEN, &s);
		cam_log_stat("[CAPTURE] （colorbar OFF のフレーム 1 枚目）", &s);
		cam_save_row0();
		sum1 = cam_frame_sum();
		rowdiff_off = cam_row_diff(0U, 120U);
		m5_log_now_u32("[CAPTURE] colorbar OFF rowdiff(行0 vs 行120, /640)=", rowdiff_off);

		/*
		 *  run3 (1): 留保を閉じる —— **実景フレームでも幾何を測る**。
		 *  RESULT-run2 §5-1: run2 は colorbar ON でしか測っておらず、
		 *  「実景でも行が 640B で切れている」を実証できていなかった。
		 *  実景の SAD は 0 にはならない。**最小を与える d だけ**を見る。
		 */
		cam_stride_scan(&bd_off, &bs_off, &s640_off, &ms_off, &submin_off, &subarg_off);
		m5_log_now_u32("[CAPTURE] [実景] SAD 最小を与える d（期待 640）=", (unsigned int) bd_off);
		m5_log_now_u32("[CAPTURE] [実景] その SAD=", (unsigned int) bs_off);
		m5_log_now_u32("[CAPTURE] [実景] SAD(d=640)=", (unsigned int) s640_off);
		m5_log_now_u32("[CAPTURE] [実景] SAD の全 d 平均（比較用）=", (unsigned int) ms_off);
		sad1_off   = cam_sad_at(1U * FRAME_LINE);
		sad120_off = cam_sad_at(120U * FRAME_LINE);
		m5_log_now_u32("[CAPTURE] [実景] SAD(行0,行1)=",   (unsigned int) sad1_off);
		m5_log_now_u32("[CAPTURE] [実景] SAD(行0,行120)=", (unsigned int) sad120_off);

		/*
		 *  実景側の「形」（これが **参照** になる）。
		 *  実景は隣接行が本来違う（被写体があるので当たり前）⇒ **「広く薄い」の実例**。
		 *  ⇒ 異常層の形が実景の形に似ているのか、まったく別の形なのかが分かる。
		 *  この 1 組が無いと「n=200 は広いのか狭いのか」を判断する基準が無い。
		 */
		cam_row_shape_log("scene", 0U, 1U);

		cam_build_row_sig();
		cam_save_row_sig();

		cam_capture_frame(CAM_REC_LEN, &s);
		cam_log_stat("[CAPTURE] （colorbar OFF のフレーム 2 枚目）", &s);
		sum2 = cam_frame_sum();
		static_off = cam_row0_vs_saved();
		cam_build_row_sig();
		rowsig_off = cam_row_sig_diff();
		m5_log_now_u32("[CAPTURE] colorbar OFF 2 枚間の先頭行 不一致バイト数=", static_off);
		m5_log_now_u32("[CAPTURE] colorbar OFF チェックサム一致(1=一致)=",
					   (sum1 == sum2) ? 1U : 0U);
		m5_log_now_u32("[CAPTURE] colorbar OFF 2 枚間で署名が違う行の本数(/240)=", rowsig_off);

		/*
		 *  ---- 判定 camstride（手順 5 でアームごとに分割）----
		 *
		 *  2026-07-25（`DESIGN.md` §3・原則 3）: **カラーバー側を GATE、
		 *  実景側を OBSERVE に分けた。**
		 *  【なぜ】これは**内容（画素値）の測定**なので、実景は被写体に依存する。
		 *  実測（8 run）: カラーバー側は **argmin=640 で全 run 不変**、
		 *  実景側は **640 → 320 へ動いた**（暗くて構造が無いと相関の谷が立たない）。
		 *  ⇒ 旧 `PASS_MIN_AT_640_CB_ONLY` は「実景で外した」ことを**合否の名前に
		 *  埋めていた**が、それは被写体の性質であって欠陥ではない。
		 *
		 *  GATE にできる根拠（原則 7）: この判定は**余裕が桁違い**である
		 *  ——SAD(640)=0 に対し全 d 平均は約 70,912。ノイズで argmin は動かない。
		 *  （同じ「カラーバー上の内容の測定」でも `camstatic_cb` は完全一致を要求＝
		 *  余裕ゼロなので GATE にできない。）
		 *
		 *  旧キー `camstride` も当面**併記**する（対応の実証後に別 commit で削除）。
		 */
		/*
		 *  2026-07-29: `camstride_cb` を **GATE から OBSERVE へ降格**した。
		 *  **判定式もキーも値の綴りも変えていない**——過去 10 run との比較可能性を
		 *  壊さないため。変えたのは「GATE を名乗るか」だけである。
		 *  降格の理由は `cam_stride_scan()` の頭のコメント（倍数 1280 との構造的同点）。
		 *  上の 1262-1265 行の「余裕が桁違い」という旧根拠は **比較相手を
		 *  間違えていた**（全 d 平均に対しては桁違いでも、1280 に対しては 9%）。
		 *  GATE の役目は下の `camstride_fund` が引き継ぐ。
		 */
		if (bd == FRAME_LINE) {
			m5_log_now("[CAPTURE] VERDICT camstride_cb=PASS_MIN_AT_640 "
					   "(OBSERVE へ降格。argmin は倍数 1280 と構造的に同点で"
					   "ノイズで入れ替わる。GATE は camstride_fund)");
		}
		else {
			m5_log_now("[CAPTURE] VERDICT camstride_cb=FAIL_MIN_NOT_640 "
					   "(OBSERVE へ降格。これ単独では欠陥を意味しない。値は上のログ)");
		}

		/*
		 *  新 GATE: 640 が**基本**周期か（640 未満に競合する周期が無いか）。
		 *  条件 2 本の意味は `camstride_fund_pass()` の頭のコメントを見ること
		 *  （2 本目が無いと negative control が PASS してしまう）。
		 */
#if CAMSTRIDE_FUND_CALIB
		/*  較正 run（AC §7-2 の決定）: 閾値が未確定なので **OBSERVE として出す**。
		 *  段 Y の合否には**数えない**。`sub_min` の実測を見て比を確定した後、
		 *  `CAMSTRIDE_FUND_CALIB` を 0 にして GATE 化する。 */
		m5_log_now(camstride_fund_pass(s640, ms, submin)
				   ? "[CAPTURE] VERDICT camstride_fund=OBSERVE_CALIB_WOULD_PASS "
					 "(OBSERVE。閾値未確定の較正 run。合否に数えない)"
				   : "[CAPTURE] VERDICT camstride_fund=OBSERVE_CALIB_WOULD_FAIL "
					 "(OBSERVE。閾値未確定の較正 run。合否に数えない)");
#else
		if (camstride_fund_pass(s640, ms, submin)) {
			m5_log_now("[CAPTURE] VERDICT camstride_fund=PASS_640_IS_FUNDAMENTAL "
					   "(GATE。640 未満に競合周期が無く、SAD が全潰れでもない)");
		}
		else {
			m5_log_now("[CAPTURE] VERDICT camstride_fund=FAIL_NOT_FUNDAMENTAL "
					   "(GATE。640 未満に競合周期が在るか、SAD が全潰れ。値は上のログ)");
		}
#endif
		m5_log_now((bd_off == FRAME_LINE)
				   ? "[CAPTURE] VERDICT camstride_scene=OBSERVED_MIN_AT_640 "
					 "(OBSERVE。実景は被写体依存なので合否を名乗らない)"
				   : "[CAPTURE] VERDICT camstride_scene=OBSERVED_MIN_AT_OTHER "
					 "(OBSERVE。実景に構造が無いと谷が立たない＝欠陥ではない。値は上のログ)");

		/*  旧キー `camstride` は削除した（2026-07-25）。新旧併記を 15 本のログで
		 *  機械照合し矛盾 0 件を確認したうえで落とした。新は camstride_cb / camstride_scene。 */
		if ((sad1_on < sad120_on) && (sad1_off < sad120_off)) {
			m5_log_now("[CAPTURE] VERDICT camgeom=PASS_NEAR_ROWS_CLOSER_BOTH");
		}
		else if (sad1_on < sad120_on) {
			m5_log_now("[CAPTURE] VERDICT camgeom=PASS_NEAR_ROWS_CLOSER_CB_ONLY");
		}
		else {
			m5_log_now("[CAPTURE] VERDICT camgeom=NO_ROW_STRUCTURE");
		}

		/*  判定 camcb: 「書けた」ではなく「効いた」を見る  */
		if (!cb_on_ok || !cb_off_ok) {
			m5_log_now("[CAPTURE] VERDICT camcb=FAIL_SCCB "
					   "(0x2e の読み書きが SCCB レベルで失敗)");
		}
		else if (((rb_on & 0x01U) == 0x01U) && ((rb_off & 0x01U) == 0x00U)
				 && (rb_on < 0x100U) && (rb_off < 0x100U)) {
			m5_log_now("[CAPTURE] VERDICT camcb=PASS_BIT_READBACK "
					   "(ON で bit0=1・OFF で bit0=0 が読み返せた)");
		}
		else {
			m5_log_now("[CAPTURE] VERDICT camcb=FAIL_NOT_STICKY "
					   "(書込みは成功したのに読み返すと変わっていない)");
		}

		/*
		 *  判定 camstatic（run3 で作り替えた。RESULT-run2 §5-3 の欠陥修正）
		 *
		 *  run2 の版は**先頭行 640B ＝ フレームの 0.4% だけ**で判定しておきながら
		 *  `PASS_STATIC_...`（＝フレームが静止している）と名乗っていた。しかも実測で
		 *  「先頭行は一致・全体チェックサムは不一致」と食い違った。
		 *  CONTINUATION-2 §3 の「判定名に結論を書き込むと実測がその言葉に引きずられる」
		 *  型そのものなので、**240 行すべての署名比較**へ変え、名前も測定に合わせる。
		 *  `PARTIAL_...` の受け皿を用意するのは、run2 の観測（先頭は一致・全体は不一致）が
		 *  ありのままに出る場所が要るから。二択にすると事実が潰れる。
		 */
		/*
		 *  2026-07-25（手順 5・原則 5 と原則 7）: **アームごとの OBSERVE に分けた。**
		 *
		 *  【なぜ GATE にしないか】原則 7。この判定は**行署名の完全一致**を要求するので
		 *  **余裕がゼロ**であり、**センサノイズ 1 ビットで行が「相違」に転ぶ**。
		 *  実測: カラーバー側でも**同一バイナリ 4 run で 160/177/178/176 と振れた**。
		 *  ⇒ **完全一致を要求する判定は原理的に GATE にできない。**
		 *
		 *  【なぜ名前を変えるか】原則 5。旧 `FAIL_NOT_STATIC` は
		 *  **「静止しているはず」という前提を名前に埋めていた**。被写体が動いていれば
		 *  「静止していない」は**正しい観測**であって失敗ではない。
		 *  ⇒ 事実だけを書く（`OBSERVED_ROWSDIFF_*`）。数は上の生値行。
		 *
		 *  副産物として前提が 1 つ崩れた: **カラーバーでも 2 枚間で 160/240 行が相違する**
		 *  ＝既知入力なのは**模様**であって**画素値**ではない。
		 *
		 *  旧キー `camstatic` も当面**併記**する（対応の実証後に別 commit で削除）。
		 */
		m5_log_now((rowsig_on == 0U)
				   ? "[CAPTURE] VERDICT camstatic_cb=OBSERVED_ROWSDIFF_ZERO "
					 "(OBSERVE。カラーバー 2 枚間で相違行 0＝完全再現。数は上の生値行)"
				   : "[CAPTURE] VERDICT camstatic_cb=OBSERVED_ROWSDIFF_NONZERO "
					 "(OBSERVE。完全一致は余裕ゼロなので GATE にしない。数は上の生値行)");
		m5_log_now((rowsig_off == 0U)
				   ? "[CAPTURE] VERDICT camstatic_scene=OBSERVED_ROWSDIFF_ZERO "
					 "(OBSERVE。実景でも相違 0＝暗所・レンズ塞がりの可能性。数は上の生値行)"
				   : "[CAPTURE] VERDICT camstatic_scene=OBSERVED_ROWSDIFF_NONZERO "
					 "(OBSERVE。被写体依存なので合否を名乗らない。数は上の生値行)");

		/*  旧キー `camstatic` は削除した（2026-07-25）。新旧併記を 15 本のログで
		 *  機械照合し矛盾 0 件を確認したうえで落とした。新は camstatic_cb / camstatic_scene。 */

		/*  判定 campc（run1 と同じ指標。比較のため残す）  */
		if (!cb_on_ok || !cb_off_ok) {
			m5_log_now("[CAPTURE] VERDICT campc=INCONCLUSIVE_SCCB "
					   "(カラーバーの切替えが SCCB で失敗＝試験が不成立)");
		}
		else if ((rowdiff_on <= 32U) && (rowdiff_off >= 128U)) {
			m5_log_now("[CAPTURE] VERDICT campc=PASS_ROWID_ONLY_WITH_COLORBAR");
		}
		else if (rowdiff_on > 32U) {
			m5_log_now("[CAPTURE] VERDICT campc=FAIL_NO_ROW_IDENTITY");
		}
		else {
			m5_log_now("[CAPTURE] VERDICT campc=FAIL_ROWID_ALWAYS");
		}
	}

	/*
	 *  ---- NC: desc 境界に合わない rec_data_bytelen で崩れることの実演 ----
	 *  run2 で主指標を差し替えた（RESULT-run1 §4）。`len` は**コピー量**であって
	 *  受信量ではなく、EOF ごとに無条件で 7,680B 積むので必ず 153,600 に達する
	 *  （run1 実測: len=153,600・EOF=75・FB 超過打切り 55）。判別能力を持つのは
	 *  **EOF 回数**と**FB 超過打切り回数**。
	 */
	m5_log_now_u32("[CAPTURE] ---- NC: rec_data_bytelen を境界非整合へ ----", CAM_REC_NC);
	cam_capture_frame(CAM_REC_NC, &nc_st);
	cam_log_stat("[CAPTURE] （NC のフレーム）", &nc_st);
	if ((nc_st.neof != CAM_CHUNKS) || (nc_st.novf != 0U)) {
		m5_log_now("[CAPTURE] VERDICT camnc=PASS_ACCOUNTING_BREAKS "
				   "(境界非整合では EOF 回数か FB 超過打切り回数が合わない)");
	}
	else {
		m5_log_now("[CAPTURE] VERDICT camnc=FAIL_WORKS_ANYWAY "
				   "(境界一致は本質ではなかった＝仮説の反証)");
	}

#ifdef M5_CAM_FRAMEDUMP
	/*  T-4: フレーム全体の持ち出し。既存の判定を 1 つも動かさないよう**末尾**に置く。 */
	cam_framedump_phase();
#endif

	m5_log_now("[CAPTURE] ---- G-4d END ----");
}

/*
 *  DVP のピンを GPIO マトリクス経由で LCD_CAM の入力信号へ繋ぐ
 *
 *  【なぜ要るか（初版で欠けていた）】
 *  信号プローブで `FUN_IE=1` を確認していたが、それは**パッドの入力バッファが
 *  有効**という意味でしかない。**ペリフェラルへの結線は別**である。
 *  I2C で `set_pin`（`common.cpp:1170-`）が
 *  `esp_rom_gpio_connect_in_signal()` を呼んでいたのと同じことを、
 *  カメラの 11 本についてやる必要がある。
 *  初版はこれを飛ばしたため、CAM の設定もディスクリプタも正しいのに
 *  **GDMA が 1 バイトも受け取らなかった**（`rx_desc` の owner が 1 のまま。
 *  `build/g3c2/s6c-run1.log`）。
 *
 *  【番地・信号番号（一次情報）】
 *    gpio_reg.h:2669   GPIO_FUNC0_IN_SEL_CFG_REG = 0x60004000 + 0x154
 *                      （信号 n → +n*4。下位 6bit に GPIO 番号、bit7 = マトリクス経由）
 *    gpio_sig_map.h:235-273
 *      CAM_DATA_IN0..7 = 133..140 / CAM_PCLK = 149 / CAM_H_ENABLE = 150 / CAM_V_SYNC = 152
 *  【ピン（回路図で一次確認済）】
 *    D0..D7 = 39,40,41,42,15,16,48,47 / PCLK = 45 / HREF = 38 / VSYNC = 46
 *
 *  2026-07-24（G-4d）2 点の変更:
 *   (a) **`CAM_H_SYNC`(151) への結線をやめた。** あれは `VH_DE_MODE_EN=1`
 *       （VSYNC が死んでいた時代の回避策）が要求したもので、上流 `ll_cam_set_pin`
 *       （`ll_cam.c:384-418`）は HSYNC を結線しない。`VH_DE_MODE_EN=0` へ戻したので不要。
 *   (b) **IO_MUX を明示的に構成する**（`PIN_FUNC_SELECT` + 入力有効 + プルなし）。
 *       これまでは `M5.begin()` の副作用に暗黙に依存していた（レビュー §B が
 *       「過去 4 件のスタブ欠落と同型の潜在依存」と指摘）。
 *   `CAM_V_SYNC` の反転（`vsync_invert = true`）は `cam_vsync_route()` が持つ。
 *     上流も `ll_cam_set_pin` で `cam->vsync_invert` を渡している（`ll_cam.c:394`）。
 */
static void
cam_route_pins(void)
{
	static const uint8_t	sig[11] = {
		133U, 134U, 135U, 136U, 137U, 138U, 139U, 140U,	/* CAM_DATA_IN0..7 */
		149U,			/* CAM_PCLK      */
		150U,			/* CAM_H_ENABLE (DE) */
		152U			/* CAM_V_SYNC    */
	};
	static const uint8_t	pin[11] = {
		39U, 40U, 41U, 42U, 15U, 16U, 48U, 47U,			/* D0..D7 */
		45U,			/* PCLK  */
		38U,			/* HREF → DE    */
		46U				/* VSYNC */
	};
	unsigned int	i;

	for (i = 0U; i < 11U; i++) {
		/*  (b) パッド側を先に整える。マトリクスだけ張っても入力バッファが
		 *  無効／別機能に割り当てられていれば信号は届かない。 */
		cam_pin_input(pin[i]);
		GPIO_FUNC_IN_SEL[sig[i]] = (uint32_t) pin[i] | IN_SEL_USE_MATRIX;
	}
	/*  VSYNC だけは反転入力にする（上流 `cam_obj->vsync_invert = true` 固定、
	 *  `cam_hal.c:546`）。合成 VSYNC（`cam_do_vsync`）もこの反転を使う。 */
	cam_vsync_route(true);
	/*  G-3e 真因修正（2026-07-23）: M5.begin()（表示/ボード初期化）が GPIO46(VSYNC) を
	 *  出力=High に設定しており，ESP がセンサの VSYNC を上書きしていた（GPIO_ENABLE1 の
	 *  bit14=1・GPIO_OUT1 bit14=1 を実測）。cam_route_pins は入力マトリクスしか設定せず，
	 *  出力ドライバを無効化していなかったのが欠陥。DVP 入力ピンの出力ドライバを無効化して
	 *  センサ出力を読めるようにする。これで vsobs=VSYNC_PRESENT になる（RESULT-G3d.md）。
	 *  ※HREF(38) が動いていたのは pin38 が出力にされていなかったから（非対称の説明）。 */
	{
		volatile uint32_t *const en1  = (volatile uint32_t *)(uintptr_t)0x6000402CU; /* GPIO_ENABLE1_REG  (32-63) */
		volatile uint32_t *const en0c = (volatile uint32_t *)(uintptr_t)0x60004028U; /* GPIO_ENABLE_W1TC  (0-31)  */
		volatile uint32_t *const en1c = (volatile uint32_t *)(uintptr_t)0x60004034U; /* GPIO_ENABLE1_W1TC (32-63) */

		m5_log_now_u32("[CAPTURE] GPIO_ENABLE1（出力有効, 前）=", (unsigned int) *en1);
		m5_log_now_u32("[CAPTURE]   VSYNC(46) 出力有効?(bit14, 1=真因)=", (unsigned int)((*en1 >> 14) & 1U));
		*en1c = 0x0001E7C0U;	/* 出力無効化: 38,39,40,41,42,45,46,47,48 (pin-32) */
		*en0c = 0x00018000U;	/* 出力無効化: D4=15, D5=16 */
		m5_log_now_u32("[CAPTURE] GPIO_ENABLE1（無効化後・bit14=0 期待）=", (unsigned int) *en1);
	}
	/*  書けたことを読み返しで確かめる（書込み経路の positive control）。 */
	m5_log_now_u32("[CAPTURE] IN_SEL[CAM_PCLK=149]（期待 0xad=45|0x80）=",
				   (unsigned int) GPIO_FUNC_IN_SEL[149]);
	m5_log_now_u32("[CAPTURE] IN_SEL[CAM_DATA_IN0=133]（期待 0xa7=39|0x80）=",
				   (unsigned int) GPIO_FUNC_IN_SEL[133]);
	m5_log_now_u32("[CAPTURE] IN_SEL[CAM_V_SYNC=152]（期待 0xee=46|0x80|0x40 反転）=",
				   (unsigned int) GPIO_FUNC_IN_SEL[152]);
	m5_log_now_u32("[CAPTURE] IO_MUX[PCLK=45]（MCU_SEL=1・FUN_IE=1 期待）=",
				   (unsigned int) sil_rew_mem(IOMUX_REG(45U)));
}

/*
 *  長時間観測：VSYNC / HREF の**遷移回数**を数える（read-only）
 *
 *  【なぜ要るか】G-3a/G-3b の観測窓は 4096 サンプル ≒ 1ms しかなく、
 *  20fps のフレーム周期 50ms を**捉えられていない**。
 *  極性（`CAM_VSYNC_INV` / `CAM_HSYNC_INV`）を推測で設定し始める前に、
 *  **センサが実際にどんな波形を出しているか**を測る。
 *  「測ってから設定する」——推測合戦にしないため。
 *
 *  約 200ms 観測すれば 20fps なら VSYNC の遷移が 8 回程度見えるはず。
 *  見えなければ「VSYNC が動いていない」＝別の問題。
 */
static void
cam_observe_long(void)
{
	volatile uint32_t *const in1 = (volatile uint32_t *)(uintptr_t)0x60004040U;
	const uint32_t	NS = 2000000U;		/* ざっくり 200ms 相当 */
	uint32_t		prev = *in1;
	uint32_t		n_vs = 0U, n_hr = 0U, n_pc = 0U;
	uint32_t		vs_hi = 0U, hr_hi = 0U;
	uint32_t		k;
	/*  G-3e 多ピン sweep: in1(GPIO32..63) 各ビットの遷移数を数え，フレームレート級
	 *  （200ms で数〜数十回）の遷移がどこかのピンに出ていないかを見る。出ていれば
	 *  「VSYNC は別ピン／観測誤り」，どこにも無ければ「センサがフレーム同期を生成せず」。 */
	uint32_t		tr[32];
	unsigned int	bi;

	for (bi = 0U; bi < 32U; bi++) { tr[bi] = 0U; }

	for (k = 0U; k < NS; k++) {
		const uint32_t	cur = *in1;
		const uint32_t	ch  = cur ^ prev;
		uint32_t		chb = ch;

		while (chb != 0U) {			/* G-3e: 遷移した全ビットを数える */
			tr[(unsigned int) __builtin_ctz(chb)]++;
			chb &= chb - 1U;
		}
		if ((ch & (1U << (46 - 32))) != 0U) { n_vs++; }
		if ((ch & (1U << (38 - 32))) != 0U) { n_hr++; }
		if ((ch & (1U << (45 - 32))) != 0U) { n_pc++; }
		if ((cur & (1U << (46 - 32))) != 0U) { vs_hi++; }
		if ((cur & (1U << (38 - 32))) != 0U) { hr_hi++; }
		prev = cur;
	}
	m5_log_now("[CAPTURE] ---- 長時間観測（約 200ms 相当）----");
	m5_log_now_u32("[CAPTURE] サンプル数=", (unsigned int) NS);
	m5_log_now_u32("[CAPTURE] VSYNC(46) 遷移回数=", (unsigned int) n_vs);
	m5_log_now_u32("[CAPTURE] VSYNC High だったサンプル数=", (unsigned int) vs_hi);
	m5_log_now_u32("[CAPTURE] HREF(38)  遷移回数=", (unsigned int) n_hr);
	m5_log_now_u32("[CAPTURE] HREF High だったサンプル数=", (unsigned int) hr_hi);
	m5_log_now_u32("[CAPTURE] PCLK(45)  遷移回数（エイリアス）=", (unsigned int) n_pc);
	m5_log_now("[CAPTURE] ---- G-3e 多ピン sweep（in1=GPIO32..63 遷移数・非0のみ）----");
	for (bi = 0U; bi < 32U; bi++) {
		if (tr[bi] != 0U) {
			m5_log_now_u32("[CAPTURE] sweep GPIO=", bi + 32U);
			m5_log_now_u32("[CAPTURE]   遷移数=", (unsigned int) tr[bi]);
		}
	}
	if (n_vs == 0U) {
		m5_log_now("[CAPTURE] VERDICT vsobs=NO_VSYNC (フレーム同期が出ていない)");
	}
	else {
		m5_log_now("[CAPTURE] VERDICT vsobs=VSYNC_PRESENT (フレーム同期あり)");
	}
}

void
m5_cam_capture_try(void)
{
	unsigned int	nc_chg, on_chg, off_chg;
	unsigned int	nd_nc = 0U, nd_on = 0U, nd_off = 0U;

#if defined(M5_SDSPI)
	/*
	 *  §38 追補: カメラが ch0 に触る**前**に撮る（実行順序に依存しないため。
	 *  上の extern 宣言のコメント参照）。M2M 試験が先に走っていれば
	 *  `gdma_ch0_have` が既に立っており本呼び出しは no-op。
	 */
	m5_gdma_ch0_snapshot();
#endif

#ifdef M5_CAM_FB_PSRAM
	/*  段Y: **カメラを動かす前に**、getter の writeback が効くことを数値で確かめる。 */
	m5_cam_fb_wb_check();
#endif

	m5_log_now("==== [CAPTURE] G-3c: LCD_CAM+GDMA で画素を運ぶ ====");
	m5_log_now_u32("[CAPTURE] 取得長（フレーム全体ではない）=", CAP_LEN);

	/*  ---- LCD_CAM のクロックと初期設定 ---- */
	sil_wrw_mem(SYS_PERIP_CLK_EN1,
				sil_rew_mem(SYS_PERIP_CLK_EN1) | SYS_LCDCAM_BIT);
	sil_wrw_mem(SYS_PERIP_RST_EN1,
				sil_rew_mem(SYS_PERIP_RST_EN1) & ~SYS_LCDCAM_BIT);
	sil_wrw_mem(GDMA_MISC_CONF,
				sil_rew_mem(GDMA_MISC_CONF) | BIT_GDMA_CLK_EN);

	/*  CAM をリセットしてから 8bit で構成する。
	 *  2BYTE_EN=0（8bit 入力）、VH_DE_MODE_EN=0（VSYNC/HSYNC モード）、
	 *  VSYNC_FILTER_EN=1（グリッチ除去）。極性反転は既定のまま（未検証なので触らない）。 */
	sil_wrw_mem(LCDCAM_CAM_CTRL1, CAM_RESET | CAM_AFIFO_RESET);
	sil_wrw_mem(LCDCAM_CAM_CTRL1, 0U);

	/*  CAM_CTRL: **クロック源を選ぶ**（0 は "Clock source is disabled"）。
	 *  データのサンプリングは外部 PCLK(20MHz) が行うが、モジュール内部ロジックには
	 *  別途クロックが要る。PLL_F160M(=3) を分周 2 で 80MHz とし、PCLK に対して
	 *  十分速くしておく。分周値の選定はこちらの判断であり、
	 *  「これでなければならない」という一次情報は持っていない。 */
	sil_wrw_mem(LCDCAM_CAM_CTRL,
				(3U << CAM_CLK_SEL_S) | (2U << CAM_CLKM_DIV_NUM_S));

	/*
	 *  CAM_CTRL1: 取得バイト長 ＋ VH_DE_MODE_EN=1。2BYTE_EN=0 で 8bit。
	 *
	 *  2026-07-22: `VH_DE_MODE_EN` を **1** にした。推測ではなく
	 *  **レジスタ説明と実測の一致**による:
	 *    ヘッダ :237-240「1: Input control signals are CAM_DE and CAM_HSYNC.
	 *                    **CAM_VSYNC is 1**. 0: ... CAM_DE and CAM_VSYNC ...」
	 *    実測（200ms 観測）: **VSYNC は遷移 0 回・常時 High**、HREF は 9,102 回遷移、
	 *    PCLK は走っている（`build/g3c4/s6c-run1.log`）
	 *  ⇒ 「CAM_VSYNC is 1」という mode 1 の前提が**まさに現状**である。
	 *  mode 1 は DE と HSYNC の両方を要求するので、HREF を
	 *  `CAM_H_ENABLE`(150) と `CAM_H_SYNC`(151) の**両方**へ結線した。
	 *  VSYNC フィルタは VSYNC を使わないので外す。
	 */
	sil_wrw_mem(LCDCAM_CAM_CTRL1,
				((CAP_LEN - 1U) & 0xFFFFU) | CAM_VH_DE_MODE_EN);
	sil_wrw_mem(LCDCAM_CAM_CTRL, sil_rew_mem(LCDCAM_CAM_CTRL) | CAM_UPDATE);
	/*  DVP ピンを LCD_CAM へ結線する（初版で欠けていた）。 */
	cam_route_pins();

	m5_log_now_u32("[CAPTURE] CAM_CTRL=",  (unsigned int) sil_rew_mem(LCDCAM_CAM_CTRL));
	m5_log_now_u32("[CAPTURE] CAM_CTRL1=", (unsigned int) sil_rew_mem(LCDCAM_CAM_CTRL1));

	/*  ---- AC-G3c-1: negative control を**先に**。CAM を start しない ---- */
	(void) m5_gc0308_write_reg(GC0308_ADDR, GC_REG_OUTPUT_EN, 0x00U);	/* ストリーム OFF */
	nc_chg = cap_once(false, &nd_nc);
	m5_log_now_u32("[CAPTURE] NC（CAM 未起動）変化バイト数（期待 0）=", nc_chg);
	m5_log_now((nc_chg == 0U)
			   ? "[CAPTURE] VERDICT cap_nc=PASS_NO_WRITE_WITHOUT_CAM (判定は有効)"
			   : "[CAPTURE] VERDICT cap_nc=FAIL_WROTE_WITHOUT_CAM (別経路が書いている)");

	/*  ---- AC-G3d: 初期化レジスタ列を適用（フレームタイミングを完成させる）----
	 *  G-3c で「VSYNC が一度も出ない＝初期化列不足」という推測に至った。
	 *  vendored 表（320×240 RGB565）を順に SCCB で書く。書込み失敗は
	 *  fail-closed で捕まえ、判定に出す（「全部書けた」と「途中失敗」を分ける）。 */
	{
		unsigned int	nw = 0U, nd = 0U;
		bool_t			ok;

		ok = m5_gc0308_apply_320x240_rgb565(GC0308_ADDR, &nw, &nd);
		m5_log_now_u32("[CAPTURE] 初期化列: 書いたレジスタ数=", nw);
		m5_log_now_u32("[CAPTURE] 初期化列: 遅延(0xff)回数=", nd);
		if (ok) {
			m5_log_now("[CAPTURE] VERDICT caminit=PASS_APPLIED "
					   "(初期化列を最後まで SCCB で書けた)");
		}
		else {
			m5_log_now_u32("[CAPTURE] 初期化列: 途中で SCCB 失敗。書けた数=", nw);
			m5_log_now("[CAPTURE] VERDICT caminit=FAIL_SCCB "
					   "(途中で書込みが失敗＝表は完全には入っていない)");
		}
	}

	/*  ---- AC-G3c-2/3: ストリーム ON ＋ CAM start ---- */
	/*  G-3e（2026-07-23）: 0x25=0xff（全出力 ON）を試したが VSYNC は出ず＝output-enable
	 *  ビット説は反証。正値 0x0f に戻す（RESULT-G3d.md）。 */
	(void) m5_gc0308_write_reg(GC0308_ADDR, GC_REG_OUTPUT_EN, 0x0FU);
	/*  設定を推測で変える前に、センサが実際に何を出しているかを測る。 */
	cam_observe_long();
	on_chg = cap_once(true, &nd_on);
	m5_log_now_u32("[CAPTURE] 取得後 変化バイト数=", on_chg);
	m5_log_now_u32("[CAPTURE] 値の種類（1=全部同値, 2=複数）=", nd_on);
	m5_log_now_u32("[CAPTURE] rx_desc.dw0（owner=bit31 が 0 なら完了）=",
				   (unsigned int) cap_rx_desc.dw0);
	m5_log_now_u32("[CAPTURE] 先頭 4 バイト b0=", (unsigned int) cap_buf[0]);
	m5_log_now_u32("[CAPTURE]   b1=", (unsigned int) cap_buf[1]);
	m5_log_now_u32("[CAPTURE]   b2=", (unsigned int) cap_buf[2]);
	m5_log_now_u32("[CAPTURE]   b3=", (unsigned int) cap_buf[3]);

	/*  ---- AC-G4d: フルフレーム捕捉（ll_cam.c 忠実移植）----
	 *  ここで LCD_CAM は `cam_ll_config()` により上流構成
	 *  （`vh_de_mode_en=0` / `vsync_filter_en=1` / `rec_data_bytelen=7679`）へ
	 *  **張り替わる**。以降の `cap_once` は同じ構成の下で走る（下の可逆性試験は
	 *  「ストリームを止めれば止まる」を見るものなので構成に依らない）。 */
	cam_fullframe_try();

	/*  ---- AC-G3c-5: 可逆性。ストリームを戻して再取得 ---- */
	(void) m5_gc0308_write_reg(GC0308_ADDR, GC_REG_OUTPUT_EN, 0x00U);
	off_chg = cap_once(true, &nd_off);
	m5_log_now_u32("[CAPTURE] ストリーム OFF 後 変化バイト数（期待 0）=", off_chg);

	/*
	 *  ---- 総合判定 ----
	 *  2026-07-25（手順 5・原則 2）: **`NO_DATA` を `INCONCLUSIVE_*` へ改名した。**
	 *  【なぜ】`NO_DATA`（変化 0＝そもそも何も動いていない）は**試験の不成立**であって
	 *  失敗ではない。しかし旧名は `NOT_REVERSIBLE`（本当の異常）と**同じ顔**をしていた。
	 *  実測でこの 2 値は**同一バイナリ 4 run でも混在した**（類型 C・原因未特定）。
	 *  不成立と失敗が分かれていないと、振れを「回帰」と誤読する。
	 *  ⇒ 電池の `battpc` で不成立と失敗を分けたのが実際に効いた（満充電を不具合と
	 *  誤認せずに済んだ）ので、同じ作法をここへ広げる。
	 *  `capture` が振れる**原因の究明は別項目**（本 AC の対象外と宣言済み）。
	 */
	if (nc_chg != 0U) {
		m5_log_now("[CAPTURE] VERDICT capture=INVALID_NC_FAILED (NC が破れているので判定しない)");
	}
	else if ((on_chg == 0U) && (off_chg == 0U)) {
		m5_log_now("[CAPTURE] VERDICT capture=INCONCLUSIVE_NO_DATA "
				   "(変化 0＝経路が繋がっていない。**試験の不成立**であって失敗ではない。"
				   "同一バイナリでも NOT_REVERSIBLE と混在する＝類型 C・原因は別項目)");
	}
	else if ((on_chg != 0U) && (off_chg == 0U) && (nd_on >= 2U)) {
		m5_log_now("[CAPTURE] VERDICT capture=PASS_BYTES_MOVED "
				   "(可逆性あり・複数の値＝データ経路が本当にバイトを運んだ)");
	}
	else if ((on_chg != 0U) && (off_chg == 0U)) {
		m5_log_now("[CAPTURE] VERDICT capture=UNIFORM_ONLY "
				   "(可逆だが全部同値＝固定電位の疑い。『取れた』とは書かない)");
	}
	else {
		m5_log_now("[CAPTURE] VERDICT capture=NOT_REVERSIBLE "
				   "(ストリーム OFF でも変化＝因果が確定しない)");
	}

	/*  後始末: ストリームは OFF のまま（上で戻してある）。CAM も停止済み。 */
	m5_log_now("[CAPTURE] 主張の上限は「バイトが変化した」まで。"
			   "フレーム取得・画像としての正しさは主張しない");
	m5_log_now("==== [CAPTURE] G-3c END ====");
}

/*
 *  ============================================================================
 *  P-1-1（2026-07-25）: 捕捉したフレームを外（LCD 描画）へ渡す口
 *  ============================================================================
 *  AC は `非公開作業記録/20260725-camera-lcd-display/AC.md`。
 *
 *  `frame_buf` を extern せず **getter で const ポインタを返す**。描画側は読むだけで
 *  よく、書ける口を開けると「誰が壊したか」を追えなくなる。
 *  寸法も getter で渡す（描画側に 320/240 をハードコードさせない）。
 */
const uint8_t *
m5_cam_frame_buf(void)
{
#ifdef M5_CAM_FB_PSRAM
	/*
	 *  ここで **writeback する**（2026-07-28・段Y）。
	 *
	 *  【なぜ「ここ」なのか — 構造で保証する】
	 *  `frame_buf` が外へ出る口は**この getter だけ**である（`extern` していない）。
	 *  ⇒ **writeback を通らずにポインタを手に入れる経路が原理的に無い。**
	 *  呼出し側（`m5_sensors.cpp` の `pushImage` 直前）に置く案もあったが、
	 *    それは「入れ忘れる経路」を作る——描画箇所が増えるたびに人が覚えていないといけない。
	 *  **所有者（このモジュール）が出すときに整えて出す**方が、覚えることが 1 つ減る。
	 *
	 *  【なぜ writeback が要るのか — 実測済み】`pscache=PASS_WRITEBACK_REQUIRED`
	 *  （実機 2b-2）: writeback しないと CPU の書込みはダーティなキャッシュ行に留まり、
	 *  **PSRAM の実体には届かない**。LGFX の `Bus_SPI::writeBytes` は
	 *  呼出し側バッファを**直接 DMA** し、`esp_cache_msync` は**ディスクリプタにしか**
	 *  呼ばない（`Bus_SPI.cpp:725,910`。M5GFX に `psram` の文字列は 0 件）。
	 *  ⇒ writeback しなければ DMA は**古いデータ**を読む。
	 *
	 *  【コスト】毎回 153,600 B を writeback する。まず**正しさ**を取る。
	 *  速度が問題になったら「書いたときだけ」に絞る（dirty フラグ）——
	 *    ただしそれは「フラグを立て忘れる経路」を作るので、**測ってから**やること。
	 */
	{
		extern bool_t	cache_hal_writeback_addr(uint32_t vaddr, uint32_t size);
		uint8_t			*p = cam_fb();

#ifndef M5_CAM_FB_NOWB
		if (p != NULL) {
			(void) cache_hal_writeback_addr((uint32_t)(uintptr_t) p,
											(uint32_t) FRAME_BYTES);
		}
#else
		/*  negative control（-DA1_M5_CAM_FB_NOWB=ON）: writeback を**わざと外す**。
		 *  `psfbwb` が FAIL に転びること／LCD の表示が壊れることを実演するためだけの構成。
		 *  **板に残してはならない**（残すと以後の run が常に壊れた表示になる）。 */
		(void) cache_hal_writeback_addr;	/* 未使用警告よけ（宣言は残す） */
#endif
		return((const uint8_t *) p);
	}
#else
	return((const uint8_t *) frame_buf);
#endif
}

#ifdef M5_CAM_FB_PSRAM
/*
 *  ============================================================================
 *  段Y の GATE: `psfbwb` — **getter の writeback が本当に PSRAM へ届くか**
 *  ============================================================================
 *  【何を確かめるのか】`pscache`（2b-2 実機 PASS）は **機構**を示した:
 *  「writeback しなければ CPU の書込みはキャッシュに留まる」。
 *  しかしそれは「**この応用（getter 経由）でも writeback が効いている**」を示さない。
 *  ⇒ ここでは **production の経路そのもの**（`m5_cam_frame_buf()`）を通して測る。
 *
 *  【なぜ GDMA を使わないのか — 設計を 1 つ捨てた記録】
 *  当初は「GDMA M2M で PSRAM→SRAM へコピーして突き合わせる」案を考えた。
 *  **却下した。**`m5_gdma_m2m.c:132-133` が
 *      「ディスクリプタとバッファは内蔵 SRAM に置く。INLINK_ADDR が 20bit しか
 *        無いため PSRAM には置けない」
 *  と**明記している**。⇒ GDMA に PSRAM を読ませること自体が **未知2（GDMA の
 *  ext-mem 制約）そのもの**であり、**段Y はそれを持ち込まないための段**である。
 *  1 因子を守るために、DMA を使わずに同じ問いへ答える方法を採る。
 *
 *  【どうやって DMA 無しで「DMA が見る景色」を測るのか】
 *  `invalidate`（＝ダーティ行を書き戻さずに捨てる）してから読み返せば、
 *  **キャッシュを外した PSRAM の実体**が見える。それは DMA が見るものと同じである。
 *
 *  【always-pass でない根拠】`-DA1_M5_CAM_FB_NOWB=ON` で getter の writeback を
 *  外すと、**この判定は必ず FAIL に転ぶ**（1 因子）。これが A/B である。
 */
#define M5_FBWB_OFF		4096U		/* 先頭は他と紛れるので少し内側 */
#define M5_FBWB_LEN		1024U		/* キャッシュ行(32B)の倍数 */
#define M5_FBWB_PAT		0x3C3C3C3CU

void	m5_cam_fb_wb_check(void);
void
m5_cam_fb_wb_check(void)
{
	extern bool_t		cache_hal_invalidate_addr(uint32_t vaddr, uint32_t size);
	uint32_t			addr = 0U;
	int					st   = m5_cam_fb_verdict(&addr);
	volatile uint32_t	*w;
	uint32_t			i, ne;

	m5_log_now("==== [FBWB] frame_buf(PSRAM) の writeback 検査（段Y）====");
	if (st != 1) {
		m5_log_now_u32("[FBWB] 束縛状態(1=PSRAM)=", (unsigned int) st);
		m5_log_now("[FBWB] VERDICT psfbwb=INCONCLUSIVE_NOT_BOUND "
				   "(frame_buf が PSRAM へ束縛されていない＝この検査は成立しない。"
				   "PSRAM の窓が取れているか psraminit/psemap を見ること)");
		return;
	}
	m5_log_now_u32("[FBWB] frame_buf の番地=", (unsigned int) addr);

	/*  CPU で既知パターンを書く（ダーティ行に載る）。 */
	w = (volatile uint32_t *)(uintptr_t)(addr + M5_FBWB_OFF);
	for (i = 0U; i < (M5_FBWB_LEN / 4U); i++) {
		w[i] = M5_FBWB_PAT;
	}

	/*  production の経路を通す。ここで writeback が起きる**はず**である。 */
	(void) m5_cam_frame_buf();

	/*  キャッシュを外して PSRAM の実体を見る。 */
	(void) cache_hal_invalidate_addr(addr + M5_FBWB_OFF, M5_FBWB_LEN);

	ne = 0U;
	for (i = 0U; i < (M5_FBWB_LEN / 4U); i++) {
		if (w[i] != M5_FBWB_PAT) { ne++; }
	}
	m5_log_now_u32("[FBWB] パターンと違う語数(0 が期待値)=", (unsigned int) ne);

	if (ne == 0U) {
		m5_log_now("[FBWB] VERDICT psfbwb=PASS_GETTER_WRITES_BACK "
				   "(getter を通した後は PSRAM の実体に届いている＝"
				   "**LGFX の DMA が読んでも正しいバイトが見える**。"
				   "これは機構(pscache)ではなく**応用**の確認である)");
	}
	else {
		m5_log_now("[FBWB] VERDICT psfbwb=FAIL_NOT_WRITTEN_BACK "
				   "(getter を通したのに PSRAM へ届いていない＝**writeback が効いていない**。"
				   "この状態では表示は壊れる。A1_M5_CAM_FB_NOWB=ON なら**期待どおりの FAIL**)");
	}
}
#endif /* M5_CAM_FB_PSRAM */

unsigned int
m5_cam_frame_w(void)
{
	return(FRAME_W);
}

unsigned int
m5_cam_frame_h(void)
{
	return(FRAME_H);
}

/*
 *  P-1-1: 表示用に 1 フレーム捕捉する（カラーバーの ON/OFF を指定できる）。
 *
 *  `cam_fullframe_try()` は AC 判定つきの重い試験なので、表示のためだけに呼びたくない。
 *  ここは**捕捉だけ**を行い、成否と長さを返す。
 *  戻り値: 捕捉できたバイト数（153600 なら完全長）。0 は失敗。
 *
 *  LCD_CAM は `cam_fullframe_try()` が既に上流構成へ張り替えているので、
 *  本関数はその後に呼ばれることを前提とする（`m5_cam_capture_try()` の末尾）。
 */
/*  直近の捕捉の VSYNC 待ちの様子（`m5_cam_last_*()` で取り出す）。 */
static unsigned int	cam_last_start_vsync;
static unsigned int	cam_last_vsync_spin;

unsigned int
m5_cam_grab_for_display(bool_t colorbar_on)
{
	struct cam_frame_stat	st;
	unsigned int			rb = 0x1FFU;

	/*
	 *  2026-07-25 修正（初版のバグ）: **センサ出力を ON に戻してから捕捉する。**
	 *
	 *  【初版で何が起きたか】`m5_cam_capture_try()` は可逆性試験（AC-G3c-5）の最後に
	 *  `0x25 = 0x00`（ストリーム OFF）を書いたまま終わる（同関数末尾のコメント
	 *  「後始末: ストリームは OFF のまま」）。初版の本関数はカラーバー用の
	 *  `0xFE`/`0x2E` しか触らなかったので、**センサが 1 画素も吐かない状態で捕捉**し、
	 *  4 枚とも `len=0`（EOF が来ず spin 上限で抜ける）になった。
	 *  `cam_capture_frame()` は冒頭で `frame_buf` を `CAP_FILL(0xA5)` で埋めるため、
	 *  LCD へ送られたのは**全面 0xA5A5 の単色**だった。
	 *  しかも `0xA5A5` は**バイト対称**なので `swap565` と `rgb565` が同じ色になり、
	 *  AC §4 の「どちらが自然かを人が答える」判別も**原理的に成立しなかった**
	 *  （実機 run p11 で `camdraw=NO_FULL_FRAME`・4/4 が len=0）。
	 *
	 *  ⇒ 捕捉の前に `0x25 = 0x0F` を書く。値 0x0F は G-3b/G-3e で確定した正値
	 *  （`m5_cam_capture_try()` 内の同じ書込みと一致。0xff は G-3e で反証済み）。
	 */
	(void) m5_gc0308_write_reg(GC0308_ADDR, GC_REG_OUTPUT_EN, 0x0FU);
	(void) cam_set_colorbar_rb(colorbar_on, &rb);
	cam_capture_frame(CAM_REC_LEN, &st);
	/*  直近の捕捉の「開始 VSYNC を掴めたか／待ちの spin 回数」を呼出し側へ渡す。
	 *  VSYNC 待ち修正（AC-C2 の P3/P4）を camdraw 側から検証するため。 */
	cam_last_start_vsync = st.start_vsync;
	cam_last_vsync_spin  = st.vsync_spin;
	return((unsigned int) st.len);
}

/*  直近の `m5_cam_grab_for_display()` の VSYNC 待ちの様子（P3/P4 の検証用）。 */
unsigned int
m5_cam_last_start_vsync(void)
{
	return(cam_last_start_vsync);
}

unsigned int
m5_cam_last_vsync_spin(void)
{
	return(cam_last_vsync_spin);
}

/*
 *  P-1-1: 表示が終わったらストリームを OFF へ戻す。
 *  `m5_cam_capture_try()` の後始末（ストリーム OFF）と同じ事後状態へ揃えるため。
 *  これが無いと、表示後もセンサが吐き続ける（捕捉側は停止済みなので無害だが、
 *  センサ電力を浪費し、かつ「全試験後は OFF」という既存の契約が崩れる）。
 */
void
m5_cam_stream_off_after_display(void)
{
	(void) m5_gc0308_write_reg(GC0308_ADDR, GC_REG_OUTPUT_EN, 0x00U);
}

/*
 *  ============================================================================
 *  P-1-2（2026-07-25）: 連続ストリーミング（チャンク単位で LCD へ流す）
 *  ============================================================================
 *  AC は `非公開作業記録/20260725-camera-lcd-display/AC-p12.md`。
 *
 *  【なぜチャンク単位か（AC §0 の数値から）】
 *  フレーム単位（P-1-1 の形）は捕捉 50ms ＋ 転送 34.2ms が**直列**で約 12fps 上限。
 *  しかも転送中はリング（2 チャンク＝5ms 深）が溢れて次フレームを落とす。
 *  チャンク 1 個（7,680B＝12 ライン）の転送は **1.71ms** で EOF 間隔 **2.5ms** より
 *  短いので、**EOF ごとに 12 ライン送れば捕捉と表示が同じ周期で回る**（20fps 相当）。
 *
 *  【CAM/GDMA をフレームごとに止めない】
 *  `cam_ll_start` は最初の 1 回だけ。リングは `in_check_owner=0` の循環なので
 *  DMA は自律的に回り続ける。フレーム境界は VSYNC（ラッチされる `lc_dma_int_raw`）で数える。
 *
 *  【`frame_buf` を経由しない】
 *  コールバックへ**リング内の half_buffer を直接渡す**（コピー 1 回・7,680B を省く）。
 *  ⇒ 将来 `frame_buf`（153,600B）を外して DRAM を空けられる（本 AC の対象外）。
 */
/*  CCOUNT の生読み（この TU 内専用。単位変換は呼出し側で行う）。 */
static inline uint32_t
read_ccount_cam(void)
{
	uint32_t	v;

	Asm("rsr.ccount %0" : "=a"(v));
	return(v);
}

struct cam_stream_stat {
	uint32_t	nframe;			/* 完了したフレーム数                       */
	uint32_t	nchunk;			/* 送ったチャンク総数                       */
	uint32_t	n_late;			/* コールバックから戻ったら既に次の EOF が来ていた回数 */
	uint32_t	n_badframe;		/* チャンク数が 20 でなかったフレーム数（取りこぼし） */
	uint32_t	us_total;		/* 総所要[µs]。フレーム毎の差を積む（下記）  */
	/*  診断（2026-07-25）: ユーザー目視で「動画のときだけ色が不自然」。
	 *  静止画（frame_buf 経由）は自然なのに、同じ swap565 でチャンクを直接送ると
	 *  不自然になる ⇒ **データの位相ずれ**を疑う。
	 *  静止画側はカラーバーで先頭 `f8 0a` と実測できている（p11b/p12）。
	 *  ここが `0a f8` なら**奇数バイトずれ**が確定する（RGB565 の 2 バイトが
	 *  入れ替わる＝まさに「不自然な方」に見える）。ループ内でログを出すと
	 *  2.5ms を守れないので、値だけ控えて呼出し側で出す。 */
	uint8_t		first4[4];		/* フレーム先頭チャンクの先頭 4 バイト */
	/*
	 *  2026-07-25 追加（実機 p12b の指摘 3 を受けて）
	 *
	 *  `us_total` は **VSYNC→VSYNC の積算**であり、CAM は止まらないので
	 *  **pushImage がどれだけ遅くても 50ms のまま**＝これは「**センサのフレーム周期**」で
	 *  あって「**表示のスループット**」ではない。実際 p12b は
	 *  `fps=20.01` かつ `n_badframe=1`（チャンク 3998/4000）で、
	 *  **fps が 20 でも取りこぼしは起きる**ことが実証された。
	 *  ⇒ **表示側の実時間を別に測る**（`on_chunk` に費やした µs の積算）。
	 *  これが「表示が追いつけるか」の本当の指標。
	 */
	uint32_t	us_push;		/* on_chunk に費やした総 µs（表示の実コスト） */
	uint32_t	us_push_max;	/* その最大値。取りこぼしを決めるのは平均でなく最悪値
								 *  （実機 p12c の指摘 2。平均しか無いのが穴だった） */
	uint32_t	hb_prints;		/* 区間中の [HB] UART 出力回数（指摘 2 の仮説検証） */
	uint32_t	n_hwhalf;		/* リング面を HW（EOF desc 番地）から導けた回数 */
	uint32_t	n_swhalf;		/* 導けずソフトカウンタへ退避した回数（0 が期待値） */
	uint32_t	n_idx[CAM_NDESC];	/* EOF を打った desc index の分布（{1,3} 以外が出るか） */
	/*
	 *  決定的な診断（実機 p12d の提案 2）: 完成した half の中から**既知の署名**
	 *  `f8 0a`（カラーバー先頭 2 バイト。静止画側で 2 回とも再現）を探し、
	 *  **見つかったバイト offset** を記録する。
	 *    offset == 0        … 整列している（＝正しく line 0 から始まっている）
	 *    offset が毎回同じ  … **一定のずれ**（張り直しで直る種類）
	 *    offset が毎回違う  … **tear**（フレームごとに位相が動く）
	 *    見つからない(0xFFFF)… そもそも別の領域を見ている
	 *  先頭 4 バイト 1 サンプルでは「一定ずれ」と「tear」を判別できなかった
	 *    （p12d の指摘）。offset を 8 フレームぶん採れば 1 run で決着する。
	 */
	uint16_t	sig_off[8];		/* 先頭 8 フレームの署名 offset（0xFFFF=無し） */
	uint32_t	n_rearm;		/* VSYNC ごとに張り直した回数（上流と同じ形にした） */
};

/*
 *  2026-07-25 修正（実機 p12 で発覚した計測バグ）
 *
 *  初版は「開始と終了の CCOUNT 差」1 本で総所要を測っていた。しかし
 *  **160MHz では 32bit CCOUNT は 26,843.5 ms でラップする**ため、長い区間では
 *  値が壊れる。実機 p12 の対照 (B) がまさにこれを踏み、25,108 ms と記録されたが
 *  真値は 25,108 + 26,843 = 51,951 ms（HB 実測 51 秒と一致）だった。
 *  ⇒ **フレーム毎の差（各 50ms 程度＝ラップしない）を µs で積算する。**
 *  400 フレーム × 52,400µs = 約 2,100 万µs で uint32 に収まる。
 *  fps も整数除算で 1 未満が 0 に落ちたので、**fps×100** で持つ（呼出し側で計算）。
 */

/*
 *  N フレームをチャンク単位で流す。
 *  `on_chunk(y0, ptr, lines)` は 12 ライン分の RGB565(be) を受け取る。
 *  戻り値は `st` に入れる（ログは呼出し側が出す＝ループ内でログを出すと 2.5ms を守れない）。
 */
void
m5_cam_stream_chunks(unsigned int nframes, bool_t colorbar_on,
					 void (*on_chunk)(unsigned int y0, const uint8_t *p, unsigned int lines),
					 struct cam_stream_stat *st)
{
	unsigned int	rb = 0x1FFU;
	uint32_t		rec_len_saved = CAM_REC_LEN;	/*  張り直しに使う  */
	const unsigned int	lines_per_chunk = CAM_HALF_SIZE / FRAME_LINE;	/* 12 */
	uint32_t			spin, t0;
	unsigned int		cnt = 0U;		/* 通算チャンク（リング面の選択に使う） */
	unsigned int		in_frame = 0U;	/* 現フレームで送ったチャンク数 */
#if defined(M5_NC_STREAM)
	bool_t				nc_stream_fired = false;	/* AC-V3 の NC を 1 回だけ発火させる */
#endif

	st->nframe = 0U; st->nchunk = 0U; st->n_late = 0U;
	st->n_badframe = 0U; st->us_total = 0U;
	st->first4[0] = 0U; st->first4[1] = 0U; st->first4[2] = 0U; st->first4[3] = 0U;
	st->us_push = 0U; st->us_push_max = 0U;
	st->n_hwhalf = 0U; st->n_swhalf = 0U; st->n_rearm = 0U;
	for (unsigned int i = 0U; i < CAM_NDESC; i++) { st->n_idx[i] = 0U; }
	for (unsigned int i = 0U; i < 8U; i++) { st->sig_off[i] = 0xFFFFU; }
	st->hb_prints = m5_hb_prints_get();		/*  開始時の値。終了時に差へ置き換える  */

	cam_build_ring();
	cam_dma_reset();

	/*  NC が有効なことを**ログで確認できるように**する（ループ内では 2.5ms を守れないので
	 *  ここで 1 回だけ出す）。これが無いと「注入したつもり」を検出できない。 */
#if defined(M5_NC_STREAM)
	if (!colorbar_on) {
		m5_log_now("[CAMSTREAM] NC 有効: 実景 100 フレーム目でチャンク 1 個を落とす"
				   "（AC-V3 の negative control）");
	}
#endif

	/*  ストリーム ON（capture_try がストリーム OFF で終える設計への対処。P-1-1 の教訓） */
	(void) m5_gc0308_write_reg(GC0308_ADDR, GC_REG_OUTPUT_EN, 0x0FU);
	/*  診断のためカラーバー（既知の模様）を選べるようにする。静止画側の実測
	 *  （先頭 `f8 0a`）と直接比べられる。 */
	(void) cam_set_colorbar_rb(colorbar_on, &rb);

	/*  フレーム先頭に合わせる（上限つき）。 */
	sil_wrw_mem(LCDCAM_LC_INT_CLR, 0xFFFFFFFFU);
	for (spin = 0U; spin < 20000000U; spin++) {
		if ((sil_rew_mem(LCDCAM_LC_INT_RAW) & LC_CAM_VSYNC_INT) != 0U) { break; }
	}

	/*  起動列は 1 回だけ（以降フレームごとに止めない）。 */
	cam_ll_start(CAM_REC_LEN);
	cam_do_vsync();
	sil_wrw_mem(LCDCAM_LC_INT_CLR, 0xFFFFFFFFU);
	sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_INT_CLR), BIT_IN_SUC_EOF);

	t0 = read_ccount_cam();		/*  フレーム境界ごとに採り直す（ラップ回避）  */

	for (spin = 0U; spin < 200000000U; spin++) {
		if ((sil_rew_mem(GDMA_R(CAM_CH, OFF_IN_INT_RAW)) & BIT_IN_SUC_EOF) != 0U) {
			const uint8_t	*p;

			/*
			 *  2026-07-25 修正（実機 p12c で判明した真因候補への対処）
			 *
			 *  【何が起きていたか】チャンク先頭 4 バイトが **`08 61`** で、静止画側の
			 *  同じカラーバー **`f8 0a`**（2 回とも再現）と**違っていた**
			 *  ＝ `y0=0` として送っていたチャンクは**センサの line 0 ではなかった**。
			 *  画素形式（swap565/rgb565）の問題ではない——`p` は 7,680B 境界を指し
			 *  GDMA はワード単位で書くので**バイトの偶奇はずれ得ない**（＝当初の
			 *  「奇数バイトずれ」仮説は**構造上到達不能**だった）。ずれ得るのは
			 *  **どの領域を読むか**である。
			 *
			 *  【真因候補】旧実装は `cnt % CAM_HALF_CNT` という**ソフトウェアの
			 *  通算カウンタ**でリング面を選んでいた。GDMA の `in_suc_eof` raw は
			 *  **カウンタではなく 1bit ラッチ**なので、EOF が 2 つ合体すると
			 *  DMA は 2 面進むのに `cnt` は 1 しか進まず、**以後ずっと「今 DMA が
			 *  書いている面」を読み続ける**（＝破れたデータ＝色が不自然に見える）。
			 *  実機 p12c は 3,994/4,000＝**6 個のチャンクを落としている**ので、
			 *  この位相ずれが起きる条件が実際に揃っていた。
			 *
			 *  【対処】**ハードウェアに聞く。** `IN_SUC_EOF_DES_ADDR`（+0x28）は
			 *  **EOF を打った desc の番地**を返す（G-4d の `camring` で実測済み）。
			 *  desc[1] を打てば half 0 が、desc[3] なら half 1 が完成している。
			 *  ⇒ ソフトカウンタの漂流に**原理的に影響されない**。
			 */
			{
				const uint32_t	eof_desc =
					(uint32_t) sil_rew_mem(GDMA_R(CAM_CH, OFF_IN_SUC_EOF_DES));
				const uint32_t	base = (uint32_t)(uintptr_t)&cam_desc[0];
				uint32_t		idx = 0U;

				if ((eof_desc >= base)
					&& (eof_desc < (base + (uint32_t)(CAM_NDESC * sizeof(cam_desc[0]))))) {
					idx = (eof_desc - base) / (uint32_t) sizeof(cam_desc[0]);
					st->n_hwhalf++;		/*  HW から導けた回数（診断）  */
					/*  p12d の指摘: `n_hwhalf` は「配列内だった」しか証明しない
					 *  （idx が 0/2 でも in-range で idx/2 は 0/1 になる）。
					 *  ⇒ **index の分布そのもの**を数える。{1,3} 以外が出たら
					 *    「1 EOF = 1 half」という前提が崩れている。 */
					if (idx < CAM_NDESC) { st->n_idx[idx]++; }
				}
				else {
					/*  番地が範囲外＝読めなかった。従来のカウンタへ退避する
					 *  （黙って間違った面を読まないよう、回数を残す）。 */
					idx = ((cnt % CAM_HALF_CNT) * 2U) + 1U;
					st->n_swhalf++;
				}
				/*  desc index 1 → half 0 / index 3 → half 1（half = idx / 2）  */
				p = &cam_dma_buf[((idx / 2U) % CAM_HALF_CNT) * CAM_HALF_SIZE];
			}

			/*  要因クリアは desc 番地を読んだ**後**（クリア忘れは次の EOF を見逃す）。 */
			sil_wrw_mem(GDMA_R(CAM_CH, OFF_IN_INT_CLR), BIT_IN_SUC_EOF);

			/*  フレーム先頭チャンクの先頭 4 バイトを控える（診断・ログは呼出し側）。 */
			if ((in_frame == 0U) && (st->nframe == 1U)) {
				st->first4[0] = p[0]; st->first4[1] = p[1];
				st->first4[2] = p[2]; st->first4[3] = p[3];
			}
			/*  署名 `f8 0a` を探して offset を記録（先頭 8 フレームのフレーム先頭チャンク）。
			 *  ループ内だがカラーバーの平坦部なら早く見つかるので実測で影響を見る
			 *  （us_push には入らない＝on_chunk の外）。 */
			if ((in_frame == 0U) && (st->nframe < 8U)) {
				unsigned int	k;

				for (k = 0U; k < (CAM_HALF_SIZE - 1U); k++) {
					if ((p[k] == 0xF8U) && (p[k + 1U] == 0x0AU)) {
						st->sig_off[st->nframe] = (uint16_t) k;
						break;
					}
				}
			}
			if (on_chunk != NULL) {
				const uint32_t	tp = read_ccount_cam();

				on_chunk(in_frame * lines_per_chunk, p, lines_per_chunk);
				{
					const uint32_t	us = (uint32_t)((read_ccount_cam() - tp) / 160U);

					st->us_push += us;
					if (us > st->us_push_max) { st->us_push_max = us; }
				}
			}
			cnt++; in_frame++; st->nchunk++;

			/*
			 *  AC-V3 の negative control（opt-in・既定 OFF・golden 中立）。
			 *  `camstream_scene` が **GATE として本当に落ちるか**を実演するために、
			 *  **実景側の 100 フレーム目でチャンク 1 個を意図的に落とす**。
			 *  ⇒ そのフレームの `in_frame` が **19** になり `n_badframe` が 1 増える
			 *    ⇒ 判定は **`camstream_scene=OBSERVED_BADFRAME`** へ落ちるはず
			 *      （旧記述の `PARTIAL_BADFRAME` は **GATE→OBSERVE の降格で無効**。
			 *      旧キー `camstream` の方は A-1 で決まるので今も PARTIAL_BADFRAME を出す）。
			 *  実測（p29a・one-shot 修正後）: A-2 = **3999** / `n_badframe` = 1 で予測どおり。
			 *  これは「**判定が壊れたときに落ちる**」ことの実演（原則 1 の PC）である。
			 *  カラーバー側（`colorbar_on`）には入れない: GATE は実景側だけなので。
			 */
			/*
			 *  2026-07-25 修正（初版のバグ。実機 p28b が暴いた）:
			 *  初版は `if (... && in_frame == 10U) { in_frame--; st->nchunk--; }` だった。
			 *  `in_frame` は **VSYNC まで再初期化されない**ので、`in_frame--` で 9 に戻り
			 *  次チャンクの `in_frame++` で再び 10 になり、**条件が毎チャンク再発火する**
			 *  ＝ one-shot ではなく**ラッチ**だった。
			 *  ⇒ frame 100 の 10〜20 番目の **11 個**が差し引かれ、`in_frame` は 9 で終わった。
			 *  実測が一致する: 4000 − 11 = **3989**（ログの `0xf95`）。
			 *  コメントに書いた「`in_frame` が 19 になる」も誤りだった（実際は 9）。
			 *  副作用: `on_chunk` は増分前の `in_frame` を使うので 11〜20 番目が
			 *  すべて y0=108 へ重ね描きされ、**表示も乱していた**。
			 *  ⇒ **one-shot フラグ**にして、狙いどおり「1 個だけ」落とす。
			 */
#if defined(M5_NC_STREAM)
			if ((!colorbar_on) && (st->nframe == 100U) && (in_frame == 10U)
				&& (!nc_stream_fired)) {
				nc_stream_fired = true;
				in_frame--;			/* 1 個だけ数え落とす＝取りこぼしと同じ状態 */
				st->nchunk--;
			}
#endif

			/*  戻った時点で既に次の EOF が来ていたら「余裕ゼロ」＝遅れ。 */
			if ((sil_rew_mem(GDMA_R(CAM_CH, OFF_IN_INT_RAW)) & BIT_IN_SUC_EOF) != 0U) {
				st->n_late++;
			}
		}

		/*  VSYNC＝フレーム境界。 */
		if ((sil_rew_mem(LCDCAM_LC_INT_RAW) & LC_CAM_VSYNC_INT) != 0U) {
			sil_wrw_mem(LCDCAM_LC_INT_CLR, 0xFFFFFFFFU);
			if (in_frame != 0U) {
				const uint32_t	now = read_ccount_cam();

				/*
				 *  2026-07-25 修正（実機 p12d で判明した設計上の逸脱）
				 *
				 *  【何が間違っていたか】本関数は「**リングを止めない**」設計にして
				 *  いたが、**それは私が発明したもので上流にはない**。
				 *  上流 `cam_hal.c:423` は VSYNC ごとに `cam_start_frame()` →
				 *  `:238 ll_cam_start()` で **DMA と CAM を張り直す**。
				 *  静止画パス（`cam_capture_frame_ex`）も毎フレーム張り直すので
				 *  **desc0 == line 0 が保証**される。ストリーミングだけが張り直さず、
				 *  **この非対称が「静止画は自然・動画だけ不自然」と一致する**。
				 *  G-4d を通した原則は「上流に忠実に」だった。ここで逸脱していた。
				 *
				 *  ⇒ **フレーム境界で上流と同じく張り直す。** これで各フレームの
				 *  先頭チャンクが必ず line 0 から始まる。
				 */
				cam_ll_start(rec_len_saved);
				st->n_rearm++;

				if (in_frame != CAM_CHUNKS) { st->n_badframe++; }
				/*  1 フレーム分の差だけを µs で積む（差は 50ms 程度＝ラップしない）。 */
				st->us_total += (uint32_t)((now - t0) / 160U);
				t0 = now;
				st->nframe++;
				in_frame = 0U;
				if (st->nframe >= nframes) { break; }
			}
		}
	}

	st->hb_prints = m5_hb_prints_get() - st->hb_prints;	/*  区間中の出力回数へ  */
	cam_ll_stop();
	(void) m5_gc0308_write_reg(GC0308_ADDR, GC_REG_OUTPUT_EN, 0x00U);
}

/*
 *  P-1-2: 高速な単発捕捉（VSYNC 待ちの空回りを省く）。
 *
 *  `m5_cam_grab_for_display()` は 2 回目以降 CAM 停止中に VSYNC を待って
 *  約 2.5 秒空回りする（`cam_capture_frame_ex` の §1 コメント）。対照 (B) を
 *  **「フレーム単位で回したときの本来の速さ」**として測るため、その待ちを省いた版。
 *  フレーム先頭に合わせないので**画像はフレーム境界で切れ得る**（表示用途では許容）。
 */
unsigned int
m5_cam_grab_fast(bool_t colorbar_on)
{
	struct cam_frame_stat	st;
	unsigned int			rb = 0x1FFU;

	(void) m5_gc0308_write_reg(GC0308_ADDR, GC_REG_OUTPUT_EN, 0x0FU);
	(void) cam_set_colorbar_rb(colorbar_on, &rb);
	cam_capture_frame_ex(CAM_REC_LEN, &st, true);	/* VSYNC 待ちを省く */
	return((unsigned int) st.len);
}

/*
 *  別パスの自己検査（旧 `m5_cam_gate_selfcheck`）は 2026-07-25 に**削除した。**
 *  実機で 2 度不合格になった（`非公開作業記録/20260725-verdict-redesign/RESULT-step4.md`）:
 *   1 回目 (p25): 呼ぶ位置を誤り 6 捕捉すべて len=0。それでも「差が無い」と出た
 *                 ＝**自己検査自身が always-pass** だった。
 *   2 回目 (p26): 位置は直り 6/6 完全長になったが `NO_DIFF`。
 *                 同じ run の camdraw が 5 行後に 107,520 を出しており、
 *                 **現象は起きていたのに標本に入らなかった。**
 *  真因: (a) camdraw は捕捉の間に 3 秒の表示を挟むのに、こちらは
 *  コスト削減のため挟まなかった＝**測る時間条件が違っていた**。
 *  (b) **間欠な量を 1 標本どうしの完全一致で比べていた**（率 25% でも
 *  P(6 回とも完全長)≈18%）。
 *  ⇒ 案 A: **再現をやめ、`m5_cam_draw_frames()` 自身の反復を標本にする**
 *  （`m5_sensors.cpp`）。dead code を残さないためここは削除する。
 */
