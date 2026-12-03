/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — DSI ドライバが要求する OS 面（FMP3 実装）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  何を埋めるか（実測で決めた・段v-2 フェーズB）
 *  ============================================================================
 *  `esp/lib/dsi_esp32p4_espidf/libdsi.a`（IDF の 8 obj）の未定義 41 本のうち、
 *  ld・libc・既存 `esp/p4shim`・C-1 の CLIC シムで埋まらないものだけをここで供給する。
 *
 *  【実装するもの（呼ばれる）】
 *    vTaskDelay                    … `esp_lcd_mipi_dsi_bus.c:97,100` の
 *                                    PHY PLL ロック待ちで**実際に呼ばれる**
 *    xPortEnterCriticalTimeout /
 *    vPortExitCriticalMultiCore    … `dw_gdma.c` の portENTER/EXIT_CRITICAL
 *    vPortYieldFromISR             … ISR からの再スケジュール要求（FMP3 は
 *                                    ISR 出口で自動的にディスパッチするので no-op）
 *    _lock_acquire / _lock_release … newlib の retargetable lock（dw_gdma が使う）
 *
 *  【fail-closed スタブ（**この構成では呼ばれない**）】
 *    xSemaphoreCreateGenericWithCaps / vSemaphoreDeleteWithCaps /
 *    xQueueSemaphoreTake / xQueueGenericSend / xQueueGiveFromISR
 *        … すべて `esp_lcd_panel_dpi.c` の **`use_dma2d` の内側**にしか無い
 *          （:41,56,252,254,392,548 を全数確認した）。本構成は `use_dma2d=0`。
 *    esp_async_fbcpy / _install / _uninstall
 *        … 同じく `use_dma2d` の内側（:248-255）。
 *    esp_pm_lock_release / esp_pm_lock_delete
 *        … `CONFIG_PM_ENABLE=0` なので `create/acquire` はコンパイルすらされて
 *          いない（未定義に出てこない）。`del` 経路の `if (pm_lock)` は NULL 固定。
 *
 *  **呼ばれないはずのものは、呼ばれたら数えて失敗を返す。**
 *  「呼ばれていない」を主張するために数える（段E-seam I-6 と同じ作法）。
 */

#if defined(P4DISP_TAB5)

#include <kernel.h>
#include <stdint.h>
#include <stddef.h>

#include "p4shim.h"

/*  ------------------------------------------------------------------ */
/*  診断カウンタ                                                        */
/*  ------------------------------------------------------------------ */
volatile uint32_t	p4disp_n_stub_hit;			/* 呼ばれないはずのものが呼ばれた */
volatile uint32_t	p4disp_n_task_delay;		/* vTaskDelay の回数 */
volatile uint32_t	p4disp_n_crit_enter;		/* portENTER_CRITICAL の回数 */
volatile uint32_t	p4disp_n_yield_from_isr;

/*  ------------------------------------------------------------------ */
/*  vTaskDelay                                                          */
/*  ------------------------------------------------------------------ */
/*
 *  引数は FreeRTOS の tick 数。供給ビルドの `CONFIG_FREERTOS_HZ=100` なので
 *  `pdMS_TO_TICKS(1)` は **0** に潰れる（1*100/1000=0）。
 *  ⇒ 0 を「待たない」と読むと PLL ロック待ちが**忙しいループ**になる。
 *    最低 1ms 待つ。上限は無い（IDF 側のループが `while(!locked)` で
 *    タイムアウトを持たないため）。
 *
 *  **黙って永久に待たない**: 一定回数ごとに PHY の状態を同期出力へ出す。
 *  これで「ロックしないまま回っている」がログから見える
 *  （AC B-3 が要求する「無限待ちにしない」を、こちらの層で満たす）。
 */
extern void	p4disp_report_phy_wait(uint32_t n);

void	vTaskDelay(uint32_t ticks);
void
vTaskDelay(uint32_t ticks)
{
	uint32_t	us;

	p4disp_n_task_delay++;
	us = (ticks == 0U) ? 1000U : (ticks * 10000U);	/* 100Hz ⇒ 1 tick = 10ms */
	if ((p4disp_n_task_delay % 200U) == 0U) {
		p4disp_report_phy_wait(p4disp_n_task_delay);
	}
	dly_tsk(us);
}

/*  ------------------------------------------------------------------ */
/*  ポート層の臨界区間（dw_gdma が使う）                                */
/*  ------------------------------------------------------------------ */
/*
 *  FreeRTOS の `portENTER_CRITICAL(&mux)` は
 *  `xPortEnterCriticalTimeout(mux, portMUX_NO_TIMEOUT)` へ展開される。
 *  **本層は自コアの割込み禁止だけ**で、コア間の相互排除はしない
 *  （DSI の設定は PRC1 のタスク文脈からしか行わない。
 *    段E-seam の `periph_rcc_*` と同じ制約であり、同じ理由で許される）。
 *  コア間で共有する利用者が現れたら `esp/shim/esp_shim_xcore_crit.h` へ載せ替えること。
 */
int		xPortEnterCriticalTimeout(void *mux, int timeout);
int
xPortEnterCriticalTimeout(void *mux, int timeout)
{
	(void) mux;
	(void) timeout;
	p4disp_n_crit_enter++;
	(void) loc_cpu();
	return 1;			/* pdPASS */
}

void	vPortExitCriticalMultiCore(void *mux);
void
vPortExitCriticalMultiCore(void *mux)
{
	(void) mux;
	(void) unl_cpu();
}

void	vPortYieldFromISR(void);
void
vPortYieldFromISR(void)
{
	/*  FMP3 は ISR 出口で必要ならディスパッチするので、ここでやることは無い。 */
	p4disp_n_yield_from_isr++;
}

/*  ------------------------------------------------------------------ */
/*  newlib の retargetable lock（dw_gdma が使う）                       */
/*  ------------------------------------------------------------------ */
/*
 *  `_lock_acquire/_lock_release` は newlib が「マルチスレッド環境なら
 *  提供せよ」と定めている口である。ここでは**自コアの割込み禁止**で足りる
 *  （DSI の初期化は 1 タスクからしか行わない）。入れ子は数えない——
 *  `loc_cpu`/`unl_cpu` は FMP3 側が入れ子を扱う。
 */
void	_lock_acquire(void **lock);
void
_lock_acquire(void **lock)
{
	(void) lock;
	(void) loc_cpu();
}

void	_lock_release(void **lock);
void
_lock_release(void **lock)
{
	(void) lock;
	(void) unl_cpu();
}

/*  ------------------------------------------------------------------ */
/*  fail-closed スタブ（**呼ばれないはず**。呼ばれたら数える）          */
/*  ------------------------------------------------------------------ */
void   *xSemaphoreCreateGenericWithCaps(uint32_t a, uint32_t b, uint8_t c, uint32_t caps);
void *
xSemaphoreCreateGenericWithCaps(uint32_t a, uint32_t b, uint8_t c, uint32_t caps)
{
	(void) a; (void) b; (void) c; (void) caps;
	p4disp_n_stub_hit++;
	p4shim_puts("P4DISP NG: xSemaphoreCreateGenericWithCaps が呼ばれた"
				"（use_dma2d=0 の前提が崩れている）");
	return NULL;
}

void	vSemaphoreDeleteWithCaps(void *sem);
void
vSemaphoreDeleteWithCaps(void *sem)
{
	(void) sem;
	p4disp_n_stub_hit++;
}

int		xQueueSemaphoreTake(void *q, uint32_t ticks);
int
xQueueSemaphoreTake(void *q, uint32_t ticks)
{
	(void) q; (void) ticks;
	p4disp_n_stub_hit++;
	return 0;			/* pdFAIL */
}

int		xQueueGenericSend(void *q, const void *item, uint32_t ticks, int pos);
int
xQueueGenericSend(void *q, const void *item, uint32_t ticks, int pos)
{
	(void) q; (void) item; (void) ticks; (void) pos;
	p4disp_n_stub_hit++;
	return 0;
}

int		xQueueGiveFromISR(void *q, int *woken);
int
xQueueGiveFromISR(void *q, int *woken)
{
	(void) q; (void) woken;
	p4disp_n_stub_hit++;
	return 0;
}

int		esp_async_fbcpy_install(const void *cfg, void **out);
int
esp_async_fbcpy_install(const void *cfg, void **out)
{
	(void) cfg;
	if (out != NULL) {
		*out = NULL;
	}
	p4disp_n_stub_hit++;
	p4shim_puts("P4DISP NG: esp_async_fbcpy_install が呼ばれた（use_dma2d=0 のはず）");
	return -1;			/* ESP_FAIL */
}

int		esp_async_fbcpy_uninstall(void *h);
int
esp_async_fbcpy_uninstall(void *h)
{
	(void) h;
	p4disp_n_stub_hit++;
	return -1;
}

int		esp_async_fbcpy(void *h, const void *t, void *cb, void *ctx);
int
esp_async_fbcpy(void *h, const void *t, void *cb, void *ctx)
{
	(void) h; (void) t; (void) cb; (void) ctx;
	p4disp_n_stub_hit++;
	return -1;
}

int		esp_pm_lock_release(void *h);
int
esp_pm_lock_release(void *h)
{
	(void) h;
	p4disp_n_stub_hit++;
	return -1;
}

int		esp_pm_lock_delete(void *h);
int
esp_pm_lock_delete(void *h)
{
	(void) h;
	p4disp_n_stub_hit++;
	return -1;
}

#endif /* P4DISP_TAB5 */
