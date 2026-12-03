/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — M5Stack Tab5 の最小表示（素の esp_lcd）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  何をするか（段v-2 フェーズB・判定は AC §3-2・§3-3）
 *  ============================================================================
 *  **M5GFX は 1 ファイルも使わない。** IDF の `esp_lcd`（DSI）だけで
 *  ST7121 パネルを立ち上げ、テストパターンを出す。
 *
 *  順序（AC §3-3 の表がそのままここに写してある）:
 *    1. I2C（SDA=G31/SCL=G32・ビットバン）を開く
 *    2. **0x43 の bit4（LCD_RST）だけ**を read-modify-write で叩く
 *       - 0x07(High-Z) bit4=0 / 0x03(Direction) bit4=1 / 0x05(Output) bit4=0
 *       - 10 ms 待って 0x05 bit4=1、さらに 100 ms
 *       **0x44 には 1 バイトも書かない**（P0=WLAN_PWR_EN・P4=PWROFF_PLUSE。
 *       回路図 U7 のネット名。触ると C6 の電源を勝手に入れる／本体が落ちる）
 *    3. LDO chan3 = 2500mV（MIPI DPHY。回路図 `VDD_MIPI_DPHY [2V5]`）
 *    4. DSI バス（2 lane・900Mbps）→ DBI（コマンド）→ DPI（70MHz・720x1280）
 *    5. ST7121 の初期化列（`m5/M5GFX/src/lgfx/v1/platforms/esp32p4/Panel_ST7121.hpp`
 *       のバイト列をそのまま。**意味を推測して並べ替えない**）
 *    6. `esp_lcd_panel_init()` で映像出力開始
 *    7. バックライト GPIO22 を H（ME2212 の制御入力。PWM は使わない）
 *
 *  ============================================================================
 *  値の出典（推測を混ぜない）
 *  ============================================================================
 *  [実測]  段T2 で Tab5 実機から測ったもの（パネル世代 ST7121・拡張器 0x43/0x44）
 *  [一次]  回路図（docs.m5stack.com からリンクされた PDF・2026-08-16 取得）、
 *          vendored M5GFX 0.2.25、ESP-IDF v5.5.4、PI4IOE5V6408 データシート
 *  DSI パラメタは M5GFX の ST7121 分岐（`M5GFX.cpp:2608-2670`）と
 *  UserDemo の `esp_lcd_st7121` が**同じ値**を持つ（porch は完全一致）。
 *  レーン速度だけ M5GFX=900 / UserDemo=965 と食い違うので、**M5GFX の 900 を採る**
 *  （本 repo が vendored で持っていて、いつでも読み直せる側）。
 */

#if defined(P4DISP_TAB5)

#include <kernel.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "p4shim.h"
#include "p4disp_i2c.h"
#include "p4disp_tab5.h"

#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "soc/gpio_struct.h"
#include "hal/gpio_ll.h"
#include "hal/mipi_dsi_ll.h"

extern void	esp_rom_delay_us(uint32_t us);

/*  ---- 板の定数（`fmp3/target/m5stamp_esp32p4_gcc/tab5_kit.h` と同じ出典）---- */
#define TAB5_I2C_SDA		31
#define TAB5_I2C_SCL		32
#define TAB5_EXP1			0x43		/* PI4IOE5V6408 #1（U6） */
#define TAB5_EXP2			0x44		/* PI4IOE5V6408 #2（U7）※読むだけ */
#define TAB5_EXP_LCD_RST_BIT	(1U << 4)	/* U6 P4 = LCD_RST（回路図） */
#define TAB5_INA226			0x41		/* 段T2 で同定（Manufacturer 0x5449） */
#define TAB5_BL_GPIO		22			/* LCD_BL_GPIO22 → U8(ME2212) */

/*  PI4IOE5V6408 のレジスタ（データシート DS40583 Table 2/3）  */
#define PI4_REG_ID			0x01
#define PI4_REG_DIR			0x03
#define PI4_REG_OUT			0x05
#define PI4_REG_HIZ			0x07
#define PI4_REG_IN_DEF		0x09
#define PI4_REG_PULL_EN		0x0B
#define PI4_REG_PULL_SEL	0x0D
#define PI4_REG_IN_STATUS	0x0F
#define PI4_REG_INT_MASK	0x11

static const uint8_t	s_exp_regs[8] = {
	PI4_REG_ID, PI4_REG_DIR, PI4_REG_OUT, PI4_REG_HIZ,
	PI4_REG_IN_DEF, PI4_REG_PULL_EN, PI4_REG_PULL_SEL, PI4_REG_IN_STATUS
};

/*  ---- パネル（ST7121・M5GFX の実績値）---- */
#define TAB5_H_SIZE			720
#define TAB5_V_SIZE			1280
#define TAB5_LANE_NUM		2
#define TAB5_LANE_MBPS		900
#define TAB5_DPI_MHZ		70
#define TAB5_LDO_CHAN		3
#define TAB5_LDO_MV			2500

volatile int		p4disp_tab5_rc = -100;
volatile uint32_t	p4disp_n_refresh_done;
volatile uint32_t	p4disp_exp_before[8];
volatile uint32_t	p4disp_exp_after[8];
volatile uint32_t	p4disp_exp44_before[8];
volatile uint32_t	p4disp_exp44_after[8];

void			   *p4disp_fb;
uint32_t			p4disp_fb_bytes;

static esp_lcd_dsi_bus_handle_t		s_bus;
static esp_lcd_panel_io_handle_t	s_io;
static esp_lcd_panel_handle_t		s_panel;

/*  外部（dsi_os_fmp3.c）  */
extern volatile uint32_t	p4disp_n_stub_hit;
extern volatile uint32_t	p4disp_n_task_delay;

/*  ------------------------------------------------------------------ */
/*  ST7121 初期化列（`Panel_ST7121.hpp:36-123` のバイト列をそのまま）    */
/*  ------------------------------------------------------------------ */
/*
 *  **意味は分からない（ベンダコマンド）。分からないまま正確に写すのが正しい。**
 *  最初の 0x20(INVOFF) は `Panel_DSI.cpp:174-178` が列の前に送るもの。
 *  0x11(SLPOUT) の後 80ms、0x29(DISPON) の後 800ms は UserDemo の
 *  `esp_lcd_st7121.c:184-185` と同値。
 */
typedef struct {
	uint8_t		cmd;
	uint8_t		len;
	uint16_t	delay_ms;
	const uint8_t *p;
} st7121_cmd_t;

static const uint8_t c60a[] = {0x71,0x21,0xA2};
static const uint8_t c60b[] = {0x71,0x21,0xA3};
static const uint8_t c60c[] = {0x71,0x21,0xA4};
static const uint8_t c78[]  = {0x21};
static const uint8_t c79[]  = {0xEF};
static const uint8_t cA4[]  = {0x31};
static const uint8_t cB7[]  = {0x00,0x00,0x5F,0x5F,0x44,0x1A};
static const uint8_t cB0[]  = {0x22,0x6B,0x11,0x89,0x25,0x43,0x43};
static const uint8_t cBF[]  = {0xA7,0xA7};
static const uint8_t cA5[]  = {0xF0,0x03};
static const uint8_t cD7[]  = {0x10,0x2C,0x14,0x2A,0x80,0x80};
static const uint8_t c90[]  = {0x71,0x23,0x5A,0x20,0x24,0x11,0x21};
static const uint8_t cA3[]  = {0x80,0x01,0x8C,0xFF,0x45,0x00,0x00,0x00,0x00,0x00,
                               0x46,0x00,0x00,0x1E,0x5C,0x1E,0x80,0x10,0x00,0x05,
                               0x00,0x00,0x00,0x00,0x00,0x46,0x00,0x00,0x1E,0x5C,
                               0x1E,0x80,0x10,0xEF,0x58,0x00,0x00,0x00,0xFF};
static const uint8_t cA6[]  = {0x0A,0x00,0x24,0x71,0x36,0x00,0x00,0x00,0x68,0x68,
                               0x91,0xFF,0x00,0x24,0x71,0x37,0x00,0x00,0x00,0x68,
                               0x68,0x91,0xFF,0x00,0x24,0x71,0x00,0x00,0x00,0x00,
                               0x68,0x68,0x91,0xFF,0x00,0x2C,0x71,0x00,0x01,0x00,
                               0x00,0x68,0x68,0xFF,0xFF,0x00,0x08,0x80,0x08,0x80,
                               0x06,0x00,0x00,0x00,0x00};
static const uint8_t cA7[]  = {0x1A,0x1A,0xC0,0x64,0x40,0x04,0x15,0x40,0x00,0x40,
                               0x00,0x68,0x68,0x91,0xFF,0x08,0x80,0x64,0x40,0x26,
                               0x37,0x40,0x00,0x00,0x00,0x68,0x68,0x91,0xFF,0x08,
                               0x80,0x64,0x40,0x8C,0x9D,0x40,0x00,0x00,0x00,0x68,
                               0x68,0x91,0xFF,0x08,0x80,0x64,0x40,0xAE,0xBF,0x00,
                               0x00,0x20,0x00,0x68,0x68,0x91,0xFF,0x08,0x80,0x79};
static const uint8_t cAC[]  = {0x1D,0x18,0x19,0x1D,0x18,0x19,0x04,0x1C,0x1D,0x08,
                               0x0A,0x10,0x12,0x0C,0x0E,0x14,0x16,0x00,0x1D,0x1D,
                               0x1D,0x1D,0x1D,0x18,0x19,0x1D,0x18,0x19,0x06,0x1C,
                               0x1D,0x09,0x0B,0x11,0x13,0x0D,0x0F,0x15,0x17,0x02,
                               0x1D,0x1D,0x1D,0x1D};
static const uint8_t cAD[]  = {0x0C,0x40,0x46,0x00,0x07,0x4B,0x4B,0xFF,0xFF,0xF0,
                               0x40,0x0E,0x01,0x07,0x42,0x42,0xFF,0xFF,0x01,0x00,
                               0x00,0xFF,0xFF,0xFF,0xFF};
static const uint8_t cAE[]  = {0xF0,0xFF,0x03,0xF0,0xFF,0x03,0x00};
static const uint8_t cB2[]  = {0x15,0x19,0x05,0x23,0x49,0x2D,0x03,0x2E,0x5C,0xD2,
                               0xFF,0x10,0x60,0xFD,0x20,0xC0,0x00};
static const uint8_t cE8[]  = {0x20,0x60,0x04,0x8E,0x8E,0x3E,0x04,0xDC,0xDC,0x3E,
                               0x06,0xFA,0x26,0x3E};
static const uint8_t c75[]  = {0x03,0x04};
static const uint8_t cE7[]  = {0x4B,0x00,0x00,0xBE,0x4B,0x8C,0x20,0x1A,0xF0,0x7D,
                               0x14,0x7D,0x14,0x7D,0x14,0x7D,0x14,0xFF,0x00,0x32,
                               0x30,0x73,0x00,0x00,0xC8,0x6A,0xFF,0x5A,0x64,0x38,
                               0x88,0x15,0xB1,0x01,0x01,0x64,0x01,0x01,0x7C,0xFF,
                               0x1A,0x51};
static const uint8_t cE1[]  = {0x0C,0x0C};
static const uint8_t cEA[]  = {0x15,0x00,0x01};
static const uint8_t cC8[]  = {0x00,0x00,0x04,0x08,0x10,0x00,0x1F,0x01,0x39,0x3E,
                               0x00,0x78,0x06,0xE2,0x02,0x11,0x33,0x01,0x7A,0x0D,
                               0x21,0xC4,0x0B,0x19,0x08,0x32,0xA0,0x08,0x1A,0x0A,
                               0xF3,0x7F,0x0E,0xC5,0xE8,0x03,0xFF};
static const uint8_t c60z[] = {0x71,0x21,0x00};
static const uint8_t c35[]  = {0x00};
static const uint8_t c36[]  = {0x00};
static const uint8_t c3A[]  = {0x55};

static const st7121_cmd_t	s_st7121_init[] = {
	{0x20, 0, 0, NULL},							/* INVOFF */
	{0x60, sizeof(c60a), 0, c60a},
	{0x60, sizeof(c60b), 0, c60b},
	{0x60, sizeof(c60c), 0, c60c},
	{0x78, sizeof(c78),  0, c78},
	{0x79, sizeof(c79),  0, c79},
	{0xA4, sizeof(cA4),  0, cA4},
	{0xB7, sizeof(cB7),  0, cB7},
	{0xB0, sizeof(cB0),  0, cB0},
	{0xBF, sizeof(cBF),  0, cBF},
	{0xA5, sizeof(cA5),  0, cA5},
	{0xD7, sizeof(cD7),  0, cD7},
	{0x90, sizeof(c90),  0, c90},
	{0xA3, sizeof(cA3),  0, cA3},
	{0xA6, sizeof(cA6),  0, cA6},
	{0xA7, sizeof(cA7),  0, cA7},
	{0xAC, sizeof(cAC),  0, cAC},
	{0xAD, sizeof(cAD),  0, cAD},
	{0xAE, sizeof(cAE),  0, cAE},
	{0xB2, sizeof(cB2),  0, cB2},
	{0xE8, sizeof(cE8),  0, cE8},
	{0x75, sizeof(c75),  0, c75},
	{0xE7, sizeof(cE7),  0, cE7},
	{0xE1, sizeof(cE1),  0, cE1},
	{0xEA, sizeof(cEA),  0, cEA},
	{0xC8, sizeof(cC8),  0, cC8},
	{0xC9, sizeof(cC8),  0, cC8},		/* C9 は C8 と同じ列（Panel_ST7121.hpp） */
	{0x60, sizeof(c60z), 0, c60z},
	{0x11, 0,  80, NULL},						/* SLPOUT  + 80ms */
	{0x29, 0, 800, NULL},						/* DISPON  + 800ms */
	{0x35, sizeof(c35),  0, c35},				/* TEON */
	{0x36, sizeof(c36),  0, c36},				/* MADCTL */
	{0x3A, sizeof(c3A),  0, c3A},				/* COLMOD = RGB565 */
};

/*  ------------------------------------------------------------------ */
/*  拡張器（0x43 のみ書く。0x44 は読むだけ）                            */
/*  ------------------------------------------------------------------ */
static void
s_read_all(uint8_t addr, volatile uint32_t *dst)
{
	int			i;
	uint8_t		v;

	for (i = 0; i < 8; i++) {
		if (p4disp_i2c_read_reg(addr, s_exp_regs[i], &v)) {
			dst[i] = v;
		}
		else {
			dst[i] = 0xFFFFFFFFU;		/* 読めなかった（NACK）ことを残す */
		}
	}
}

/*  read-modify-write。**触るビット以外は読んだ値をそのまま書き戻す**  */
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
/*  バックライト・INA226                                                */
/*  ------------------------------------------------------------------ */
void
p4disp_backlight(bool on)
{
	gpio_ll_func_sel(&GPIO, (uint8_t) TAB5_BL_GPIO, PIN_FUNC_GPIO);
	gpio_ll_matrix_out_default(&GPIO, (uint32_t) TAB5_BL_GPIO);
	gpio_ll_od_disable(&GPIO, (uint32_t) TAB5_BL_GPIO);
	gpio_ll_output_enable(&GPIO, (uint32_t) TAB5_BL_GPIO);
	gpio_ll_set_level(&GPIO, (uint32_t) TAB5_BL_GPIO, on ? 1U : 0U);
}

bool
p4disp_ina226_read(uint16_t *shunt_raw, uint16_t *bus_raw)
{
	bool	a, b;

	a = p4disp_i2c_read_reg16(TAB5_INA226, 0x01, shunt_raw);	/* Shunt Voltage */
	b = p4disp_i2c_read_reg16(TAB5_INA226, 0x02, bus_raw);	/* Bus Voltage   */
	return a && b;
}

/*  ------------------------------------------------------------------ */
/*  DSI 立ち上げ                                                        */
/*  ------------------------------------------------------------------ */
static bool
s_refresh_cb(esp_lcd_panel_handle_t panel, esp_lcd_dpi_panel_event_data_t *edata,
			 void *ctx)
{
	(void) panel; (void) edata; (void) ctx;
	p4disp_n_refresh_done++;
	return false;
}

/*  `dsi_os_fmp3.c` の vTaskDelay から呼ばれる（PLL ロック待ちの可視化）  */
void	p4disp_report_phy_wait(uint32_t n);
void
p4disp_report_phy_wait(uint32_t n)
{
	p4shim_put_kv("P4DISP PHY 待ち中 vTaskDelay回数", n);
}

int
p4disp_tab5_display_init(void)
{
	esp_err_t	er;
	int			i;

	/*  ---- (1) I2C ---- */
	p4disp_i2c_init(TAB5_I2C_SDA, TAB5_I2C_SCL);

	/*  書込み前の全ポート読み（AC B-0）。0x44 は**この後も読むだけ**  */
	s_read_all(TAB5_EXP1, p4disp_exp_before);
	s_read_all(TAB5_EXP2, p4disp_exp44_before);

	/*  ---- (2) LCD_RST（0x43 bit4）だけを叩く ---- */
	if (!s_rmw(TAB5_EXP1, PI4_REG_HIZ, TAB5_EXP_LCD_RST_BIT, false)) {	/* 駆動する */
		p4disp_tab5_rc = -1;
		return -1;
	}
	if (!s_rmw(TAB5_EXP1, PI4_REG_DIR, TAB5_EXP_LCD_RST_BIT, true)) {	/* 出力 */
		p4disp_tab5_rc = -2;
		return -2;
	}
	if (!s_rmw(TAB5_EXP1, PI4_REG_OUT, TAB5_EXP_LCD_RST_BIT, false)) {	/* assert */
		p4disp_tab5_rc = -3;
		return -3;
	}
	dly_tsk(10000U);						/* 10 ms（M5GFX.cpp:2565） */
	if (!s_rmw(TAB5_EXP1, PI4_REG_OUT, TAB5_EXP_LCD_RST_BIT, true)) {	/* 解除 */
		p4disp_tab5_rc = -4;
		return -4;
	}
	dly_tsk(100000U);						/* 100 ms（M5GFX.cpp:2568） */

	s_read_all(TAB5_EXP1, p4disp_exp_after);
	s_read_all(TAB5_EXP2, p4disp_exp44_after);

	/*  ---- (3) MIPI DPHY の LDO（chan3 / 2500mV）---- */
	p4shim_ldo_enable(TAB5_LDO_CHAN, TAB5_LDO_MV);
	dly_tsk(10000U);

	/*  ---- (4) DSI バス ---- */
	{
		esp_lcd_dsi_bus_config_t	bus_cfg;

		memset(&bus_cfg, 0, sizeof(bus_cfg));
		bus_cfg.bus_id = 0;
		bus_cfg.num_data_lanes = TAB5_LANE_NUM;
		bus_cfg.phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT;	/* rev<3 ⇒ PLL_F20M */
		bus_cfg.lane_bit_rate_mbps = (float) TAB5_LANE_MBPS;
		er = esp_lcd_new_dsi_bus(&bus_cfg, &s_bus);
		if (er != ESP_OK) {
			p4disp_tab5_rc = -5;
			return -5;
		}
	}

	/*  ---- (5) DBI（コマンド送出）---- */
	{
		esp_lcd_dbi_io_config_t		dbi_cfg;

		memset(&dbi_cfg, 0, sizeof(dbi_cfg));
		dbi_cfg.virtual_channel = 0;
		dbi_cfg.lcd_cmd_bits = 8;
		dbi_cfg.lcd_param_bits = 8;
		er = esp_lcd_new_panel_io_dbi(s_bus, &dbi_cfg, &s_io);
		if (er != ESP_OK) {
			p4disp_tab5_rc = -6;
			return -6;
		}
	}

	/*  ---- (6) DPI（映像）---- */
	{
		esp_lcd_dpi_panel_config_t	dpi_cfg;

		memset(&dpi_cfg, 0, sizeof(dpi_cfg));
		dpi_cfg.virtual_channel = 0;
		dpi_cfg.dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT;	/* PLL_F240M */
		dpi_cfg.dpi_clock_freq_mhz = (float) TAB5_DPI_MHZ;
		dpi_cfg.pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB565;
		dpi_cfg.num_fbs = 1;
		dpi_cfg.video_timing.h_size = TAB5_H_SIZE;
		dpi_cfg.video_timing.v_size = TAB5_V_SIZE;
		dpi_cfg.video_timing.hsync_back_porch  = 40;
		dpi_cfg.video_timing.hsync_pulse_width = 2;
		dpi_cfg.video_timing.hsync_front_porch = 40;
		dpi_cfg.video_timing.vsync_back_porch  = 24;
		dpi_cfg.video_timing.vsync_pulse_width = 20;
		dpi_cfg.video_timing.vsync_front_porch = 200;
		dpi_cfg.flags.use_dma2d = 0;		/*  **0 にする**（§2-3。DMA2D 経路の
											 *  FreeRTOS 依存を丸ごと避ける）  */
		er = esp_lcd_new_panel_dpi(s_bus, &dpi_cfg, &s_panel);
		if (er != ESP_OK) {
			p4disp_tab5_rc = -7;
			return -7;
		}
	}

	/*  フレーム完了の観測点（AC B-5）  */
	{
		esp_lcd_dpi_panel_event_callbacks_t	cbs;

		memset(&cbs, 0, sizeof(cbs));
		cbs.on_refresh_done = s_refresh_cb;
		(void) esp_lcd_dpi_panel_register_event_callbacks(s_panel, &cbs, NULL);
	}

	/*  ---- (7) パネル初期化列 ---- */
	for (i = 0; i < (int) (sizeof(s_st7121_init) / sizeof(s_st7121_init[0])); i++) {
		const st7121_cmd_t	*c = &s_st7121_init[i];

		er = esp_lcd_panel_io_tx_param(s_io, c->cmd,
									   (c->len != 0U) ? (const void *) c->p : NULL,
									   (size_t) c->len);
		if (er != ESP_OK) {
			p4disp_tab5_rc = -8;
			return -8;
		}
		if (c->delay_ms != 0U) {
			dly_tsk((uint32_t) c->delay_ms * 1000U);
		}
	}

	/*  ---- (8) 映像出力開始 ---- */
	er = esp_lcd_panel_init(s_panel);
	if (er != ESP_OK) {
		p4disp_tab5_rc = -9;
		return -9;
	}

	/*  ---- (9) フレームバッファ ---- */
	er = esp_lcd_dpi_panel_get_frame_buffer(s_panel, 1, &p4disp_fb);
	if (er != ESP_OK || p4disp_fb == NULL) {
		p4disp_tab5_rc = -10;
		return -10;
	}
	p4disp_fb_bytes = (uint32_t) TAB5_H_SIZE * TAB5_V_SIZE * 2U;

	p4disp_tab5_rc = 0;
	return 0;
}

int
p4disp_set_pattern(int pattern)
{
	if (s_panel == NULL) {
		return -1;
	}
	return (int) esp_lcd_dpi_panel_set_pattern(s_panel, (mipi_dsi_pattern_type_t) pattern);
}

/*  ------------------------------------------------------------------ */
/*  フレームバッファ（RGB565）                                          */
/*  ------------------------------------------------------------------ */
extern esp_err_t	esp_cache_msync(void *addr, size_t size, int flags);
#define MSYNC_C2M	(1 << 2)

void
p4disp_fill_rgb565(uint16_t color)
{
	uint16_t	*p = (uint16_t *) p4disp_fb;
	uint32_t	n = p4disp_fb_bytes / 2U;
	uint32_t	i;

	if (p == NULL) {
		return;
	}
	for (i = 0U; i < n; i++) {
		p[i] = color;
	}
	(void) esp_cache_msync(p4disp_fb, p4disp_fb_bytes, MSYNC_C2M);
}

/*  8 本の縦帯（左から 黒/赤/緑/青/黄/シアン/マゼンタ/白）  */
static const uint16_t	s_bar_colors[8] = {
	0x0000, 0xF800, 0x07E0, 0x001F, 0xFFE0, 0x07FF, 0xF81F, 0xFFFF
};

void
p4disp_color_bars(void)
{
	uint16_t	*p = (uint16_t *) p4disp_fb;
	uint32_t	x, y;

	if (p == NULL) {
		return;
	}
	for (y = 0U; y < TAB5_V_SIZE; y++) {
		for (x = 0U; x < TAB5_H_SIZE; x++) {
			p[y * TAB5_H_SIZE + x] = s_bar_colors[(x * 8U) / TAB5_H_SIZE];
		}
	}
	(void) esp_cache_msync(p4disp_fb, p4disp_fb_bytes, MSYNC_C2M);
}

bool
p4disp_fb_verify_fill(uint16_t color)
{
	const uint16_t	*p = (const uint16_t *) p4disp_fb;
	uint32_t		n = p4disp_fb_bytes / 2U;
	uint32_t		i;

	if (p == NULL) {
		return false;
	}
	/*  歩幅つきで全域を見る（全画素だと時間がかかる。折り返しは見逃さない）  */
	for (i = 0U; i < n; i += 257U) {
		if (p[i] != color) {
			return false;
		}
	}
	return true;
}

bool
p4disp_fb_verify_bars(void)
{
	const uint16_t	*p = (const uint16_t *) p4disp_fb;
	uint32_t		x, y;

	if (p == NULL) {
		return false;
	}
	for (y = 0U; y < TAB5_V_SIZE; y += 17U) {
		for (x = 0U; x < TAB5_H_SIZE; x += 7U) {
			if (p[y * TAB5_H_SIZE + x] != s_bar_colors[(x * 8U) / TAB5_H_SIZE]) {
				return false;
			}
		}
	}
	return true;
}

/*  ------------------------------------------------------------------ */
/*  報告                                                                */
/*  ------------------------------------------------------------------ */
void
p4disp_report(void)
{
	int		i;
	char	key[40];

	p4shim_puts("P4DISP ---- Tab5 display ----");
	p4shim_put_kv("P4DISP rc(0=OK)", (uint32_t) p4disp_tab5_rc);
	p4shim_put_kv("P4DISP fb_bytes", p4disp_fb_bytes);
	p4shim_put_kv("P4DISP fb_addr", (uint32_t) p4disp_fb);
	p4shim_put_kv("P4DISP n_refresh_done", p4disp_n_refresh_done);
	p4shim_put_kv("P4DISP n_stub_hit", p4disp_n_stub_hit);
	p4shim_put_kv("P4DISP n_task_delay", p4disp_n_task_delay);
	p4shim_put_kv("P4DISP i2c_n_nack", p4disp_i2c_n_nack);
	p4shim_put_kv("P4DISP i2c_n_write", p4disp_i2c_n_write);
	p4shim_put_kv("P4DISP i2c_n_read", p4disp_i2c_n_read);
	for (i = 0; i < 8; i++) {
		/*  "P4DISP exp43[<reg>] before/after" を 1 行ずつ  */
		key[0] = 'P'; key[1] = '4'; key[2] = 'D'; key[3] = 'I';
		key[4] = 'S'; key[5] = 'P'; key[6] = ' '; key[7] = 'e';
		key[8] = 'x'; key[9] = 'p'; key[10] = '4'; key[11] = '3';
		key[12] = 'r'; key[13] = (char) ('0' + i); key[14] = 'b';
		key[15] = '\0';
		p4shim_put_kv(key, p4disp_exp_before[i]);
		key[14] = 'a';
		p4shim_put_kv(key, p4disp_exp_after[i]);
		key[11] = '4';
		key[14] = 'b';
		p4shim_put_kv(key, p4disp_exp44_before[i]);
		key[14] = 'a';
		p4shim_put_kv(key, p4disp_exp44_after[i]);
	}
}

#endif /* P4DISP_TAB5 */
