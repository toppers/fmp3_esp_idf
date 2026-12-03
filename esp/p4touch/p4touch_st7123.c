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
 *  出典・作法の記録はヘッダ `p4touch_st7123.h` の冒頭にある。
 */

#ifdef P4TOUCH_TAB5

#include <kernel.h>
#include <stdint.h>
#include <stdbool.h>

#include "p4disp_i2c.h"
#include "p4touch_st7123.h"

#include "soc/gpio_struct.h"
#include "hal/gpio_ll.h"

extern void	esp_rom_delay_us(uint32_t us);

/*  PI4IOE5V6408 のレジスタ（段v-2 `esp/p4disp/p4disp_tab5.c` と同じ番号）  */
#define PI4_REG_DIR			0x03		/* I/O Direction（1=output） */
#define PI4_REG_OUT			0x05		/* Output State */
#define PI4_REG_HIZ			0x07		/* Output High-Z（1=High-Z） */

volatile int		p4touch_rc;
volatile uint32_t	p4touch_n_read_fail;
/*  段T8: I2C の読み回数（イベント駆動化の効果を測る物差し。AC W1）  */
volatile uint32_t	p4touch_n_i2c_read;

/*  ------------------------------------------------------------------ */
/*  拡張器の read-modify-write（触るビット以外は読んだ値を書き戻す）      */
/*  ------------------------------------------------------------------ */
static bool
s_rmw(uint8_t addr, uint8_t reg, uint8_t mask, bool set)
{
	uint8_t	v;

	if (!p4disp_i2c_read_reg(addr, reg, &v)) {
		return false;
	}
	if (set) {
		v = (uint8_t) (v | mask);
	}
	else {
		v = (uint8_t) (v & (uint8_t) ~mask);
	}
	return p4disp_i2c_write_reg(addr, reg, v);
}

/*  ------------------------------------------------------------------ */
/*  リセット（TP_RST = 0x43 bit5）                                       */
/*  ------------------------------------------------------------------ */
/*
 *  待ち時間の根拠:
 *    [doc] §5.4  tRSTW（TP_RESX Width）>= 2 ms
 *    [doc] §5.1  hardware reset 後の初期化時間 = 20 ms
 *    [gfx] M5GFX は 5 ms assert（`Touch_ST7123.cpp:88`）／
 *          拡張器の解除後 100 ms（`M5GFX.cpp:2568`）
 *  ⇒ **仕様の下限より広い側**（5 ms / 100 ms）を採る。
 */
#if defined(P4TOUCH_IRQ)
/*
 *  段T8: **マクロの取り違えをリンク時に落とすための証人。**
 *  `esp/p4m5u/p4m5u_touch_tab5.cpp` は `p4gfx_objs` に属し、そのターゲットは
 *  `FMP3_COMPILE_DEFS` を受け取らない（DEFINES は `-DESP_PLATFORM=1` だけ）。
 *  CMake が `P4TOUCH_IRQ` を明示的に渡し忘れると、あちらの
 *  `#if defined(P4TOUCH_IRQ)` が**黙って落ちる**——ビルドもリンクも通り、
 *  実機で「割込みが一度も立ち上がらない」だけになる。**実際に踏んだ。**
 *
 *  **置き場所が要点である**（詳細は `p4touch_irq.c` の同名の節）:
 *  証人は「検査したい条件と独立に生きているコード」から読まなければならない。
 *  `p4touch_reset()` は `Touch_Tab5::init()` が **`P4TOUCH_IRQ` と無関係に
 *  無条件で**呼ぶので、`--gc-sections` に落とされない。
 *  ⇒ 片側だけ立っていたら **undefined reference でリンクが落ちる**。
 */
extern const char	p4m5u_touch_uses_irq;
#endif

int
p4touch_reset(void)
{
#if defined(P4TOUCH_IRQ)
	if (p4m5u_touch_uses_irq != 1) {
		p4touch_rc = -9;
		return -9;					/* 到達不能（食い違えばリンクが通らない） */
	}
#endif
	if (!s_rmw(P4TOUCH_EXP1, PI4_REG_HIZ, P4TOUCH_TP_RST_BIT, false)) {
		p4touch_rc = -1;
		return -1;						/* 駆動する（High-Z を外す） */
	}
	if (!s_rmw(P4TOUCH_EXP1, PI4_REG_DIR, P4TOUCH_TP_RST_BIT, true)) {
		p4touch_rc = -2;
		return -2;						/* 出力にする */
	}
	if (!s_rmw(P4TOUCH_EXP1, PI4_REG_OUT, P4TOUCH_TP_RST_BIT, false)) {
		p4touch_rc = -3;
		return -3;						/* assert（Low） */
	}
	dly_tsk(5000U);						/* 5 ms（>= tRSTW 2 ms） */
	if (!s_rmw(P4TOUCH_EXP1, PI4_REG_OUT, P4TOUCH_TP_RST_BIT, true)) {
		p4touch_rc = -4;
		return -4;						/* 解除（High） */
	}
	dly_tsk(100000U);					/* 100 ms（>= 初期化 20 ms） */
	p4touch_rc = 0;
	return 0;
}

bool
p4touch_tp_rst_set(bool high)
{
	return s_rmw(P4TOUCH_EXP1, PI4_REG_OUT, P4TOUCH_TP_RST_BIT, high);
}

/*  ------------------------------------------------------------------ */
/*  レジスタ読み（16bit アドレス。[doc] §5.3.2）                         */
/*  ------------------------------------------------------------------ */
bool
p4touch_read_at(uint8_t addr7, uint16_t reg, uint8_t *buf, uint32_t len)
{
	uint8_t	w[2];

	w[0] = (uint8_t) (reg >> 8);
	w[1] = (uint8_t) (reg & 0xFFU);
	/*
	 *  段T8: **成否によらず**ここで数える。「読みに行った回数」が物差しで
	 *  あって「読めた回数」ではない（失敗も I2C バスを占有している）。
	 */
	p4touch_n_i2c_read++;
	if (!p4disp_i2c_write_read(addr7, w, 2U, buf, len)) {
		p4touch_n_read_fail++;
		return false;
	}
	return true;
}

bool
p4touch_read(uint16_t reg, uint8_t *buf, uint32_t len)
{
	return p4touch_read_at(P4TOUCH_ADDR, reg, buf, len);
}

bool
p4touch_read_info(p4touch_info_t *out)
{
	uint8_t	b[5];
	bool	ok = true;

	if (!p4touch_read(P4TOUCH_REG_FW_VERSION, &out->fw_version, 1U)) {
		ok = false;
	}
	if (!p4touch_read(P4TOUCH_REG_STATUS, &out->status, 1U)) {
		ok = false;
	}
	if (!p4touch_read(P4TOUCH_REG_FW_REV3, out->fw_rev, 4U)) {
		ok = false;
	}
	/*  0x0005..0x0009 が 5 バイト連続（MaxX H/L・MaxY H/L・MaxTouches）  */
	if (!p4touch_read(P4TOUCH_REG_MAX_X_H, b, 5U)) {
		ok = false;
	}
	else {
		out->res_x = (uint16_t) (((uint16_t) b[0] << 8) | b[1]);
		out->res_y = (uint16_t) (((uint16_t) b[2] << 8) | b[3]);
		out->max_touches = b[4];
	}
	return ok;
}

/*  ------------------------------------------------------------------ */
/*  復号器（**I2C を触らない**。合成バイト列も通せる＝AC T6-3e）          */
/*  ------------------------------------------------------------------ */
/*
 *  1 点 7 バイト（[doc] §6.6 の表）:
 *    [0] bit7=Valid / bit5-0 = X_H     [1] X_L
 *    [2] Y_H（上位は Reserved）        [3] Y_L
 *    [4] Touch Area                    [5] Touch Intensity
 *    [6] Reserved
 *  X は 6bit + 8bit ＝ 14bit、Y は上位 Reserved を落として 8bit + 8bit として読む。
 *  [gfx] `Touch_ST7123.cpp` のビットフィールドと同じ取り方である
 *  （x_h は 6bit・y_h は 8bit まるごと。Y の Reserved 幅は [doc] の図から
 *   一意に読み取れないので、**上流と同じ取り方に揃える**）。
 */
int
p4touch_decode(const uint8_t *raw, int npt, p4touch_point_t *tp, int max)
{
	int	i, n = 0;

	for (i = 0; i < npt; i++) {
		const uint8_t  *p = &raw[i * P4TOUCH_BYTES_PER_PT];

		if ((p[0] & 0x80U) == 0U) {
			continue;					/* Valid でない */
		}
		if (n >= max) {
			break;
		}
		tp[n].x = (uint16_t) (((uint16_t) (p[0] & 0x3FU) << 8) | p[1]);
		tp[n].y = (uint16_t) (((uint16_t) p[2] << 8) | p[3]);
		tp[n].area = p[4];
		tp[n].intensity = p[5];
		tp[n].id = (uint8_t) i;
		n++;
	}
	return n;
}

/*  ------------------------------------------------------------------ */
/*  ポーリング                                                          */
/*  ------------------------------------------------------------------ */
/*
 *  [doc] §6.6: 0x0010 の "With Coord." が 1 のときだけ座標が更新されている。
 *  さらに「host が最後の点の最後のレジスタまで読むと INT がクリアされる」
 *  ——つまり**読み切ること自体が ack である**。よって座標を読むときは
 *  `max_touches` 点ぶんを最後まで読む。
 */
int
p4touch_poll(p4touch_point_t *tp, int max, uint8_t *adv_out,
			 uint8_t *raw_out, int *raw_len_out)
{
	uint8_t	adv = 0U;
	uint8_t	nmax = 0U;
	uint8_t	raw[P4TOUCH_MAX_POINTS * P4TOUCH_BYTES_PER_PT];
	int		i, npt, n;

	if (raw_len_out != NULL) {
		*raw_len_out = 0;
	}
	if (!p4touch_read(P4TOUCH_REG_ADV_INFO, &adv, 1U)) {
		return -1;
	}
	if (adv_out != NULL) {
		*adv_out = adv;
	}
	if ((adv & 0x08U) == 0U) {			/* With Coord. が立っていない */
		return 0;
	}
	if (!p4touch_read(P4TOUCH_REG_MAX_X_H + 4U, &nmax, 1U)) {	/* 0x0009 */
		return -1;
	}
	npt = (int) nmax;
	if (npt > P4TOUCH_MAX_POINTS) {
		npt = P4TOUCH_MAX_POINTS;
	}
	if (npt <= 0) {
		return 0;
	}
	if (!p4touch_read(P4TOUCH_REG_COORD0, raw,
					  (uint32_t) (npt * P4TOUCH_BYTES_PER_PT))) {
		return -1;
	}
	if (raw_out != NULL) {
		for (i = 0; i < npt * P4TOUCH_BYTES_PER_PT; i++) {
			raw_out[i] = raw[i];
		}
		if (raw_len_out != NULL) {
			*raw_len_out = npt * P4TOUCH_BYTES_PER_PT;
		}
	}
	n = p4touch_decode(raw, npt, tp, max);
	return n;
}

/*  ------------------------------------------------------------------ */
/*  INT 線（読むだけ。**駆動しない**）                                   */
/*  ------------------------------------------------------------------ */
int
p4touch_gpio_level_in(int gpio, bool pullup)
{
	gpio_ll_func_sel(&GPIO, (uint8_t) gpio, PIN_FUNC_GPIO);
	gpio_ll_output_disable(&GPIO, (uint32_t) gpio);
	gpio_ll_input_enable(&GPIO, (uint32_t) gpio);
	if (pullup) {
		gpio_ll_pullup_en(&GPIO, (uint32_t) gpio);
		gpio_ll_pulldown_dis(&GPIO, (uint32_t) gpio);
	}
	else {
		gpio_ll_pullup_dis(&GPIO, (uint32_t) gpio);
		gpio_ll_pulldown_dis(&GPIO, (uint32_t) gpio);
	}
	esp_rom_delay_us(10U);
	return (int) gpio_ll_get_level(&GPIO, (uint32_t) gpio);
}

void
p4touch_int_input(void)
{
	(void) p4touch_gpio_level_in(P4TOUCH_INT_GPIO, true);
}

int
p4touch_int_level(void)
{
	return (int) gpio_ll_get_level(&GPIO, (uint32_t) P4TOUCH_INT_GPIO);
}

#endif /* P4TOUCH_TAB5 */
