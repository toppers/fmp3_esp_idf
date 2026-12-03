/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — 最小 I2C マスタ（GPIO ビットバン）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  なぜ「ビットバン」なのか（判断の記録・段v-2 フェーズB）
 *  ============================================================================
 *  Tab5 の表示は、まず **IO エキスパンダ PI4IOE5V6408(0x43) の bit4 = LCD_RST**
 *  を叩くところから始まる（AC §3-3。回路図 U6 のネット名で確定）。
 *  必要な I2C の量は「数バイトの読み書き」だけである。
 *
 *  選択肢は 3 つあった:
 *    (1) IDF の `esp_driver_i2c`（i2c_master）… FreeRTOS のセマフォ/キューと
 *        `esp_intr_alloc` に依存する。seam へ持ち込むには eth と同じ規模の
 *        シムが要る。**得るものに対して高すぎる。**
 *    (2) `hal/i2c_ll.h`（全 static inline）の上に自前のポーリング実装
 *        … 依存は無いが、**P4 のコマンド opcode は S3/LX6 と違い**
 *        （RESTART=6/WRITE=1/READ=3/STOP=2/END=4、ack 検査は `ack_exp`）、
 *        クロック分周・FIFO 制御まで含めて初見で当てる必要がある。
 *    (3) **GPIO のビットバン**（本実装）… 100kHz なら遅延ループで足り、
 *        「何が起きているか」がコードの見た目と一致する。
 *        pull-up は基板側に在る（段T2 で 0x43/0x44 が ACK した実測が根拠）。
 *
 *  ⇒ **(3) を採る。** 理由は「本段で確かめたいのは表示であって I2C ではない」
 *  こと、そして**失敗したときに原因がここだと切り分けられる**ことである。
 *  速度が要る用途（タッチのポーリング等）が出てきたら (2) へ移すこと。
 *
 *  ============================================================================
 *  電気的な作法
 *  ============================================================================
 *  I2C はオープンドレインである。**「1 を出力する」ことはしない**——
 *  GPIO をオープンドレイン（`gpio_ll_od_enable`）にして、
 *    0 を書く＝Low へ引く／1 を書く＝手を離す（基板の pull-up で High）
 *  とする。内部 pull-up も併用する（段T2 の I2C 掃引と同じ条件）。
 */

/*
 *  【2026-08-16・段 7a】`P4SDIO_TAB5` を条件に足した。
 *  Tab5 の C6（Wi-Fi）の電源は I2C IO エキスパンダ 0x44 の配下にあり、
 *  SDIO を立ち上げるにも同じビットバン I2C が要る（`esp/p4sdio/p4sdio_board.c`）。
 *  **表示を建てずに SDIO だけを建てる構成**が要るので、本ファイルを
 *  `P4DISP_TAB5` だけに縛らない。実装は無改変（条件が 1 つ増えただけ）。
 *  既定ではどちらのマクロも定義されないので、golden 13 構成は不変である。
 */
#if defined(P4DISP_TAB5) || defined(P4SDIO_TAB5)

#include <kernel.h>
#include <stdint.h>
#include <stdbool.h>

#include "p4disp_i2c.h"

#include "soc/gpio_struct.h"
#include "hal/gpio_ll.h"

extern void	esp_rom_delay_us(uint32_t us);

#define I2C_HW		(&GPIO)

/*  100kHz 相当（半周期 5us）。**速くしない**——本用途に速度は要らない。  */
#define I2C_HALF_US	5U

volatile uint32_t	p4disp_i2c_n_nack;
volatile uint32_t	p4disp_i2c_n_write;
volatile uint32_t	p4disp_i2c_n_read;

static int	s_sda = -1;
static int	s_scl = -1;

static void
s_pin_setup(int pin)
{
	gpio_ll_func_sel(I2C_HW, (uint8_t) pin, PIN_FUNC_GPIO);
	gpio_ll_matrix_out_default(I2C_HW, (uint32_t) pin);
	gpio_ll_od_enable(I2C_HW, (uint32_t) pin);		/* オープンドレイン */
	gpio_ll_pullup_en(I2C_HW, (uint32_t) pin);
	gpio_ll_input_enable(I2C_HW, (uint32_t) pin);
	gpio_ll_output_enable(I2C_HW, (uint32_t) pin);
	gpio_ll_set_level(I2C_HW, (uint32_t) pin, 1);	/* 手を離す */
}

void
p4disp_i2c_init(int sda_gpio, int scl_gpio)
{
	s_sda = sda_gpio;
	s_scl = scl_gpio;
	s_pin_setup(s_sda);
	s_pin_setup(s_scl);
	esp_rom_delay_us(10U);
}

static inline void	sda_hi(void) { gpio_ll_set_level(I2C_HW, (uint32_t) s_sda, 1); }
static inline void	sda_lo(void) { gpio_ll_set_level(I2C_HW, (uint32_t) s_sda, 0); }
static inline void	scl_hi(void) { gpio_ll_set_level(I2C_HW, (uint32_t) s_scl, 1); }
static inline void	scl_lo(void) { gpio_ll_set_level(I2C_HW, (uint32_t) s_scl, 0); }
static inline int	sda_rd(void) { return (int) gpio_ll_get_level(I2C_HW, (uint32_t) s_sda); }
static inline int	scl_rd(void) { return (int) gpio_ll_get_level(I2C_HW, (uint32_t) s_scl); }

/*
 *  クロックストレッチに付き合う（上限つき）。**上限を付けるのは、
 *  相手が黙ったときに永久に止まらないため**（本 repo の作法）。
 */
static void
s_scl_release(void)
{
	int		i;

	scl_hi();
	for (i = 0; i < 1000; i++) {
		if (scl_rd() != 0) {
			break;
		}
		esp_rom_delay_us(1U);
	}
	esp_rom_delay_us(I2C_HALF_US);
}

static void
s_start(void)
{
	sda_hi();
	s_scl_release();
	sda_lo();
	esp_rom_delay_us(I2C_HALF_US);
	scl_lo();
	esp_rom_delay_us(I2C_HALF_US);
}

static void
s_stop(void)
{
	sda_lo();
	esp_rom_delay_us(I2C_HALF_US);
	s_scl_release();
	sda_hi();
	esp_rom_delay_us(I2C_HALF_US);
}

/*  1 バイト送って ACK を読む（true=ACK）  */
static bool
s_tx(uint8_t v)
{
	int		i;
	int		ack;

	for (i = 7; i >= 0; i--) {
		if ((v >> i) & 1U) {
			sda_hi();
		}
		else {
			sda_lo();
		}
		esp_rom_delay_us(I2C_HALF_US);
		s_scl_release();
		scl_lo();
		esp_rom_delay_us(I2C_HALF_US);
	}
	sda_hi();							/* ACK ビットは相手が駆動する */
	esp_rom_delay_us(I2C_HALF_US);
	s_scl_release();
	ack = (sda_rd() == 0) ? 1 : 0;
	scl_lo();
	esp_rom_delay_us(I2C_HALF_US);
	if (!ack) {
		p4disp_i2c_n_nack++;
	}
	return (ack != 0);
}

/*  1 バイト受けて ACK/NACK を返す  */
static uint8_t
s_rx(bool ack)
{
	int			i;
	uint8_t		v = 0U;

	sda_hi();
	for (i = 7; i >= 0; i--) {
		esp_rom_delay_us(I2C_HALF_US);
		s_scl_release();
		if (sda_rd() != 0) {
			v |= (uint8_t) (1U << i);
		}
		scl_lo();
		esp_rom_delay_us(I2C_HALF_US);
	}
	if (ack) {
		sda_lo();
	}
	else {
		sda_hi();
	}
	esp_rom_delay_us(I2C_HALF_US);
	s_scl_release();
	scl_lo();
	sda_hi();
	esp_rom_delay_us(I2C_HALF_US);
	return v;
}

bool
p4disp_i2c_probe(uint8_t addr7)
{
	bool	ok;

	(void) loc_cpu();
	s_start();
	ok = s_tx((uint8_t) ((addr7 << 1) | 0U));
	s_stop();
	(void) unl_cpu();
	return ok;
}

bool
p4disp_i2c_write_reg(uint8_t addr7, uint8_t reg, uint8_t val)
{
	bool	ok;

	(void) loc_cpu();
	s_start();
	ok = s_tx((uint8_t) ((addr7 << 1) | 0U));
	if (ok) {
		ok = s_tx(reg);
	}
	if (ok) {
		ok = s_tx(val);
	}
	s_stop();
	(void) unl_cpu();
	if (ok) {
		p4disp_i2c_n_write++;
	}
	return ok;
}

bool
p4disp_i2c_read_reg(uint8_t addr7, uint8_t reg, uint8_t *out)
{
	bool	ok;

	(void) loc_cpu();
	s_start();
	ok = s_tx((uint8_t) ((addr7 << 1) | 0U));
	if (ok) {
		ok = s_tx(reg);
	}
	if (ok) {
		s_start();						/* repeated START */
		ok = s_tx((uint8_t) ((addr7 << 1) | 1U));
	}
	if (ok) {
		*out = s_rx(false);				/* 最後の 1 バイトは NACK */
	}
	s_stop();
	(void) unl_cpu();
	if (ok) {
		p4disp_i2c_n_read++;
	}
	return ok;
}

bool
p4disp_i2c_read_reg16(uint8_t addr7, uint8_t reg, uint16_t *out)
{
	bool	ok;
	uint8_t	hi = 0U, lo = 0U;

	(void) loc_cpu();
	s_start();
	ok = s_tx((uint8_t) ((addr7 << 1) | 0U));
	if (ok) {
		ok = s_tx(reg);
	}
	if (ok) {
		s_start();
		ok = s_tx((uint8_t) ((addr7 << 1) | 1U));
	}
	if (ok) {
		hi = s_rx(true);
		lo = s_rx(false);
	}
	s_stop();
	(void) unl_cpu();
	if (ok) {
		*out = (uint16_t) (((uint16_t) hi << 8) | lo);
		p4disp_i2c_n_read++;
	}
	return ok;
}

#ifdef P4TOUCH_TAB5
/*
 *  --------------------------------------------------------------------
 *  汎用「書いてから読む」（段T6・2026-08-18）
 *  --------------------------------------------------------------------
 *  設計上の要点は 2 つある。宣言側（p4disp_i2c.h）のコメントも参照。
 *
 *  (1) **16bit レジスタアドレスに届く形**である
 *      （ST7123 Interface Protocol A V01.11 §5.3.2）。
 *
 *  (2) **`loc_cpu()` を 1 バイトずつしか握らない。**
 *      上の 4 関数はトランザクション全体を握るが、タッチの座標読みは
 *      1 回で最大 70 バイトを超える。100kHz で 70 バイト＝ **6 ms 以上**
 *      割込みを止めることになり、段BLUE（`非公開作業記録/20260817-tab5-blue-alternation/`）が
 *      直したばかりの「観測していないときだけ割込みが秒単位で止まる」
 *      ＝ DSI underrun で画面が青くなる事故と**同じ型**に戻る。
 *      I2C は SCL Low の間いくらでも待てる（クロックストレッチと同じ）ので、
 *      **バイト境界で手を離しても転送は壊れない**。
 *      効いていることは実測で裏を取る（AC §5-2・T6-3 と同時に
 *      `alive_isr_brg_underrun` が 0 のままであること）。
 */
bool
p4disp_i2c_write_read(uint8_t addr7, const uint8_t *wbuf, uint32_t wlen,
					  uint8_t *rbuf, uint32_t rlen)
{
	bool		ok = true;
	uint32_t	i;

	if (wlen > 0U) {
		(void) loc_cpu();
		s_start();
		ok = s_tx((uint8_t) ((addr7 << 1) | 0U));
		(void) unl_cpu();
		for (i = 0U; ok && i < wlen; i++) {
			(void) loc_cpu();
			ok = s_tx(wbuf[i]);
			(void) unl_cpu();
		}
		if (!ok) {
			(void) loc_cpu();
			s_stop();
			(void) unl_cpu();
			return false;
		}
	}

	if (rlen > 0U) {
		(void) loc_cpu();
		s_start();							/* wlen>0 なら repeated START */
		ok = s_tx((uint8_t) ((addr7 << 1) | 1U));
		(void) unl_cpu();
		for (i = 0U; ok && i < rlen; i++) {
			(void) loc_cpu();
			rbuf[i] = s_rx(i + 1U < rlen);	/* 最後の 1 バイトだけ NACK */
			(void) unl_cpu();
		}
	}

	(void) loc_cpu();
	s_stop();
	(void) unl_cpu();

	if (ok) {
		if (rlen > 0U) {
			p4disp_i2c_n_read++;
		}
		else {
			p4disp_i2c_n_write++;
		}
	}
	return ok;
}
#endif /* P4TOUCH_TAB5 */

#endif /* P4DISP_TAB5 || P4SDIO_TAB5 */
