/*
 *  Arduino T3 — attachInterrupt / detachInterrupt
 *
 *  設計（正本: 非公開作業記録/20260813-arduino-t3/AC.md、
 *        LX6 対応は 非公開作業記録/20260814-arduino-t3-lx6/AC.md）:
 *    - CPU 線は **チップで違う**。どちらも EXTERN_LEVEL・レベル1 で、
 *      「相手のチップがコンソールに使っている方」が空いている:
 *        S3  … INT18（17 は USJ コンソール、19-21 は L2 配送未整備、22 は EDGE 型）
 *        LX6 … INT17（18 は UART0 コンソール＝USART_INTNO。
 *                     9/12 も空きだが blob の動的選択範囲 1〜15 の内側なので避ける
 *                     ——esp/shim/esp_shim_cfg.h:425-429 の設計原則）
 *    - ISR 登録は acre_isr（動的 ISR）。BL-H-6 で既定化した基盤の最初の実利用。
 *      共有ディスパッチ ISR 1 本＋ピン別コールバック表。
 *    - cfg 側の CFG_INT/ENA_DYNISR/AID_ISR は M5_ARDUINO_T3 ガード内
 *      （S3-eval = m5_cores3_eval.cfg、m5+wifi 合成 = m5_wifi_smoke.cfg）。
 *
 *  制約（利用者向け）:
 *    - **attachInterrupt はタスク文脈からのみ**（acre_isr がサービスコールのため）。
 *    - 本 TU は S3 と LX6（無印ESP32）のみ。CMake が chip で弾く。
 *    - モード定数は IDF の gpio_int_type_t と同値（Arduino.h 参照）＝写像は恒等。
 *
 *  ディスパッチの形（レベル線なので単純）:
 *    status 読み -> クリア -> 配送 -> 空になるまでループ。
 *    クリア漏れがあってもレベル線は即再入するので取りこぼしにならない
 *    （EDGE 線なら clr_int との順序設計が要った——それを避けるための線 18 である）。
 */
#include <stdint.h>
#include <kernel.h>
#include <driver/gpio.h>
#include <hal/gpio_ll.h>
#include <soc/interrupts.h>		/* ETS_GPIO_INTR_SOURCE（S3 は 16。LX6 は列挙で決まる） */
#include "rom/ets_sys.h"		/* intr_matrix_set（esp_shim_intr.c と同じ供給元） */
#include "target_serial.h"		/* USART_INTNO（コンソール線との衝突検査） */
#include "chip_ipi.h"			/* XT_IPI_INTNUM */
#include "target_timer.h"		/* XT_TIMER_INTNUM */
#include "esp_shim_intr_lines.h"	/* ESP_SHIM_INTR_NSLOT / _LINE0..3 */

#include "Arduino.h"

extern void m5_log_now(const char *msg);
extern void m5_log_now_u32(const char *msg, unsigned int v);

#define ARD_GPIO_HW		GPIO_LL_GET_HW(0)
/*
 *  CPU 割込み線（チップ単位）。値の根拠はファイル冒頭のコメントと
 *  非公開作業記録/20260814-arduino-t3-lx6/AC.md §1 の選定表。
 */
#if defined(CONFIG_IDF_TARGET_ESP32)
#define ARD_GPIO_INTNO	17U		/* LX6: 18 は UART0 コンソール */
#else
#define ARD_GPIO_INTNO	18U		/* S3 : 17 は USJ コンソール   */
#endif
#define ARD_CORE_ID		0U		/* PRC1/CORE0 固定（esp_shim_intr.c と同じ前提） */

/*
 *  ------------------------------------------------------------------
 *  ビルド時の機械照合（esp_shim_intr_lines.h と同じ作法）
 *  ------------------------------------------------------------------
 *  cfg 側の CFG_INT/ENA_DYNISR とこの値がずれたら acre_isr が E_OBJ を返し、
 *  attachInterrupt が上の m5_log_now_u32 で**大声で**報告する（沈黙しない）。
 *  一方、**他の使用者との衝突は実行時には静かに壊れる**（tick が奪われる／
 *  コンソールが止まる）ので、ここで先に落とす。
 *
 *  (0) 参照する定義が見えていること。見えていないと `#if X == Y` が
 *      0==0＝真 や 0==17＝偽 に化けて検査が素通りする。
 */
#if !defined(XT_TIMER_INTNUM)
#error "XT_TIMER_INTNUM が見えていない（target_timer.h）。線の衝突検査が素通りする"
#endif
#if !defined(XT_IPI_INTNUM)
#error "XT_IPI_INTNUM が見えていない（chip_ipi.h）。線の衝突検査が素通りする"
#endif
#if !defined(USART_INTNO)
#error "USART_INTNO が見えていない（target_serial.h）。線の衝突検査が素通りする"
#endif
#if !defined(ESP_SHIM_INTR_NSLOT)
#error "ESP_SHIM_INTR_NSLOT が見えていない（esp_shim_intr_lines.h）。検査が素通りする"
#endif
#if (ARD_GPIO_INTNO == XT_TIMER_INTNUM)
#error "arduino_interrupt: CPU割込み線が tick(XT_TIMER_INTNUM) と衝突している"
#endif
#if (ARD_GPIO_INTNO == XT_IPI_INTNUM)
#error "arduino_interrupt: CPU割込み線が IPI(XT_IPI_INTNUM) と衝突している"
#endif
#if (ARD_GPIO_INTNO == USART_INTNO)
#error "arduino_interrupt: CPU割込み線がコンソール(USART_INTNO) と衝突している"
#endif
#if (ARD_GPIO_INTNO == ESP_SHIM_INTR_LINE0)
#error "arduino_interrupt: CPU割込み線が esp_shim_intr スロット0 と衝突している"
#endif
#if (ESP_SHIM_INTR_NSLOT >= 2) && (ARD_GPIO_INTNO == ESP_SHIM_INTR_LINE1)
#error "arduino_interrupt: CPU割込み線が esp_shim_intr スロット1 と衝突している"
#endif
#if (ESP_SHIM_INTR_NSLOT >= 3) && (ARD_GPIO_INTNO == ESP_SHIM_INTR_LINE2)
#error "arduino_interrupt: CPU割込み線が esp_shim_intr スロット2 と衝突している"
#endif
#if (ESP_SHIM_INTR_NSLOT >= 4) && (ARD_GPIO_INTNO == ESP_SHIM_INTR_LINE3)
#error "arduino_interrupt: CPU割込み線が esp_shim_intr スロット3 と衝突している"
#endif

static void	(*ard_isr_tbl[GPIO_NUM_MAX])(void);
static ID	ard_isrid;			/* 0 = 未登録 */

/*  診断カウンタ（沈黙させない。probe と検死の両方が読む）  */
volatile uint32_t	ard_intr_n_dispatch;	/* ディスパッチ ISR の起動回数 */
volatile uint32_t	ard_intr_n_call;		/* ユーザハンドラ呼出し回数   */
volatile uint32_t	ard_intr_n_orphan;		/* ハンドラ未登録ピンの発火   */

static void
ard_gpio_dispatch(EXINF exinf)
{
	uint32_t	status;
	uint32_t	status_hi;

	(void) exinf;
	ard_intr_n_dispatch++;
	for (;;) {
		gpio_ll_get_intr_status(ARD_GPIO_HW, ARD_CORE_ID, &status);
		gpio_ll_get_intr_status_high(ARD_GPIO_HW, ARD_CORE_ID, &status_hi);
		if (status == 0U && status_hi == 0U) {
			break;
		}
		/*  先にクリアしてから配送する。配送中の新イベントは status を再度立て、
		 *  ループの次周（またはレベル線の再入）で拾われる。  */
		gpio_ll_clear_intr_status(ARD_GPIO_HW, status);
		gpio_ll_clear_intr_status_high(ARD_GPIO_HW, status_hi);
		while (status != 0U) {
			uint32_t	pin = (uint32_t) __builtin_ctz(status);

			status &= status - 1U;
			if (ard_isr_tbl[pin] != NULL) {
				ard_intr_n_call++;
				(*ard_isr_tbl[pin])();
			}
			else {
				ard_intr_n_orphan++;
			}
		}
		while (status_hi != 0U) {
			uint32_t	pin = 32U + (uint32_t) __builtin_ctz(status_hi);

			status_hi &= status_hi - 1U;
			if (pin < (uint32_t) GPIO_NUM_MAX && ard_isr_tbl[pin] != NULL) {
				ard_intr_n_call++;
				(*ard_isr_tbl[pin])();
			}
			else {
				ard_intr_n_orphan++;
			}
		}
	}
}

void
attachInterrupt(uint8_t pin, void (*fn)(void), int mode)
{
	if (pin >= (uint8_t) GPIO_NUM_MAX || fn == NULL) {
		return;
	}
	if (mode < RISING || mode > ONHIGH) {
		return;
	}
	if (ard_isrid == 0) {
		T_CISR	cisr;
		ER_ID	erid;

		cisr.isratr = TA_NULL;
		cisr.exinf  = (EXINF) 0;
		cisr.intno  = (INTNO) ARD_GPIO_INTNO;
		cisr.isr    = ard_gpio_dispatch;
		cisr.isrpri = 1;
		erid = acre_isr(&cisr);
		if (erid < 0) {
			/*  沈黙させない。ここで失敗すると attach しても永久に届かない。
			 *  よくある原因: cfg の M5_ARDUINO_T3 ブロック欠落（E_OBJ）や
			 *  AID_ISR 不足（E_NOID）。  */
			m5_log_now_u32("[ARD] attachInterrupt: acre_isr FAIL ercd=",
						   (unsigned int)(-erid));
			return;
		}
		ard_isrid = (ID) erid;
		/*  GPIO ソースを線 18 へ配線（PRO=CORE0 の GPIO 割込み）。  */
		intr_matrix_set(0, ETS_GPIO_INTR_SOURCE, (uint32_t) ARD_GPIO_INTNO);
		m5_log_now_u32("[ARD] attachInterrupt: dispatch isr erid=",
					   (unsigned int) erid);
	}
	ard_isr_tbl[pin] = fn;
	gpio_ll_set_intr_type(ARD_GPIO_HW, (uint32_t) pin, (gpio_int_type_t) mode);
	if (pin < 32U) {
		gpio_ll_clear_intr_status(ARD_GPIO_HW, 1UL << pin);
	}
	else {
		gpio_ll_clear_intr_status_high(ARD_GPIO_HW, 1UL << (pin - 32U));
	}
	gpio_ll_intr_enable_on_core(ARD_GPIO_HW, ARD_CORE_ID, (uint32_t) pin);
}

void
detachInterrupt(uint8_t pin)
{
	if (pin >= (uint8_t) GPIO_NUM_MAX) {
		return;
	}
	gpio_ll_intr_disable(ARD_GPIO_HW, (uint32_t) pin);
	gpio_ll_set_intr_type(ARD_GPIO_HW, (uint32_t) pin, GPIO_INTR_DISABLE);
	ard_isr_tbl[pin] = NULL;
}
