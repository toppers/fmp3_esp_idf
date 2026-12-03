/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — M5Stack Tab5 タッチのイベント駆動化（段T8）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  設計の意図・段T6 が見送った理由と本段の解き方は `p4touch_irq.h` の冒頭。
 */

#if defined(P4TOUCH_TAB5) && defined(P4TOUCH_IRQ)

#include <kernel.h>
#include <sil.h>
#include <stdint.h>
#include <stdbool.h>

#include "p4touch_st7123.h"
#include "p4touch_irq.h"
#include "esp_shim_intr_clic.h"

extern void	esp_rom_delay_us(uint32_t us);

/*
 *  GPIO のレジスタ（**直値。出典つき**）。
 *  `esp-idf/components/soc/esp32p4/register/hw_ver1/soc/`:
 *    reg_base.h:112  DR_REG_GPIO_BASE = DR_REG_HPPERIPH1_BASE(0x500C0000) + 0x20000
 *    gpio_reg.h:209  GPIO_STATUS_REG      = base + 0x44
 *    gpio_reg.h:221  GPIO_STATUS_W1TS_REG = base + 0x48
 *    gpio_reg.h:233  GPIO_STATUS_W1TC_REG = base + 0x4C
 *    gpio_reg.h:353  GPIO_PIN0_REG        = base + 0x74（以降 4 バイト刻み）
 *    gpio_reg.h:385  GPIO_PIN0_INT_TYPE_S = 7  （幅 3）
 *    gpio_reg.h:407  GPIO_PIN0_INT_ENA_S  = 13 （幅 5）
 *  `hal/esp32p4/include/hal/gpio_ll.h:44` GPIO_LL_INTR0_ENA = BIT(0)
 *    ＝ INT_ENA の最下位ビットが CPU 側 GPIO_INTR0 への許可である。
 *  C-1 の `esp/shim/app/clicintr_probe/clicintr_probe.c:93-99` が同じ値を
 *  持ち、**実機で 128 発撃って 128 回到達している**（同 probe の I-2b）。
 */
#define P4T_GPIO_BASE			0x500E0000UL
#define P4T_GPIO_STATUS_REG		((uint32_t *)(P4T_GPIO_BASE + 0x44UL))
#define P4T_GPIO_W1TS_REG		((uint32_t *)(P4T_GPIO_BASE + 0x48UL))
#define P4T_GPIO_W1TC_REG		((uint32_t *)(P4T_GPIO_BASE + 0x4CUL))
#define P4T_GPIO_PIN_REG(n)		((uint32_t *)(P4T_GPIO_BASE + 0x74UL + 4UL * (n)))
#define P4T_PIN_INT_TYPE_S		7
#define P4T_PIN_INT_TYPE_M		(0x7UL << P4T_PIN_INT_TYPE_S)
#define P4T_PIN_INT_ENA_S		13
#define P4T_PIN_INT_ENA_M		(0x1FUL << P4T_PIN_INT_ENA_S)
#define P4T_PIN_INT_ENA0		(0x1UL << P4T_PIN_INT_ENA_S)	/* GPIO_LL_INTR0_ENA */

/*  GPIO23 は 0..31 の側なので `status`（`status1` ではない）に居る  */
#define P4T_INT_BIT				(1UL << P4TOUCH_INT_GPIO)

/*
 *  ============================================================================
 *  マクロの取り違えを**リンク時に**落とすための相互参照（段T8）
 *  ============================================================================
 *  `esp/p4m5u/p4m5u_touch_tab5.cpp` は `p4gfx_objs` に属し、そのターゲットは
 *  `FMP3_COMPILE_DEFS` を受け取らない（DEFINES は `-DESP_PLATFORM=1` だけ）。
 *  CMake が `P4TOUCH_IRQ` を明示的に渡し忘れると、あちら側の
 *  `#if defined(P4TOUCH_IRQ)` が**黙って落ちる**——ビルドもリンクも通り、
 *  実機で「割込みが一度も立ち上がらない」だけになる。**実際に踏んだ**
 *  （最初の実機 run で `p4touch_irq_alloc_rc` が初期値のままだった）。
 *
 *  ⇒ **この TU が建っているなら、あちらの `#if` も立っていなければならない。**
 *  それをリンカに検査させる。片側だけなら undefined reference で落ちる。
 *
 *  **どこから参照するかが要点である**（2 度外した。`logs/25-macro-witness-pc.txt`）:
 *    1 回目 … ファイルスコープのポインタ 1 個で参照した
 *             ⇒ `--gc-sections` がその節ごと捨てて**リンクが通った**。
 *    2 回目 … `p4touch_irq_init()` の中から読んだ
 *             ⇒ C++ 側で `#if` が落ちると**この関数の呼出し元も消える**ので、
 *               関数ごと gc されて**やはりリンクが通った**（循環していた）。
 *    3 回目 … **`P4TOUCH_IRQ` と無関係に必ず呼ばれる関数**
 *             （`p4touch_st7123.c` の `p4touch_reset()`。`Touch_Tab5::init()` が
 *               無条件に呼ぶ）から読む ⇒ 発火する。
 *  ⇒ 未定義参照は「**生き残った再配置**」にしか残らない。証人は
 *    「検査したい条件と独立に生きているコード」に置かなければ意味が無い。
 *  実体（`extern` 宣言と参照）は `p4touch_st7123.c` の側に在る。
 */
volatile uint32_t	p4touch_irq_n_isr;
volatile uint32_t	p4touch_irq_n_hit;
volatile uint32_t	p4touch_irq_n_other;
volatile uint32_t	p4touch_irq_n_relatch;
volatile int		p4touch_irq_alloc_rc = 0x7FFFFFFF;	/* まだ呼んでいない */
volatile int		p4touch_irq_line = -1;
volatile uint32_t	p4touch_irq_map;

/*
 *  ISR とタスクの間で受け渡す 1 バイト。
 *    ISR は **立てるだけ**、タスクは **倒すだけ**。
 *  ⇒ 排他は要らない（RISC-V の 1 語ストアは分割されない）。
 *  タスク側は「倒してから読む」順にする。逆順だと、読んでいる最中に来た
 *  アサートを取りこぼす（lost wakeup）。倒してから読めば、最悪 1 回余分に
 *  読むだけで済む。
 */
static volatile uint8_t		s_pending;
/*  一発モード（レベル割込みの storm を構造で塞ぐ。`p4touch_irq.h` 参照）  */
static volatile uint8_t		s_oneshot;
static volatile uint8_t		s_ready;

/*  ------------------------------------------------------------------ */
/*  ピンの割込み設定（**pad は入力のまま。1 度も出力にしない**）          */
/*  ------------------------------------------------------------------ */
static void
p4t_pin_intr_disable(void)
{
	uint32_t	v = sil_rew_mem(P4T_GPIO_PIN_REG(P4TOUCH_INT_GPIO));

	v &= ~P4T_PIN_INT_ENA_M;
	sil_wrw_mem(P4T_GPIO_PIN_REG(P4TOUCH_INT_GPIO), v);
}

/*
 *  種別を変えて許可する。**必ず 3 段でやる**（順序に意味がある）:
 *    (1) 許可を落としたまま種別だけ書く
 *    (2) 状態ビットを掃除する
 *    (3) 許可する
 *
 *  なぜ 3 段か（**実測で決めた。推測ではない**）:
 *  当初は 1 回の書込みで「種別 ＋ 許可」を同時に立てていた。すると
 *  **種別を LOW_LEVEL から NEGEDGE へ戻す書込みが GPIO23 の状態ビットを
 *  1 回立て**、ISR が 1 回余分に入場した（`logs/33-t8-run4.log` で
 *  `W2_isr_at_s3_after_high=2` -> `W2_isr_at_s4_after_low=3` かつ
 *  `W2d_delta_low_level=0` ＝ delta の窓の外＝後始末の中で上がっていた）。
 *  害は無かった（保留が 1 回立つだけで、次の読みが 1 回増える）が、
 *  **説明のつかない割込みを残さない**。
 *  ⇒ 種別の書換えが状態を立てても (2) で掃除してから (3) で許可する。
 *  レベル種別でも取りこぼさない——条件が続いていれば状態は即座に立ち直る。
 *  （その通りであることは W2-c が引き続き 1 を返すことで実演される。）
 *
 *  **機序そのものは未確認**（種別の書換えでエッジ検出器が 1 回発火する、
 *  という現象を実測しただけである）。
 */
static void
p4t_pin_intr_set(int type)
{
	uint32_t	v = sil_rew_mem(P4T_GPIO_PIN_REG(P4TOUCH_INT_GPIO));

	/*  (1) 許可を落としたまま種別だけ書く  */
	v &= ~(P4T_PIN_INT_TYPE_M | P4T_PIN_INT_ENA_M);
	v |= ((uint32_t) type << P4T_PIN_INT_TYPE_S) & P4T_PIN_INT_TYPE_M;
	sil_wrw_mem(P4T_GPIO_PIN_REG(P4TOUCH_INT_GPIO), v);

	/*  (2) 種別の書換えが立てた状態ビットを掃除する  */
	sil_wrw_mem(P4T_GPIO_W1TC_REG, P4T_INT_BIT);

	/*  (3) 許可する  */
	v |= P4T_PIN_INT_ENA0;
	sil_wrw_mem(P4T_GPIO_PIN_REG(P4TOUCH_INT_GPIO), v);
}

/*  既定へ戻す（NEGEDGE・許可・状態クリア）  */
static void
p4t_pin_intr_default(void)
{
	p4t_pin_intr_disable();
	sil_wrw_mem(P4T_GPIO_W1TC_REG, P4T_INT_BIT);
	p4t_pin_intr_set(P4TOUCH_INTR_NEGEDGE);
}

/*  ------------------------------------------------------------------ */
/*  ISR                                                                 */
/*  ------------------------------------------------------------------ */
/*
 *  C-1 のシム（`esp/shim/esp_shim_intr_clic.c`）が CLIC 線の ISR から
 *  スロット表を引いてここへ配送する。`arg` は使わない。
 *
 *  **状態のクリアを落とすと即 storm する**（GPIO はレベル扱いで cfg され、
 *  シムは `TA_EDGE` を付けない）。よって立っていたビットは全部クリアする。
 */
static void
p4touch_irq_isr(void *arg)
{
	uint32_t	st;

	(void) arg;
	p4touch_irq_n_isr++;

	/*
	 *  一発モードなら、まずこのピンの割込みを止める。
	 *  レベル種別で撃つ positive control（`p4touch_irq_pc_level`）が
	 *  無限に入場しないための構造的な歯止めである。
	 */
	if (s_oneshot != 0U) {
		s_oneshot = 0U;
		p4t_pin_intr_disable();
	}

	st = sil_rew_mem(P4T_GPIO_STATUS_REG);
	if ((st & P4T_INT_BIT) != 0U) {
		p4touch_irq_n_hit++;
		s_pending = 1U;
	}
	if ((st & ~P4T_INT_BIT) != 0U) {
		p4touch_irq_n_other++;
	}
	if (st != 0U) {
		sil_wrw_mem(P4T_GPIO_W1TC_REG, st);
	}
}

/*  ------------------------------------------------------------------ */
/*  立ち上げ                                                            */
/*  ------------------------------------------------------------------ */
int
p4touch_irq_init(void)
{
	struct intr_handle_data_t  *h = NULL;
	int							rc, slot;

	if (s_ready != 0U) {
		return 0;
	}

	/*  GPIO23 を入力（内部プルアップ）にする。**駆動しない**  */
	p4touch_int_input();

	/*
	 *  **配線する前に線を黙らせる。** シムは「確保した瞬間に既に鳴っている
	 *  要因が 1 回配送され得る」ことを実測で記録している
	 *  （`esp/shim/esp_shim_intr_clic.c:180-207`）。
	 */
	p4t_pin_intr_disable();
	sil_wrw_mem(P4T_GPIO_W1TC_REG, P4T_INT_BIT);

	rc = (int) esp_intr_alloc(SRC_GPIO_INTR0, 0, p4touch_irq_isr, NULL, &h);
	p4touch_irq_alloc_rc = rc;
	if (rc != ESP_OK) {
		return -1;
	}

	slot = esp_shim_clic_intr_slot_of_source(SRC_GPIO_INTR0);
	p4touch_irq_line = (slot >= 0) ? esp_shim_clic_intr_line_of(slot) : -1;
	p4touch_irq_map = esp_shim_clic_intr_read_map(SRC_GPIO_INTR0);

	/*
	 *  **書いた側の主張ではなく MAP レジスタの読み返しで確かめる**
	 *  （C-1 の I-1b と同じ作法）。食い違ったら成功と呼ばない。
	 */
	if ((p4touch_irq_line <= 0)
			|| (p4touch_irq_map != (uint32_t) p4touch_irq_line)) {
		return -2;
	}

	p4t_pin_intr_default();

	/*
	 *  立ち上げ時点で既に INT がアサートされている（＝読み残しが在る）なら
	 *  保留を立てておく。そうしないと「Low のまま固まってエッジが二度と
	 *  来ない」状態から抜けられない。
	 */
	if (p4touch_int_level() == 0) {
		s_pending = 1U;
	}
	s_ready = 1U;
	return 0;
}

int
p4touch_irq_ready(void)
{
	return (s_ready != 0U) ? 1 : 0;
}

int
p4touch_irq_pending(void)
{
	return (s_pending != 0U) ? 1 : 0;
}

/*  ------------------------------------------------------------------ */
/*  イベント駆動の 1 回                                                  */
/*  ------------------------------------------------------------------ */
int
p4touch_poll_event(p4touch_point_t *tp, int max, uint8_t *adv_out,
				   uint8_t *raw_out, int *raw_len_out)
{
	int	n;

	if (adv_out != NULL) {
		*adv_out = 0U;
	}
	if (raw_len_out != NULL) {
		*raw_len_out = 0;
	}
	if (s_pending == 0U) {
		return 0;						/*  **I2C を 1 バイトも読まない**  */
	}
	s_pending = 0U;						/*  倒してから読む（lost wakeup 対策）  */

	n = p4touch_poll(tp, max, adv_out, raw_out, raw_len_out);

	/*
	 *  読み切っても INT がまだ Low なら、エッジはもう来ない。
	 *  ⇒ **保留を立て直す**（I2C を余分に使わない塞ぎ方）。
	 */
	if (p4touch_int_level() == 0) {
		s_pending = 1U;
		p4touch_irq_n_relatch++;
	}
	return n;
}

/*  ------------------------------------------------------------------ */
/*  判別力の実演                                                        */
/*  ------------------------------------------------------------------ */
void
p4touch_irq_pc_inject(void)
{
	sil_wrw_mem(P4T_GPIO_W1TS_REG, P4T_INT_BIT);
	esp_rom_delay_us(200U);				/*  ISR が入場するのを待つ  */
}

uint32_t
p4touch_irq_pc_level(int type, uint32_t us)
{
	uint32_t	before, after;

	before = p4touch_irq_n_isr;

	p4t_pin_intr_disable();
	sil_wrw_mem(P4T_GPIO_W1TC_REG, P4T_INT_BIT);
	s_oneshot = 1U;
	p4t_pin_intr_set(type);

	esp_rom_delay_us(us);

	p4t_pin_intr_disable();
	s_oneshot = 0U;
	after = p4touch_irq_n_isr;

	p4t_pin_intr_default();
	return after - before;
}

uint32_t
p4touch_irq_nc_masked_inject(void)
{
	uint32_t	before, after;

	before = p4touch_irq_n_isr;

	p4t_pin_intr_disable();				/*  **許可しないまま**状態だけ立てる  */
	sil_wrw_mem(P4T_GPIO_W1TS_REG, P4T_INT_BIT);
	esp_rom_delay_us(1000U);
	after = p4touch_irq_n_isr;

	p4t_pin_intr_default();
	return after - before;
}

#endif /* P4TOUCH_TAB5 && P4TOUCH_IRQ */
