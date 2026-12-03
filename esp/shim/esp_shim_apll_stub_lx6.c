/*
 *  LX6(無印ESP32) の I2S ドライバが参照する APLL 三点セットの
 *  **fail-closed スタブ**（BL-B-2・2026-08-13）
 *
 *  【なぜ要るか】ESP-IDF の `i2s_std.c` / `i2s_pdm.c` は
 *  `SOC_I2S_SUPPORTS_APLL`（LX6 では 1）のとき APLL を確保する経路を持つ。
 *  その先は `clk_ctrl_os.c` → `rtc_clk_apll_{enable,coeff_calc,coeff_set}`
 *  （`esp_hw_support/port/esp32/rtc_clk.c`）である。
 *  ⇒ **リンクには実体が要る**。S3 は APLL 非対応なのでこの依存は出ない。
 *
 *  【なぜ rtc_clk.c を持ってこないか】同ファイルは
 *  `rtc_clk_cpu_freq_set_config()` など **CPU クロック切替そのもの**を含み、
 *  本リポジトリは同名の実装を `esp/bt/hal/rtc_clk.c`（libbt_hal.a）に
 *  既に持っている。libi2s.a と libbt_hal.a が同時にリンクされる構成が
 *  将来できた瞬間に**多重定義**になる。「今は当たらない」を根拠に
 *  地雷を埋めない。
 *
 *  【なぜスタブで良いと言えるか（推測ではない）】M5Unified の
 *  `Speaker_Class::_setup_i2s()` / `Mic_Class::_setup_i2s()` は
 *  クロック源を **`I2S_CLK_SRC_PLL_160M` で明示指定**する
 *  （`m5/M5Unified/src/utility/Speaker_Class.cpp` の
 *   `i2s_config.clk_cfg.clk_src` 代入）。APLL 枝は
 *  `clk_cfg->clk_src == I2S_CLK_SRC_APLL` のときだけ通るので、
 *  **この構成では到達しない**。
 *
 *  【到達したらどうなるか（fail-closed の中身）】
 *  `rtc_clk_apll_coeff_calc()` が **false（＝分周値を出せなかった）**を返すので、
 *  IDF 側は APLL を有効化せずエラーを上位へ返す。
 *  **黙って違うクロックで鳴る**ことは起きない。ここが「安全側」の意味である。
 *  それでも「APLL が使える」とは主張しない——**使えない**。
 */
#include <stdbool.h>
#include <stdint.h>

/*  シグネチャは esp-idf/components/esp_hw_support/port/esp32/include/soc/rtc.h に合わせる。 */
void	rtc_clk_apll_enable(bool enable);
bool	rtc_clk_apll_coeff_calc(uint32_t freq, uint32_t *_o_div,
								uint32_t *_sdm0, uint32_t *_sdm1, uint32_t *_sdm2);
void	rtc_clk_apll_coeff_set(uint32_t o_div, uint32_t sdm0,
							   uint32_t sdm1, uint32_t sdm2);

void
rtc_clk_apll_enable(bool enable)
{
	(void) enable;
	/*  何もしない。coeff_calc が false を返すので、そもそもここへ
	 *  「有効化のため」に来る経路は閉じている。 */
}

bool
rtc_clk_apll_coeff_calc(uint32_t freq, uint32_t *_o_div,
						uint32_t *_sdm0, uint32_t *_sdm1, uint32_t *_sdm2)
{
	(void) freq;
	if (_o_div != 0) { *_o_div = 0U; }
	if (_sdm0  != 0) { *_sdm0  = 0U; }
	if (_sdm1  != 0) { *_sdm1  = 0U; }
	if (_sdm2  != 0) { *_sdm2  = 0U; }
	return false;		/*  fail-closed: 「出せなかった」と答える  */
}

void
rtc_clk_apll_coeff_set(uint32_t o_div, uint32_t sdm0, uint32_t sdm1, uint32_t sdm2)
{
	(void) o_div; (void) sdm0; (void) sdm1; (void) sdm2;
	/*  coeff_calc が false を返す以上、IDF はここを呼ばない。 */
}
