/*
 *  M5 評価アプリ（旧称：表示スモーク）（ESP32-S3 CoreS3 / FMP3）— 段階1（1-5）実 M5GFX 経路
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ビルド：-fno-exceptions -fno-rtti -fno-threadsafe-statics -std=gnu++17
 *          ＋ -include m5/idf_compat/m5_idf_prelude.h（ambient ESP-IDF ヘッダ供給）
 *
 *  1-5 の主眼：実 M5GFX（M5GFX.cpp + lgfx 一式）を design.md §4(SPI)/§6(I2C) の
 *    ミニスタブでリンク可能にし，CoreS3 autodetect 経路を QEMU で走らせる。
 *    QEMU には CoreS3 実 HW（AXP2101/AW9523B）が無いため I2C はタイムアウトし，
 *    autodetect は「CoreS3 非検出」に落ちる。合格基準＝クラッシュせず begin() に
 *    到達し，I2C タイムアウトがエラーとして正しく扱われること（design.md/1-5）。
 */

#include <cstdint>
#include <cstring>

#include "M5GFX.h"

/*  2026-08-01（LX6+M5+wifi合成構成トライ）：以下はS3固有の positive control
 *  診断（74行目以降、〜1116行目）専用のinclude。`soc/system_reg.h`等は
 *  S3固有命名でLX6のヘッダには存在しない。診断本体と同じガードで囲む
 *  （design.md §10.6参照）。 */
#ifndef TOPPERS_LX6_PROCEED_TO_KERNEL
#include <soc/soc.h>
#include <soc/system_reg.h>
#include <soc/spi_reg.h>
#include <soc/gpio_reg.h>			/* GPIO_FUNCn_OUT/IN_SEL_CFG_REG（配線読み戻し） */
#include <soc/io_mux_reg.h>			/* IO_MUX_GPIOn_REG / MCU_SEL / PIN_FUNC_GPIO */
#include <soc/gpio_sig_map.h>		/* FSPICLK/FSPID/FSPIQ 信号 IDX / SIG_GPIO_OUT_IDX */
#include <soc/gpio_pins.h>			/* GPIO_MATRIX_CONST_ONE/ZERO_INPUT（定数入力） */
#include <driver/spi_common.h>
#include <driver/gpio.h>			/* gpio_set_direction / GPIO_MODE_INPUT_OUTPUT */
#include <esp_rom_gpio.h>			/* esp_rom_gpio_connect_in/out_signal（DIAG-LOOP 入力源差替） */
#endif /* !TOPPERS_LX6_PROCEED_TO_KERNEL */

#include "lgfx/v1/platforms/esp32/common.hpp"   /* lgfx::i2c / lgfx::gpio / pinMode 群（診断用） */

/*  C 側（m5_cores3_eval.c）のログ橋（kernel.h を C++ へ持ち込まない）。 */
extern "C" void m5_log(const char *msg);
extern "C" void m5_log_u32(const char *msg, unsigned int v);

/*  即時出力（logtask 非経由・target_fput_log 直）。停止位置の判定に使う行はこちら。
 *  m5_log/m5_log_u32 は syslog＝logtask 経由の遅延出力なので、main_task が固まると
 *  以後まとめて消える＝「どこで止まったか」を構造的に示せない（1-10 の教訓）。 */
extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);
extern "C" void m5_wdt_dump(const char *tag);

/*  1-12：begin() 内の無限スピンを「スピン中に」観測する周期ダンプの arm/disarm。
 *  arm 後は 1 秒周期の CRE_CYC(M5_SPIN_CYC) が SPI2/GPIO/SYSTEM を read-only で
 *  ダンプする（最大 20 回）。begin() が復帰したら必ず disarm する。 */
extern "C" void m5_spin_probe_arm(void);
extern "C" void m5_spin_probe_disarm(void);

/*  1-13：PS/INTENABLE の即時ダンプ（タスク文脈から呼ぶこと）。 */
extern "C" void m5_log_now_ps(const char *tag);

/*  positive control のビジーウェイト長を CPU 周波数から算出する。 */
#ifndef TOPPERS_S3_CPU_FREQ_MHZ
#define TOPPERS_S3_CPU_FREQ_MHZ	160		/* プロジェクト既定＝160MHz */
#endif

/*
 *  2026-08-01（LX6+M5+wifi合成構成トライ）：本ファイルはCoreS3(S3)固有の
 *  positive control診断（GPSPI2/GPIOマトリクスのレジスタ直叩き）を大量に
 *  含む。以下、m5diag_*ヘルパから始まりm5_gfx_run()前半のpositive control
 *  群まで（〜593行目）はS3固有のためLX6では丸ごと除外する
 *  （design.md §10.6参照。`TOPPERS_LX6_PROCEED_TO_KERNEL`で判定——cfgファイル
 *  （m5_wifi_smoke.cfg等）は`TOPPERS_ESP32_LX6`で判定するが、本ファイルは
 *  意図的に`kernel.h`を持ち込まない設計（39-40行目コメント）のため
 *  `chip_stddef.h`経由の`TOPPERS_ESP32_LX6`がプリプロセッサから見えず、
 *  代わりにCMakeがコマンドラインへ直接`-D`するこちらのマクロを使う。
 *  668-1035行目・1086-1116行目のRECAPも同様に個別ガード済み）。
 */
#ifndef TOPPERS_LX6_PROCEED_TO_KERNEL
/*
 *  ---- 1-7 診断ヘルパ：CoreS3 内部 I2C バスのビットバング検出（gate #1 の複製）----
 *  M5GFX.cpp:90 `_detect_i2c_device` は static なので外から呼べない。CoreS3 autodetect
 *  の「入口ゲート」＝この関数が全アドレスの ACK を得て `~0u` を返すこと，で決まる。
 *  同一ロジックを lgfx の公開プリミティブ（pinMode/gpio::command/gpio_lo/hi/in/
 *  delayMicroseconds＝すべて register 直・自作 GPIO スタブ非経由）で忠実に再現し，
 *  実機で「ビットバング検出そのものが成立するか」を begin() から独立に実測する。
 *  アドレスバイト＋ACK＋STOP のみ（レジスタ/データ書込み無し）＝AXP2101 の設定は不変＝安全。
 *  戻り: 全 addr が ACK なら ~0u（= M5GFX が gate #1 通過とみなす値）。
 */
namespace {

uint32_t
m5diag_detect_i2c(uint8_t pin_sda, uint8_t pin_scl, const uint8_t *addr_list)
{
	using namespace lgfx;
	gpio::pin_backup_t backup_sda(pin_sda);
	gpio::pin_backup_t backup_scl(pin_scl);

	const uint8_t cmd_i2c_stop_list[] = {
		gpio::command_write_low , pin_scl,
		gpio::command_delay_usec, 3,
		gpio::command_write_low , pin_sda,
		gpio::command_delay_usec, 3,
		gpio::command_write_high, pin_scl,
		gpio::command_delay_usec, 5,
		gpio::command_write_high, pin_sda,
		gpio::command_delay_usec, 5,
		gpio::command_end
	};

	pinMode(pin_scl, pin_mode_t::output);
	pinMode(pin_sda, pin_mode_t::output);
	for (int i = 0; i < 8; ++i) { gpio::command(cmd_i2c_stop_list); }

	const uint8_t cmd_list[] = {
		gpio::command_write_low          , pin_scl,
		gpio::command_read               , pin_scl,
		gpio::command_write_low          , pin_sda,
		gpio::command_read               , pin_sda,
		gpio::command_mode_input_pulldown, pin_scl,
		gpio::command_delay_usec         , 10,
		gpio::command_read               , pin_scl,
		gpio::command_mode_input_pullup  , pin_scl,
		gpio::command_mode_input_pulldown, pin_sda,
		gpio::command_delay_usec         , 10,
		gpio::command_read               , pin_sda,
		gpio::command_mode_input_pullup  , pin_sda,
		gpio::command_end
	};

	uint32_t result = gpio::command(cmd_list);
	if (result == 0x03) {
		result = ~0u;
		for (; addr_list[0] != 0; ++addr_list) {
			uint_fast8_t addr7bit = addr_list[0];
			uint_fast16_t sda_bits = (addr7bit << 2u) + 1u;
			delayMicroseconds(5);
			gpio_lo(pin_sda);
			delayMicroseconds(5);
			for (int i = 0; i < 9; ++i) {
				gpio_lo(pin_scl);
				if (sda_bits & 0x100u) { gpio_hi(pin_sda); }
				else                   { gpio_lo(pin_sda); }
				sda_bits <<= 1;
				delayMicroseconds(3);
				gpio_hi(pin_scl);
				delayMicroseconds(6);
			}
			bool hit = !gpio_in(pin_sda);
			result = (result << 1) + hit;
			gpio::command(cmd_i2c_stop_list);
		}
	} else {
		result = 0;
	}
	backup_sda.restore();
	backup_scl.restore();
	return result;
}

/*
 *  ---- 1-8 診断ヘルパ：GPIO マトリクス／IO_MUX 配線の読み戻し ----
 *  esp_rom_gpio_connect_*_signal は GPIO マトリクス（func_out/in_sel_cfg）と GPIO_ENABLE
 *  しか触らず，IO_MUX の MCU_SEL は変えない。実 spi_common.c は各 SPI ピンで
 *  gpio_func_sel(FUNC_GPIO) を呼び MCU_SEL=GPIO を設定する。本スタブは 1-7 まで
 *  これを欠いていた。MCU_SEL がブート既定のまま（≠GPIO）だと FSPICLK/FSPID 信号が
 *  パッドへ届かず，SCLK がパネルでトグルしない → 生値が dummy 不変（1-7 の 0xffffff3f）
 *  になり得る。この関数群で「意図した信号番号／MCU_SEL が実際にレジスタへ着地したか」を
 *  推測でなく実測する（read-only・AXP2101 非関与＝安全）。
 */

/*  IO_MUX MCU_SEL（bits[14:12]）。GPIO=PIN_FUNC_GPIO(=1)。pin は 3/35/36/37 のみ想定。 */
uint32_t
m5diag_mcu_sel(int pin)
{
	uint32_t io_mux_reg;
	switch (pin) {
	case  3: io_mux_reg = IO_MUX_GPIO3_REG;  break;	/* CoreS3 LCD CS */
	case 35: io_mux_reg = IO_MUX_GPIO35_REG; break;
	case 36: io_mux_reg = IO_MUX_GPIO36_REG; break;
	case 37: io_mux_reg = IO_MUX_GPIO37_REG; break;
	default: return 0xFFFFFFFFu;
	}
	return (REG_READ(io_mux_reg) >> MCU_SEL_S) & MCU_SEL_V;
}

/*
 *  GPIO_PINn_REG の PAD_DRIVER ビット（1=open-drain / 0=通常プッシュプル）。
 *  1-10（B-1 検証）の中核観測点。lgfx の pinMode は非 output モードで
 *  `GPIO.pin[pin].pad_driver = 1`（common.cpp:460-462）を立て復元しない。実 ESP-IDF の
 *  gpio_set_direction は非 OD モードで必ず gpio_od_disable を呼ぶ（esp_driver_gpio/src/gpio.c）が，
 *  本ポートのスタブ（m5_gpio_stub.c）は pad_driver に触れないため OD が残留し得る。
 *  1 なら High 側が内部弱プルアップ（~45kΩ）頼み＝8〜16MHz でパッドに実効クロック/データが出ない。
 */
uint32_t
m5diag_pad_driver(int pin)
{
	uint32_t v = REG_READ(GPIO_PIN0_REG + (uint32_t)(pin) * 4u);
	return (v & GPIO_PIN0_PAD_DRIVER_M) ? 1u : 0u;
}

/*  ピンの出力配線を読み戻してログ：MCU_SEL / func_out_sel（信号IDX）/ OEN_SEL。 */
void
m5diag_dump_out(const char *pin_tag, int pin)
{
	uint32_t outc    = REG_READ(GPIO_FUNC0_OUT_SEL_CFG_REG + (uint32_t)(pin) * 4u);
	uint32_t out_sel = outc & GPIO_FUNC0_OUT_SEL_V;			/* 駆動する信号 IDX（既定256=GPIO） */
	uint32_t oen_sel = (outc >> GPIO_FUNC0_OEN_SEL_S) & 1u;	/* 1=OE強制(GPIO_ENABLE)/0=周辺器OE */
	m5_log(pin_tag);
	m5_log_u32("    MCU_SEL(1=GPIOマトリクス)=", m5diag_mcu_sel(pin));
	m5_log_u32("    func_out_sel(信号IDX,既定256)=", out_sel);
	m5_log_u32("    OEN_SEL(0=周辺器OEでtri-state可)=", oen_sel);
	m5_log_u32("    pad_driver(1=OpenDrain,期待0)=", m5diag_pad_driver(pin));	/* 1-10 B-1 */
}

/*  信号の入力配線を読み戻してログ：どの GPIO からこの信号を拾うか。 */
void
m5diag_dump_in(const char *sig_tag, int sig)
{
	uint32_t inc      = REG_READ(GPIO_FUNC0_IN_SEL_CFG_REG + (uint32_t)(sig) * 4u);
	uint32_t func_in  = inc & GPIO_FUNC0_IN_SEL_V;			/* 入力元 GPIO 番号 */
	uint32_t sig_in   = (inc >> GPIO_SIG0_IN_SEL_S) & 1u;	/* 1=マトリクス経路有効 */
	m5_log(sig_tag);
	m5_log_u32("    入力元GPIO(func_in_sel)=", func_in);
	m5_log_u32("    sig_in_sel(1=マトリクス経路)=", sig_in);
}

}  /* namespace */
#endif /* !TOPPERS_LX6_PROCEED_TO_KERNEL （層1：m5diag_*ヘルパ、ここまで） */

/*  esp_timer_get_time（CCOUNT 由来）。lgfx::micros()/millis() の土台。 */
extern "C" long long esp_timer_get_time(void);
/*  esp_rom_delay_us は prelude 経由の <esp_rom_sys.h> で宣言済み（M5GFX の register 直
 *  I2C ビットタイミングが多用）。 */

#ifndef TOPPERS_LX6_PROCEED_TO_KERNEL
/*
 *  B-2 マクロ検証（prelude の SPI_DMA_CH_AUTO 上書きが効いているか）
 *
 *  2026-07-26: **構成ごとに期待値が違う**ので両方を検査する。
 *  「0 であること」だけを見る形だと、案 A で封鎖を解除したときに
 *  **コンパイルが落ちて理由が分からない**（実際 p84 でここが落ちた）。
 *  ⇒ 構成ごとの期待値を**明示**する。どちらの構成でも検査は生きている
 *  （＝片方を消して always-pass にしていない）。
 *  2026-08-01：この検証自体もS3のGDMA/M5_SDSPI文脈向け（LX6にはGDMA自体が
 *  無いため意味を成さない）。層1と同じ理由でLX6では除外する。
 */
#if defined(M5_SDSPI)
/*  案 A: IDF の本物が GDMA を正規に確保するので DMA 経路を開ける（prelude 参照）。 */
static_assert((int)SPI_DMA_CH_AUTO == 3,
			  "B2_MACRO_CHECK(M5_SDSPI): SPI_DMA_CH_AUTO が IDF 本来の 3 になっていない"
			  "（prelude の封鎖解除が効いていない）");
#else
/*  スタブ構成: GDMA を誰も設定しないので DMA 経路を封鎖したまま。 */
static_assert((int)SPI_DMA_CH_AUTO == 0,
			  "B2_MACRO_CHECK: SPI_DMA_CH_AUTO が 0 になっていない");
#endif
#endif /* !TOPPERS_LX6_PROCEED_TO_KERNEL */

extern "C" void
m5_gfx_run(void)
{
	/*
	 *  ---- 末尾再掲用サマリ（1-10・USJ reopen ギャップ対策）----
	 *  実機 USJ は書込み後の再列挙で行頭側のログを取りこぼすことがある（1-8/1-9 で 2 run 連続）。
	 *  重要診断値をここに退避し，idling 直前にまとめて再出力する（安価な保険）。
	 *  0xFFFFFFFF/0xDEADBEEF は「未採取」を表す番兵（採取済みの 0 と区別するため）。
	 *  2026-08-01：LX6では層2/RECAP自体を実行しないため大半は未使用のまま
	 *  0xFFFFFFFF/0xDEADBEEF に留まるが、606行目の sum_board への代入は
	 *  ガード外（chip非依存部分）にあるため宣言自体は無条件で必要。
	 */
	unsigned int	sum_board = 0xFFFFFFFFu;
	uint32_t		sum_od35 = 0xFFFFFFFFu, sum_od36 = 0xFFFFFFFFu, sum_od37 = 0xFFFFFFFFu;
	uint32_t		sum_aw02 = 0xFFFFFFFFu, sum_aw03 = 0xFFFFFFFFu;
	uint32_t		sum_aw04 = 0xFFFFFFFFu, sum_aw05 = 0xFFFFFFFFu, sum_aw11 = 0xFFFFFFFFu;
	uint32_t		sum_id_d1 = 0xDEADBEEFu, sum_id_d0 = 0xDEADBEEFu;
	uint32_t		sum_clk_rd = 0xDEADBEEFu;
	/*  2026-08-03: 上の集計変数は chip ガードの中でしか読まれないため、
	 *  ガードが立たない構成では -Wunused-variable になる。宣言を消すことは
	 *  できない（ガード外のコードが名前を必要とする）ので、**使ったことを
	 *  明示する**。生成コードには影響しない。 */
	(void) sum_board;  (void) sum_od35; (void) sum_od36; (void) sum_od37;
	(void) sum_aw02;   (void) sum_aw03; (void) sum_aw04; (void) sum_aw05;
	(void) sum_aw11;   (void) sum_id_d1; (void) sum_id_d0; (void) sum_clk_rd;

	/*
	 *  2026-08-01（LX6+M5+wifi合成構成トライ）：ここから605行目付近
	 *  （display.begin()直前）までは起動待ち後のS3固有positive control群
	 *  （層2）。design.md §10.6参照。
	 */
#ifndef TOPPERS_LX6_PROCEED_TO_KERNEL
	/*
	 *  ---- 起動待ち（1-8・USJ reopen ギャップ対策）----
	 *  実機 USJ コンソールは書込み後の watchdog_reset→USB 再列挙（~2s）中に出力を
	 *  取りこぼす（1-8 run1 で「34 messages are lost」＝DIAG-MUX-PRE が欠落）。
	 *  reopen-loop キャプチャが接続を確立してから診断を出力するよう，冒頭で ~2.6s
	 *  待つ。純粋な遅延（レジスタ/AXP 非関与）。QEMU では reopen 無しなので無害。
	 */
#ifdef M5_QEMU_HARNESS
	/*  QEMU ハーネス（m5/app/m5_cores3_eval/qemu）では USB 再列挙が存在せず
	 *  待つ理由が無い。かつ esp_rom_delay_us は CCOUNT ビジーウェイトなので
	 *  QEMU では実時間の数倍のウォールクロックを消費し、採取窓を食い潰す。
	 *  このマクロは QEMU ハーネスの CMakeLists.txt でのみ定義される
	 *    （seam 実機ビルド＝root CMakeLists.txt では未定義＝挙動不変）。 */
#else
	for (int i = 0; i < 26; ++i) { esp_rom_delay_us(100000U); }	/* ~2.6s */
#endif

	/*  USJ 接続確立後の最初の即時出力。ここ以降の [NOW] 系は確実に採取できる
	 *  （起動直後の main_task 側 [NOW] は reopen ギャップで落ちる可能性がある）。 */
	m5_log_now("[NOW] ==== m5_gfx_run 開始（USJ 起動待ち ~2.6s 完了）====");
	m5_wdt_dump("[WDT] m5_gfx_run 入口の read-back:");

	/*
	 *  ---- positive control（i-2）：I2C/SPI タイムアウトの土台＝時間が進むことの実演 ----
	 *  M5GFX の register 直 I2C は `while(!done && micros()-t0 < 14ms)` で回る。
	 *  esp_timer_get_time（CCOUNT）が進まないと QEMU で無限ループになる。ここで
	 *  begin() 前に「時間が単調増加すること」を実測して示す。
	 */
	{
		long long t0 = esp_timer_get_time();
		volatile unsigned int spin = 0U;
		while (spin < 2000000U) { spin++; }		/* 短いビジー待ち */
		long long t1 = esp_timer_get_time();
		m5_log_u32("[PC-TIME] esp_timer_get_time t0(us)=", static_cast<unsigned int>(t0));
		m5_log_u32("[PC-TIME] esp_timer_get_time t1(us)=", static_cast<unsigned int>(t1));
		if (t1 > t0) {
			m5_log("[PC-TIME] OK: 時間が単調増加（I2C/SPI タイムアウトが有限で機能する）");
		} else {
			m5_log("[PC-TIME] FAIL: 時間が進まない（タイムアウトが無限ループ化する恐れ）");
		}
	}

	/*
	 *  ---- positive control（i）：SPI バス確保が GPSPI2 クロックレジスタを
	 *       実際に変化させることの実演 ----
	 *  spi_bus_initialize（m5_spi_bus_stub.c）呼出しの前後で
	 *  SYSTEM_PERIP_CLK_EN0_REG の SYSTEM_SPI2_CLK_EN ビットを観測する。
	 *  ピンは -1（配線スキップ）にしてクロック有効化のみを純粋に観測する。
	 */
	/*
	 *  2026-07-26（p78 実測）: **案 A（IDF の spi_master に SPI2 を持たせる）では
	 *  この 2 つの PC を走らせてはいけない。**
	 *
	 *  【何が起きたか】p78 のトレースで、`[SPITR] ==> spi_bus_initialize host=1
	 *  dma_chan=0` が **`display.begin()` より前**に出ていた。これは LGFX の
	 *  `spi::init` ではなく、**すぐ下の PC（:283）そのもの**である（引数が一致・
	 *  出力順が `[BEGIN] -> P1 M5GFX::init_impl` より前）。
	 *
	 *  【なぜ有害か】この PC は上のコメントどおり **`m5_spi_bus_stub.c` の
	 *  スタブ時代に書かれた**。スタブは「クロックを有効にして即 ESP_OK」だった。
	 *  ところが案 A では**IDF の本物**が呼ばれるので:
	 *    `spicommon_periph_claim` が **SPI2 を占有**する（p78 実測 ret=1）
	 *    しかも **ピンは全部 −1**（:278-282。配線しない PC だから当然）
	 *  ⇒ 後から LGFX が本物のピンで `spi_bus_initialize(SPI2_HOST,…)` を呼んでも
	 *    **`ESP_ERR_INVALID_STATE` で失敗**する。LGFX は `ESP_LOGW` だけで**続行**
	 *    するので（common.cpp:689）、**誰も気づけない**——fail-open。
	 *
	 *  【下の self-test（:327-）も同じ理由で外す】あれは SPI2 のレジスタを
	 *  **直接書いて転送を 1 回起動する**。IDF がバスを所有している状態で
	 *  横から叩けば、ドライバの持つ状態と実機のレジスタが食い違う。
	 *
	 *  **PC を消すのではなく、IDF が SPI2 を持つ構成でだけ飛ばす。**
	 *  スタブ構成（既定・表示は A 等級で安定）では今までどおり走る＝**退行させない**。
	 *  これが原因かどうかは**次の実機 run で決まる**。今は「スタブ前提の PC が
	 *  本物のドライバを叩いていた」という**事実**だけが確定している。
	 */
#if !defined(M5_SDSPI)
	{
		std::uint32_t before = REG_READ(SYSTEM_PERIP_CLK_EN0_REG) & SYSTEM_SPI2_CLK_EN;
		spi_bus_config_t cfg;
		std::memset(&cfg, 0, sizeof(cfg));
		cfg.mosi_io_num = -1;
		cfg.miso_io_num = -1;
		cfg.sclk_io_num = -1;
		cfg.quadwp_io_num = -1;
		cfg.quadhd_io_num = -1;
		esp_err_t r = spi_bus_initialize(SPI2_HOST, &cfg, 0);
		std::uint32_t after = REG_READ(SYSTEM_PERIP_CLK_EN0_REG) & SYSTEM_SPI2_CLK_EN;
		m5_log_u32("[PC-SPI] spi_bus_initialize rc(0=ESP_OK)=", static_cast<unsigned int>(r));
		m5_log_u32("[PC-SPI] SPI2_CLK_EN before=", before ? 1U : 0U);
		m5_log_u32("[PC-SPI] SPI2_CLK_EN after =", after  ? 1U : 0U);
		if (before == 0U && after != 0U) {
			m5_log("[PC-SPI] OK: spi_bus_initialize が SPI2 クロックを 0->1 に変化させた");
		} else {
			m5_log("[PC-SPI] NOTE: SPI2 クロックビットが期待通り遷移せず（要確認）");
		}
	}

	/*
	 *  ---- positive control（i-3・1-6）：GPSPI2 の機能マスタクロックゲート確認 ----
	 *  m5_spi_bus_stub.c の項目1b で立てた SPI_CLK_GATE_REG(2) を読み返し，
	 *  clk_en|mst_clk_active|mst_clk_sel = 0x7 になっていることを実証する。
	 *  これが 0 のままだと（＝旧スタブ），以降の SPI 転送で SPI_USR が永久に
	 *    落ちず begin() 内 Bus_SPI::wait() が無限ハングする（1-5 の症状）。
	 */
	{
		std::uint32_t clkg = REG_READ(SPI_CLK_GATE_REG(2));
		m5_log_u32("[PC-SPI2] SPI_CLK_GATE_REG(2)=", static_cast<unsigned int>(clkg));
		std::uint32_t want = SPI_CLK_EN | SPI_MST_CLK_ACTIVE | SPI_MST_CLK_SEL;
		if ((clkg & want) == want) {
			m5_log("[PC-SPI2] OK: clk_en|mst_clk_active|mst_clk_sel すべて有効（機能クロック ON）");
		} else {
			m5_log("[PC-SPI2] FAIL: マスタクロックゲート未設定（転送が完了せずハングする）");
		}
	}

	/*
	 *  ---- positive control（i-4・1-6・decoupled bounded self-test）----
	 *  begin() や電源 IC(AXP2101) 経路から「独立に」，GPSPI2 で最小の 8bit MOSI
	 *  CPU 転送を 1 回起動し，SPI_USR ビットが「有界回数以内に落ちる（＝転送が
	 *  実際に完了する）」ことを直接実測する。ピンは配線しない（外部トグル無し・
	 *  I2C/AXP2101 に一切触れない＝安全）。
	 *  この self-test の意義（advisor 指摘）：もし修正後も begin() がハングした
	 *    場合，本 self-test が PASS していれば「残るハングは SPI クロックゲート
	 *    起因ではない（I2C/電源経路の可能性）」と切り分けられ，貴重な実機／電源
	 *    サイクルを推測で浪費せずに済む。
	 *  QEMU 較正：QEMU は SPI2 の転送完了（USR クリア）をモデル化しないため，
	 *    QEMU 上では本 self-test は TIMEOUT する見込み（＝モデル限界であって
	 *    修正の失敗ではない）。実機でのみ「USR が落ちる」ことを検証する。
	 */
	{
		const std::uint32_t idx = 2U;			/* GPSPI2 */
		REG_WRITE(SPI_CLOCK_REG(idx),  SPI_CLK_EQU_SYSCLK);	/* 有効クロック（無分周） */
		REG_WRITE(SPI_USER_REG(idx),   SPI_USR_MOSI);		/* MOSI のみ・half-duplex */
		REG_WRITE(SPI_MS_DLEN_REG(idx), 7U);				/* 8bit 転送（bitlen-1） */
		REG_WRITE(SPI_W0_REG(idx),     0xFFU);				/* 送出データ */

		/*  設定反映（SPI_UPDATE を有界待ち）。 */
		REG_WRITE(SPI_CMD_REG(idx), SPI_UPDATE);
		std::uint32_t ug;
		unsigned int uc = 0U;
		const unsigned int kBound = 1000000U;
		for (ug = REG_READ(SPI_CMD_REG(idx)); (ug & SPI_UPDATE) && uc < kBound; uc++) {
			ug = REG_READ(SPI_CMD_REG(idx));
		}

		/*  転送起動。 */
		REG_WRITE(SPI_CMD_REG(idx), SPI_USR);

		/*  有界待ち：USR が落ちるまで（旧スタブは永久に落ちない）。 */
		unsigned int i;
		bool cleared = false;
		for (i = 0U; i < kBound; i++) {
			if ((REG_READ(SPI_CMD_REG(idx)) & SPI_USR) == 0U) {
				cleared = true;
				break;
			}
		}
		m5_log_u32("[PC-SPI2] self-test USR-cleared(1=完了,0=timeout)=", cleared ? 1U : 0U);
		m5_log_u32("[PC-SPI2] self-test spin-count（完了までの反復数）=", i);
		if (cleared) {
			m5_log("[PC-SPI2] OK: GPSPI2 転送が有界回数で完了（クロックゲート修正が機能）");
		} else {
			m5_log("[PC-SPI2] TIMEOUT: USR が落ちなかった（QEMU なら想定内・実機なら修正不足）");
		}
	}
#else	/* M5_SDSPI */
	/*
	 *  案 A（IDF が SPI2 を所有）では上の 2 PC を飛ばした。
	 *  **飛ばしたことを必ず言う**——黙って飛ばすと「PC が PASS した」と
	 *  区別が付かなくなる（本セッションで狩ってきた型）。
	 */
	m5_log_now("[PC-SPI] 案 A（M5_SDSPI）なので SPI2 の PC 2 本を**飛ばした**"
			   "（spi_bus_initialize の事前 claim と、レジスタ直叩き self-test）。"
			   "理由: どちらもスタブ前提で書かれており、IDF が所有するバスを横から奪う");
#endif	/* !M5_SDSPI */

	/*
	 *  ---- 実 M5GFX autodetect + begin() ----
	 *  グローバルではなく関数ローカル static（-fno-threadsafe-statics 下でガード無し・
	 *  main_task 単一文脈からの 1 回呼出しなので安全）。begin() 内で AXP2101(0x34)/
	 *  AW9523B(0x58) を register 直 I2C で叩き，QEMU では 14ms タイムアウト（有限）で
	 *  非検出に落ちる。null パネル参照を避けるため width() は begin() 成功時のみ。
	 */
	/*
	 *  ---- 診断 A（1-7・I2C ペリフェラル経路＝gate #2 の機構）----
	 *  CoreS3 内部 I2C（SDA=GPIO12 / SCL=GPIO11 / I2C_NUM_1）で AXP2101(0x34)・
	 *  AW9523B(0x58) を register 直 I2C で READ する（書込みはしない＝AXP 設定不変＝安全）。
	 *  positive control：AW9523B の chip-ID レジスタ 0x10 は必ず 0x23 を返す（既知値）。
	 *  negative control：非実装アドレス 0x55 は NACK（has_error）になるはず。
	 *  → 「ペリフェラル I2C が実機で機能し，かつ両デバイスが実在・応答する」ことの実測。
	 */
	{
		const int i2c_port = 1;			/* I2C_NUM_1（CoreS3 内部バス） */
		const int sda = 12, scl = 11;
		const uint32_t freq = 400000U;
		lgfx::i2c::init(i2c_port, sda, scl);
		auto aw_id  = lgfx::i2c::readRegister8(i2c_port, 0x58, 0x10, freq);	/* AW9523 chip ID → 0x23 */
		auto axp_ic = lgfx::i2c::readRegister8(i2c_port, 0x34, 0x03, freq);	/* AXP2101 IC-type（読取専用） */
		auto absent = lgfx::i2c::readRegister8(i2c_port, 0x55, 0x00, freq);	/* 非実装＝NACK 期待 */
		lgfx::i2c::release(i2c_port);

		m5_log_u32("[DIAG-I2C] AW9523(0x58) present(has_value)=", aw_id.has_value() ? 1U : 0U);
		if (aw_id.has_value()) m5_log_u32("[DIAG-I2C] AW9523 reg0x10 chipID(期待0x23)=", aw_id.value());
		m5_log_u32("[DIAG-I2C] AXP2101(0x34) present(has_value)=", axp_ic.has_value() ? 1U : 0U);
		if (axp_ic.has_value()) m5_log_u32("[DIAG-I2C] AXP2101 reg0x03=", axp_ic.value());
		m5_log_u32("[DIAG-I2C] absent(0x55) has_error(期待1)=", absent.has_error() ? 1U : 0U);

		bool pc_ok = aw_id.has_value() && (aw_id.value() == 0x23) && absent.has_error();
		if (pc_ok) {
			m5_log("[DIAG-I2C] PC-OK: AW9523=0x23 応答／非実装0x55は NACK＝ペリフェラルI2Cは健全・両デバイス実在");
		} else {
			m5_log("[DIAG-I2C] PC-NG: 期待どおりに識別できず（下の生値で切り分け）");
		}
	}

	/*
	 *  ---- 診断 B（1-7・ビットバング検出＝gate #1 の機構）----
	 *  M5GFX の CoreS3 autodetect が最初に通す入口ゲート `_detect_i2c_device` を複製実行。
	 *  対象 {0x34,0x58} が両方 ACK すれば ~0u（begin() が CoreS3 ブロックへ入る条件）。
	 *  negative control：非実装 {0x55} だけの list は ~0u にならない（識別力の実演）。
	 */
	{
		const uint8_t real_list[]   = { 0x34, 0x58, 0x00 };
		const uint8_t absent_list[] = { 0x55, 0x00 };
		uint32_t r_real   = m5diag_detect_i2c(12, 11, real_list);
		uint32_t r_absent = m5diag_detect_i2c(12, 11, absent_list);
		m5_log_u32("[DIAG-BB] detect{0x34,0x58} result(期待0xFFFFFFFF=~0u)=", r_real);
		m5_log_u32("[DIAG-BB] gate#1 通過(1=~0u)=", (r_real == ~0u) ? 1U : 0U);
		m5_log_u32("[DIAG-BB] detect{0x55} result(negctrl・~0uでないはず)=", r_absent);
		if (r_real == ~0u && r_absent != ~0u) {
			m5_log("[DIAG-BB] PC-OK: 実在addrは~0u／非実装は非~0u＝ビットバング検出は識別力あり・gate#1成立");
		} else if (r_real != ~0u) {
			m5_log("[DIAG-BB] gate#1 不成立：ビットバング検出が実在デバイスを ~0u と判定できず（begin()はCoreS3ブロックへ入れない）");
		} else {
			m5_log("[DIAG-BB] NOTE: negctrl も ~0u（識別力の実演に失敗・要確認）");
		}
	}

	/*  ---- 診断（1-5）：esp_rom_delay_us が QEMU で戻るか（I2C ビットタイミングの土台）---- */
	m5_log("[PC-ROM] esp_rom_delay_us(1000) 呼出し前");
	esp_rom_delay_us(1000U);
	m5_log("[PC-ROM] esp_rom_delay_us(1000) から復帰（ROM 遅延は QEMU で機能）");

	/*
	 *  ---- 診断 MUX-PRE（1-8・配線の verdict）----
	 *  begin() や DIAG-PID が SPI ピンを配線する「前」に，GPIO35/36/37 の IO_MUX
	 *  MCU_SEL と func_out_sel を pristine（ブート既定）状態で読む。ここまでの
	 *  positive control は SPI ピンを配線しない（PC-SPI は pins=-1，I2C 診断は 11/12）
	 *  ので 35/36/37 は未着手のはず。
	 *  verdict（advisor 指摘）：SCLK(36)/MOSI(37) の pristine MCU_SEL が 1(=GPIO
	 *    マトリクス) で「ない」なら，旧スタブでは FSPICLK/FSPID がパッドへ届かず，
	 *    これが getBoard()=0 の根本（仮説A 確定）。既に 1 なら仮説A は棄却され，
	 *    tri-state/OEN 等（仮説B）へ切替える。out_sel が既定 256(=SIG_GPIO_OUT) の
	 *    ままであることも「まだ配線されていない」ことの傍証（positive control の基準線）。
	 */
	{
		m5_log("[DIAG-MUX-PRE] SPI 配線前の GPIO35/36/37 pristine 状態（MCU_SEL/out_sel）:");
		m5diag_dump_out("[DIAG-MUX-PRE] GPIO36(SCLK):", 36);
		m5diag_dump_out("[DIAG-MUX-PRE] GPIO37(MOSI):", 37);
		m5diag_dump_out("[DIAG-MUX-PRE] GPIO35(MISO/DC):", 35);
		uint32_t ms36 = m5diag_mcu_sel(36);
		uint32_t ms37 = m5diag_mcu_sel(37);
		if (ms36 != (uint32_t)PIN_FUNC_GPIO || ms37 != (uint32_t)PIN_FUNC_GPIO) {
			m5_log("[DIAG-MUX-PRE] VERDICT: SCLK/MOSI の pristine MCU_SEL≠GPIO＝旧スタブは"
				   "FSPICLK/FSPID をパッドへ結べていない → 仮説A（IO_MUX未設定）が原因の可能性大");
		} else {
			m5_log("[DIAG-MUX-PRE] VERDICT: pristine で既に MCU_SEL=GPIO＝仮説A は棄却"
				   "（信号はマトリクスへ結ばれ得る）→ 別要因（tri-state/クロック/給電）へ");
		}
	}

	m5_log("[M5GFX] begin(): CoreS3 autodetect 開始（AXP2101/AW9523B を I2C 探索。"
		   "実機では両者とも応答あり／QEMU では応答無しでタイムアウト）");

	/*
	 *  停止位置判定の最重要ペア（即時出力）。
	 *    BEGIN-PRE が出て BEGIN-POST が出なければ → begin() の中で止まっている。
	 *    両方出れば                               → begin() は戻っており停止位置はその後。
	 *  1-10 まではこの判定が原理的に不可能だった（m5_log は logtask 経由＝全消失）。
	 */
	m5_wdt_dump("[WDT] display.begin() 直前の read-back:");

	/*
	 *  ==========================================================
	 *  1-13 positive control：周期ハンドラが「タスクのスピンを横取りできる」実証
	 *  ==========================================================
	 *  1-12 では arm が begin() 直前だったため、`[SPIN]` が 1 行も出なかった事実から
	 *    (A) begin() 中に割込みが止まっている
	 *    (B) 周期ハンドラがそもそも一度も発火していない（＝計装不良）
	 *  を区別できなかった。ここで **begin() を呼ぶ前に** 素のビジーウェイトで
	 *  数秒足踏みし、その間に `[HB]` が出ることを先に見せる。
	 *
	 *  dly_tsk ではなくビジーウェイトである点が本質。dly_tsk で待って戻って
	 *    きても言えるのは「tick は動く」までで、**CPU を離さないタスクを割込みが
	 *    横取りできる**ことの実証にはならない。本件が問うているのは後者である。
	 *    ここは begin() 内のスピンと同じ形（サービスコールを呼ばない純ループ）。
	 *  CCOUNT 直読で待つ（dly_tsk・HRT に依存しない）。
	 */
	/*  m5_log_now_ps は M5_DIAG_VERBOSE で自己ゲート済み（m5_diag.c:511-522）。
	 *  出力は既定で出ないが、PS/INTENABLE の**退避**は続くので [HB] が
	 *  「最後にタスク文脈で見えた PS」を出せる。よってここは残す。 */
	m5_log_now_ps("[PS] positive control 開始（begin() 前・タスク文脈）:");
#ifdef M5_DIAG_STAGE1
	/*
	 *  S6-c #3 是正（2026-07-21）：この 1-13 positive control を M5_DIAG_STAGE1 で
	 *  ゲートする。
	 *
	 *  【なぜ必要だったか】S6 の観測系修復は「段階1 の調査用診断は既定 OFF」に
	 *  仕分けたが、その網は m5_log()/m5_log_u32()（m5_cores3_eval.c:180-199 で
	 *  ゲート）に掛かる経路だけを捕まえる。ここは **m5_log_now() 直書き**だったため
	 *  網から漏れ、既定ビルドでも 2 行を出し続け、かつ **毎 run 4 秒を消費**していた
	 *  （実機 run のたびに 4 秒。S6-c の頻度計測のように同一イメージを複数回走らせる
	 *  作業では純粋な損失）。
	 *
	 *  【なぜ消さずに残すか】この PC は「CPU を離さないタスクを割込みが横取りできる」
	 *  ことの実証であり、1-12 の誤診（(A) 割込みが止まっている／(B) 周期ハンドラが
	 *  一度も発火していない、を区別できなかった）を解いた根拠そのものである。
	 *  -DM5_DIAG_STAGE1=ON で再実演できる形にして残す（doctrine: ソースは消さない）。
	 */
	m5_log_now("[PC-INT] >>>> ここから 4 秒ビジーウェイト（サービスコール無し）。"
			   "この間に [HB] が出れば「割込みはタスクのスピンを横取りできる」<<<<");
	{
		/*  CCOUNT は 32bit・160MHz なら約 26.8s でラップするので 4s は安全。 */
		uint32_t t0, now;
		__asm__ __volatile__ ("rsr %0, ccount" : "=a"(t0));
		do {
			__asm__ __volatile__ ("rsr %0, ccount" : "=a"(now));
		} while ((uint32_t)(now - t0) <
				 (uint32_t)(4U * (uint32_t)TOPPERS_S3_CPU_FREQ_MHZ * 1000U * 1000U));
	}
	m5_log_now("[PC-INT] <<<< ビジーウェイト終了。上に [HB] が 3〜4 行分あれば "
			   "positive control 成立（周期ハンドラは発火する）。無ければ計装不良で "
			   "「割込みが止まっている」という結論は成り立たない >>>>");
#endif /* M5_DIAG_STAGE1 */
#endif /* !TOPPERS_LX6_PROCEED_TO_KERNEL */

	m5_log_now("[NOW] >>>> display.begin() 呼出し直前 <<<<");
	m5_log_now_ps("[PS] begin() 呼出し直前（タスク文脈）:");

	static M5GFX display;
	m5_spin_probe_arm();		/* 以後 1s 毎に [SPIN] ダンプ（最大 20 回） */
	bool ok = display.begin();
	m5_spin_probe_disarm();		/* 復帰したら止める */

	m5_log_now("[NOW] <<<< display.begin() から復帰 >>>>");
	m5_log_now_ps("[PS] begin() 復帰直後（タスク文脈）:");
	m5_log_now_u32("[NOW] begin() 戻り値(1=ok,0=no panel)=", ok ? 1U : 0U);
	m5_log_now_u32("[NOW] getBoard()=", static_cast<unsigned int>(display.getBoard()));

	m5_log_u32("[M5GFX] begin() returned(1=ok,0=no panel)=", ok ? 1U : 0U);
	m5_log_u32("[M5GFX] getBoard()=", static_cast<unsigned int>(display.getBoard()));
	sum_board = static_cast<unsigned int>(display.getBoard());

#ifdef M5_DIAG_STAGE1
	/*
	 *  ---- 診断 BL（2026-07-30・「begin() は成功するのに画面が真っ暗」の切り分け）----
	 *
	 *  【何を測るか】begin() の後の AXP2101 の **バックライト関連レジスタ**を読み返す。
	 *    0x90 = LDOS ON/OFF control 0（**bit7 = DLDO1 enable**＝バックライト電源）
	 *    0x99 = DLDO1 電圧設定（M5GFX は brightness を ((b+641)>>5) に写像して書く。
	 *           既定 _brightness=127 なら **0x18**）
	 *
	 *  【なぜ要るか】経路は在る:
	 *    M5GFX の CoreS3 autodetect が 0x90=0xBF/0x94/0x95 を書き、Light_M5StackCoreS3 を装着
	 *    → LGFX_Device::init_impl が setBrightness(_brightness=127) を呼ぶ
	 *    → Light_M5StackCoreS3::setBrightness が 0x90 bit7 を ON にし 0x99 を書く。
	 *  それでも消灯している ⇒ **「書いたつもり」か「書けたが点かない」かを分ける**必要がある。
	 *  lgfx の i2c 系は戻り値を捨てる呼び方をしており、バスが死んでいても
	 *   **黙って無効化されるだけでエラーにならない**（同型の罠を m5/shim/m5_dlight.cpp が記録済み）。
	 *
	 *  【安全】**読み出しのみ。AXP2101 への書込みは 1 バイトもしない。**
	 *  【golden】本ブロックは M5_DIAG_STAGE1（既定 OFF）の中だけなので、
	 *   既定ビルド（= golden の像）は 1 バイトも変わらない。
	 *
	 *  【判定（先に書く）】
	 *    0x90 bit7 = 1 かつ 0x99 = 0x18 → 設定は入っている ⇒ 原因は AXP より先（パネル/回路/給電）
	 *    0x90 bit7 = 0                  → 書込みが効いていない ⇒ I2C 書込み経路が本命
	 *    そもそも読めない（has_error）   → I2C 経路自体が死んでいる ⇒ さらに手前
	 */
	{
		const int i2c_port = 1;			/* I2C_NUM_1（CoreS3 内部バス） */
		const int sda = 12, scl = 11;
		const uint32_t freq = 400000U;
		lgfx::i2c::init(i2c_port, sda, scl);
		auto r90 = lgfx::i2c::readRegister8(i2c_port, 0x34, 0x90, freq);
		auto r99 = lgfx::i2c::readRegister8(i2c_port, 0x34, 0x99, freq);
		auto raw = lgfx::i2c::readRegister8(i2c_port, 0x58, 0x10, freq);	/* AW9523 chipID=0x23（PC） */
		lgfx::i2c::release(i2c_port);

		m5_log("[DIAG-BL] begin() 後の AXP2101 バックライト系（read-only）:");
		m5_log_u32("[DIAG-BL] AW9523 chipID 読めたか(PC・期待1)=", raw.has_value() ? 1U : 0U);
		if (raw.has_value()) m5_log_u32("[DIAG-BL] AW9523 chipID(期待0x23)=", raw.value());
		m5_log_u32("[DIAG-BL] AXP 0x90 読めたか=", r90.has_value() ? 1U : 0U);
		if (r90.has_value()) {
			m5_log_u32("[DIAG-BL] AXP 0x90(LDO enable)=", r90.value());
			m5_log_u32("[DIAG-BL] AXP 0x90 bit7(DLDO1=バックライト電源・期待1)=",
					   (r90.value() & 0x80U) ? 1U : 0U);
		}
		m5_log_u32("[DIAG-BL] AXP 0x99 読めたか=", r99.has_value() ? 1U : 0U);
		if (r99.has_value()) m5_log_u32("[DIAG-BL] AXP 0x99(DLDO1 電圧・期待0x18)=", r99.value());

		if (r90.has_value() && (r90.value() & 0x80U) && r99.has_value() && r99.value() != 0U) {
			m5_log("[DIAG-BL] VERDICT: 設定は入っている（DLDO1 有効・電圧非0）"
				   "⇒ 消灯の原因は AXP より先（パネル駆動／バックライト回路／給電）");
		} else if (r90.has_value() && !(r90.value() & 0x80U)) {
			m5_log("[DIAG-BL] VERDICT: DLDO1 が無効のまま"
				   "⇒ setBrightness の I2C 書込みが効いていない（silent failure が本命）");
		} else {
			m5_log("[DIAG-BL] VERDICT: AXP2101 を読めない ⇒ I2C 経路自体を先に疑う");
		}
	}
#endif /* M5_DIAG_STAGE1 */

	/*
	 *  2026-08-01（LX6+M5+wifi合成構成トライ）：ここから1035行目までは
	 *  CoreS3固有の診断（AW9523 I2Cレジスタ直読・FSPID_IN_IDX/SPI2_HOST等
	 *  S3固有GPIOマトリクス信号名の直接使用）。classic ESP32のヘッダには
	 *  これらのシンボル自体が存在せずコンパイルできない（Codexレビューで
	 *  発見。design.md §10.6参照）。LX6ではこのブロックを丸ごとスキップする。
	 */
#ifndef TOPPERS_LX6_PROCEED_TO_KERNEL
	/*
	 *  ---- 診断 OD（1-10・B-1「スタブの open-drain 未解除」の直接検証）----
	 *  機序（実ソースで裏取り済み）:
	 *   1. M5GFX の CoreS3 autodetect は SPI 初期化「前」に GPIO35/36/37 を
	 *      pull-up probe する（M5GFX.cpp CoreS3 ブロックの command_mode_input_pullup×3）。
	 *   2. lgfx の pinMode は非 output モードで pad_driver=1（open-drain）を立て，復元しない
	 *      （lgfx/v1/platforms/esp32/common.cpp:460-462）。
	 *   3. 実 ESP-IDF の gpio_set_direction は非 OD モードで必ず gpio_od_disable するが
	 *      （esp_driver_gpio/src/gpio.c），本ポートのスタブ（m5_gpio_stub.c:38-54）は
	 *      pad_driver に触れない＝OD が残留する。
	 *  ⇒ SCLK(36)/MOSI(37) が OD のままパネル ID 読取に突入し，High 側が弱プルアップ頼みで
	 *     実効クロック/データがパネルへ届かない（1-7 の 0xffffff3f・dummy 不変と無矛盾）。
	 *  begin() 復帰「直後」に読む（この後の fresh Bus_SPI の init が状態を上書きし得るため）。
	 *  read-only（AXP2101 非関与）＝安全境界内。反証可能：0 なら B-1 は棄却される。
	 */
	{
		sum_od36 = m5diag_pad_driver(36);
		sum_od37 = m5diag_pad_driver(37);
		sum_od35 = m5diag_pad_driver(35);
		m5_log("[DIAG-OD] begin() 復帰直後の pad_driver（1=OpenDrain / 0=通常プッシュプル）:");
		m5_log_u32("[DIAG-OD] GPIO36(SCLK)    pad_driver=", sum_od36);
		m5_log_u32("[DIAG-OD] GPIO37(MOSI)    pad_driver=", sum_od37);
		m5_log_u32("[DIAG-OD] GPIO35(MISO/DC) pad_driver=", sum_od35);
		if (sum_od36 != 0U || sum_od37 != 0U) {
			m5_log("[DIAG-OD] VERDICT: B-1 確定 — SCLK/MOSI が open-drain のまま残留。"
				   "スタブ gpio_set_direction が実 IDF と違い OD を解除しないのが原因"
				   "（クロックゲート→FSPID_IN→MCU_SEL に続く実ドライバ手順欠落の4件目）");
		} else {
			m5_log("[DIAG-OD] VERDICT: B-1 棄却 — pad_driver=0（OD ではない）。"
				   "0xffffff3f の原因は別系統（静的ビット勘定／AW9523 出力経路へ回帰）");
		}
		/*  CS(GPIO3)：lgfx は pinMode(output) で駆動するため pad_driver=0 の見込み
		 *  （B-1 影響外の確認。read-back はほぼ無料なので同梱）。 */
		m5_log_u32("[DIAG-OD] GPIO3(CS) pad_driver(期待0)=",        m5diag_pad_driver(3));
		m5_log_u32("[DIAG-OD] GPIO3(CS) MCU_SEL(1=GPIO)=",          m5diag_mcu_sel(3));
		m5_log_u32("[DIAG-OD] GPIO3(CS) GPIO_OUT bit3(1=deassert)=", (REG_READ(GPIO_OUT_REG) >> 3) & 1u);
		m5_log_u32("[DIAG-OD] GPIO3(CS) GPIO_ENABLE bit3(期待1)=",   (REG_READ(GPIO_ENABLE_REG) >> 3) & 1u);
	}

	/*
	 *  ---- B-2 対策（1-10）：検出成功後に SPI の DMA 経路を全面封鎖する ----
	 *
	 *  【問題】M5GFX の CoreS3 autodetect は bus_cfg.dma_channel = SPI_DMA_CH_AUTO(3) を渡す
	 *  （M5GFX.cpp:1430）。本ポートは **GDMA のクロック投入も割当もしていない**
	 *  （m5_spi_bus_stub.c は dma_chan を受け取るだけ）。
	 *
	 *  【機序（lgfx 実ソースで確認）】DMA 経路に入るか否かの門は **`_cfg.dma_channel` ただ一つ**
	 *  （Bus_SPI.cpp:569 writePixels / :701 writeBytes / :883 addDMAQueue / :1068 readBytes /
	 *   :1256 _setup_dma_desc_links）。`search_dma_out_ch()`（common.cpp:344-368）の戻り値は
	 *  レジスタアドレスを決めるだけで門には関与しない。S3 は SOC_GDMA_SUPPORTED のため
	 *  config() 側の初期化分岐（Bus_SPI.cpp:155-165）は空で，`_spi_dma_out_link_reg` の既定値は
	 *  Bus_SPI.hpp:195,199 の **nullptr**。これを埋めるのは init() の
	 *  `if (assigned_dma_ch >= 0)`（Bus_SPI.cpp:220-228）だけ。したがって：
	 *    - 検出**失敗**(-1) → nullptr のまま → **アドレス 0 への書込み（StoreProhibited）**
	 *    - 検出**成功**(GDMA 未クロックでの誤ヒット) → 実 GDMA レジスタを掴むが未クロックで
	 *      データが供給されず **SPI_USR が落ちず wait_spi() で無限ハング**
	 *  ⇒ どちらに転んでも壊れる。到達点は writeBytes(>64B) の
	 *    **Bus_SPI.cpp:720** `*spi_dma_out_link_reg = 0;`（718 は別行＝要注意）。
	 *  これは潜在バグではなく **現行バグ**（getBoard()=0 に隠れていただけ）。塗りつぶしは
	 *    writePixels の 2 チャンク目（128B）で必ず DMA 経路に入る。
	 *
	 *  【対策】`Bus_SPI::config()` は public かつ冪等（Bus_SPI.cpp:146-188 は _cfg 代入と
	 *  レジスタ/マスク再計算のみで `_inited` を触らず init() 再実行も不要）。begin() 完了後に
	 *  dma_channel=0 へ差し替えれば上記5経路すべてが CPU FIFO 経路へ倒れる。
	 *  M5GFX/M5Unified submodule は **無改変**のまま（公開 API のみ使用）。
	 *  将来 GDMA を実装したらこのブロックを削るだけで DMA 化へ戻せる。
	 */
	m5_log_now("[NOW] 段階: DIAG-OD 完了 → DIAG-DMA（DMA 経路封鎖）へ");
	if (ok) {
		lgfx::v1::Panel_Device *panel = display.getPanel();
		lgfx::v1::IBus *bus = (panel != nullptr) ? panel->getBus() : nullptr;
		if (bus != nullptr && bus->busType() == lgfx::v1::bus_type_t::bus_spi) {
			auto *sbus = static_cast<lgfx::v1::Bus_SPI *>(bus);
			auto bcfg = sbus->config();			/* 値コピー（getter は const&） */
			m5_log_u32("[DIAG-DMA] begin() 後の bus dma_channel(3=AUTO)=",
					   static_cast<unsigned int>(bcfg.dma_channel));
			bcfg.dma_channel = 0;				/* DMA 経路を全面封鎖＝CPU FIFO へ */
			sbus->config(bcfg);
			m5_log_u32("[DIAG-DMA] 封鎖後 dma_channel(期待0)=",
					   static_cast<unsigned int>(sbus->config().dma_channel));
			m5_log("[DIAG-DMA] OK: GDMA 未実装のため DMA 経路を封鎖（CPU FIFO 経路で描画）");
		} else {
			m5_log("[DIAG-DMA] NOTE: SPI バスを取得できず dma_channel を封鎖できなかった"
				   "（描画で DMA 経路に入る恐れ＝要確認）");
		}
	}

	/*
	 *  ---- 診断 C（1-7・in-situ 測定：begin() は電源投入ブロックへ到達したか）----
	 *  M5GFX の CoreS3 ブロックは gate #1（ビットバング検出）+ gate #2（AW9523 reg0x10==0x23）を
	 *  通過した「後」，SPI パネル ID 読取（gate #3）の「前」に AW9523B の CONFIG を書く
	 *  （M5GFX.cpp:1471-1473: reg0x04=0x18 / reg0x05=0x0C / reg0x11=0x10）。gate #3 失敗時も
	 *  この書込みは残る（reset 既定 0xFF/0xFF/0x00 と相違＝良い弁別子）。begin() 復帰後に
	 *  read-only で読み返すことで「begin() が in-situ で gate #1+#2 を通過したか」を**推測でなく実測**する。
	 *   - 一致（0x18/0x0C/0x10）→ begin() は電源投入ブロック到達＝gate#1+#2 通過→残る失敗は gate#3(SPI パネルID/MISO)
	 *   - 既定のまま       → begin() は gate#1 か gate#2 で bail（診断A/Bで機構を切り分け）
	 *  AW9523B の read のみ（AXP2101 非関与・書込み無し）＝安全境界内。
	 *
	 *  1-16 修正：**検出に成功した場合はこのブロックを丸ごとスキップする**。
	 *  本ブロックは `getBoard()=0`（検出失敗）を切り分けるための道具であり、
	 *  内部で **独自の `lgfx::Bus_SPI` を生成して `init()`／`release()` する**。
	 *  `Bus_SPI::release()` は SPI ピンに `gpio_reset_pin()` を掛ける
	 *  （`M5GFX/src/lgfx/v1/platforms/esp32/Bus_SPI.cpp:244`）ため、
	 *  **begin() が構成した表示用バスのピン設定を破壊する**。さらに DIAG-LOOP は
	 *  GPIO マトリクスを張り替える。その結果、検出成功後に本ブロックを通すと
	 *  **後続の描画がパッドに一切出ず「バックライトは点くが画面は真っ黒」**になる
	 *  （1-16 実機で実証：`begin() returned=1` / `getBoard()=0x0a` / `panel width=320` かつ
	 *   `段階1 AC: LCD へ…描画` まで到達しているのに表示が出なかった）。
	 *  ⇒ 検出失敗時（`!ok`）のみ実行する。
	 */
	if (!ok) {
		const int i2c_port = 1;
		const uint32_t freq = 400000U;
		lgfx::i2c::init(i2c_port, 12, 11);
		auto r04 = lgfx::i2c::readRegister8(i2c_port, 0x58, 0x04, freq);	/* 期待 0x18（既定0xFF） */
		auto r05 = lgfx::i2c::readRegister8(i2c_port, 0x58, 0x05, freq);	/* 期待 0x0C（既定0xFF） */
		auto r11 = lgfx::i2c::readRegister8(i2c_port, 0x58, 0x11, freq);	/* 期待 0x10（既定0x00） */
		/*  1-10（1-9 申し送り#1）：出力ポートレジスタ 0x02(P0)/0x03(P1) を read-only で確認。
		 *  M5GFX の CoreS3 ブロックはここへ「パネル給電/RST 解放」を含む値を書く（probe 結果で
		 *  VBUS 5V boost 分岐＝2 通り）。RST 解放が未成立なら「AW9523 出力書込み経路の欠落」＝
		 *  ソフトで詰められる真因へ回帰する（＝候補1 の直接証拠）。read のみ＝安全境界内。 */
		auto r02 = lgfx::i2c::readRegister8(i2c_port, 0x58, 0x02, freq);	/* P0 出力（期待 0x05 or 0x07） */
		auto r03 = lgfx::i2c::readRegister8(i2c_port, 0x58, 0x03, freq);	/* P1 出力（期待 0x03 or 0x83） */
		lgfx::i2c::release(i2c_port);

		if (r04.has_value()) m5_log_u32("[DIAG-RB] AW9523 reg0x04(期待0x18/既定0xFF)=", r04.value());
		if (r05.has_value()) m5_log_u32("[DIAG-RB] AW9523 reg0x05(期待0x0C/既定0xFF)=", r05.value());
		if (r11.has_value()) m5_log_u32("[DIAG-RB] AW9523 reg0x11(期待0x10/既定0x00)=", r11.value());
		if (r02.has_value()) m5_log_u32("[DIAG-RB] AW9523 reg0x02 P0出力(期待0x05/0x07)=", r02.value());
		if (r03.has_value()) m5_log_u32("[DIAG-RB] AW9523 reg0x03 P1出力(期待0x03/0x83)=", r03.value());
		if (r02.has_value()) sum_aw02 = r02.value();
		if (r03.has_value()) sum_aw03 = r03.value();
		if (r04.has_value()) sum_aw04 = r04.value();
		if (r05.has_value()) sum_aw05 = r05.value();
		if (r11.has_value()) sum_aw11 = r11.value();
		{
			/*  期待ビットが立っているか（両分岐に共通のビットのみを判定に使う）。 */
			bool p0_ok = r02.has_value() && ((r02.value() & 0x05U) == 0x05U);
			bool p1_ok = r03.has_value() && ((r03.value() & 0x03U) == 0x03U);
			if (p0_ok && p1_ok) {
				m5_log("[DIAG-RB] OUT-OK: AW9523 出力に期待ビットが着地＝パネル給電/RST 解放は成立"
					   "（＝候補1「AW9523 出力書込み経路の欠落」は棄却。読取側＝B-1 の線が残る）");
			} else {
				m5_log("[DIAG-RB] OUT-NG: AW9523 出力の期待ビットが立っていない＝パネル給電/RST が"
					   "解放されていない可能性（＝真因が読取側でなく出力書込み経路にある）");
			}
		}
		bool reached = r04.has_value() && r04.value() == 0x18
		            && r05.has_value() && r05.value() == 0x0C
		            && r11.has_value() && r11.value() == 0x10;
		if (reached) {
			m5_log("[DIAG-RB] 測定: begin() は電源投入ブロック到達済＝gate#1+#2 通過→getBoard()=0 の原因は gate#3(SPIパネルID/MISO読取)");
		} else {
			m5_log("[DIAG-RB] 測定: AW9523 CONFIG が書換わっていない＝begin() は gate#1 か gate#2 で bail（診断A/B参照）");
		}

		/*
		 *  ---- 診断 D（1-7 run3・gate#3 の生値を観測）----
		 *  begin() 内 `_read_panel_id(bus_spi, GPIO_NUM_3)`（M5GFX.cpp:1491,745）を，CoreS3 の
		 *  Bus_SPI 設定（MOSI=37/MISO=35/SCLK=36/DC=35・3線・freq_read=16MHz）で忠実に再現し，
		 *  読み取った生 32bit 値をログする。begin() は gate#3 失敗時も AXP LDO(0x90=0xBF)を落とさ
		 *  ないため LCD 給電は継続（AXP へは書込まない＝安全）。fresh Bus_SPI を config()+init()
		 *  して自作スタブの muxing（今回の FSPID_IN 追加含む）を張り直してから読むので忠実。
		 *  期待: 下位バイト==0xE3（ILI9342）。
		 *   - 0x000000 → D 線 low サンプル/入力未達，0xFFFFFF → フロート，
		 *   - 0xE3 が下位以外に居る → dummy/整列ずれ（読取はほぼ機能），
		 *   - もっともらしいが誤り → クロック/タイミング。
		 */
		{
			const int cs_pin = 3;			/* CoreS3 LCD CS = GPIO3 */
			lgfx::Bus_SPI bus;
			auto bcfg = bus.config();
			bcfg.spi_host  = SPI2_HOST;
			bcfg.pin_mosi  = 37;
			bcfg.pin_miso  = 35;
			bcfg.pin_sclk  = 36;
			bcfg.pin_dc    = 35;
			bcfg.spi_mode  = 0;
			bcfg.spi_3wire = true;
			bcfg.freq_write = 40000000;
			bcfg.freq_read  = 16000000;
			bcfg.dma_channel = 0;			/* DMA 無し（スタブは CPU 転送のみ） */
			bus.config(bcfg);
			bus.init();

			/*
			 *  ---- 診断 MUX-POST（1-8・修正が着地したことの positive control）----
			 *  bus.init() は spi::init→spi_bus_initialize（=1-8 修正後スタブ）を通る。
			 *  ここで GPIO35/36/37 の配線を読み戻す。DIAG-MUX-PRE との差分:
			 *   - MCU_SEL 36/37 が pristine≠1 → 1(GPIO) に変化していれば「修正が着地」した
			 *     positive control（pristine が既に 1 なら MCU_SEL に差は出ないが，
			 *     out_sel が 256→101/103 に変わる差分が read-back の識別力を担保する）。
			 *   - func_out_sel: 36→101(FSPICLK)/37→103(FSPID) を期待。
			 *   - 入力: FSPID_IN(103) の入力元が 37，FSPIQ_IN(102) が 35 を期待。
			 */
			m5_log("[DIAG-MUX-POST] bus.init() 後（1-8 修正スタブ通過）の配線読み戻し:");
			m5diag_dump_out("[DIAG-MUX-POST] GPIO36(SCLK,期待out_sel=101):", 36);
			m5diag_dump_out("[DIAG-MUX-POST] GPIO37(MOSI,期待out_sel=103):", 37);
			m5diag_dump_out("[DIAG-MUX-POST] GPIO35(MISO/DC):", 35);
			m5diag_dump_in ("[DIAG-MUX-POST] FSPID_IN(103,期待元GPIO=37):", FSPID_IN_IDX);
			m5diag_dump_in ("[DIAG-MUX-POST] FSPIQ_IN(102,期待元GPIO=35):", FSPIQ_IN_IDX);
			{
				bool routed = m5diag_mcu_sel(36) == (uint32_t)PIN_FUNC_GPIO
				           && m5diag_mcu_sel(37) == (uint32_t)PIN_FUNC_GPIO
				           && (REG_READ(GPIO_FUNC0_OUT_SEL_CFG_REG + 36u * 4u) & GPIO_FUNC0_OUT_SEL_V) == (uint32_t)FSPICLK_OUT_IDX
				           && (REG_READ(GPIO_FUNC0_OUT_SEL_CFG_REG + 37u * 4u) & GPIO_FUNC0_OUT_SEL_V) == (uint32_t)FSPID_OUT_IDX;
				if (routed) {
					m5_log("[DIAG-MUX-POST] OK: SCLK/MOSI とも MCU_SEL=GPIO かつ out_sel=FSPICLK/FSPID＝"
						   "信号がパッドへ結線済（修正着地）");
				} else {
					m5_log("[DIAG-MUX-POST] NOTE: 期待配線に一致せず（上の生値で切り分け）");
				}
			}

			/*  _read_panel_id 相当（cmd=0x04 RDDID, dummy_read_bit=1）。 */
			auto read_id = [&](uint32_t cmd, uint8_t dummy) -> uint32_t {
				bus.beginTransaction();
				lgfx::pinMode(cs_pin, lgfx::pin_mode_t::output);
				lgfx::gpio_hi(cs_pin);
				bus.writeCommand(0, 8);
				bus.wait();
				lgfx::gpio_lo(cs_pin);
				bus.writeCommand(cmd, 8);
				bus.beginRead(dummy);
				/*  1-10（1-8 計画の積み残し）：読取相へ切替わった直後の分周設定を採取。
				 *  freq_read=16MHz が実際にクロックレジスタへ着地しているかの確認
				 *  （最初の呼出し＝実 CoreS3 と同じ dummy=1 の値のみ保持）。 */
				if (sum_clk_rd == 0xDEADBEEFu) { sum_clk_rd = REG_READ(SPI_CLOCK_REG(2)); }
				uint32_t r = bus.readData(32);
				bus.endTransaction();
				lgfx::gpio_hi(cs_pin);
				return r;
			};

			uint32_t id_d1 = read_id(0x04, 1);	/* CoreS3 が実際に使う呼出し */
			uint32_t id_d0 = read_id(0x04, 0);	/* dummy=0（整列切り分け用） */
			bus.release();
			sum_id_d1 = id_d1;
			sum_id_d0 = id_d0;
			m5_log_u32("[DIAG-PID] beginRead 直後 SPI_CLOCK_REG(2)=", sum_clk_rd);

			m5_log_u32("[DIAG-PID] _read_panel_id(cmd=0x04,dummy=1) raw32=", id_d1);
			m5_log_u32("[DIAG-PID]   下位バイト(期待0xE3)=", id_d1 & 0xFFU);
			m5_log_u32("[DIAG-PID] _read_panel_id(cmd=0x04,dummy=0) raw32=", id_d0);
			if ((id_d1 & 0xFFU) == 0xE3U) {
				m5_log("[DIAG-PID] OK: パネルID 0xE3 検出（ILI9342）＝SPI 読取経路は機能");
			} else if (id_d1 == 0x00000000U && id_d0 == 0x00000000U) {
				m5_log("[DIAG-PID] 生値=0：D線 low/入力未達（サンプル pin か OE か入力信号）");
			} else if ((id_d1 & 0x00FFFFFFU) == 0x00FFFFFFU) {
				m5_log("[DIAG-PID] 生値=0xFFFFFF：フロート（何も駆動していない）");
			} else {
				m5_log("[DIAG-PID] 生値は 0/0xFF 以外＝部分的にデータあり（整列/タイミング/pin を要検討）");
			}

			/*
			 *  ---- 診断 LOOP（1-9・decoupled 読取経路 positive control。advisor 設計）----
			 *  gate#3 の SIO 読取が 0xffffff3f 不変（1-7/1-8）・routing は register で正しい
			 *  （1-8）。残る問い＝「読取経路（SCLK+サンプル+シフト+W0 キャプチャ）自体が
			 *  既知レベルを忠実に運ぶか」を，パネル応答から切り離して検証する。
			 *  AXP2101/パネルに一切触れない：CS(GPIO3) は deassert のまま（パネルはバスを
			 *    無視），(A) の入力は GPIO マトリクス定数（外部パッド非駆動），(B) の pad 駆動は
			 *    plain GPIO（周辺器非駆動＝contention 無し）。すべて read-only／自己完結。
			 *
			 *  1-7 の FSPID_IN 配線は「前後で raw 値が変わったか」を採取しておらず（raw は
			 *    run3＝配線後のみ），SIO が FSPID_IN(GPIO37) と FSPIQ_IN(GPIO35) の**どちらを
			 *    サンプルするか**は未確定（候補γ）。テスト(A)がこれを自己同定する。
			 *
			 *  (A) 2入力定数テスト（候補γ解決＋core PC）:
			 *      FSPID_IN(103)←CONST_ONE(0x38) かつ FSPIQ_IN(102)←CONST_ZERO(0x3C) を同時強制
			 *      → 32bit SIO 読取。W0=0xFFFFFFFF ⇒ SIO は FSPID_IN(37) をサンプル／
			 *      0x00000000 ⇒ FSPIQ_IN(35)。定数を入替（FSPID←ZERO/FSPIQ←ONE）して W0 が
			 *      反転すれば「サンプル線が定数に追従＝読取経路が既知レベルを忠実に運ぶ」
			 *      positive control（反転しない＝同値なら経路そのものが死＝要スタブ修正）。
			 *  (B) パッド込みテスト（サンプル線のパッド入力バッファ）:
			 *      (A) で判明した pin を SIG_GPIO_OUT(256=plain GPIO)で hi/lo 駆動し，入力信号
			 *      ←同 pin で 32bit 読取。distinct 正答＝パッド込み読取経路も健全。
			 *  各 override 後に func_in_sel を読み返し，レバー着地を確認（instrument PC）。
			 */
			{
				/*  1回の SIO 32bit 読取（DIAG-PID の read_id と同型・writeCommand 無し・
				 *  CS は deassert 維持）。beginRead(0) は dummy 無しの純読取セットアップ。 */
				auto sio_read32 = [&]() -> uint32_t {
					bus.beginTransaction();
					lgfx::gpio_hi(cs_pin);			/* CS deassert 維持（パネル無視） */
					bus.beginRead(0);
					uint32_t r = bus.readData(32);
					bus.endRead();
					bus.endTransaction();
					lgfx::gpio_hi(cs_pin);
					return r;
				};

				/*  ---- (A) 2入力定数テスト ---- */
				esp_rom_gpio_connect_in_signal(GPIO_MATRIX_CONST_ONE_INPUT,  FSPID_IN_IDX, false);
				esp_rom_gpio_connect_in_signal(GPIO_MATRIX_CONST_ZERO_INPUT, FSPIQ_IN_IDX, false);
				m5_log("[DIAG-LOOP] (A1) FSPID_IN<-CONST_ONE(0x38) / FSPIQ_IN<-CONST_ZERO(0x3C):");
				m5diag_dump_in("[DIAG-LOOP]   FSPID_IN(103):", FSPID_IN_IDX);
				m5diag_dump_in("[DIAG-LOOP]   FSPIQ_IN(102):", FSPIQ_IN_IDX);
				uint32_t capA1 = sio_read32();
				m5_log_u32("[DIAG-LOOP] (A1) SIO read32 (FSPID=1,FSPIQ=0) W0=", capA1);

				esp_rom_gpio_connect_in_signal(GPIO_MATRIX_CONST_ZERO_INPUT, FSPID_IN_IDX, false);
				esp_rom_gpio_connect_in_signal(GPIO_MATRIX_CONST_ONE_INPUT,  FSPIQ_IN_IDX, false);
				uint32_t capA2 = sio_read32();
				m5_log_u32("[DIAG-LOOP] (A2) SIO read32 (FSPID=0,FSPIQ=1) W0=", capA2);

				int sampled_pin = -1;			/* SIO がサンプルするパッド */
				uint32_t sampled_in_sig = 0U;
				if (capA1 == 0xFFFFFFFFu && capA2 == 0x00000000u) {
					sampled_pin = 37; sampled_in_sig = FSPID_IN_IDX;
					m5_log("[DIAG-LOOP] (A) VERDICT: SIO は FSPID_IN(GPIO37) をサンプル・"
						   "定数に追従＝読取経路(SCLK+サンプル+W0)は健全（スタブの D 入力配線は正しい）");
				} else if (capA1 == 0x00000000u && capA2 == 0xFFFFFFFFu) {
					sampled_pin = 35; sampled_in_sig = FSPIQ_IN_IDX;
					m5_log("[DIAG-LOOP] (A) VERDICT: SIO は FSPIQ_IN(GPIO35) をサンプル・"
						   "定数に追従＝読取経路は健全。候補γ確定：SIO 読取は D(37) でなく Q(35) を"
						   "サンプルする＝スタブは GPIO35 を FSPID_IN 相当に配線すべき（要修正）");
				} else {
					m5_log("[DIAG-LOOP] (A) VERDICT: W0 が定数の反転にならない"
						   "（capA1/capA2 が ~0/0 の対にならない）＝読取経路そのものが既知レベルを"
						   "運べていない→SCLK/サンプル段の未完（要スタブ修正）");
				}

				/*  ---- (B) パッド込みテスト（サンプル線が判明した場合のみ）---- */
				if (sampled_pin == 37) {
					/*  pin37 を plain GPIO 出力で駆動（周辺器出力は切離＝contention 無し），
					 *  入力バッファ有効（INPUT_OUTPUT）で FSPID_IN←37 を復帰。DC は 35 なので
					 *  beginRead 内 dc_control(35) と衝突しない。 */
					gpio_set_direction((gpio_num_t)sampled_pin, GPIO_MODE_INPUT_OUTPUT);
					esp_rom_gpio_connect_out_signal((uint32_t)sampled_pin, SIG_GPIO_OUT_IDX, false, false);
					esp_rom_gpio_connect_in_signal((uint32_t)sampled_pin, sampled_in_sig, false);
					m5_log_u32("[DIAG-LOOP] (B) pad self-drive on GPIO", (unsigned)sampled_pin);
					m5diag_dump_in("[DIAG-LOOP]   sampled in_sig src:", (int)sampled_in_sig);

					lgfx::gpio_hi(sampled_pin);
					uint32_t capB1 = sio_read32();
					lgfx::gpio_lo(sampled_pin);
					uint32_t capB0 = sio_read32();
					m5_log_u32("[DIAG-LOOP] (B) pad=HIGH W0=", capB1);
					m5_log_u32("[DIAG-LOOP] (B) pad=LOW  W0=", capB0);
					if (capB1 == 0xFFFFFFFFu && capB0 == 0x00000000u) {
						m5_log("[DIAG-LOOP] (B) VERDICT: パッド入力バッファ込みの読取経路も distinct 正答"
							   "＝パッド経由の読取も健全→残る未応答はパネル側（配線/給電/コマンド）");
					} else {
						m5_log("[DIAG-LOOP] (B) VERDICT: パッド駆動値が W0 に忠実に載らない"
							   "＝パッド入力バッファ/方向切替(OEN)に問題（候補：方向切替）");
					}
				} else if (sampled_pin == 35) {
					m5_log("[DIAG-LOOP] (B) skip: サンプル線が GPIO35(=DC 共有)。plain GPIO 駆動が"
						   "beginRead 内 dc_control(35) と衝突するため (B) は非実施（(A) で γ 確定済＝"
						   "スタブの D 入力配線が根本原因の疑い濃厚）");
				} else {
					m5_log("[DIAG-LOOP] (B) skip: (A) がサンプル線を同定できず（読取経路そのものが不健全）");
				}

				/*
				 *  スタブ既定の muxing へ復帰（hygiene）。
				 *  1-10 修正（レビュー D-6）：(B) は pin37 の **出力**を SIG_GPIO_OUT へ
				 *  差し替える（612行）が，従来はここで **入力側しか戻していなかった**。
				 *  出力を戻さないと以降この bus の SPI 書込みがパッドへ出ない（＝段階1 の
				 *  描画が無音で失敗する）。各 run は再 init するため過去データへの影響は無いが，
				 *  同一 run 内で描画へ進む今後は必須。
				 */
				esp_rom_gpio_connect_out_signal(37, FSPID_OUT_IDX, false, false);
				esp_rom_gpio_connect_in_signal(37, FSPID_IN_IDX, false);
				esp_rom_gpio_connect_in_signal(35, FSPIQ_IN_IDX, false);
			}
		}
	}
#endif /* !TOPPERS_LX6_PROCEED_TO_KERNEL */
	if (ok) {
		/*
		 *  ---- 段階1 AC（1-10）：LCD へ文字＋図形を描く ----
		 *  AC: (i) USJ に FMP3 バナー，(ii) LCD に "FMP3 on CoreS3" ＋矩形/円，
		 *      (iii) 60 秒運転でハング/例外なし（下の liveness ループ）。
		 *  DMA は上で封鎖済（CPU FIFO 経路）。fillScreen/fillRect/drawString とも
		 *    writePixels/writeBytes を通るが，dma_channel=0 のため DMA 分岐に入らない。
		 */
		m5_log_now("[NOW] 段階: 描画開始（fillScreen/fillRect/drawString・CPU FIFO 経路）");
		m5_log_now_u32("[NOW]   panel width=",  static_cast<unsigned int>(display.width()));
		m5_log_now_u32("[NOW]   panel height=", static_cast<unsigned int>(display.height()));
		m5_log_u32("[M5GFX] panel width=",  static_cast<unsigned int>(display.width()));
		m5_log_u32("[M5GFX] panel height=", static_cast<unsigned int>(display.height()));

		display.startWrite();
		m5_log_now("[NOW]   startWrite 完了 → fillScreen（最初の大量転送・DMA 封鎖の実効確認点）");
		display.fillScreen(0x0000);						/* 黒でクリア */
		m5_log_now("[NOW]   fillScreen 完了 → fillRect/drawRect");
		display.fillRect(8, 8, display.width() - 16, 40, 0x001F);	/* 青の帯 */
		display.drawRect(4, 4, display.width() - 8, display.height() - 8, 0xFFFF);	/* 白枠 */
		m5_log_now("[NOW]   矩形描画完了 → 文字描画（フォント展開＝operator new を通る）");
		display.setTextColor(0xFFFF);
		display.setTextSize(2);
		display.setCursor(18, 20);
		display.print("FMP3 on CoreS3");
		display.setTextSize(1);
		display.setCursor(18, 60);
		display.print("TOPPERS/FMP3 + M5GFX (no FreeRTOS)");
		display.fillCircle(60,  display.height() - 60, 28, 0xF800);	/* 赤 */
		display.fillCircle(140, display.height() - 60, 28, 0x07E0);	/* 緑 */
		display.fillCircle(220, display.height() - 60, 28, 0xFFE0);	/* 黄 */
		display.drawCircle(140, display.height() - 60, 40, 0xFFFF);
		display.endWrite();
		m5_log_now("[NOW] 段階: 描画完了（endWrite まで到達）");
		m5_log("[M5GFX] 段階1 AC: LCD へ文字＋矩形＋円を描画（DMA 封鎖・CPU FIFO 経路）");
	} else {
		m5_log("[M5GFX] CoreS3 パネル未検出（getBoard()=0）— QEMU では I2C 応答が無いため想定内だが，"
			   "実機では異常（原因は上の DIAG-* を参照）。クラッシュせず復帰はしている");
	}

	/*
	 *  2026-08-01（LX6+M5+wifi合成構成トライ）：RECAPは668行目付近で除外した
	 *  診断ブロックの`sum_od36`等をまとめて再出力するだけなので、同じ理由で
	 *  LX6では除外する（design.md §10.6参照）。
	 */
#ifndef TOPPERS_LX6_PROCEED_TO_KERNEL
	/*
	 *  ---- 末尾再掲（1-10・USJ reopen ギャップ対策の保険）----
	 *  実機 USJ は書込み直後の再列挙で行頭側のログを落とすことがある（1-8/1-9 で 2 run 連続。
	 *  1-8 run1 は「34 messages are lost」で DIAG-MUX-PRE が丸ごと欠落した）。ホスト接続が
	 *  確実に確立した後に，判定に必要な値だけをまとめて再出力する。純粋な再出力（レジスタ/
	 *  AXP 非関与・新たな測定はしない）＝安全かつ結論に影響しない。
	 */
	for (int i = 0; i < 10; ++i) { esp_rom_delay_us(100000U); }	/* ~1.0s */
	m5_log("==== [RECAP] 重要診断の再掲（USJ 欠落対策・値は上記と同一）====");
	m5_log_u32("[RECAP] getBoard()(0=未検出)=",            sum_board);
	m5_log_u32("[RECAP] pad_driver GPIO36(SCLK)=",         sum_od36);
	m5_log_u32("[RECAP] pad_driver GPIO37(MOSI)=",         sum_od37);
	m5_log_u32("[RECAP] pad_driver GPIO35(MISO/DC)=",      sum_od35);
	m5_log_u32("[RECAP] AW9523 0x02 P0出力(期待0x05/0x07)=", sum_aw02);
	m5_log_u32("[RECAP] AW9523 0x03 P1出力(期待0x03/0x83)=", sum_aw03);
	m5_log_u32("[RECAP] AW9523 0x04(期待0x18)=",           sum_aw04);
	m5_log_u32("[RECAP] AW9523 0x05(期待0x0C)=",           sum_aw05);
	m5_log_u32("[RECAP] AW9523 0x11(期待0x10)=",           sum_aw11);
	m5_log_u32("[RECAP] DIAG-PID raw32 dummy=1=",          sum_id_d1);
	m5_log_u32("[RECAP] DIAG-PID 下位バイト(期待0xE3)=",    sum_id_d1 & 0xFFU);
	m5_log_u32("[RECAP] DIAG-PID raw32 dummy=0=",          sum_id_d0);
	m5_log_u32("[RECAP] beginRead 直後 SPI_CLOCK_REG(2)=",  sum_clk_rd);
	if (sum_od36 != 0U || sum_od37 != 0U) {
		m5_log("[RECAP] VERDICT: B-1 確定（SCLK/MOSI が open-drain 残留）→ スタブの"
			   " gpio_set_direction に OD 解除を追加して再測定（run B）");
	} else if (sum_od36 == 0U && sum_od37 == 0U) {
		m5_log("[RECAP] VERDICT: B-1 棄却（pad_driver=0）→ AW9523 出力(0x02/0x03)の判定と"
			   " 0xffffff3f の静的ビット勘定へ回帰");
	}
	m5_log("==== [RECAP] ここまで ====");
#endif /* !TOPPERS_LX6_PROCEED_TO_KERNEL */

	/*
	 *  ---- 段階1 AC (iii)：60 秒 liveness（1-10）----
	 *  「ハング/例外が無い」を**出力の不在**で示すのは positive control にならないので，
	 *  10 秒ごとにハートビートを出し，パネル検出時は画面のカウンタも更新する
	 *  （＝CPU FIFO 経路の描画を繰り返し叩いて生存を能動的に実演する）。
	 *  60 秒を超えて固まればハートビートが途切れるので，欠落＝異常と判定できる。
	 */
	{
#ifdef M5_QEMU_HARNESS
		/*  QEMU ハーネス短縮：2 拍 × 1s。esp_rom_delay_us は CCOUNT ビジー
		 *  ウェイトで QEMU では実時間の ~4-5 倍のウォールクロックを食うため、
		 *  60 秒版は採取窓（数分）を要して合否判定が事実上取れない。
		 *  「ハートビートが所定回数出て、その後 begin()後の経路が復帰する」という
		 *  検証の骨格は拍数を減らしても保たれる（実機 AC (iii) の 60 秒運転は
		 *  seam ビルド側で従来どおり実施される＝M5_QEMU_HARNESS 未定義）。 */
		const int beats = 2;					/* 1s × 2 = 2s（QEMU） */
		const int subdiv = 10;					/* 100ms × 10 = 1s */
#elif defined(M5_FAST_BOOT)
		/*
		 *  M5_FAST_BOOT（2026-07-25 追加・opt-in・既定 OFF）
		 *
		 *  【なぜ要るか】カメラ表示（P-1-1）を実機で目視するには `[CAMDRAW]` の窓まで
		 *  **起動から約 95 秒**待つ必要があり、**そのうち 60 秒が本ループ**だった
		 *  （実測 `非公開作業記録/20260722-evidence/p11b-camdraw.log` の HB 通番）。
		 *  カメラの確認をするたびに 60 秒待つのは、本ループが検証している対象
		 *  （段階1 AC(iii)＝60 秒ハングしないこと）と**無関係な待ち時間**である。
		 *
		 *  【何を保ち、何を捨てるか】
		 *   - 保つ: 「ハートビートが所定回数出て、その後 begin() 後の経路が復帰する」
		 *     という**検証の骨格**（QEMU 短縮版と同じ論法。:1002-1007）。
		 *   - 捨てる: **60 秒という時間の長さ**そのもの。したがって
		 *     **`M5_FAST_BOOT` ビルドは段階1 AC(iii) の合格を主張できない。**
		 *     非退行の基準（`[S6A] 60s 完走`）を採るときは**既定ビルドを使うこと。**
		 *
		 *  既定 OFF。既定ビルドのバイト列は 1 バイトも変わらない（本ブロックは
		 *    `#elif` なので未定義時は従来の `#else` へ落ちる）。
		 */
		const int beats = 1;					/* 5s × 1 = 5s（fast boot） */
		const int subdiv = 50;					/* 100ms × 50 = 5s */
#else
		const int beats = 6;					/* 10s × 6 = 60s */
		const int subdiv = 100;					/* 100ms × 100 = 10s */
#endif
		m5_log_now("[NOW] 段階: liveness ループ開始");
		for (int b = 1; b <= beats; ++b) {
			for (int i = 0; i < subdiv; ++i) { esp_rom_delay_us(100000U); }
			m5_log_now_u32("[NOW] heartbeat beat=", (unsigned int) b);
			m5_log_u32("[LIVE] heartbeat beat=", (unsigned int) b);
			if (ok) {
				display.startWrite();
				display.fillRect(8, display.height() - 24, 120, 16, 0x0000);
				display.setTextColor(0xFFFF);
				display.setTextSize(1);
				display.setCursor(10, display.height() - 22);
				display.print("alive ");
				/*  2026-07-25 修正: 旧実装は `b * 10` と**1 拍 =10 秒を決め打ち**して
				 *  いたが、拍の長さは `subdiv`（100ms 単位）で決まる。QEMU 版（1 拍
				 *  =1 秒）でも `M5_FAST_BOOT`（1 拍 =5 秒）でも**画面が嘘をつく**。
				 *  `subdiv / 10` が 1 拍の秒数（100→10s / 10→1s / 50→5s）。 */
				display.print(b * (subdiv / 10));
				display.print("s");
				display.endWrite();
			}
		}
		/*
		 *  2026-07-25 修正: **完了メッセージが実際の運転時間を偽っていた。**
		 *  `M5_FAST_BOOT`（1 拍 5 秒）でも `#else` 側に落ちて
		 *  「60 秒運転完了：…（段階1 AC (iii)）」と出力していた（実機 p11c で実測）。
		 *  ＝**5 秒しか回っていないのに 60 秒運転と AC(iii) 合格を名乗っていた。**
		 *  上の `M5_FAST_BOOT` ブロック（:1024 付近）の「fast は AC(iii) を主張できない」
		 *  というコメントと**出力が矛盾**していた。
		 *  ⇒ 3 構成それぞれが**実際に回した時間だけ**を述べるようにする。
		 *  AC(iii) の合格を名乗るのは既定ビルド（60 秒）だけ。
		 */
		/*  QEMU 分岐は**元の文言のまま**にする（「QEMU 短縮 2 拍」と明示していて
		 *  AC(iii) を主張していない＝既に正直）。文言を伸ばしたら QEMU ハーネスの
		 *  DRAM が 68 バイト溢れてリンクできなかった（SRAM のみのハーネスで
		 *  .rodata も DRAM を食う）。CLAUDE.md/CONTINUATION-2 §6 の
		 *  「実機計装を足したら QEMU も回す（DRAM 溢れの既知罠）」の実例。 */
#ifdef M5_QEMU_HARNESS
		m5_log_now("[NOW] liveness 完了（QEMU 短縮 2 拍）：ハング/例外なし");
		m5_log("[LIVE] liveness 完了（QEMU 短縮 2 拍）：ハング/例外なし");
#elif defined(M5_FAST_BOOT)
		m5_log_now("[NOW] liveness 完了（M5_FAST_BOOT 短縮 1 拍＝5 秒）：ハング/例外なし"
				   "（AC (iii) の 60 秒運転ではない）");
		m5_log("[LIVE] liveness 完了（M5_FAST_BOOT 短縮 1 拍＝5 秒）：ハング/例外なし"
			   "（AC (iii) の 60 秒運転ではない）");
#else
		m5_log_now("[NOW] 60 秒運転完了：ハング/例外なし（段階1 AC (iii)）");
		m5_log("[LIVE] 60 秒運転完了：ハング/例外なし（段階1 AC (iii)）");
#endif
	}
}
