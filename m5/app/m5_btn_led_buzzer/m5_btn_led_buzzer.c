/*
 *  M5Stack Core Basic（無印 ESP32 / LX6）ボタン・LED・ブザー サンプル
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  【目的】M5Stack Core Basic の GPIO ペリフェラル（3ボタン・スピーカ）を
 *  FMP3 から直接叩く最小サンプル。ESP-IDF のドライバは使わず，レジスタ直
 *  （sil_wrw_mem/sil_rew_mem）で完結する。M5 系の第一歩として，
 *  「入力（ボタン）」「出力（LED）」「時間制御を伴う出力（ブザー）」を1本で示す。
 *
 *  【対象ボード】M5Stack Core Basic（ESP32-D0WDQ6-V3 = 無印 LX6・Dual Core）。
 *  コンソールは UART0 → オンボード CP2104。CoreS3（ESP32-S3）とは別物なので注意
 *  （CoreS3 はボタンが静電タッチ・電源が AXP2101 で，本サンプルは動かない）。
 *
 *  【ピン割当】
 *    BtnA = GPIO39 / BtnB = GPIO38 / BtnC = GPIO37   … 入力・active-low
 *      GPIO34-39 は入力専用で**内部プルアップを持たない**。M5 基板側の
 *        外付けプルアップに依存する（押下で L）。
 *    Buzzer = GPIO25 … オンボードスピーカ。方形波でビープ
 *    LED    = GPIO26 … 出力トグル。Core Basic にユーザ LED は無いので，
 *                      外部 LED を繋ぐと光る（繋がなくても本サンプルは動く）
 *
 *  【動作】BtnA=短いビープ / BtnB=長い低めのビープ / BtnC=LED トグル。
 *  押下（立下りエッジ）を syslog でコンソールへ出す。
 *
 *  【レジスタ】すべて ESP-IDF ヘッダの実定義で確認済み（括弧内が出典）。
 *  推測値は使っていない。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>
#include "m5_btn_led_buzzer.h"

/*  ---- ESP32(LX6) GPIO / IO_MUX レジスタ ---- */
#define M5B_GPIO_BASE			0x3FF44000U						/* reg_base.h:16  DR_REG_GPIO_BASE     */
#define M5B_GPIO_OUT_W1TS		(M5B_GPIO_BASE + 0x0008U)		/* gpio_reg.h:26                       */
#define M5B_GPIO_OUT_W1TC		(M5B_GPIO_BASE + 0x000CU)		/* gpio_reg.h:34                       */
#define M5B_GPIO_ENABLE_W1TS	(M5B_GPIO_BASE + 0x0024U)		/* gpio_reg.h:82                       */
#define M5B_GPIO_IN1			(M5B_GPIO_BASE + 0x0040U)		/* gpio_reg.h:138  GPIO32-39, bit=pin-32 */
#define M5B_GPIO_FUNC_OUT_SEL(n)	(M5B_GPIO_BASE + 0x0530U + (uint32_t)(n) * 4U)	/* gpio_reg.h:7065 */
#define M5B_SIG_GPIO_OUT		256U							/* GPIO_OUT レジスタを直接パッドへ出す */

#define M5B_IOMUX_BASE			0x3FF49000U						/* reg_base.h:25  DR_REG_IO_MUX_BASE   */
#define M5B_IOMUX_GPIO25		(M5B_IOMUX_BASE + 0x24U)		/* io_mux_reg.h:302                    */
#define M5B_IOMUX_GPIO26		(M5B_IOMUX_BASE + 0x28U)		/* io_mux_reg.h:308                    */
#define M5B_IOMUX_GPIO37		(M5B_IOMUX_BASE + 0x08U)		/* io_mux_reg.h:345                    */
#define M5B_IOMUX_GPIO38		(M5B_IOMUX_BASE + 0x0CU)		/* io_mux_reg.h:350                    */
#define M5B_IOMUX_GPIO39		(M5B_IOMUX_BASE + 0x10U)		/* io_mux_reg.h:355                    */
#define M5B_MCU_SEL_S			12U								/* io_mux_reg.h:66                     */
#define M5B_PIN_FUNC_GPIO		2U								/* io_mux_reg.h:85（S3 は 1，LX6 は 2） */
#define M5B_FUN_IE				(1U << 9)						/* io_mux_reg.h:53                     */
#define M5B_FUN_DRV_S			10U								/* io_mux_reg.h:61                     */

/*  ---- ピン割当 ---- */
#define M5B_PIN_BTN_A			39U
#define M5B_PIN_BTN_B			38U
#define M5B_PIN_BTN_C			37U
#define M5B_PIN_BUZZER			25U
#define M5B_PIN_LED				26U

/*  ---- ビープのパラメタ ---- */
#define M5B_BEEP_SHORT_MS		80U
#define M5B_BEEP_SHORT_HZ		2000U
#define M5B_BEEP_LONG_MS		300U
#define M5B_BEEP_LONG_HZ		1000U

/*  ---- ポーリング周期（チャタリング吸収も兼ねる） ---- */
#define M5B_POLL_US				20000U		/* 20ms */

/*
 *  出力ピンの初期化：IO_MUX を GPIO 機能にし，GPIO マトリクスを「GPIO 直出力」に
 *  向けたうえで出力イネーブル。初期値は L。
 *  FUN_DRV は既定の 2 を明示的に入れる（0 にすると駆動能力が落ちる）。
 */
static void
m5b_out_init(uint32_t iomux_reg, uint32_t pin)
{
	sil_wrw_mem((uint32_t *) iomux_reg,
				(M5B_PIN_FUNC_GPIO << M5B_MCU_SEL_S) | (2U << M5B_FUN_DRV_S));
	sil_wrw_mem((uint32_t *) M5B_GPIO_FUNC_OUT_SEL(pin), M5B_SIG_GPIO_OUT);
	sil_wrw_mem((uint32_t *) M5B_GPIO_ENABLE_W1TS, 1U << pin);
	sil_wrw_mem((uint32_t *) M5B_GPIO_OUT_W1TC, 1U << pin);
}

/*
 *  入力ピンの初期化：IO_MUX を GPIO 機能にし，入力バッファを有効化する。
 *  GPIO34-39 は内部プルを持たないので，ここでは何も足さない（M5 基板の外付け
 *    プルアップに依存する）。
 */
static void
m5b_in_init(uint32_t iomux_reg)
{
	sil_wrw_mem((uint32_t *) iomux_reg,
				(M5B_PIN_FUNC_GPIO << M5B_MCU_SEL_S) | M5B_FUN_IE);
}

static void
m5b_out_set(uint32_t pin, bool_t level)
{
	if (level) {
		sil_wrw_mem((uint32_t *) M5B_GPIO_OUT_W1TS, 1U << pin);
	}
	else {
		sil_wrw_mem((uint32_t *) M5B_GPIO_OUT_W1TC, 1U << pin);
	}
}

/*  ボタンは active-low（押下で L）。pin は 32 以上なので GPIO_IN1 を見る。 */
static bool_t
m5b_btn_pressed(uint32_t pin)
{
	uint32_t	in1 = sil_rew_mem((const uint32_t *) M5B_GPIO_IN1);

	return (bool_t)((in1 & (1U << (pin - 32U))) == 0U);
}

/*
 *  ブザー：GPIO25 を方形波でトグルする。
 *  半周期 = 1e6 / (2 * freq_hz) [us]。sil_dly_nse は ns 指定なので 1000 倍する。
 *  ビジーウェイトなのでこの間タスクは CPU を離さないが，割込み（tick）は生きている。
 *    最長でも 300ms 程度の想定。
 */
static void
m5b_beep(uint32_t ms, uint32_t freq_hz)
{
	uint32_t	half_us = 1000000U / (2U * freq_hz);
	uint32_t	cycles  = (ms * 1000U) / (half_us * 2U);
	uint32_t	i;

	for (i = 0U; i < cycles; i++) {
		m5b_out_set(M5B_PIN_BUZZER, true);
		sil_dly_nse(half_us * 1000U);
		m5b_out_set(M5B_PIN_BUZZER, false);
		sil_dly_nse(half_us * 1000U);
	}
}

/*
 *  メインタスク（PRC1）。
 */
void
m5b_task(intptr_t exinf)
{
	bool_t		led = false;
	bool_t		prev_a = false, prev_b = false, prev_c = false;
	uint32_t	press_count = 0U;

	(void) exinf;

	syslog(LOG_NOTICE, "==== M5Stack Core Basic: button / LED / buzzer sample ====");
	syslog(LOG_NOTICE, "  BtnA(GPIO39)=short beep / BtnB(GPIO38)=long beep / BtnC(GPIO37)=LED toggle");
	syslog(LOG_NOTICE, "  Buzzer=GPIO25(onboard speaker) / LED=GPIO26(external LED if wired)");

	m5b_in_init(M5B_IOMUX_GPIO39);
	m5b_in_init(M5B_IOMUX_GPIO38);
	m5b_in_init(M5B_IOMUX_GPIO37);
	m5b_out_init(M5B_IOMUX_GPIO25, M5B_PIN_BUZZER);
	m5b_out_init(M5B_IOMUX_GPIO26, M5B_PIN_LED);

	/*
	 *  起動時の自己確認（positive control）：ボタンを押さなくても「ブザーと LED の
	 *  出力経路が生きている」ことを1回だけ実演する。これが鳴らない/光らない場合，
	 *  以降ボタンを押しても無反応なのは入力側ではなく出力側の問題と切り分けられる。
	 */
	syslog(LOG_NOTICE, "  self-test: beep once and blink LED");
	m5b_beep(60U, 1500U);
	m5b_out_set(M5B_PIN_LED, true);
	(void) dly_tsk(200000U);
	m5b_out_set(M5B_PIN_LED, false);

	syslog(LOG_NOTICE, "  ready. press A / B / C");

	while (true) {
		bool_t	a = m5b_btn_pressed(M5B_PIN_BTN_A);
		bool_t	b = m5b_btn_pressed(M5B_PIN_BTN_B);
		bool_t	c = m5b_btn_pressed(M5B_PIN_BTN_C);

		/*  立下りエッジ（離された状態→押された状態）だけを拾う。 */
		if (a && !prev_a) {
			press_count++;
			syslog(LOG_NOTICE, "[%u] BtnA pressed -> short beep", press_count);
			m5b_beep(M5B_BEEP_SHORT_MS, M5B_BEEP_SHORT_HZ);
		}
		if (b && !prev_b) {
			press_count++;
			syslog(LOG_NOTICE, "[%u] BtnB pressed -> long beep", press_count);
			m5b_beep(M5B_BEEP_LONG_MS, M5B_BEEP_LONG_HZ);
		}
		if (c && !prev_c) {
			press_count++;
			led = !led;
			m5b_out_set(M5B_PIN_LED, led);
			syslog(LOG_NOTICE, "[%u] BtnC pressed -> LED %s (GPIO26)",
				   press_count, led ? "ON" : "OFF");
		}
		prev_a = a;
		prev_b = b;
		prev_c = c;

		(void) dly_tsk(M5B_POLL_US);
	}
}
