/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — M5Stack Tab5 のタッチ（Sitronix ST712x）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ==========================================================================
 *  一次資料（段T6・2026-08-18。判定基準 `非公開作業記録/20260818-tab5-t6-touch/AC.md §2`）
 *  ==========================================================================
 *  [doc]  Sitronix "ST7123 Touch Screen Controller Interface Protocol A" V01.11
 *         (2023/12/25)。**M5Stack 自身が配布している PDF**:
 *         https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1132/
 *             ST7123-TDDI-Interface-Protocol-V01.11.pdf.pdf
 *         2026-08-18 取得・sha256
 *         40db033ce31fa5785dac1698b9271561382609150e6d3e7b1f5fcdb9f838efce
 *  [gfx]  vendored `m5/M5GFX/src/lgfx/v1/platforms/esp32p4/Touch_ST7123.{hpp,cpp}`
 *         および `m5/M5GFX/src/M5GFX.cpp:2527,2541,2548,2585-2600,2704-2720`
 *  [sch]  Tab5 回路図（M5Stack 公式）。`TP_RST` = IO エキスパンダ 0x43 の P5、
 *         `TP_INT_GPIO23` = SoC GPIO23。
 *
 *  **ST712x にはチップ ID レジスタが無い**（[doc] §6 の一覧に存在しない）。
 *  よって「ID が一致したから ST7121」とは言えない。本実装が拠るのは
 *  「既定アドレス 0x55 に居て [doc] §6 のレジスタ地図がそのとおり読める」
 *  ことと、「FW version = 1 を [gfx] が ST7121 と呼ぶ」ことである。
 */

#ifndef P4TOUCH_ST7123_H
#define P4TOUCH_ST7123_H

#include <stdint.h>
#include <stdbool.h>

/*  I2C アドレス（7bit）。[doc] §5.3.1 の既定値・[gfx] `default_addr`  */
#define P4TOUCH_ADDR			0x55
/*  IO エキスパンダ #1（PI4IOE5V6408 U6）と `TP_RST` のビット [sch]  */
#define P4TOUCH_EXP1			0x43
#define P4TOUCH_TP_RST_BIT		0x20		/* P5 */
/*  INT 線 [gfx]/[sch]  */
#define P4TOUCH_INT_GPIO		23

/*  レジスタ（16bit アドレス。[doc] §6 の表）  */
#define P4TOUCH_REG_FW_VERSION	0x0000U
#define P4TOUCH_REG_STATUS		0x0001U
#define P4TOUCH_REG_MAX_X_H		0x0005U		/* 0x0005..0x0009 が連続で 5 バイト */
#define P4TOUCH_REG_SENS_CNT_H	0x000AU		/* 0x000A/0x000B */
#define P4TOUCH_REG_FW_REV3		0x000CU		/* 0x000C..0x000F が 4 バイト */
#define P4TOUCH_REG_ADV_INFO	0x0010U
#define P4TOUCH_REG_COORD0		0x0014U		/* 1 点 7 バイト */

#define P4TOUCH_BYTES_PER_PT	7
#define P4TOUCH_MAX_POINTS		10			/* [doc] 0x0014..0x0059 ＝ 10 点 */

typedef struct {
	uint16_t	x;
	uint16_t	y;
	uint8_t		id;
	uint8_t		area;
	uint8_t		intensity;
} p4touch_point_t;

typedef struct {
	uint8_t		fw_version;
	uint8_t		status;					/* 0x0001 の生値 */
	uint8_t		fw_rev[4];				/* 0x000C..0x000F */
	uint16_t	res_x;					/* 0x0005/0x0006 */
	uint16_t	res_y;					/* 0x0007/0x0008 */
	uint8_t		max_touches;			/* 0x0009 */
} p4touch_info_t;

/*
 *  TP_RST（0x43 bit5）を叩いてタッチ IC をリセットする。
 *  **0x43 の bit5 以外・0x44 の全ビットには触らない**（read-modify-write）。
 *  戻り値 0 = 成功。負値は失敗した段階の番号。
 */
int		p4touch_reset(void);

/*
 *  `TP_RST`（0x43 bit5）を直接 High/Low にする（read-modify-write。
 *  **bit5 以外・0x44 の全ビットには触らない**）。true = 書けた。
 *  「タッチを黙らせた状態で何が ACK し続けるか」を測るのに使う
 *  （段T6 の 0x28 の居場所切り分け・AC §4-bis）。
 */
bool	p4touch_tp_rst_set(bool high);

/*  16bit レジスタアドレスの読み（[doc] §5.3.2）。true = 全バイト ACK  */
bool	p4touch_read(uint16_t reg, uint8_t *buf, uint32_t len);
/*  任意アドレスへ同じ読みを撃つ（判別力の実演 T6-2f/T6-2g 用）  */
bool	p4touch_read_at(uint8_t addr7, uint16_t reg, uint8_t *buf, uint32_t len);

/*  FW/解像度/最大点数をまとめて読む。true = 全部読めた  */
bool	p4touch_read_info(p4touch_info_t *out);

/*
 *  座標テーブルの生バイト列を復号する（**判定器そのもの**）。
 *  `raw` は 0x0014 から `npt` 点ぶん（`npt * 7` バイト）。
 *  戻り値 = Valid ビットが立っていた点数（`max` で頭打ち）。
 *  **この関数は I2C を触らない**ので、合成バイト列を通して
 *  「1 点と数えられること」を実演できる（AC T6-3e）。
 */
int		p4touch_decode(const uint8_t *raw, int npt, p4touch_point_t *tp, int max);

/*
 *  1 回ポーリングする。
 *    `adv_out` に 0x0010 の生値、`raw_out`（NULL 可）に読んだ座標バイト列。
 *  戻り値 >= 0 … 有効点数 ／ -1 … I2C 読み失敗
 */
int		p4touch_poll(p4touch_point_t *tp, int max, uint8_t *adv_out,
					 uint8_t *raw_out, int *raw_len_out);

/*  INT 線（GPIO23）を入力（内部プルアップ）にする。**駆動しない**  */
void	p4touch_int_input(void);
/*  INT 線のレベル（0/1）  */
int		p4touch_int_level(void);
/*  任意 GPIO を入力にしてレベルを読む（読み口の判別力の実演 T6-4c 用）  */
int		p4touch_gpio_level_in(int gpio, bool pullup);

/*  診断  */
extern volatile int			p4touch_rc;
extern volatile uint32_t	p4touch_n_read_fail;

/*
 *  ==========================================================================
 *  ここから下は**ファイル末尾に足すこと**（段T6 §3 の事故の再発防止）
 *  ==========================================================================
 *  P4 の `app_xip.bin` は esptool `elf2image` が **ELF 全体の sha256** を
 *  `esp_app_desc_t.app_elf_sha256` へ書き込む。ELF には DWARF が入っており、
 *  **ヘッダの途中に行を挿すと以降の宣言の `DW_AT_decl_line` が全部ずれる**
 *  ⇒ 機械語が 1 バイトも変わっていなくても golden の sha256 が動く。
 *  段T6 で実際に `seam-p4-tab5-gfx` と `seam-p4-hosted-wifi` を DIFF させた。
 */

/*
 *  I2C の読み回数（`p4touch_read_at()` の入口で必ず 1 増える）。
 *  段T8（2026-08-18）で追加。**イベント駆動化の効果を測る物差しそのもの**
 *  である（無タッチ時にポーリングが何回読み、イベント駆動が何回読むか）。
 *  判定基準 `非公開作業記録/20260818-tab5-m5-consolidation/AC.md` W1。
 */
extern volatile uint32_t	p4touch_n_i2c_read;

#endif /* P4TOUCH_ST7123_H */
