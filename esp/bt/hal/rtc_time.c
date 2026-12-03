/*
 * SPDX-FileCopyrightText: 2015-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdint.h>
#include "esp_rom_sys.h"
#include "soc/rtc.h"
#include "soc/rtc_cntl_reg.h"
#include "hal/clk_tree_ll.h"
#include "soc/timer_group_reg.h"
#include "esp_private/periph_ctrl.h"
/*  $ESPIDF(v5.5.4) 供給ヘッダには hal/timg_ll.h・hal/rtc_timer_ll.h が存在せず
 *  (esp-hal-3rdparty=より新しいIDFスナップショットでの分割/リネーム)、
 *  timg_ll_enable_bus_clock()/timg_ll_reset_register()/rtc_timer_ll_get_cycle_count()
 *  も同様に無い。TOPPERS_ESPIDF_WIFI_BLOB供給時はv5.5.4の対応API
 *  (periph_module_enable/reset, hal/rtc_cntl_ll.h の rtc_cntl_ll_get_rtc_time)へ
 *  委譲する（実装は下方のenable_timer_group0_for_calibration/rtc_time_getで使用、
 *  校正アルゴリズム自体は無改変）。 */
#if defined(TOPPERS_ESPIDF_WIFI_BLOB)
#include "hal/rtc_cntl_ll.h"
/*  soc_clk_freq_calculation_src_t/CLK_CAL_* は $ESPIDF(v5.5.4) の soc/rtc.h に無く、
 *  代わりに rtc_cal_sel_t/RTC_CAL_*(soc/esp32s3/include/soc/rtc.h)を使う
 *  (esp-hal-3rdparty=より新しいIDFでの改名。soc/rtc.hのrtc_clk_cal()プロトタイプ
 *  自体がrtc_cal_sel_tを要求するため、単純typedefでなくマクロ置換で型を一致させる)。
 *  値の対応(同じRTCクロックソースを指す): RTC_SLOW(現在選択中のSLOW_CLK)→RTC_MUX(0)、
 *  RC_SLOW(内蔵RC発振器)→INTERNAL_OSC(3、ESP32-S3の~136-150kHz内蔵RC。IDF版により
 *  呼称が異なるだけで同一クロックドメイン)、32K_XTAL→32K_XTAL(2、値も一致)。
 *  CLK_CAL_RC_FAST_D256は本ファイル(rtc_time.c/rtc_init.c)では未使用のため対応不要。 */
#define soc_clk_freq_calculation_src_t rtc_cal_sel_t
#define CLK_CAL_RTC_SLOW RTC_CAL_RTC_MUX
#define CLK_CAL_RC_SLOW RTC_CAL_INTERNAL_OSC
#define CLK_CAL_32K_XTAL RTC_CAL_32K_XTAL
#define CLK_CAL_RC_FAST_D256 RTC_CAL_8MD256
/*  $ESPIDF(v5.5.4)のsoc/rtc.hはrtc_clk_cal_internal()を非static(公開API)として
 *  前方宣言する(esp-hal-3rdpartyでは未公開static版に戻された＝版差)。ヘッダの
 *  前方宣言と定義側のリンケージ不一致(static違い)を避けるため、この関数の定義
 *  にのみ空マクロSTATIC_UNLESS_ESPIDF_BLOBを使う(下記rtc_clk_cal_internal定義箇所)。 */
#define STATIC_UNLESS_ESPIDF_BLOB
#else
#include "hal/timg_ll.h"
#include "hal/rtc_timer_ll.h"
#define STATIC_UNLESS_ESPIDF_BLOB static
#endif

/* Calculation of RTC_SLOW_CLK is performed using a special feature of TIMG0.
 * This feature counts the number of XTAL clock cycles within a given number of
 * RTC_SLOW_CLK cycles.
 *
 * Slow clock frequency calculation feature has two modes of operation: one-off and cycling.
 * In cycling mode (which is enabled by default on SoC reset), counting of XTAL
 * cycles within RTC_SLOW_CLK cycle is done continuously. Cycling mode is enabled
 * using TIMG_RTC_CALI_START_CYCLING bit. In one-off mode counting is performed
 * once, and TIMG_RTC_CALI_RDY bit is set when counting is done. One-off mode is
 * enabled using TIMG_RTC_CALI_START bit.
 */

/**
 * @brief Clock frequency calculation function used by rtc_clk_cal and rtc_clk_cal_ratio
 * @param cal_clk_sel which clock to calculate frequency
 * @param slowclk_cycles number of slow clock cycles to count
 * @return number of XTAL clock cycles within the given number of slow clock cycles
 */
STATIC_UNLESS_ESPIDF_BLOB uint32_t rtc_clk_cal_internal(soc_clk_freq_calculation_src_t cal_clk_sel, uint32_t slowclk_cycles)
{
    if (cal_clk_sel == CLK_CAL_RTC_SLOW) {
        soc_rtc_slow_clk_src_t slow_clk_src = rtc_clk_slow_src_get();
        if (slow_clk_src == SOC_RTC_SLOW_CLK_SRC_RC_SLOW) {
            cal_clk_sel = CLK_CAL_RC_SLOW;
        } else if (slow_clk_src == SOC_RTC_SLOW_CLK_SRC_XTAL32K) {
            cal_clk_sel = CLK_CAL_32K_XTAL;
        } else if (slow_clk_src == SOC_RTC_SLOW_CLK_SRC_RC_FAST_D256) {
            cal_clk_sel = CLK_CAL_RC_FAST_D256;
        }
    }

    /* Enable requested clock (150k clock is always on) */
    bool dig_32k_xtal_enabled = clk_ll_xtal32k_digi_is_enabled();
    if (cal_clk_sel == CLK_CAL_32K_XTAL && !dig_32k_xtal_enabled) {
        clk_ll_xtal32k_digi_enable();
    }

    bool rc_fast_enabled = clk_ll_rc_fast_is_enabled();
    bool rc_fast_d256_enabled = clk_ll_rc_fast_d256_is_enabled();
    if (cal_clk_sel == CLK_CAL_RC_FAST_D256) {
        rtc_clk_8m_enable(true, true);
        clk_ll_rc_fast_d256_digi_enable();
    }
    /* There may be another calibration process already running during we call this function,
     * so we should wait the last process is done.
     */
    if (GET_PERI_REG_MASK(TIMG_RTCCALICFG_REG(0), TIMG_RTC_CALI_START_CYCLING)) {
        /**
         * Set a small timeout threshold to accelerate the generation of timeout.
         * The internal circuit will be reset when the timeout occurs and will not affect the next calibration.
         */
        REG_SET_FIELD(TIMG_RTCCALICFG2_REG(0), TIMG_RTC_CALI_TIMEOUT_THRES, 1);
        while (!GET_PERI_REG_MASK(TIMG_RTCCALICFG_REG(0), TIMG_RTC_CALI_RDY)
                && !GET_PERI_REG_MASK(TIMG_RTCCALICFG2_REG(0), TIMG_RTC_CALI_TIMEOUT));
    }

    /* Prepare calibration */
    clk_ll_freq_calulation_set_target(cal_clk_sel);
    CLEAR_PERI_REG_MASK(TIMG_RTCCALICFG_REG(0), TIMG_RTC_CALI_START_CYCLING);
    REG_SET_FIELD(TIMG_RTCCALICFG_REG(0), TIMG_RTC_CALI_MAX, slowclk_cycles);
    /* Figure out how long to wait for calibration to finish */

    /* Set timeout reg and expect time delay*/
    uint32_t expected_freq;
    if (cal_clk_sel == CLK_CAL_32K_XTAL) {
        REG_SET_FIELD(TIMG_RTCCALICFG2_REG(0), TIMG_RTC_CALI_TIMEOUT_THRES, RTC_SLOW_CLK_X32K_CAL_TIMEOUT_THRES(slowclk_cycles));
        expected_freq = SOC_CLK_XTAL32K_FREQ_APPROX;
    } else if (cal_clk_sel == CLK_CAL_RC_FAST_D256) {
        REG_SET_FIELD(TIMG_RTCCALICFG2_REG(0), TIMG_RTC_CALI_TIMEOUT_THRES, RTC_SLOW_CLK_8MD256_CAL_TIMEOUT_THRES(slowclk_cycles));
        expected_freq = SOC_CLK_RC_FAST_D256_FREQ_APPROX;
    } else {
        REG_SET_FIELD(TIMG_RTCCALICFG2_REG(0), TIMG_RTC_CALI_TIMEOUT_THRES, RTC_SLOW_CLK_150K_CAL_TIMEOUT_THRES(slowclk_cycles));
        expected_freq = SOC_CLK_RC_SLOW_FREQ_APPROX;
    }
    uint32_t us_time_estimate = (uint32_t)(((uint64_t) slowclk_cycles) * MHZ / expected_freq);
    /* Start calibration */
    CLEAR_PERI_REG_MASK(TIMG_RTCCALICFG_REG(0), TIMG_RTC_CALI_START);
    SET_PERI_REG_MASK(TIMG_RTCCALICFG_REG(0), TIMG_RTC_CALI_START);

    /* Wait for calibration to finish up to another us_time_estimate */
    esp_rom_delay_us(us_time_estimate);
    uint32_t cal_val;
    while (true) {
        if (GET_PERI_REG_MASK(TIMG_RTCCALICFG_REG(0), TIMG_RTC_CALI_RDY)) {
            cal_val = REG_GET_FIELD(TIMG_RTCCALICFG1_REG(0), TIMG_RTC_CALI_VALUE);
            break;
        }
        if (GET_PERI_REG_MASK(TIMG_RTCCALICFG2_REG(0), TIMG_RTC_CALI_TIMEOUT)) {
            cal_val = 0;
            break;
        }
    }
    CLEAR_PERI_REG_MASK(TIMG_RTCCALICFG_REG(0), TIMG_RTC_CALI_START);

    /* if dig_32k_xtal was originally off and enabled due to calibration, then set back to off state */
    if (cal_clk_sel == CLK_CAL_32K_XTAL && !dig_32k_xtal_enabled) {
        clk_ll_xtal32k_digi_disable();
    }

    if (cal_clk_sel == CLK_CAL_RC_FAST_D256) {
        clk_ll_rc_fast_d256_digi_disable();
        rtc_clk_8m_enable(rc_fast_enabled, rc_fast_d256_enabled);
    }

    return cal_val;
}

uint32_t rtc_clk_cal_ratio(soc_clk_freq_calculation_src_t cal_clk_sel, uint32_t slowclk_cycles)
{
    assert(slowclk_cycles);
    uint64_t xtal_cycles = rtc_clk_cal_internal(cal_clk_sel, slowclk_cycles);
    uint64_t ratio_64 = ((xtal_cycles << RTC_CLK_CAL_FRACT)) / slowclk_cycles;
    uint32_t ratio = (uint32_t)(ratio_64 & UINT32_MAX);
    return ratio;
}

static inline bool rtc_clk_cal_32k_valid(uint32_t xtal_freq, uint32_t slowclk_cycles, uint64_t actual_xtal_cycles)
{
    uint64_t expected_xtal_cycles = (xtal_freq * 1000000ULL * slowclk_cycles) >> 15; // xtal_freq(hz) * slowclk_cycles / 32768
    uint64_t delta = expected_xtal_cycles / 2000;                                    // 5/10000
    return (actual_xtal_cycles >= (expected_xtal_cycles - delta)) && (actual_xtal_cycles <= (expected_xtal_cycles + delta));
}

uint32_t rtc_clk_cal(soc_clk_freq_calculation_src_t cal_clk_sel, uint32_t slowclk_cycles)
{
    assert(slowclk_cycles);
    soc_xtal_freq_t xtal_freq = rtc_clk_xtal_freq_get();
    uint64_t xtal_cycles = rtc_clk_cal_internal(cal_clk_sel, slowclk_cycles);

    if ((cal_clk_sel == CLK_CAL_32K_XTAL) && !rtc_clk_cal_32k_valid((uint32_t)xtal_freq, slowclk_cycles, xtal_cycles)) {
        return 0;
    }

    uint64_t divider = ((uint64_t)xtal_freq) * slowclk_cycles;
    uint64_t period_64 = ((xtal_cycles << RTC_CLK_CAL_FRACT) + divider / 2 - 1) / divider;
    uint32_t period = (uint32_t)(period_64 & UINT32_MAX);
    return period;
}

uint64_t rtc_time_us_to_slowclk(uint64_t time_in_us, uint32_t period)
{
    assert(period);
    if (time_in_us > (UINT64_MAX >> RTC_CLK_CAL_FRACT)) {
        return ((time_in_us / period) << RTC_CLK_CAL_FRACT) + ((time_in_us % period) << RTC_CLK_CAL_FRACT) / period;
    }
    return (time_in_us << RTC_CLK_CAL_FRACT) / period;
}

uint64_t rtc_time_slowclk_to_us(uint64_t rtc_cycles, uint32_t period)
{
    return (rtc_cycles * period) >> RTC_CLK_CAL_FRACT;
}

uint64_t rtc_time_get(void)
{
#if defined(TOPPERS_ESPIDF_WIFI_BLOB)
    return rtc_cntl_ll_get_rtc_time();
#else
    return rtc_timer_ll_get_cycle_count(0);
#endif
}

void rtc_clk_wait_for_slow_cycle(void) //This function may not by useful any more
{
    SET_PERI_REG_MASK(RTC_CNTL_SLOW_CLK_CONF_REG, RTC_CNTL_SLOW_CLK_NEXT_EDGE);
    while (GET_PERI_REG_MASK(RTC_CNTL_SLOW_CLK_CONF_REG, RTC_CNTL_SLOW_CLK_NEXT_EDGE)) {
        esp_rom_delay_us(1);
    }
}

uint32_t rtc_clk_freq_cal(uint32_t cal_val)
{
    if (cal_val == 0) {
        return 0;   // cal_val will be denominator, return 0 as the symbol of failure.
    }
    return 1000000ULL * (1 << RTC_CLK_CAL_FRACT) / cal_val;
}

uint32_t rtc_clk_freq_to_period(uint32_t) __attribute__((alias("rtc_clk_freq_cal")));

/// @brief if the calibration is used, we need to enable the timer group0 first
__attribute__((constructor))
static void enable_timer_group0_for_calibration(void)
{
#if defined(TOPPERS_ESPIDF_WIFI_BLOB)
    /*  $ESPIDF(v5.5.4) には timg_ll_enable_bus_clock/timg_ll_reset_register が無い
     *  (esp-hal-3rdparty=より新しいIDFでの分割API)。v5.5.4のperiph_module_enable/
     *  resetは内部で参照カウント管理するため、PERIPH_RCC_ACQUIRE_ATOMICでの
     *  手動ref_count判定は不要（同等の効果）。 */
    periph_module_enable(PERIPH_TIMG0_MODULE);
    periph_module_reset(PERIPH_TIMG0_MODULE);
#else
#ifndef BOOTLOADER_BUILD
    PERIPH_RCC_ACQUIRE_ATOMIC(PERIPH_TIMG0_MODULE, ref_count) {
        if (ref_count == 0) {
            timg_ll_enable_bus_clock(0, true);
            timg_ll_reset_register(0);
        }
    }
#else
    _timg_ll_enable_bus_clock(0, true);
    _timg_ll_reset_register(0);
#endif
#endif
}
