/*
 *  M5GFX 用 SPI バス確保ミニスタブ（classic ESP32(LX6)版・Phase H M2C）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ------------------------------------------------------------------
 *  役割（m5_spi_bus_stub.c の S3 版と同じ最小面。移植元のコメント参照）
 *  ------------------------------------------------------------------
 *  M5GFX の SPI 転送はレジスタ直（common.cpp / Bus_SPI.cpp）で，本物の
 *  spi_master ドライバは不要。common.cpp の spi::init が使う ESP-IDF SPI API は
 *  「バス確保・ピン配線・DMAチャネル割当」だけ：spi_bus_initialize /
 *  spi_bus_add_device / spi_device_acquire_bus / spi_device_release_bus /
 *  spi_bus_free / spi_bus_remove_device。本スタブはこの6個を提供する。
 *
 *  S3版との違い（世代差。一次情報：esp-idf v5.5.4 submodule）
 *  ------------------------------------------------------------------
 *  1. **ペリフェラル**：M5Stack Core Basic は VSPI(SPI3_HOST)固定。
 *     M5GFX.cpp:1288-1315 の board_M5Stack autodetectブロックが
 *     pin_mosi=GPIO23/pin_miso=GPIO19/pin_sclk=GPIO18 を設定しており、
 *     これは classic ESP32 の**VSPIデフォルトピン**と一致する
 *     （esp-idf/components/soc/esp32/include/soc/gpio_sig_map.h の
 *      VSPICLK_*_IDX=63 等はデフォルトIO_MUX配線と同じ信号番号）。
 *  2. **クロック有効化レジスタ**：S3は`SYSTEM_PERIP_CLK_EN0_REG`だが、
 *     classic ESP32は`DPORT_PERIP_CLK_EN_REG`/`DPORT_PERIP_RST_EN_REG`
 *     （`DR_REG_DPORT_BASE+0x0C0`/`+0x0C4`）に`DPORT_SPI3_CLK_EN`/
 *     `DPORT_SPI3_RST`ビットを持つ
 *     （hal/esp32/include/hal/clk_gate_ll.h:61,139 で確認・一次情報）。
 *  3. **S3特有の「機能マスタクロックゲート」(SPI_CLK_GATE_REG)はclassicに
 *     存在しない**。hal/esp32/include/hal/spi_ll.h:141-153の
 *     `spi_ll_enable_clock()`/`spi_ll_set_clk_source()`は
 *     「//empty, keep this for compatibility」と明記された**no-op**であり、
 *     classic世代のSPIペリフェラルはDPORTのクロックEnableだけで動く
 *     （S3のBus_SPI::wait()無限ハング事故はこの世代差が無ければ起きない）。
 *     ⇒ 本ファイルはDPORT_SPI3_CLK_ENの有効化のみ行い、S3版のような
 *     追加のマスタクロック起動ステップは持たない（意図的な省略。
 *     「classicにも同じ手順が要るはず」という類推をしない——一次情報で
 *     確認した事実のみを実装する）。
 *  4. **GPIOマトリクス信号名**：S3の`FSPI*_*_IDX`に対応するのは
 *     classicの`VSPI*_*_IDX`（gpio_sig_map.h）。
 *
 *  M0C 0C-4で特定した「classic版spi_bus_stubで埋めるべきシンボル」の実装
 *  （M2C 2C-2 本体）。実機（M5Stack Core Basic、MAC xx:xx:xx:xx:5c:64）での
 *  検証は`非公開作業記録/20260710-m5-arduino-idf-mode/tasklist.md` M2C参照。
 */

#include <stdint.h>
#include <string.h>
#include <driver/spi_common.h>
#include <driver/spi_master.h>
#include <soc/soc.h>
#include <soc/dport_reg.h>
#include <soc/spi_reg.h>
#include <soc/gpio_sig_map.h>
#include <soc/io_mux_reg.h>			/* PIN_FUNC_GPIO */
#include <esp_rom_gpio.h>
#include <driver/gpio.h>
#include <hal/gpio_ll.h>			/* gpio_ll_func_sel（IO_MUX 機能選択） */

#define M5_SPI_GPIO_HW	GPIO_LL_GET_HW(0)

/*  m5_diag_core.c（m5_mark系）。kernel.h を本 TU へ持ち込まないためプロトタイプの
 *  みをローカル宣言する（S3版と同じ作法）。 */
extern void m5_mark(const char *tag, unsigned int id);
extern void m5_mark_u32(const char *tag, unsigned int id, unsigned int v);

/*
 *  ============================================================================
 *  ここから下の 8 本は `A1_M5_SDSPI=ON` では**コンパイルしない**（2026-08-02・Task 3c）
 *  ============================================================================
 *  S3版 m5_spi_bus_stub.c:111-129（130〜248行目のガード）と同じ理由・同じ設計。
 *  【なぜ】microSD を ESP-IDF の `sdmmc`/`sdspi_host` で使うには、
 *  **`spi_bus_add_device()` が本物でなければならない**（`sdspi_host_init_device()` が呼ぶ）。
 *  本スタブが`A1_M5_SDSPI`に関わらず無条件でこれら関数を定義していたため、
 *  リンク時に`libsdspi.a`側の本物の実体（`spi_common.o`等）を**シンボル名の一致で
 *  黙って上書きしていた**（Task 3bのレビューで発見。詳細は
 *  `非公開作業記録/20260802-m5-factory-demo/plan-stage0-sd-spike.md` Task 3c参照）。
 *  ⇒ SD 構成では**スタブを外して IDF の `spi_master` に SPI2/HSPI を任せる**（S3と同じ案A）。
 *
 *  LX6版がS3版と異なる点（ガード対象が6本ではなく8本）：
 *  下の`spicommon_dmaworkaround_idle`/`_transfer_active`の2本も同じ理由で
 *  ガードする必要がある。これは classic ESP32 固有の DMA チャネル共有対策
 *  （SPI2/SPI3 と I2S0/I2S1 が DMA チャネルを2本だけ共有する制約への対策。
 *  詳細は当該関数手前のコメント参照）で、`libsdspi.a`が同梱する
 *  `esp-idf/.../gpspi/spi_common.c`にも同名の本物の実体がある。S3はGDMAチップ
 *  （SPI/I2S毎に専用チャネル）なのでこの対策自体を持たず、この2関数がS3版に
 *  存在しない＝S3版はガードが6本で足りている理由でもある。
 *  6関数だけガードして2関数を無guardのまま残すと、LCD用スタブの独自DMA状態
 *  （`s_m5_spi_dmawa_busy`/`s_m5_spi_dmawa_mux`）とSD用（libsdspi.aのspi_common.o内の
 *  本物の状態）が別々の実体で並存する「split-brain」になり得るため、
 *  `portMUX`状態変数・専用includeも含め同じガードへ入れる。
 *
 *  危険を明記する: **M5GFX も `spi_bus_initialize()` を呼ぶ**
 *  （`lgfx/v1/platforms/esp32/common.cpp` の `spi::init`）。
 *  ⇒ SD 構成では **LCD も IDF の実 SPI 初期化を通る**ことになる。
 *  **表示が壊れる可能性がある**。だから
 *   ・**既定（`A1_M5_SDSPI` 未定義）では従来どおりスタブを使う**（基準を動かさない）
 *   ・SD 構成を焼いたら**まず表示の非退行を確かめる**
 *  「SD が読めた」より先に「表示が生きている」を見ること（実機確認はTask 4）。
 */
#if !defined(M5_SDSPI)
/*
 *  最終レビュー Minor 4（2026-08-02）: 以下の3統計変数と2本のGPIO配線ヘルパは
 *  このガード内（`M5_SDSPI` 未定義＝スタブを使う既定ビルド）でしか参照されない。
 *  以前はガードの外（ファイル冒頭）に置いていたため、`A1_M5_SDSPI=ON` ビルド
 *  （LX6 SD 有効）では誰からも参照されず `-Wunused-variable`/`-Wunused-function`
 *  の対象になっていた。実際に使う場所と同じスコープへ移す。
 */

/*  M5Stack Core Basic は VSPI(SPI3_HOST) 一系統のみ。デバイスハンドルは
 *  ダミー実体を返す（M5GFX は handle の非 NULL 性しか見ず，転送はレジスタ直
 *  で行う。S3版と同じ設計）。 */
static uint8_t		s_m5_spi_dev_dummy;
static int			s_m5_spi_bus_refcnt;
static unsigned int	s_m5_spi_bus_init_calls;

/*  VSPI ピン配線（GPIO マトリクス）。pin<0 は未使用としてスキップ。
 *  S3版 m5_spi_wire_out/in と同じ手順（IO_MUX の MCU_SEL を GPIO マトリクスへ
 *  向ける点も含む。理由はS3版のコメント参照——本ファイルでは重複記載しない）。 */
static void
m5_spi_wire_out(int pin, uint32_t out_sig)
{
	if (pin < 0) {
		return;
	}
	gpio_set_direction((gpio_num_t)pin, GPIO_MODE_INPUT_OUTPUT);
	esp_rom_gpio_connect_out_signal((uint32_t)pin, out_sig, false, false);
	gpio_ll_func_sel(M5_SPI_GPIO_HW, (uint8_t)pin, PIN_FUNC_GPIO);
}

static void
m5_spi_wire_in(int pin, uint32_t in_sig)
{
	if (pin < 0) {
		return;
	}
	gpio_ll_input_enable(M5_SPI_GPIO_HW, (uint32_t)pin);
	esp_rom_gpio_connect_in_signal((uint32_t)pin, in_sig, false);
	gpio_ll_func_sel(M5_SPI_GPIO_HW, (uint8_t)pin, PIN_FUNC_GPIO);
}

esp_err_t
spi_bus_initialize(spi_host_device_t host_id, const spi_bus_config_t *bus_config,
				   spi_dma_chan_t dma_chan)
{
	(void) dma_chan;		/* 初期実装は DMA 無し（S3版と同じ方針） */

	s_m5_spi_bus_init_calls++;
	m5_mark_u32("[MK] spi_bus_initialize in  #", 0x10U, s_m5_spi_bus_init_calls);

	/*  DPORT_SPI3_CLK_EN（クロック有効化）＋ DPORT_SPI3_RST（リセットパルス）。
	 *  一次情報：hal/esp32/include/hal/clk_gate_ll.h:61,139。
	 *  positive controlの観測点：この3行でDPORT_PERIP_CLK_EN_REGの
	 *  DPORT_SPI3_CLK_ENビットが0→1に変化する。 */
	DPORT_SET_PERI_REG_MASK(DPORT_PERIP_CLK_EN_REG, DPORT_SPI3_CLK_EN);
	DPORT_SET_PERI_REG_MASK(DPORT_PERIP_RST_EN_REG, DPORT_SPI3_RST);		/* reset assert */
	DPORT_CLEAR_PERI_REG_MASK(DPORT_PERIP_RST_EN_REG, DPORT_SPI3_RST);	/* reset deassert */

	/*  S3版のSPI_CLK_GATE_REG相当のステップは存在しない（ファイル冒頭コメント
	 *  §3参照。classic世代はDPORTクロック有効化のみで駆動する）。 */

	/*  GPIO マトリクス配線（MOSI=VSPID_out/in, SCLK=VSPICLK_out, MISO=VSPIQ_in）。
	 *  MOSI に in も配線する理由はS3版と同じ（spi_3wire=trueの3線SIOモードで
	 *  パネルIDを読むため。M5Stack Core Basicもspi_3wire=trueで
	 *  bus_cfg.pin_miso=GPIO19だがpanel ID読取はD線(MOSI)からサンプルされ得る
	 *  ——S3版の同処理をそのまま踏襲。実機で読めなければ見直す）。 */
	if (bus_config != NULL) {
		m5_spi_wire_out(bus_config->mosi_io_num, VSPID_OUT_IDX);
		if (bus_config->mosi_io_num >= 0) {
			esp_rom_gpio_connect_in_signal((uint32_t)bus_config->mosi_io_num,
										   VSPID_IN_IDX, false);
		}
		m5_spi_wire_out(bus_config->sclk_io_num, VSPICLK_OUT_IDX);
		m5_spi_wire_in(bus_config->miso_io_num,  VSPIQ_IN_IDX);
	}
	(void) host_id;		/* M5Stack Core Basic は VSPI(SPI3_HOST) 固定 */
	m5_mark_u32("[MK] spi_bus_initialize out #", 0x11U, s_m5_spi_bus_init_calls);
	return(ESP_OK);
}

esp_err_t
spi_bus_add_device(spi_host_device_t host_id,
				   const spi_device_interface_config_t *dev_config,
				   spi_device_handle_t *handle)
{
	(void) host_id;
	/*  CS ピン配線（devcfg.spics_io_num）。 */
	if (dev_config != NULL && dev_config->spics_io_num >= 0) {
		m5_spi_wire_out(dev_config->spics_io_num, VSPICS0_OUT_IDX);
	}
	if (handle != NULL) {
		*handle = (spi_device_handle_t)&s_m5_spi_dev_dummy;
	}
	return(ESP_OK);
}

esp_err_t
spi_device_acquire_bus(spi_device_handle_t device, TickType_t wait)
{
	(void) device; (void) wait;
	s_m5_spi_bus_refcnt++;
	return(ESP_OK);
}

void
spi_device_release_bus(spi_device_handle_t dev)
{
	(void) dev;
	if (s_m5_spi_bus_refcnt > 0) {
		s_m5_spi_bus_refcnt--;
	}
}

esp_err_t
spi_bus_remove_device(spi_device_handle_t device)
{
	(void) device;
	return(ESP_OK);
}

esp_err_t
spi_bus_free(spi_host_device_t host_id)
{
	(void) host_id;
	return(ESP_OK);
}

/*
 *  2026-08-01（Phase H M2C・リンク段の追加分）
 *  ------------------------------------------------------------------
 *  Bus_SPI.cpp（M5GFX共通実装）が `_dma_ch`（M5GFX自前のbus_cfg.dma_channel
 *  由来。本スタブのspi_bus_initializeの戻り値とは無関係）が非0のとき
 *  `spicommon_dmaworkaround_idle/transfer_active` を呼ぶ。これは classic ESP32
 *  固有のハード事情（一次情報：esp-idf/components/esp_driver_spi/src/gpspi/
 *  spi_common.c:1033-1088）：SPI2/SPI3 と I2S0/I2S1 が **DMAチャネルを2本だけ
 *  共有**しており、片方が転送中に別ペリフェラルがそのDMAチャネルをリセット
 *  すると転送が壊れる（S3以降はSPI/I2S毎に専用GDMAチャネルを持ちこの制約が
 *  無い＝該当2関数がS3側で不要な理由）。
 *  本スタブは実体（busy計装＋クリティカルセクション）をそのまま移植する
 *  （spi_bus_free等でDMAチャネルのリセットを自前で行わないため
 *  `spicommon_dmaworkaround_req_reset`は誰も呼ばず、移植不要）。
 *
 *  2026-08-02（Task 3c）: この2本もファイル冒頭のガードに含める（`M5_SDSPI`定義時は
 *  `libsdspi.a`のspi_common.oが本物を持つ。ガード対象8本の一部＝ファイル先頭コメント参照）。
 *  `portMUX_TYPE`/`s_m5_spi_dmawa_*`はこの2関数からしか参照されないため、
 *  対応する`#include <freertos/FreeRTOS.h>`も含め同じガードに入れる
 *  （このファイルの他の未ガードコードは使わない＝ガード対象を広げすぎない）。
 */
#include <freertos/FreeRTOS.h>			/* portMUX_TYPE, portENTER/EXIT_CRITICAL_ISR */

static volatile int	s_m5_spi_dmawa_busy[2] = {0, 0};
static portMUX_TYPE	s_m5_spi_dmawa_mux = portMUX_INITIALIZER_UNLOCKED;

void
spicommon_dmaworkaround_idle(int dmachan)
{
	portENTER_CRITICAL_ISR(&s_m5_spi_dmawa_mux);
	s_m5_spi_dmawa_busy[dmachan - 1] = 0;
	portEXIT_CRITICAL_ISR(&s_m5_spi_dmawa_mux);
}

void
spicommon_dmaworkaround_transfer_active(int dmachan)
{
	portENTER_CRITICAL_ISR(&s_m5_spi_dmawa_mux);
	s_m5_spi_dmawa_busy[dmachan - 1] = 1;
	portEXIT_CRITICAL_ISR(&s_m5_spi_dmawa_mux);
}

#endif /* !M5_SDSPI */
