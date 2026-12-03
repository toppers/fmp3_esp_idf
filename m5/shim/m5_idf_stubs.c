/*
 *  M5GFX 用 ESP-IDF ミニスタブ群（M5 ビルド専用）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  1-5 link probe で未定義だった ESP-IDF 関数のうち，SPI/GPIO/カーネル以外を
 *  まとめる：i2c_new/del_master_bus・ledc_*・nvs_*・esp_cache_msync・
 *  esp_efuse_get_pkg_ver・rtc_clk_cpu_freq_get_config・esp_log*。いずれも本物の
 *  ドライバ（esp_pm/割込みアロケータ依存）をリンクしないための最小実装。
 */

#include <stdint.h>
#include <stdarg.h>
#include <esp_err.h>
#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <driver/ledc.h>
#include <nvs.h>
#include <esp_log.h>
#include <soc/rtc.h>
#include <soc/soc.h>
/*  2026-08-01（Phase H M2C）：soc/system_reg.hはS3以降の命名（SYSTEM_*）で
 *  classic ESP32には存在しない。classicはDPORT_*命名のsoc/dport_reg.hを使う
 *  （下のi2c_new_master_bus内のchip分岐と対応）。 */
#if defined(TOPPERS_LX6_PROCEED_TO_KERNEL)
#include <soc/dport_reg.h>
#else
#include <soc/system_reg.h>
#endif

#include "m5_stub_trace.h"			/* S2: M5_STUB_HIT（黙る no-op を作らない） */

#ifndef TOPPERS_S3_CPU_FREQ_MHZ
#define TOPPERS_S3_CPU_FREQ_MHZ	160
#endif

/*  2026-08-14（A-2 残件(8)）: 無印ESP32(LX6) の CPU 周波数。正本は
 *  `TOPPERS_ESP32_CPU_FREQ_MHZ`（CMakeLists.txt が LX6 構成へ渡す。
 *  既定 160＝ESP-IDF 既定）。S3 用の `TOPPERS_S3_CPU_FREQ_MHZ` を
 *  LX6 で流用しない（名前が示すとおり別物である）。 */
#if defined(TOPPERS_ESP32_CPU_FREQ_MHZ)
#define M5_LX6_CPU_FREQ_MHZ		TOPPERS_ESP32_CPU_FREQ_MHZ
#else
#define M5_LX6_CPU_FREQ_MHZ		160
#endif

/*
 *  ------------------------------------------------------------------
 *  periph_rcc_enter/exit：M5GFX(Bus_SPI) の PERIPH_RCC_ATOMIC マクロが使う
 *  クロックゲート RMW 用クリティカルセクション（1-5 link probe で唯一必要な
 *  periph_ctrl 由来シンボル）。
 *  ------------------------------------------------------------------
 *  esp/wifi/hal_src/periph_ctrl.c 本体は hal_stub_include（libc スタブが C++ を
 *  壊す）に依存するため M5 では使えない。中身は「共有スピンロックの取得/解放」
 *  だが，M5 は単一コア・main_task 単一文脈でこれらが走るのは初期化時のみ・
 *  対象レジスタへ並行アクセスする ISR も無いため no-op で安全（＝実質競合なし）。
 */
/*  S2：この 2 本にだけ M5_STUB_HIT を付けていない。理由：これらは「デバイスへの
 *  操作」ではなく「共有スピンロックの取得/解放」であり、no-op でも失われる
 *  ドライバ手順が無い（上のコメントの根拠）。段階1 の 4 件（1-6/1-7/1-8/1-16）は
 *  いずれも**デバイス設定の一手順の欠落**で、この 2 本はその型に当たらない。
 *  加えて M5GFX の SPI 設定 RMW ごとに呼ばれるため、計装すると出力が増えるだけで
 *  診断価値が無い。 */
#ifndef M5_USE_ESP_SHIM	/* 合成構成では esp/shim が定義する（多重定義になる） */
void periph_rcc_enter(void) { }
void periph_rcc_exit(void)  { }
#endif /* !M5_USE_ESP_SHIM */


/*
 *  ------------------------------------------------------------------
 *  I2C（新 API・handle のみ）
 *  ------------------------------------------------------------------
 *  M5GFX CoreS3 経路は i2c_new_master_bus でバスを確保するだけで，実際の
 *  トランザクションは register 直（I2C0/I2C1 構造体）で行う（1-5 実測：
 *  i2c_master_transmit/receive/add_device は未参照）。本スタブはバスの
 *  I2C ペリフェラルクロックを有効化し，ダミーハンドルを返す。
 */
static uint8_t	s_m5_i2c_bus_dummy[2];

/*  1-12：到達点マーカ（m5_cores3_eval.c・即時出力／logtask 非経由）。
 *  `_light->init(0)`（AW9523B バックライト＝I2C）まで来たかの判定に使う。 */
extern void m5_mark_u32(const char *tag, unsigned int id, unsigned int v);

esp_err_t
i2c_new_master_bus(const i2c_master_bus_config_t *bus_config,
				   i2c_master_bus_handle_t *ret_bus_handle)
{
	int	port = 0;

	if (bus_config != NULL) {
		port = (int)bus_config->i2c_port;
	}
	m5_mark_u32("[MK] i2c_new_master_bus in  port=", 0x30U, (unsigned int) port);
	/*  register 直アクセスが効くよう I2C ペリフェラルクロックを有効化。
	 *  2026-08-01（Phase H M2C）：classic ESP32(LX6)はSYSTEM_*ではなくDPORT_*
	 *  レジスタ（DPORT_PERIP_CLK_EN_REG/DPORT_PERIP_RST_EN_REG、DR_REG_DPORT_BASE+
	 *  0x0C0/0x0C4）を使う（一次情報：hal/esp32/include/hal/clk_gate_ll.h:32-35,
	 *  110-113）。S3側の分岐・レジスタ名は無変更。 */
#if defined(TOPPERS_LX6_PROCEED_TO_KERNEL)
	if (port == 1) {
		DPORT_SET_PERI_REG_MASK(DPORT_PERIP_CLK_EN_REG, DPORT_I2C_EXT1_CLK_EN);
		DPORT_CLEAR_PERI_REG_MASK(DPORT_PERIP_RST_EN_REG, DPORT_I2C_EXT1_RST);
	}
	else {
		DPORT_SET_PERI_REG_MASK(DPORT_PERIP_CLK_EN_REG, DPORT_I2C_EXT0_CLK_EN);
		DPORT_CLEAR_PERI_REG_MASK(DPORT_PERIP_RST_EN_REG, DPORT_I2C_EXT0_RST);
	}
#else
	if (port == 1) {
		REG_SET_BIT(SYSTEM_PERIP_CLK_EN0_REG, SYSTEM_I2C_EXT1_CLK_EN);
		REG_CLR_BIT(SYSTEM_PERIP_RST_EN0_REG, SYSTEM_I2C_EXT1_RST);
	}
	else {
		REG_SET_BIT(SYSTEM_PERIP_CLK_EN0_REG, SYSTEM_I2C_EXT0_CLK_EN);
		REG_CLR_BIT(SYSTEM_PERIP_RST_EN0_REG, SYSTEM_I2C_EXT0_RST);
	}
#endif
	if (ret_bus_handle != NULL) {
		int idx = (port == 1) ? 1 : 0;
		*ret_bus_handle = (i2c_master_bus_handle_t)&s_m5_i2c_bus_dummy[idx];
	}
	m5_mark_u32("[MK] i2c_new_master_bus out port=", 0x31U, (unsigned int) port);
	return(ESP_OK);
}

esp_err_t
i2c_del_master_bus(i2c_master_bus_handle_t bus_handle)
{
	(void) bus_handle;
	m5_mark_u32("[MK] i2c_del_master_bus     =", 0x32U, 0U);
	return(ESP_OK);
}

/*
 *  ------------------------------------------------------------------
 *  LEDC（バックライト PWM）
 *  ------------------------------------------------------------------
 *  CoreS3 のバックライトは AW9523B(I2C) 経由なので LEDC は使わない。参照は
 *  Light_PWM.cpp（他ボード用・S3 では未実行経路）からのみ。no-op（ESP_OK）。
 *  design.md §4：初期は GPIO ON/OFF 代替で足りる。
 *
 *  2026-08-01（Phase H M2C・実機発見）：M5Stack Core Basicは design.md §4の
 *  前提（LEDC自体を使わない）が成立しない——Core BasicのバックライトはPMIC
 *  ではなくLEDC(PWM,GPIO32)が本来の経路（`Light_PWM.cpp`が
 *  `ledc_channel_config`→`ledc_timer_config`→`setBrightness()`内の
 *  `ledc_set_duty`/`ledc_update_duty`を呼ぶ）。全no-opのままだとGPIO32が
 *  未設定のままで**バックライトが一切点かない**ことを実機で確認した
 *  （UARTログはM5.begin()完走・[Autodetect] M5Stack成功を示すが、画面/
 *  バックライトとも無反応）。
 *  ⇒ design.md §4と同じ思想（本物のPWM周波数生成は行わず、GPIO ON/OFFで
 *  代替）をCore Basic向けに実装する：`ledc_channel_config`が渡す
 *  `gpio_num`をchannel→GPIOの対応として記録し、`ledc_set_duty`で
 *  duty>0ならHIGH・0ならLOWにする。`ledc_timer_config`/`ledc_update_duty`は
 *  実処理不要のためno-opのまま。
 */
#define M5_LEDC_MAX_CH	8
static int8_t	s_m5_ledc_ch_gpio[M5_LEDC_MAX_CH] = { -1, -1, -1, -1, -1, -1, -1, -1 };

static void
m5_ledc_gpio_set(int ch, int level)
{
	if (ch < 0 || ch >= M5_LEDC_MAX_CH) { return; }
	if (s_m5_ledc_ch_gpio[ch] < 0) { return; }
	gpio_set_direction((gpio_num_t) s_m5_ledc_ch_gpio[ch], GPIO_MODE_OUTPUT);
	gpio_set_level((gpio_num_t) s_m5_ledc_ch_gpio[ch], level);
}

esp_err_t ledc_timer_config(const ledc_timer_config_t *timer_conf)
{ M5_STUB_HIT("ledc_timer_config"); (void) timer_conf; return(ESP_OK); }

esp_err_t ledc_channel_config(const ledc_channel_config_t *ledc_conf)
{
	M5_STUB_HIT("ledc_channel_config");
	if (ledc_conf == NULL) { return(ESP_OK); }
	if (ledc_conf->channel >= 0 && ledc_conf->channel < M5_LEDC_MAX_CH) {
		s_m5_ledc_ch_gpio[ledc_conf->channel] = (int8_t) ledc_conf->gpio_num;
	}
	/*  初期duty（Light_PWM::init が invert 込みで設定する値）を即時反映。 */
	m5_ledc_gpio_set((int) ledc_conf->channel, (ledc_conf->duty != 0));
	return(ESP_OK);
}

esp_err_t ledc_set_duty(ledc_mode_t speed_mode, ledc_channel_t channel, uint32_t duty)
{
	M5_STUB_HIT("ledc_set_duty");
	(void) speed_mode;
	m5_ledc_gpio_set((int) channel, (duty != 0));
	return(ESP_OK);
}

esp_err_t ledc_update_duty(ledc_mode_t speed_mode, ledc_channel_t channel)
{ M5_STUB_HIT("ledc_update_duty"); (void) speed_mode; (void) channel; return(ESP_OK); }

/*
 *  ------------------------------------------------------------------
 *  NVS（タッチ校正値等の保存）— 常に「未保存」を返し既定値で動かす
 *  ------------------------------------------------------------------
 */
#ifndef M5_USE_ESP_SHIM	/* 合成構成では esp/shim が定義する（多重定義になる） */
esp_err_t nvs_open(const char *name, nvs_open_mode_t open_mode, nvs_handle_t *out_handle)
{
	M5_STUB_HIT("nvs_open");
	(void) name; (void) open_mode;
	if (out_handle != NULL) { *out_handle = 0; }
	return(ESP_ERR_NVS_NOT_FOUND);
}

esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *out_value)
{
	M5_STUB_HIT("nvs_get_u32");
	(void) handle; (void) key; (void) out_value;
	return(ESP_ERR_NVS_NOT_FOUND);
}

esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value)
{
	M5_STUB_HIT("nvs_set_u32");
	(void) handle; (void) key; (void) value;
	return(ESP_OK);
}

void nvs_close(nvs_handle_t handle)
{ M5_STUB_HIT("nvs_close"); (void) handle; }
#endif /* !M5_USE_ESP_SHIM */

/*
 *  ------------------------------------------------------------------
 *  その他の ESP-IDF ambient
 *  ------------------------------------------------------------------
 */

/*  DMA キャッシュ同期：S3 の M5GFX 現行実装は明示書戻しを要さない（1-4 M0 調査。
 *  そもそも P4 専用経路。CPU 書込み経路では no-op で安全）。 */
esp_err_t esp_cache_msync(void *addr, size_t size, int flags)
{ M5_STUB_HIT("esp_cache_msync"); (void) addr; (void) size; (void) flags; return(ESP_OK); }

/*  チップパッケージ版数：CoreS3 の autodetect 判定には未使用（0 で無害）。 */
uint32_t esp_efuse_get_pkg_ver(void)
{ M5_STUB_HIT("esp_efuse_get_pkg_ver"); return(0U); }

/*  CPU クロック設定取得：M5GFX は SPI クロック分周計算に freq_mhz を使う。
 *  プロジェクト既定（160MHz・PLL）を返す。
 *
 *  2026-08-14（A-2 残件(8)）: LX6 分岐を追加した。従来は無印ESP32(LX6) でも
 *  S3 用マクロ `TOPPERS_S3_CPU_FREQ_MHZ`（LX6 ビルドでは -D が渡らず
 *  本ファイル :38-39 のフォールバック 160）と S3 の PLL 値
 *  （source_freq_mhz=480 / div=3）を返していた。freq_mhz は偶然一致して
 *  いた（LX6 既定も 160）が、source_freq_mhz と div は事実として誤りである
 *  ——LX6 の 160MHz は BBPLL 320M の 2 分周（fmp3/target/esp32_devkitc_gcc/
 *  target_kernel_impl.c の esp32_cpu_clock_init_pll: 240MHz のときだけ
 *  BBPLL 480M、それ以外は 320M）。
 *  現在この 2 メンバを読む経路は無い（lgfx は classic ESP32 では
 *  src_clock=80MHz(APB) を使い、`cpu_freq_conf.freq_mhz < 80` のときだけ
 *  source_freq_mhz/div を見る。160>=80 なので入らない。
 *  非公開作業記録/20260813-lx6-i2c-hang/README.md §1-7）が、誤った事実を
 *  残さないために正す。 */
void rtc_clk_cpu_freq_get_config(rtc_cpu_freq_config_t *out_config)
{
	M5_STUB_HIT("rtc_clk_cpu_freq_get_config");
	if (out_config == NULL) { return; }
	out_config->source = SOC_CPU_CLK_SRC_PLL;
#if defined(TOPPERS_LX6_PROCEED_TO_KERNEL)
	/*  無印ESP32(LX6)：BBPLL は 240MHz のときだけ 480M、80/160MHz は 320M。 */
	out_config->source_freq_mhz =
			(M5_LX6_CPU_FREQ_MHZ == 240) ? 480U : 320U;
	out_config->div =
			((M5_LX6_CPU_FREQ_MHZ == 240) ? 480U : 320U) / M5_LX6_CPU_FREQ_MHZ;
	out_config->freq_mhz = M5_LX6_CPU_FREQ_MHZ;
#else
	out_config->source_freq_mhz = 480;					/* CPU PLL（S3） */
	out_config->div = 480U / TOPPERS_S3_CPU_FREQ_MHZ;
	out_config->freq_mhz = TOPPERS_S3_CPU_FREQ_MHZ;
#endif
}

#if defined(TOPPERS_LX6_PROCEED_TO_KERNEL)
/*
 *  2026-08-01（Phase H M2C・classic ESP32(LX6)専用追加分）
 *  ------------------------------------------------------------------
 *  gpio_pulldown_dis/gpio_pullup_en（M5Unified.cpp board_M5Stack ケース、
 *  GPIO18/19/23＝VSPIのSCLK/MISO/MOSI、SDカード通信速度改善のプルアップ/
 *  プルダウン設定）。この3ピンは classic ESP32 の RTC_GPIO 範囲
 *  （0,2,4,12-15,25-27,32-39）に**入らない**ため、一次情報（esp-idf本物の
 *  gpio.c:83-91,140-148）の分岐は必ず「非RTC経路」＝gpio_hal_pullup_en/
 *  gpio_hal_pulldown_dis 相当（実体は gpio_ll_* のレジスタ直書き）を通る。
 *  ⇒ 本スタブは real gpio.c の当該分岐だけを gpio_ll 直呼びで再現する
 *  （esp_ipc/割込みアロケータ等が要る real gpio.c 本体は引き込まない）。
 */
#include <hal/gpio_ll.h>

esp_err_t gpio_pulldown_dis(gpio_num_t gpio_num)
{
	gpio_ll_pulldown_dis(GPIO_LL_GET_HW(0), (uint32_t) gpio_num);
	return(ESP_OK);
}

esp_err_t gpio_pullup_en(gpio_num_t gpio_num)
{
	gpio_ll_pullup_en(GPIO_LL_GET_HW(0), (uint32_t) gpio_num);
	return(ESP_OK);
}

/*
 *  タッチセンサ（M5Unified.cpp `_read_touch_pad`）：
 *  `#if defined(CONFIG_IDF_TARGET_ESP32) && SOC_TOUCH_SENSOR_SUPPORTED` の下、
 *  `_check_boardtype()` の `EFUSE_RD_CHIP_VER_PKG_ESP32PICOD4`
 *  （AtomLite/AtomU/AtomMatrix識別）分岐からのみ呼ばれる。M5Stack Core Basic
 *  は ESP32D0WDQ6 パッケージ（`m5gfx::get_pkg_ver()`が別の値を返す）なので
 *  実行時にこの分岐へは**到達しない**——が、コンパイラは
 *  `get_pkg_ver()`（実行時関数）の戻り値を静的に確定できないため、リンクは
 *  シンボルを要求する。実 touch_sensor ドライバ（esp_ipc/rtc_ctrl 等に依存）
 *  を引き込むのは M2C の最小目的に対して代償が大きいため no-op とする。
 *  M5_STUB_HIT で計装するのは「本当に到達しない」という上の推論が誤りで
 *  あった場合に気づけるようにするため（黙る no-op を作らない、の方針）。
 */
#include <driver/touch_sensor_legacy.h>

esp_err_t touch_pad_init(void)
{ M5_STUB_HIT("touch_pad_init"); return(ESP_OK); }

esp_err_t touch_pad_deinit(void)
{ M5_STUB_HIT("touch_pad_deinit"); return(ESP_OK); }

esp_err_t touch_pad_config(touch_pad_t touch_num, uint16_t threshold)
{ M5_STUB_HIT("touch_pad_config"); (void) touch_num; (void) threshold; return(ESP_OK); }

esp_err_t touch_pad_read(touch_pad_t touch_num, uint16_t *touch_value)
{
	M5_STUB_HIT("touch_pad_read");
	(void) touch_num;
	if (touch_value != NULL) { *touch_value = 0U; }
	return(ESP_OK);
}

/*
 *  __getreent：`m5/shim/m5_rom_libc_esp32.c` が本体を提供する（ROM syscall
 *  stub table版。単純な「共有_reentを返す関数」を定義するだけでは、Ex_I2C
 *  初回アクセス時にROM内部が直接syscall_table_ptr経由で__getreentへ飛び
 *  NULL参照でクラッシュすることを実機で確認した——詳細は同ファイル参照）。
 */
#endif /* TOPPERS_LX6_PROCEED_TO_KERNEL */

/*
 *  ------------------------------------------------------------------
 *  ログ（esp_log v2 の可変長 API・esp_log_timestamp）
 *  ------------------------------------------------------------------
 *  従来は no-op だったが、それにより M5GFX の [Autodetect] 系ログ（パネル
 *  検出の唯一の内部証跡）が全滅していた。切り分けに使えるよう FMP3 の
 *  低レベルログ出力へ転送する。
 *
 *  なぜ syslog() マクロへ横流ししないか
 *    (1) FMP3 の syslog() は syslog_0..syslog_5 の**可変引数5個まで**しか無く、
 *        printf 形式の任意引数を取る esp_log をそのまま被せられない。
 *    (2) FMP3 の syslog はフォーマット文字列と %s 引数を**ポインタのまま**
 *        ログバッファへ積み、logtask が後で整形する（遅延整形）。ここで
 *        スタック上の一時バッファを渡すと、整形時には既に無効なポインタになる。
 *  なぜ vsnprintf を使わないか
 *    M5 構成は esp/shim/esp_shim_libc.c をリンクしておらず、ROM newlib にも
 *    vsnprintf の実体は無い（esp_shim_libc.c 冒頭コメント参照）。使うと
 *    undefined reference になる。
 *  → 採った方法：FMP3 自身の整形エンジンを直接使う。
 *      tt_syslog()   … va_list を SYSLOG レコード（logpar[0]=format,
 *                      logpar[1..5]=引数）へ詰める（library/vasyslog.c）
 *      syslog_printf() … そのレコードを putc コールバックで**即時**出力する
 *                      （library/log_output.c）
 *    出力先 putc は **m5_putc_now_ext**（m5/shim/m5_diag_core.c）。
 *    2026-07-27（m5-6）までは target_fput_log 直呼びだったが、UART 構成の
 *      それは**無界スピン**なので有界ラッパへ差し替えた（下の詳細参照）。
 *      経路・順序は syssvc/syslog.c の低レベル出力と同じままで、アプリの
 *      syslog() 出力と混ざらずに出る。整形が即時なのでバッファ寿命
 *      問題は起きず、追加のスタックも使わない（SYSLOG レコードは 28B 程度）。
 *    引数が5個を超えた分は syslog_printf が '%' をそのまま出力するだけで、
 *    配列外参照はしない（i >= TNUM_LOGPAR-1 のガード）。
 *
 *  出力量（USJ を溢れさせない）
 *    本構成の実測（2026-07-21）：
 *      esp/config/esp32s3/sdkconfig.h  CONFIG_LOG_VERSION = 1
 *      m5/idf_compat/nuttx/config.h CONFIG_ESPRESSIF_LOG_LEVEL = 3(INFO)
 *        → CONFIG_LOG_MAXIMUM_LEVEL も 3 なので ESP_LOGD/ESP_LOGV は
 *          **コンパイル時に消える**（M5GFX.cpp:157 の i2c 全アドレス走査ログ
 *          ＝ESP_LOGV、:758 の read cmd ログ＝ESP_LOGD が該当）。実際に出るのは
 *          ESP_LOGI 以上＝[Autodetect] のボード判定結果など数行で、USJ は溢れない。
 *      CONFIG_LOG_COLORS 未定義 → LOG_COLOR_* は空文字列＝ANSI エスケープは出ない。
 *    下の M5_LOG_LEVEL は**実行時**の保険（1=ERROR … 5=VERBOSE、既定 3）。
 *    D/V を実際に出したい場合は CONFIG_ESPRESSIF_LOG_LEVEL 側も上げる必要がある
 *    （そちらがコンパイル時ゲートだから）。
 *
 *  タグの前置は LOG_VERSION で分岐する
 *    v1 では ESP_LOG_LEVEL マクロが format を LOG_FORMAT() で
 *    `"I (%u) %s: " <ユーザ書式> "\n"` に包み、可変引数の先頭2つが
 *    timestamp と tag になる＝タグは format 側に既に入っている。
 *    v2 では format がユーザ書式そのもので、タグ付けは esp_log() の責務。
 *    そこで v2 のときだけ "[tag] " を自前で前置する。
 */
#include <t_stddef.h>
#include <t_syslog.h>
#include <log_output.h>
#include <target_syssvc.h>			/* target_fput_log（下の参照。直呼びはしない） */

#ifndef M5_LOG_LEVEL
#define M5_LOG_LEVEL	3			/* ESP_LOG_INFO */
#endif

/*
 *  2026-07-27（レビュー m5-6）：本 esp_log 経路の 1 文字出力を
 *  `target_fput_log` 直呼びから **有界**な `m5_putc_now_ext`（宣言は
 *  m5_stub_trace.h、実体は m5/shim/m5_diag_core.c）へ差し替えた。
 *
 *  【理由】A1_CONSOLE_USJ=OFF 構成の `target_fput_log` は
 *    fmp3/arch/xtensa_gcc/esp32s3/chip_serial.c の `esp32s3_uart0_putc`＝
 *      do { cnt = UART_STATUS_REG>>16 & 0x3FF; } while (cnt >= 100);
 *    という**上限の無いスピン**で、UART0 の TX が掃けなくなると
 *    ESP_LOGI 1 行の途中でシステムごと永久に止まる。
 *    これは本リポジトリ自身が既に doctrine として明文化している
 *    （m5/shim/m5_unified_stubs.c:31-32、m5/shim/m5_diag_core.c:125-138、
 *      m5/shim/m5_stub_trace.h:53-68 ＝「即時出力は必ず m5_putc_now_ext を通す」）。
 *    esp_log 系だけがその doctrine から漏れていた。
 *  【意味は同じ】`m5_putc_now_ext` は USJ 構成では `target_fput_log` へそのまま
 *    委譲し、UART 構成でも '\n' の前に '\r' を付ける挙動を保つ。違うのは
 *    スピンが 200000 周で打ち切られ `m5_uart_stall` が増える点だけ（文字は
 *    落ちるが、システムも観測も止まらない）。
 *  【syslog_printf の putc 型】`log_output.h:62` は `void (*putc)(char)`。
 *    `m5_putc_now_ext` は `void m5_putc_now_ext(char)`（m5_stub_trace.h:69）で
 *    完全に一致するため、ラッパ無しでそのまま渡せる。
 *  fmp3/ 側（chip_serial.c）には触らない：golden 5 構成をバイト不変に保つため。
 */

static void __attribute__((unused))	/*  構成によっては未使用  */
m5_log_puts(const char *s)
{
	while (*s != '\0') {
		m5_putc_now_ext(*s++);
	}
}

#ifndef M5_USE_ESP_SHIM	/* 合成構成では esp/shim が定義する（多重定義になる） */
void esp_log(esp_log_config_t config, const char *tag, const char *format, ...)
{
	SYSLOG		logbuf;
	va_list		ap;
	const char *p;
	char		last;

	if (format == NULL) {
		return;
	}
	/*  レベル絞り込み（ESP_LOG_NONE=0 … ESP_LOG_VERBOSE=5）。 */
	if ((int) config.opts.log_level > (int) M5_LOG_LEVEL) {
		return;
	}

#if !defined(CONFIG_LOG_VERSION) || (CONFIG_LOG_VERSION >= 2)
	if (tag != NULL) {
		m5_putc_now_ext('[');
		m5_log_puts(tag);
		m5_log_puts("] ");
	}
#else
	(void) tag;					/* v1 は format 側にタグが埋め込まれている */
	(void) m5_log_puts;
#endif

	va_start(ap, format);
	tt_syslog(&logbuf, format, ap);
	va_end(ap);
	syslog_printf(format, &(logbuf.logpar[1]), m5_putc_now_ext);

	/*  ESP_LOG_VERSION=1 経路の書式は末尾に '\n' を含む。二重改行を避ける。 */
	last = '\0';
	for (p = format; *p != '\0'; p++) {
		last = *p;
	}
	if (last != '\n') {
		m5_putc_now_ext('\n');
	}
}

uint32_t esp_log_timestamp(void)
{ return(0U); }
#endif /* !M5_USE_ESP_SHIM */
