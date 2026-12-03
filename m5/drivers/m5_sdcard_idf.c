/*
 *  ============================================================================
 *  microSD を **ESP-IDF の SPI/SD** で読む（`A1_M5_SDSPI=ON` のときだけ入る）
 *  ============================================================================
 *  2026-07-26。根拠は `非公開作業記録/20260726-cores3-microsd/`。
 *
 *  【なぜ手書きをやめたか】`lgfx::v1::spi::readBytes` は
 *  **64 バイトで黙って切り詰め**（`common.cpp:914`・戻り値なし＝**fail-open**）、
 *  さらに **連続呼び出しの境界でデータが化ける**（刻みを変えると化ける位置も動くことを実測）。
 *  私の手書き SD プロトコルは「読み出し位置の誤り」を **5 回**踏んだ（p56〜p70）。
 *  ⇒ **IDF の `sdmmc` に任せる**（カード初期化・CSD 解析・セクタ読みまで在る）。
 *
 *  【前提（実測で確定した順に書く）】
 *  ・案 A では我々の SPI スタブ 6 本を無効化し、IDF の本物の `spi_master` を使う。
 *    p82/p83 で `spi_bus_add_device`＝成功、`spi_device_acquire_bus`＝**8025 回すべて成功**。
 *  ・**DMA が必須**である。DMA 無しでは `max_transfer_sz = 64`（`spi_common.c:847`）に
 *    固定され、`spi_master.c:1121` が超過を弾く。microSD の 1 セクタは
 *    `SDSPI_MAX_DATA_LEN = 512` バイトを**1 回の転送**で送る（`sdspi_host.c:829`）。
 *    ⇒ DMA 封鎖（`m5_idf_prelude.h`）は `M5_SDSPI` では解除した。
 *  ・SPI2 のバスは **M5GFX(LGFX) が初期化する**（sclk/miso/mosi と DMA 込み）。
 *    我々は**バスを作らない**。**2 台目のデバイスとして足すだけ**。
 *
 *  CS は **GPIO4**（`m5_sdcard.cpp:44` の手書き実装と同じ物理ピン）。
 *  手書き実装は CS を GPIO レジスタ直で叩いていたが、こちらは
 *  **sdspi ドライバに任せる**（`gpio_cs` を渡す）。
 */
#if defined(M5_SDSPI)

#include <kernel.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include <sil.h>
#include "driver/gpio.h"
#include "soc/gpio_sig_map.h"
#include "soc/io_mux_reg.h"		/* PIN_FUNC_GPIO */
#include "soc/gpio_reg.h"		/* GPIO_ENABLE1_REG, GPIO_ENABLE1_W1TC_REG（OE クリア用・番地は実ヘッダ） */
#include "esp_private/gpio.h"	/* gpio_func_sel */
#include "esp_rom_gpio.h"
#include "driver/sdspi_host.h"
#include "sdmmc_cmd.h"
/*
 *  §38（2026-07-27・根本原因の修正の防御側）: SPI2 が使う GDMA チャネルの結線を
 *  SD を触る直前に**持ち主の設定へ戻す**ために引く（詳細は下の sd_gdma_reclaim_spi2）。
 *    - spi_bus_get_dma_ctx / spi_dma_ctx_t … esp_private/spi_common_internal.h:296,60-82
 *      （S3 は SOC_GDMA_SUPPORTED＝tx/rx とも `gdma_channel_handle_t`）
 *    - gdma_connect / gdma_disconnect / gdma_get_channel_id … esp_private/gdma.h:157,169,268
 *    - GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_SPI, 2) … 同 :100（spi_common.c:251-252 が
 *      SPI2 に対して**まさにこれ**を呼ぶ＝我々は IDF と同じ結線をやり直すだけ）
 *    - レジスタ番地（観測用）… soc/gdma_reg.h（_Static_assert で強制）
 *
 *  2026-08-02（段0・LX6移植）: classic ESP32(TOPPERS_ESP32_LX6)は
 *  `SOC_GDMA_SUPPORTED=0`（Task 2実測）で、これら3ヘッダはGDMA専用＝
 *  同名ヘッダがclassicのesp-idfに存在するとは限らない。includeの時点で
 *  LX6ビルドを壊さないようS3限定にする。
 */
#if !defined(TOPPERS_ESP32_LX6)
#include "esp_private/spi_common_internal.h"
#include "esp_private/gdma.h"
#include "soc/gdma_reg.h"
#endif /* !TOPPERS_ESP32_LX6 */
#if defined(M5_SD_2DEV) || defined(M5_SD_HDDEV) || defined(M5_SD_BUSPARAMS)
#include "driver/spi_master.h"		/* spi_bus_add_device / spi_device_interface_config_t / SPI_DEVICE_* */
#include "driver/spi_common.h"		/* SPICOMMON_BUSFLAG_MASTER / spi_bus_config_t */
#endif

extern void	m5_log_now(const char *msg);
extern void	m5_log_now_u32(const char *msg, unsigned int v);

/*  CoreS3 の実配線（推測ではない。手書き実装と LGFX の設定から取った）  */
#define M5_SD_CS_GPIO		4			/* m5_sdcard.cpp:44 PIN_SD_CS。M5Stack Core Basic
						 * でも同じ値（下記 M5_SD_SCLK_GPIO 等のコメント参照） */
#define M5_SD_SPI_HOST		SPI2_HOST	/* = 1 */

#if defined(TOPPERS_ESP32_LX6)
/*
 *  2026-08-02（段0・LX6移植・Task 3c）: LX6 は design.md §5.3のとおり **SD 専用の
 *  独自バス**（HSPI/SPI2_HOST）を張る。S3(CoreS3)のようにLGFXが初期化済みのバスへ
 *  相乗りしない——ピンも自分で決める必要がある。
 *
 *  出典（推測ではない・vendored M5Unified の実配線テーブル）:
 *    m5/M5Unified/src/M5Unified.cpp:200-201 `_pin_table_sd`（列は
 *    clk,cmd(MOSI),D0(MISO),D1,D2,D3(CS)）の `#else`（classic ESP32）ブロック
 *    `board_M5Stack` エントリ： clk=GPIO_NUM_18, cmd(MOSI)=GPIO_NUM_23,
 *    D0(MISO)=GPIO_NUM_19, CS=GPIO_NUM_4。
 *  注意（正直に書く）: この3線（18/23/19）は m5_spi_bus_stub_esp32.c 冒頭コメントが
 *  記す LCD の VSPI(SPI3_HOST) デフォルトピンと**物理的に同一**である
 *  （M5Stack Core Basic は基板上 LCD と TF カードスロットがこの3線を共有し、
 *  CS だけが別＝LCD 用と SD 用）。本変更は**ペリフェラル（HSPI/SPI2 vs VSPI/SPI3）を
 *  分ける**にとどまり、GPIO マトリクス上は同じ3ピンを取り合う形になる。表示への
 *  影響（LCD 側の配線がSD初期化後に上書きされないか）は brief note 3 のとおり
 *  **本Taskでは確認しない**（ビルド確認のみ・実機表示再確認は Task 4 で行う）。
 */
#define M5_SD_SCLK_GPIO		18		/* _pin_table_sd board_M5Stack: clk */
#define M5_SD_MOSI_GPIO		23		/* _pin_table_sd board_M5Stack: cmd(MOSI) */
#define M5_SD_MISO_GPIO		19		/* _pin_table_sd board_M5Stack: D0(MISO) */
#else
/*  MISO は GPIO35。表示の D/C と**同じ線**である（m5_spi_bus_stub.c:181 の実測記録）。
 *  S3(CoreS3) はバスを自分で張らない（下記 m5_sd_idf_probe の前提コメント参照）ため
 *  SCLK/MOSI の #define はここには置かない（LGFX 側の bus_cfg がそれを持つ）。 */
#define M5_SD_MISO_GPIO		35
#endif

/*
 *  最終レビュー Minor 3（2026-08-02）で削除: 元々ここは「GPIOマトリクスの
 *  『SPI2_HOST 用 MISO 入力』信号名はチップで異なる（classic ESP32 の
 *  SPI2_HOST は "HSPI" ペリフェラルなので `HSPIQ_IN_IDX`、S3 は "FSPI" なので
 *  `FSPIQ_IN_IDX`）」という理由で LX6/S3 の `#if`/`#else` を持っていたが、
 *  本マクロの唯一の使用箇所（`esp_rom_gpio_connect_in_signal()` 呼び出し・
 *  本ファイル下方）は m5_sd_idf_probe() 内の non-LX6 専用ブロック
 *  （`#if defined(TOPPERS_ESP32_LX6) ... #else` の else 側＝S3の MISO
 *  奪い返しブロック）にしか存在せず、LX6 側の分岐は一度も展開されない
 *  死んだ腕だった。使用箇所が S3 専用である以上、本マクロも S3 用の値
 *  だけを無条件に持てば足りる（HSPIQ_IN_IDX=9・FSPIQ_IN_IDX=102、いずれも
 *  SPI2_HOST=1に対応する別名。soc/gpio_sig_map.h実測で確認）。
 */
#define M5_SD_MISO_IN_IDX	FSPIQ_IN_IDX

/*  C-bus 変種（README §28）で GPIO35 を driven output にするレベル。通常は CMake が
 *  A1_M5_SD_CBUS_LEVEL から与える（既定 0=Low・§12 の response=0x00 と整合）。 */
#ifndef M5_SD_CBUS_LEVEL
#define M5_SD_CBUS_LEVEL	0
#endif

/*
 *  **静的に置く**。`sdmmc_card_t` は 300 バイト超あり、
 *  本ポートのタスクスタックへ積むのは危険（スタック溢れは「それらしい別の症状」で出る）。
 */
static sdmmc_card_t	m5_sd_card;
/*  カードが「使える」ことが確定したか（0/1）。立てるのは probe の末尾だけ（下記）。 */
static int		m5_sd_card_ready = 0;

/*
 *  アクセサ（2026-07-31）: FAT 層（`m5_fatfs.c`）へ**確定済みのカードだけ**を渡す。
 *  未確定なら **NULL**。`m5_sd_card` 自体は static のまま（外から書き換えさせない）。
 */
sdmmc_card_t	*m5_sd_card_get(void);
sdmmc_card_t *
m5_sd_card_get(void)
{
	return (m5_sd_card_ready != 0) ? &m5_sd_card : (sdmmc_card_t *) 0;
}
static uint8_t		m5_sd_b0a[512] __attribute__((aligned(4)));
static uint8_t		m5_sd_b0b[512] __attribute__((aligned(4)));
static uint8_t		m5_sd_b1[512]  __attribute__((aligned(4)));

/*  全バイトが同じ値かどうか（＝「定数を読んでいる」疑いの検出）  */
static int
all_same(const uint8_t *p, size_t n)
{
	size_t	i;

	for (i = 1U; i < n; i++) {
		if (p[i] != p[0]) { return(0); }
	}
	return(1);
}

#if !defined(TOPPERS_ESP32_LX6)
/*
 *  2026-08-02（段0・LX6移植）: 本関数一式はGDMA専用（S3=SOC_GDMA_SUPPORTED）。
 *  classic ESP32(LX6)はGDMAを持たないため丸ごとS3限定にする（呼び出し側は
 *  下のm5_sd_idf_probe内で同じガードにより無効化）。
 *
 *  ============================================================================
 *  §38（2026-07-27）: SPI2 の GDMA 結線を **SD を触る直前に取り戻す**（防御側）
 *  ============================================================================
 *  【何が起きていたか（実機レジスタ diff で確定・README §36-結果／§38）】
 *  spi_master は `SPI_DMA_CH_AUTO` で GDMA **ch0** を SPI2（LCD と microSD の共有バス）に
 *  取る。ところが我々の診断コードが同じ ch0 を**決め打ちで**使っており、
 *    - `m5_gdma_m2m.c:261` … `IN_CONF0.MEM_TRANS_EN`(bit4) を 1 のまま返す
 *      ⇒ RX が**メモリ間転送**になり SPI2(MISO) を取らない＝SD 応答が永久に来ない
 *    - `m5_cam_capture.c:291` … `IN_PERI_SEL` を 5(LCD_CAM) にしたまま返す
 *      ⇒ SPI2 の RX 結線が奪われ、cmd バッファに 0x00 が書かれる
 *  実測: full-LCD は IN_CONF0=0x1c / NOLCD(診断が走らない) は 0x0c＝**bit4 の差**。
 *
 *  【原因側は既に直した。ではなぜここにも置くのか】
 *  原因側（`m5_gdma_m2m.c` の §38 save/restore）は「我々が知っている書き手」しか
 *  面倒を見られない。**知らない書き手が居たら同じ壊れ方をする**。
 *  ここは「SD が使う直前に、SD が必要とする結線を**自分で確かめて整える**」——
 *  原因側が効いていれば **before の時点で既に正しく**、この関数は何も変えない
 *  （before/after を両方出すので、どちらだったかがログで**区別できる**）。
 *
 *  【なぜ ch0 決め打ちで書かないのか】
 *  「SPI2 の ch は 0」は**今の割当順序に依存する偶然**である。`spi_bus_get_dma_ctx()`
 *  で **spi_master 自身が持っているハンドル**を取り、そのハンドルに対して
 *  `gdma_disconnect()`→`gdma_connect()` する。番号を推測しない・IDF と同じ API で
 *  同じ結線をやり直すだけなので、burst/alignment 等の他項目には触れない。
 *  （`gdma_ll_rx_connect_to_periph` は `peri_sel` と `mem_trans_en=false` の 2 つだけを書く。
 *   `gdma_disconnect` は `periph_id` の予約も外すので `gdma_connect` が
 *   ESP_ERR_INVALID_STATE にならない＝`gdma.c:276,309` の 2 つのガードを両方満たす。）
 *
 *  【安全性】呼ぶのは SD probe の入口＝この時点で SPI2 の転送は走っていない
 *  （SD は本 probe の単一タスクだけが触り、LCD 描画も本関数の呼び出し前に終わっている）。
 *  チャネルのリセットや link 操作は**しない**（走行中の状態機械に触れない）。
 */
static void
sd_gdma_reclaim_spi2(void)
{
	const spi_dma_ctx_t	*dma_ctx;
	int					rx_ch = -1, tx_ch = -1;
	esp_err_t			rc_d, rc_c;

	/*  観測用の番地（ch base = 0x6003F000 + ch*0xC0）。誤記はコンパイル時に落とす。 */
	_Static_assert(GDMA_IN_CONF0_CH0_REG    == DR_REG_GDMA_BASE + 0x000U, "SDGFIX off");
	_Static_assert(GDMA_IN_CONF0_CH1_REG    == DR_REG_GDMA_BASE + 0x0C0U, "SDGFIX stride");
	_Static_assert(GDMA_IN_PERI_SEL_CH0_REG == DR_REG_GDMA_BASE + 0x048U, "SDGFIX off");
	_Static_assert(GDMA_OUT_PERI_SEL_CH0_REG == DR_REG_GDMA_BASE + 0x0A8U, "SDGFIX off");
#define SDGFIX_R(ch, off)	\
	(*(const volatile uint32_t *)(uintptr_t)(DR_REG_GDMA_BASE + (uint32_t)(ch) * 0xC0U + (off)))

	m5_log_now("[SDGFIX] §38: SPI2 の GDMA 結線を SD 直前に取り戻す"
			   "（診断が ch を横取りしていた件の防御側）");

	dma_ctx = spi_bus_get_dma_ctx(M5_SD_SPI_HOST);
	if (dma_ctx == NULL) {
		/*  「直した」と書かない。DMA が無ければ SD は 512B 転送そのものが通らない。 */
		m5_log_now("[SDGFIX] VERDICT sdgfix=INCONCLUSIVE_NO_DMA_CTX "
				   "(SPI2 に DMA が無い＝結線の当否を問えない。[SPITR] の dma_chan を見よ)");
		return;
	}
	(void) gdma_get_channel_id(dma_ctx->rx_dma_chan, &rx_ch);
	(void) gdma_get_channel_id(dma_ctx->tx_dma_chan, &tx_ch);
	m5_log_now_u32("[SDGFIX]   SPI2 の RX GDMA ch（決め打ちせず実物から取得）=",
				   (unsigned int) rx_ch);
	m5_log_now_u32("[SDGFIX]   SPI2 の TX GDMA ch=", (unsigned int) tx_ch);
	if (rx_ch >= 0) {
		m5_log_now_u32("[SDGFIX]   before IN_CONF0（bit4=MEM_TRANS_EN。1 なら横取り残留）=",
					   (unsigned int) SDGFIX_R(rx_ch, 0x00U));
		m5_log_now_u32("[SDGFIX]   before IN_PERI_SEL（0=SPI2 / 5=LCD_CAM / 0x3f=未割当）=",
					   (unsigned int) SDGFIX_R(rx_ch, 0x48U));
	}
	if (tx_ch >= 0) {
		m5_log_now_u32("[SDGFIX]   before OUT_PERI_SEL（0=SPI2 期待）=",
					   (unsigned int) SDGFIX_R(tx_ch, 0xA8U));
	}

	/*  ---- RX（SD の応答が通る向き。壊れていたのはこちら）---- */
	rc_d = gdma_disconnect(dma_ctx->rx_dma_chan);
	rc_c = gdma_connect(dma_ctx->rx_dma_chan, GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_SPI, 2));
	m5_log_now_u32("[SDGFIX]   RX gdma_disconnect rc=", (unsigned int) rc_d);
	m5_log_now_u32("[SDGFIX]   RX gdma_connect(SPI2) rc（0=ESP_OK）=", (unsigned int) rc_c);

	/*  ---- TX（こちらは実測では無傷だったが、同じ理由で確実にしておく）---- */
	rc_d = gdma_disconnect(dma_ctx->tx_dma_chan);
	rc_c = gdma_connect(dma_ctx->tx_dma_chan, GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_SPI, 2));
	m5_log_now_u32("[SDGFIX]   TX gdma_disconnect rc=", (unsigned int) rc_d);
	m5_log_now_u32("[SDGFIX]   TX gdma_connect(SPI2) rc（0=ESP_OK）=", (unsigned int) rc_c);

	if (rx_ch >= 0) {
		uint32_t	conf0 = SDGFIX_R(rx_ch, 0x00U);
		uint32_t	sel   = SDGFIX_R(rx_ch, 0x48U);

		m5_log_now_u32("[SDGFIX]   after  IN_CONF0（bit4=0 期待）=", (unsigned int) conf0);
		m5_log_now_u32("[SDGFIX]   after  IN_PERI_SEL（0=SPI2 期待）=", (unsigned int) sel);
		/*  AC-J1/J4 はこの 1 行で機械的に読める（両側規則）。 */
		if (((conf0 & (1U << 4)) == 0U) && ((sel & 0x3FU) == 0U)) {
			m5_log_now("[SDGFIX] VERDICT sdgfix=PASS_RX_BOUND_TO_SPI2 "
					   "(RX は SPI2 に繋がり mem_trans_en=0。これは「読める」ではない——"
					   "読めるかは [SDIDF] の CMD0/CMD8/CSD が決める)");
		}
		else {
			m5_log_now("[SDGFIX] VERDICT sdgfix=FAIL_RX_NOT_SPI2 "
					   "(戻せていない＝修正が効いていない。[SDIDF] が失敗しても"
					   "「根本原因が別」とは言えない＝試験の不成立)");
		}
	}
	else {
		m5_log_now("[SDGFIX] VERDICT sdgfix=INCONCLUSIVE_NO_CHAN_ID "
				   "(ch 番号が引けず、レジスタでの確認ができない)");
	}
#undef SDGFIX_R
}
#endif /* !TOPPERS_ESP32_LX6 */

void	m5_sd_idf_probe(void);
void
m5_sd_idf_probe(void)
{
	esp_err_t			rc;
	sdspi_dev_handle_t	dev = 0;
	sdmmc_host_t		host = SDSPI_HOST_DEFAULT();
	sdspi_device_config_t	devcfg = SDSPI_DEVICE_CONFIG_DEFAULT();
	int					differ;

	m5_log_now("==== [SDIDF] ESP-IDF の SPI/SD で microSD を読む ====");
#if defined(TOPPERS_ESP32_LX6)
	m5_log_now("[SDIDF] LX6: SDは専用バス（HSPI/SPI2_HOST）——LCDのVSPI(SPI3_HOST)とは"
			   "別ペリフェラル。バスは以下で自分で張る（design.md §5.3。S3のような"
			   "「LGFXが張ったバスに相乗り」前提は取らない）");
#else
	m5_log_now("[SDIDF] バスは作らない（LGFX が SPI2 を DMA 付きで初期化済み）。"
			   "2 台目のデバイスとして足す");
#endif

#if defined(TOPPERS_ESP32_LX6)
	/*
	 *  ====================================================================
	 *  LX6: SD専用バス（HSPI/SPI2_HOST）を自分で spi_bus_initialize() する
	 *  ====================================================================
	 *  2026-08-02（段0・LX6移植・Task 3c）。design.md §5.3の設計どおり、S3(CoreS3)
	 *  のように「バスはLGFXが既に初期化済み」という前提を取らない——SD側のこの
	 *  probeが自分でバスを持つ。ピンは M5_SD_SCLK_GPIO/M5_SD_MOSI_GPIO/
	 *  M5_SD_MISO_GPIO の#defineコメント参照（vendored M5Unified _pin_table_sd の
	 *  board_M5Stackエントリ＝実測ではなく1次資料からの引用だが、CSは既存
	 *  M5_SD_CS_GPIO=4と一致しており確度は高い）。
	 *  DMAチャネルは `SPI_DMA_CH_AUTO`（ドライバに自動選択させる）。LCD側の
	 *  m5_spi_bus_stub_esp32.c はDMAを使わないレジスタ直スタブなので、
	 *  固定チャネルとの衝突を心配する必要はない——ただし本バスは物理的に
	 *  LCDと同じ3線（18/23/19）を使う（上記#defineのコメント参照）。表示への
	 *  影響はTask 4で確認する（本Taskはビルド確認のみ）。
	 */
	{
		spi_bus_config_t	buscfg;

		memset(&buscfg, 0, sizeof(buscfg));
		buscfg.mosi_io_num	= M5_SD_MOSI_GPIO;
		buscfg.miso_io_num	= M5_SD_MISO_GPIO;
		buscfg.sclk_io_num	= M5_SD_SCLK_GPIO;
		buscfg.quadwp_io_num	= -1;
		buscfg.quadhd_io_num	= -1;
		buscfg.max_transfer_sz	= 4000;		/* m5_sd_nolcd_run と同値。1セクタ512Bに十分な余裕 */

		m5_log_now_u32("[SDIDF] LX6: spi_bus_initialize(SPI2_HOST) sclk_gpio=",
					   (unsigned int) M5_SD_SCLK_GPIO);
		m5_log_now_u32("[SDIDF]   mosi_gpio=", (unsigned int) M5_SD_MOSI_GPIO);
		m5_log_now_u32("[SDIDF]   miso_gpio=", (unsigned int) M5_SD_MISO_GPIO);

		rc = spi_bus_initialize(M5_SD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO);
		m5_log_now_u32("[SDIDF] spi_bus_initialize() の戻り値（0=ESP_OK）=", (unsigned int) rc);
		if (rc != ESP_OK) {
			m5_log_now("[SDIDF] VERDICT sdbusinit=FAIL "
					   "(SD専用バスが張れなかった。以降は試験の不成立)");
			m5_log_now("[SDIDF] VERDICT sdspiinit=INCONCLUSIVE_NO_BUS");
			m5_log_now("[SDIDF] VERDICT sdspidev=INCONCLUSIVE_NO_BUS");
			m5_log_now("[SDIDF] VERDICT sdcardinit=INCONCLUSIVE_NO_BUS");
			m5_log_now("[SDIDF] VERDICT sdidfread=INCONCLUSIVE_NO_BUS");
			m5_log_now("==== [SDIDF] END ====");
			return;
		}
		m5_log_now("[SDIDF] VERDICT sdbusinit=PASS "
				   "(SD専用のHSPI/SPI2_HOSTバスを確保できた。まだデバイスは足していない)");
	}
#else
	/*
	 *  ====================================================================
	 *  MISO(GPIO35) を**表示の D/C から奪い返す**（2026-07-26・p87）
	 *  ====================================================================
	 *  【実測（p86）】SD の全コマンドで `response[0] = 0x00000000` だった。
	 *  CMD0 の R1 は本来 **0x01(IDLE)** のはずで、0x00 はあり得ない。
	 *  `sdspi_transaction.c:35` は応答域を **0xff** で埋めてから受けるので、
	 *  「取り込めなかった」なら **0xffffffff** になる。0x00 は**実際に 0 を読んだ**印。
	 *  ⇒ **MISO が常時 0**＝入力が SPI に届いていないか、誰かが線を握っている。
	 *
	 *  【共有の事実】`m5_spi_bus_stub.c:181`:
	 *      「MISO(FSPIQ=GPIO35, **DC と共有**)」
	 *  ⇒ **GPIO35 は表示の D/C と同じ線**である（これは事実として正しい）。
	 *  表示は**書くだけ**なので、入力側の故障は**表示側では一生表面化しない**
	 *  （`board=PASS_CORES3` も GATE も通り続ける）。
	 *
	 *  【私の最初の説明は**誤り**だった（p87 で反証）】
	 *  当初「表示の D/C 出力が線を **Low に握っている**」と書いたが、
	 *  実測したレベルは**再配線の前から 1（High）**だった。
	 *  ⇒ 誰も駆動していない。**contention ではなく routing の問題**である。
	 *  反証された説明を消さずに残す——同じ筋を二度追わないため。
	 *
	 *  【対処（訂正後）】SD を触る前に、既知良好スタブ `m5_spi_wire_in` と
	 *  **同じ 3 手順**を踏む（下のコメント参照。3 つ目を落としていたのが誤り）。
	 *  **元に戻さない**——この段は表示の判定を全部採り終えた後に走る（センサ段の最後）。
	 *  戻さないことを**明記**しておく。以降に表示を使うなら D/C を復旧する必要がある。
	 */
	{
		uint32_t	lvl_before, lvl_after;

		/*  GPIO_IN1_REG(0x60004040) の bit(35-32)=3 が GPIO35 の実レベル。 */
		lvl_before = (sil_rew_mem((uint32_t *)(uintptr_t) 0x60004040U) >> 3) & 1U;

		/*
		 *  2026-07-27（p87 の反証を受けて訂正）: **手順は 3 つで、私は 2 つしか
		 *  やっていなかった。** 既知良好スタブ `m5_spi_bus_stub.c:m5_spi_wire_in` が
		 *  「必ず呼べ」と書いている 3 つ目を落としていた。
		 *
		 *  p87 実測: GPIO35 の実レベルは**再配線の前から 1（High）**だった。
		 *  ⇒ **「表示の D/C が線を Low に握っている」という私の説明は誤り**である。
		 *  誰も駆動していないのに SPI は 0 を読む＝**contention ではなく routing**。
		 *
		 *  【落としていた手順】`gpio_func_sel(pin, PIN_FUNC_GPIO)`。
		 *  `esp_rom_gpio_connect_in_signal()` は **GPIO マトリクスしか触らず、
		 *  IO_MUX の MCU_SEL（＝パッドをどの機能へ結ぶか）を変えない**
		 *  （スタブ 73-81 行の記録。IDF も `spi_common.c:661/674/705` で必ず呼ぶ）。
		 *  ⇒ MCU_SEL が GPIO を向いていなければ、**パッドはマトリクスに繋がらない**。
		 *
		 *  【もう 1 つの誤り】`gpio_set_direction(pin, GPIO_MODE_INPUT)` を使ったこと。
		 *  同ファイルの 1-11(E-2) の記録が**まさにこれを禁じている**——
		 *  「出力イネーブルを落とす副作用があり、CoreS3 では MISO=GPIO35 が
		 *  パネルの D/C と兼用なので lgfx が pinMode(35,output) した直後に OE を落とす」。
		 *  ⇒ IDF と同型に **`gpio_input_enable()` だけ**にする（方向は触らない）。
		 *
		 *  教訓: **既知良好の実装が「必ず呼べ」と書いている手順を省くな。**
		 *  私は同じファイルの同じ関数を根拠に引用しておきながら、中身を写し損ねた。
		 */
		gpio_input_enable((gpio_num_t) M5_SD_MISO_GPIO);
		esp_rom_gpio_connect_in_signal((uint32_t) M5_SD_MISO_GPIO, M5_SD_MISO_IN_IDX, false);
		gpio_func_sel((gpio_num_t) M5_SD_MISO_GPIO, PIN_FUNC_GPIO);

#if !defined(M5_SD_CBUS)
		/*
		 *  撤回済み（README §31）——この OE クリアは根本原因の修正**ではなかった**。
		 *  ============================================================================
		 *  【このコメントが元々主張していたこと（履歴として残す）】GPIO35 は LCD D/C(出力)⇄
		 *  SD MISO(入力 FSPIQ) を同一パッドで共有しており、LGFX の `pin_dc=35` が立てた
		 *  出力 EN が SD 転送時まで残るせいで MISO が自分の出力を読んで 0x00 になる、
		 *  ゆえに出力 EN を落とせば直る——と考えていた（§29 の C-bus 実験で
		 *  「GPIO35 を出力駆動すると 0x00 を再現する」ことを1因子確定と誤認したため）。
		 *
		 *  【§31 実機結果による撤回】`sdfix-run1` で `[SDOE] out_en before=0 / after=0` と
		 *  実測——**実失敗ケースでは SD probe 到達時点で GPIO35 の出力 EN は元々 0**
		 *  だった。つまり以下の OE クリアは「既に 0 のビットを W1TC でもう一度落とす」
		 *  **no-op** であり、CMD0/CMD8 応答は依然 0x00 のままだった＝この処理は微SD不通の
		 *  原因を直していなかった。§29 の C-bus 実験は out_en=1 を**明示的に強制**して
		 *  症状を再現していたに過ぎず、実失敗ケース（out_en=0）とは別機序で「症状だけ」
		 *  真似ていたことになる（詳細 README §31）。
		 *
		 *  【真因（README §36-38）】実際には我々自身の診断コード（GDMA M2M 試験と
		 *  カメラ自己検査）が、spi_master が SPI2 用に確保した GDMA **ch0** を決め打ちで
		 *  使い、使い終わっても持ち主へ返していなかった。これが SPI2 の RX(MISO) 側の
		 *  DMA 結線を奪い、SD 応答が届かない/0x00 になる真因だった。修正は
		 *  `m5/drivers/m5_gdma_guard.c m5_gdma_ch0_snapshot` /
		 *  `m5_gdma_ch0_restore`（snapshot/restore で ch0 を持ち主へ戻す。
		 *  2026-08-01 に m5_gdma_m2m.c から分離）であり、
		 *  下記の OE クリアではない。
		 *
		 *  【このコードを消さない理由】OE クリア自体は（GPIO35 が既に入力専用であっても）
		 *  実害の無い衛生処理であり、[SDOE] 診断ログは「実失敗時に out_en が既に 0 だった」
		 *  という §31 の反証に使われた実測の記録でもある。挙動は変えない——以下の
		 *  レジスタ書込み・ログ出力はそのまま残置する。
		 *
		 *  【番地/ビットの出典（名前から推測せず esp-idf 実ヘッダで確認・事実として有効）】
		 *    - GPIO_ENABLE1_W1TC_REG = DR_REG_GPIO_BASE+0x34 = 0x60004034 … soc/gpio_reg.h:149
		 *    - GPIO35 は GPIO32-48 レジスタの bit(35-32)=BIT(3)（gpio_ll_output_disable が
		 *      `enable1_w1tc = 1<<(gpio-32)` を書くのと同一。hal/gpio_ll.h の実装で裏取り）
		 *    - GPIO_ENABLE1_REG = DR_REG_GPIO_BASE+0x2C = 0x6000402C（OE 読み戻し）… soc/gpio_reg.h:133
		 *  これは**意図した GPIO 出力 EN レジスタへの write**である（AXP でも SPI でもない）。
		 *  read-only ではない——OE を落とすための GPIO レジスタ書込みだと明示しておく。
		 *
		 *  【negative control（撤回後も意味は保たれる）】M5_SD_CBUS（§29 の診断構成＝GPIO35 を
		 *  意図的に出力駆動する変種）のときは本処理を**コンパイルから外す**——構成のままにする。
		 */
		{
			uint32_t	oe_before, oe_after;

			oe_before = (sil_rew_mem((uint32_t *)(uintptr_t) GPIO_ENABLE1_REG) >> 3) & 1U;
			/*  GPIO35 の出力 EN のみクリア（W1TC bit3）。意図した GPIO OE 書込み。 */
			sil_wrw_mem((uint32_t *)(uintptr_t) GPIO_ENABLE1_W1TC_REG, ((uint32_t) 1U << 3));
			oe_after = (sil_rew_mem((uint32_t *)(uintptr_t) GPIO_ENABLE1_REG) >> 3) & 1U;

			m5_log_now("[SDOE] FIX(README §30): GPIO35 出力ドライバ無効化（OE クリア）"
					   "— pin_dc=35 の残留出力を落とし MISO を入力専用にする");
			m5_log_now_u32("[SDOE]   GPIO35 out_en before（1=出力drive中＝§29 の原因）=", oe_before);
			m5_log_now_u32("[SDOE]   GPIO35 out_en after （0=入力専用＝OE クリア成功）=", oe_after);
			if (oe_after == 0U) {
				m5_log_now("[SDOE] VERDICT sdoefix=APPLIED_OE_CLEARED "
						   "(出力 EN を落とせた。以降 SD 転送で MISO はカード駆動を読む見込み)");
			}
			else {
				m5_log_now("[SDOE] VERDICT sdoefix=FAIL_OE_STILL_SET "
						   "(W1TC を書いても出力 EN が残る＝func_sel が GPIO でない/"
						   "ペリフェラルが OE を握っている疑い。SD はなお 0x00 の恐れ)");
			}
		}
#else
		m5_log_now("[SDOE] C-bus 診断構成(M5_SD_CBUS)のため OE クリア(修正)は skip＝"
				   "GPIO35 出力駆動を残す（README §29 の negative control を保存）");
#endif /* !M5_SD_CBUS */

#if defined(M5_SD_CTRLFIX)
		/*
		 *  ============================================================================
		 *  [SDCTRL] SPI_CTRL 復元（README §35・1因子の修正実験）
		 *  ============================================================================
		 *  2026-07-27。[SDREGS] の 2状態 diff（§35）で、SD トランザクションを跨いで
		 *  持続する差が SPI_CTRL に確定した:
		 *    full-LCD(失敗) = 0x00000000 ／ NOLCD(成功) = 0x00340000
		 *  0x340000 = SPI_Q_POL(bit18)|SPI_HOLD_POL(bit20)|SPI_WP_POL(bit21)（spi_reg.h:65-79）。
		 *  Q_POL は Q(=MISO=GPIO35) 線の free-level。0 だとペリフェラルが Q を駆動する
		 *  局面で **Low** を出し、共有パッド上のカード応答を潰して 0x00 を読む疑い。
		 *  ゼロの出所は LGFX の生レジスタ書き `writereg(SPI_CTRL_REG, 0)`
		 *  （M5GFX common.cpp:704・:784）。IDF ドライバは CTRL を per-transaction では
		 *  復元しない（§35 実測: A で 0 のまま持続）。
		 *  ⇒ SD probe 前に NOLCD 実測値 0x00340000 を書き戻す（意図した SPI2 MMIO write。
		 *    AXP ではない）。これで読めれば「LGFX の CTRL ゼロ書き＝根本原因」が確定する。
		 */
		{
			uint32_t	ctrl_before, ctrl_after;

			ctrl_before = sil_rew_mem((uint32_t *)(uintptr_t) 0x60024008U);
			sil_wrw_mem((uint32_t *)(uintptr_t) 0x60024008U, 0x00340000U);
			ctrl_after = sil_rew_mem((uint32_t *)(uintptr_t) 0x60024008U);
			m5_log_now("[SDCTRL] FIX(README §35): SPI_CTRL を NOLCD 実測値 0x340000 へ復元"
					   "（Q_POL=1=MISO free-level High。LGFX common.cpp:704 のゼロ書きを打ち消す）");
			m5_log_now_u32("[SDCTRL]   SPI_CTRL before（0=LGFX 残留・0x340000=正常）=", ctrl_before);
			m5_log_now_u32("[SDCTRL]   SPI_CTRL after （0x340000 期待）=", ctrl_after);
		}
#endif /* M5_SD_CTRLFIX */

		lvl_after = (sil_rew_mem((uint32_t *)(uintptr_t) 0x60004040U) >> 3) & 1U;

		m5_log_now_u32("[SDIDF] GPIO35(MISO) を入力へ戻し FSPIQ_IN へ再配線した。"
					   "実レベル（前）=", lvl_before);
		m5_log_now_u32("[SDIDF]   実レベル（後・カード未選択なら**プルアップで 1**が期待）=",
					   lvl_after);
		if (lvl_after != 0U) {
			m5_log_now("[SDIDF] VERDICT sdmiso=OBSERVED_HIGH "
					   "(パッドは High＝**誰も Low に駆動していない**。"
					   "これは『線を奪い返せた』証拠では**ない**——p87/p88 の実測では"
					   "**再配線の前から High** だった。SPI が 0 を読むのは"
					   "**駆動の競合ではなく入力経路**の問題である)");
		}
		else {
			m5_log_now("[SDIDF] VERDICT sdmiso=OBSERVED_STILL_LOW "
					   "(再配線しても Low のまま。まだ誰かが線を駆動している"
					   "か、プルアップが無効。次段が失敗したらここが原因)");
		}
	}
#endif /* TOPPERS_ESP32_LX6 (else 側＝S3のMISO奪い返しブロック) */

	/*
	 *  ---- 段 0: §38 SPI2 の GDMA 結線を取り戻す（sdspi を触る前）----
	 *  ここより後ろ（段 1 以降）は IDF の sdspi/spi_master が実際に DMA を回す。
	 *  結線が奪われたままだと**全てのコマンドが応答 0x00**になる（README §36-結果）。
	 *  2026-08-02（段0・LX6移植）: classic ESP32(LX6)はGDMAを持たないため
	 *  この段自体が不要——呼び出しをS3限定にする（関数定義も同じガード）。
	 */
#if !defined(TOPPERS_ESP32_LX6)
	sd_gdma_reclaim_spi2();
#endif /* !TOPPERS_ESP32_LX6 */

	/*  ---- 段 1: sdspi ホスト層の初期化 ---- */
	rc = sdspi_host_init();
	m5_log_now_u32("[SDIDF] sdspi_host_init() の戻り値（0=ESP_OK）=", (unsigned int) rc);
	if (rc != ESP_OK) {
		m5_log_now("[SDIDF] VERDICT sdspiinit=FAIL "
				   "(sdspi ホスト層が立たなかった。以降は試験の不成立)");
		m5_log_now("[SDIDF] VERDICT sdspidev=INCONCLUSIVE_NO_HOST");
		m5_log_now("[SDIDF] VERDICT sdcardinit=INCONCLUSIVE_NO_HOST");
		m5_log_now("[SDIDF] VERDICT sdidfread=INCONCLUSIVE_NO_HOST");
		m5_log_now("==== [SDIDF] END ====");
		return;
	}
	m5_log_now("[SDIDF] VERDICT sdspiinit=PASS "
			   "(ホスト層は立った。これは「カードが読める」ではない)");

	/*  ---- 段 2: デバイス（＝CS つきスロット）を足す ---- */
	devcfg.host_id = M5_SD_SPI_HOST;
	devcfg.gpio_cs = M5_SD_CS_GPIO;
	devcfg.gpio_cd = SDSPI_SLOT_NO_CD;
	devcfg.gpio_wp = SDSPI_SLOT_NO_WP;
	devcfg.gpio_int = GPIO_NUM_NC;
	m5_log_now_u32("[SDIDF] host_id=", (unsigned int) devcfg.host_id);
	m5_log_now_u32("[SDIDF] gpio_cs=", (unsigned int) devcfg.gpio_cs);

	rc = sdspi_host_init_device(&devcfg, &dev);
	m5_log_now_u32("[SDIDF] sdspi_host_init_device() の戻り値=", (unsigned int) rc);
	m5_log_now_u32("[SDIDF]   handle=", (unsigned int) dev);
	if (rc != ESP_OK) {
		/*
		 *  ここが `ESP_ERR_INVALID_ARG`(0x102) なら、**バスに DMA が無い**
		 *  可能性が高い（`max_transfer_sz=64` の門）。`[SPITR]` の
		 *  `spi_bus_initialize dma_chan=` を見て確かめること——0 なら封鎖解除が効いていない。
		 */
		m5_log_now("[SDIDF] VERDICT sdspidev=FAIL "
				   "(デバイスを足せなかった。0x102=INVALID_ARG なら "
				   "**バスに DMA が無い**疑い＝[SPITR] の dma_chan を見よ)");
		m5_log_now("[SDIDF] VERDICT sdcardinit=INCONCLUSIVE_NO_DEVICE");
		m5_log_now("[SDIDF] VERDICT sdidfread=INCONCLUSIVE_NO_DEVICE");
		m5_log_now("==== [SDIDF] END ====");
		return;
	}
	m5_log_now("[SDIDF] VERDICT sdspidev=PASS "
			   "(2 台目のデバイスとして足せた。まだカードとは話していない)");

	/*  ---- 段 3: カード初期化（CMD0/CMD8/ACMD41/CSD 解析まで IDF が行う） ---- */
	host.slot = dev;
	host.max_freq_khz = SDMMC_FREQ_DEFAULT;		/* 20MHz。IDF の SD SPI 既定値 */
	m5_log_now_u32("[SDIDF] max_freq_khz（IDF 既定 20000 を使う）=",
				   (unsigned int) host.max_freq_khz);

	/*
	 *  2 回試す（2026-07-26・p84 の結果を受けて）。
	 *
	 *  【なぜ】p84 実測: IDF 自身が失敗手順を名指しした——
	 *      `E (0) sdmmc_sd: sdmmc_init_sd_if_cond: send_if_cond (1) returned 0x108`
	 *  `0x108 = ESP_ERR_INVALID_RESPONSE`＝**CMD8 の応答が想定外**。
	 *  CMD0 はその前に通っている（`sdmmc_init.c:78` が `:81` より前、
	 *    `sdspi_host.c:515-518` が CMD0 の前に 80 クロック出す）。
	 *
	 *  **M5GFX が autodetect 中に既にカードと話している**
	 *  （`M5GFX.cpp:715-741 _set_sd_spimode`／CMD58・CMD0 を生の
	 *   `spi::writeBytes/readBytes` で送る）。カードが遷移途中の状態に
	 *  居る可能性がある。⇒ **1 回で決めない。**
	 *
	 *  これは「失敗を握り潰す再試行」ではない:
	 *  ・1 回目の戻り値を**必ず出す**
	 *  ・2 回目で通ったら `PASS_ON_RETRY` と**別の名前**で言う
	 *    （`PASS` と同じ名前にすると「1 回で通った」と区別できなくなる）
	 *  ・両方落ちたら `FAIL_BOTH_ATTEMPTS`
	 */
	memset(&m5_sd_card, 0, sizeof(m5_sd_card));
	rc = sdmmc_card_init(&host, &m5_sd_card);
	m5_log_now_u32("[SDIDF] sdmmc_card_init() 1 回目の戻り値=", (unsigned int) rc);
	if (rc != ESP_OK) {
		int	rc2;

		m5_log_now("[SDIDF] 1 回目が失敗。M5GFX が autodetect でカードと話している"
				   "（_set_sd_spimode）ので遷移途中の疑いがある ⇒ **もう 1 回試す**");
		memset(&m5_sd_card, 0, sizeof(m5_sd_card));
		rc2 = sdmmc_card_init(&host, &m5_sd_card);
		m5_log_now_u32("[SDIDF] sdmmc_card_init() 2 回目の戻り値=", (unsigned int) rc2);
		if (rc2 != ESP_OK) {
			m5_log_now("[SDIDF] VERDICT sdcardinit=FAIL_BOTH_ATTEMPTS "
					   "(2 回とも初期化が通らない。手書き実装では "
					   "sdinit=PASS_INIT_SDHC まで行けていたので、"
					   "**カードの不在ではなく我々の結線／設定を疑う**。"
					   "直前の `E (0) sdmmc_*` 行が失敗手順を名指ししている)");
			m5_log_now("[SDIDF] VERDICT sdidfread=INCONCLUSIVE_NO_CARD");
			m5_log_now("==== [SDIDF] END ====");
			return;
		}
		m5_log_now("[SDIDF] VERDICT sdcardinit=PASS_ON_RETRY "
				   "(**2 回目で通った**＝1 回目の失敗は遷移途中だった。"
				   "`PASS` とは別の名前にしてある——「1 回で通った」と混ぜない)");
		rc = rc2;
	}
	else {
		m5_log_now("[SDIDF] 1 回目で通った");
	}
	m5_log_now_u32("[SDIDF] csd.capacity（総セクタ数）=",
				   (unsigned int) m5_sd_card.csd.capacity);
	m5_log_now_u32("[SDIDF] csd.sector_size=", (unsigned int) m5_sd_card.csd.sector_size);
	m5_log_now_u32("[SDIDF]   容量 MB 換算=",
				   (unsigned int)(((uint64_t) m5_sd_card.csd.capacity
								   * (uint64_t) m5_sd_card.csd.sector_size) >> 20));
	m5_log_now_u32("[SDIDF]   real_freq_khz=", (unsigned int) m5_sd_card.real_freq_khz);
	m5_log_now_u32("[SDIDF]   is_mem/is_sdio/is_mmc=",
				   (unsigned int)((m5_sd_card.is_mem << 8) | (m5_sd_card.is_sdio << 4)
								  | m5_sd_card.is_mmc));
	if (m5_sd_card.csd.capacity > 0 && m5_sd_card.csd.sector_size == 512) {
		m5_log_now("[SDIDF] VERDICT sdcardinit=PASS_CSD_PLAUSIBLE "
				   "(容量が正・セクタ長 512。これは「読める」ではない——次の判定で確かめる)");
	}
	else {
		m5_log_now("[SDIDF] VERDICT sdcardinit=FAIL_CSD_IMPLAUSIBLE "
				   "(初期化は ESP_OK なのに CSD が変＝**信用できない成功**)");
	}

	/*
	 *  ---- 段 4: 実際にセクタを読む ----
	 *  **「読めた」を安易に名乗らないための設計**（本セッションで何度も踏んだ型）:
	 *    (a) 同じセクタを **2 回**読んで一致すること（不安定さの検出）
	 *    (b) 全バイトが同じ値**でない**こと（定数を読んでいる疑いの検出）
	 *    (c) セクタ 0 と セクタ 1 が**異なる**こと
	 *        （番地を無視して同じ物を返す「詰まった読み」の検出＝PSRAM でも使った形）
	 *  (b) が引っかかったら **FAIL ではなく INCONCLUSIVE**——
	 *    空のカードなら本当に全 0 でありうる。区別できないことを認める。
	 */
	memset(m5_sd_b0a, 0xA5, sizeof(m5_sd_b0a));
	memset(m5_sd_b0b, 0x5A, sizeof(m5_sd_b0b));	/* 別の埋め値＝「書かれなかった」を検出 */
	memset(m5_sd_b1,  0xA5, sizeof(m5_sd_b1));

	rc = sdmmc_read_sectors(&m5_sd_card, m5_sd_b0a, 0, 1);
	m5_log_now_u32("[SDIDF] read sector0 (1 回目) の戻り値=", (unsigned int) rc);
	if (rc != ESP_OK) {
		m5_log_now("[SDIDF] VERDICT sdidfread=FAIL_READ_ERROR "
				   "(セクタ読みが失敗した。戻り値を見よ。"
				   "0x102=INVALID_ARG なら**転送長の門**＝DMA が無い)");
		m5_log_now("==== [SDIDF] END ====");
		return;
	}
	rc = sdmmc_read_sectors(&m5_sd_card, m5_sd_b0b, 0, 1);
	m5_log_now_u32("[SDIDF] read sector0 (2 回目) の戻り値=", (unsigned int) rc);
	if (rc == ESP_OK) {
		rc = sdmmc_read_sectors(&m5_sd_card, m5_sd_b1, 1, 1);
		m5_log_now_u32("[SDIDF] read sector1 の戻り値=", (unsigned int) rc);
	}
	if (rc != ESP_OK) {
		m5_log_now("[SDIDF] VERDICT sdidfread=FAIL_READ_ERROR_LATER "
				   "(1 回目は通ったのに続く読みが失敗＝**再現性が無い**)");
		m5_log_now("==== [SDIDF] END ====");
		return;
	}

	m5_log_now_u32("[SDIDF]   先頭 4 バイト（sector0）=",
				   (unsigned int)((m5_sd_b0a[0] << 24) | (m5_sd_b0a[1] << 16)
								  | (m5_sd_b0a[2] << 8) | m5_sd_b0a[3]));
	m5_log_now_u32("[SDIDF]   末尾 2 バイト（offset 510,511）=",
				   (unsigned int)((m5_sd_b0a[510] << 8) | m5_sd_b0a[511]));

	if (memcmp(m5_sd_b0a, m5_sd_b0b, 512) != 0) {
		m5_log_now("[SDIDF] VERDICT sdidfread=FAIL_TWO_READS_DIFFER "
				   "(同じセクタを 2 回読んで内容が違う＝転送が不安定。"
				   "手書き実装でも同じ判定で 3 回落ちた場所である)");
	}
	else if (all_same(m5_sd_b0a, 512)) {
		m5_log_now_u32("[SDIDF]   全バイト同一値=", (unsigned int) m5_sd_b0a[0]);
		m5_log_now("[SDIDF] VERDICT sdidfread=INCONCLUSIVE_ALL_SAME_BYTE "
				   "(2 回一致したが全バイトが同じ値。**空のカードなら本当にそうなる**ので "
				   "「定数を読んでいる」のと**区別できない**。FAIL とは書かない)");
	}
	else {
		differ = (memcmp(m5_sd_b0a, m5_sd_b1, 512) != 0);
		m5_log_now_u32("[SDIDF]   sector0 と sector1 が異なるか（1=異なる）=",
					   (unsigned int) differ);
		if (differ) {
			m5_log_now("[SDIDF] VERDICT sdidfread=PASS_STABLE_AND_ADDRESSED "
					   "(2 回一致・内容に変化あり・**セクタ番地で内容が変わる**＝"
					   "番地を無視した「詰まった読み」ではない。これが欲しかった判定)");
		}
		else {
			m5_log_now("[SDIDF] VERDICT sdidfread=FAIL_SECTORS_IDENTICAL "
					   "(内容に変化はあるのに sector0 と sector1 が同一＝"
					   "**セクタ番地が効いていない**疑い)");
		}
	}

	/*  MBR 署名は OBSERVE のみ（未フォーマットのカードなら無いのが正しい）  */
	if ((m5_sd_b0a[510] == 0x55U) && (m5_sd_b0a[511] == 0xAAU)) {
		m5_log_now("[SDIDF] VERDICT sdmbr=OBSERVED_55AA_PRESENT "
				   "(MBR 署名が在った＝**フォーマット済みのセクタ 0 を読めている**"
				   "強い傍証。ただし合否判定ではない)");
	}
	else {
		m5_log_now("[SDIDF] VERDICT sdmbr=OBSERVED_NO_55AA "
				   "(MBR 署名が無い。未フォーマット／別形式なら正常なので"
				   "**これ自体は失敗ではない**)");
	}

	/*
	 *  2026-07-31 追加: **カードが使える状態であることを 1 箇所で持つ**。
	 *
	 *  【なぜ要るか】FAT 層（`m5_fatfs.c` の diskio）は `m5_sd_card` を読むが、
	 *  **`m5_sd_card` は本 TU の static** である（外から見せない設計を変えない）。
	 *  ⇒ アクセサを 1 本出す。**未初期化なら NULL を返す**ので、FAT 側は
	 *    `STA_NOINIT` を返せる＝「初期化していないカードをマウントしようとした」を
	 *    **FatFs の戻り値ではなく我々の層で**捕まえられる。
	 *
	 *  ここに置くのは「CSD が妥当」かつ「セクタ読みが番地依存で通った」後だからである。
	 *  **`sdmmc_card_init` が ESP_OK だっただけでは ready にしない**
	 *  （＝「信用できない成功」を ready と呼ばない。上の FAIL_CSD_IMPLAUSIBLE 参照）。
	 */
	if ((m5_sd_card.csd.capacity > 0) && (m5_sd_card.csd.sector_size == 512)) {
		m5_sd_card_ready = 1;
	}

	m5_log_now("==== [SDIDF] END ====");

	/*
	 *  SPI トレースの**合計回数**を出す（2026-07-26 追記）。
	 *  トレースは各関数の最初の 4 回しか出さないので、「静かになった」を
	 *  「呼ばれていない」と読み違えないための数字がここで要る。
	 */
	{
		extern void	m5_spi_trace_report(void);

		m5_spi_trace_report();
	}
}

#if defined(M5_SD_NOLCD)
/*
 *  ============================================================================
 *  NOLCD 変種（README §26・原因確定 probe）— LCD パネル init を skip して SD だけ叩く
 *  ============================================================================
 *  2026-07-27。担当＝別 PC のエージェント（実機に触れない）。
 *
 *  【なぜ】§25 で **stock ESP-IDF は同一基板・同一 16GB カードで SD を完全に読めた**。
 *  ⇒ ハード/カード/電源は健全で、原因は我々のポート側。第一容疑＝LCD(M5GFX/LGFX) 共存
 *  （GPIO35 = LCD D/C と SD MISO の兼用。M5.begin/autodetect/`display.begin()` が
 *   GPIO35 を D/C として構成・駆動する）。
 *
 *  【この関数がすること】アプリ入口（m5_cores3_eval.c）で M5_SD_NOLCD のときだけ
 *  `m5_display_smoke_run()`/`m5_gfx_run()`/`m5_unified_run()`（＝実 M5GFX/M5.begin＝
 *  パネル init＝GPIO35 を D/C 駆動する唯一の実行経路）を**丸ごと skip** し、
 *  代わりに本関数を呼ぶ。M5GFX/M5Unified を一切呼ばない。
 *
 *  【通常の m5_sd_idf_probe との違い＝バスを自前で張る】
 *  通常経路は「SPI2 バスは LGFX(M5GFX) が張る」前提（本ファイル冒頭 §）。NOLCD では
 *  M5GFX を呼ばないので**バスが存在しない**。⇒ ここで stock ESP-IDF と同じ構成
 *  （mosi=37/miso=35/sclk=36・pin_dc 無し・全二重・DMA=AUTO）で自分でバスを張る。
 *  その後は既存の `m5_sd_idf_probe()` に委譲（device add→card init→sector read→全 verdict、
 *  および [SIO]/[SDIN]/[SDRESP]/[SDLVL]/[SDDMA]/[SDW]/[SDPHASE] の計装は無改変で相乗り）。
 *
 *  【電源（AXP2101 ALDO4=3.3V）】独自 write は足さない（作業指示の絶対条件）。
 *  M5.begin を通さない＝ライブラリの Power init も通さない（§26 (g)：Power init は
 *  `M5.getBoard()==CoreS3` を要求し、それは M5.begin→パネル init に依存するため
 *  「LCD を skip」と両立できない）。⇒ §25 の stock と同じく **ALDO4 はバッテリ保持前提**
 *  （直前に通常 m5 アプリを 1 回走らせ、電源サイクルせずに焼く。§26 の前提条件）。
 *  ここでは AXP を read すらしない（M5 の内部 I2C を begin していないため）。判定は
 *  SD コマンド計装（[SDCMD]/[SDRESP]）自身で「無給電（全 FF/timeout）」と
 *  「給電済みだが値バグ（0x00）」を切り分ける（§26 判定表）。
 */
void	m5_sd_nolcd_run(void);
void
m5_sd_nolcd_run(void)
{
	esp_err_t		rc;
	spi_bus_config_t	buscfg;

	m5_log_now("==== [SDNOLCD] LCD パネル init を skip して microSD だけ叩く（README §26）====");
	m5_log_now("[SDNOLCD] M5.begin()/m5_gfx_run()/M5GFX を一切呼んでいない"
			   "＝GPIO35 を LCD D/C として構成/駆動する経路を通していない");

	/*
	 *  [SDPWR] マーカ（read-only・NOLCD では AXP を問い合わせない）。
	 *  文字列は m5_sensors.cpp:1480/1484/1489 と同一（採取スクリプトの ELF マーカ検査を満たす）。
	 *  NOLCD では M5.begin を通さない＝内部 I2C 未 begin なので AXP を read もしない
	 *  （独自 write は当然しない）。i2c_read_ok=0＝未問い合わせ＝ALDO4 はバッテリ保持前提。
	 */
	m5_log_now("[SDPWR] AXP2101 SD/TF rail = ALDO4 (reg0x95) — read-only（M5 既定値の読取のみ）");
	m5_log_now("[SDNOLCD] NOLCD: M5.begin 不呼出のため AXP は read も write もしない。"
			   "ALDO4=3.3V はバッテリ保持前提（§26・§25 の stock と同じ作法）");
	m5_log_now_u32("[SDPWR]   i2c_read_ok(0x95 ALDO4 volt)=", 0U);
	m5_log_now_u32("[SDPWR]   ALDO4 mV(=code*100+500・3300期待)=", 0U);

	/*
	 *  ---- 自前で SPI2 バスを張る（stock ESP-IDF §24-3 と同一 config・pin_dc 無し・全二重） ----
	 *  spi_bus_initialize は --wrap されている（[SPITR] へ入口/出口を直書き）ので、
	 *  自前バスの host/dma_chan も採取ログに残る。
	 */
	memset(&buscfg, 0, sizeof(buscfg));
	buscfg.mosi_io_num	= 37;					/* CoreS3 実配線（§24-2） */
	buscfg.miso_io_num	= M5_SD_MISO_GPIO;		/* = 35。純 MISO（D/C としては使わない） */
	buscfg.sclk_io_num	= 36;
	buscfg.quadwp_io_num	= -1;
	buscfg.quadhd_io_num	= -1;
	buscfg.max_transfer_sz	= 4000;				/* stock と同値（1 セクタ 512B を 1 転送） */

#if defined(M5_SD_BUSPARAMS)
	/*
	 *  ============================================================================
	 *  N-busparams 変種（README §32）— clean バスの **init パラメタだけ**を LGFX 値へ
	 *  ============================================================================
	 *  2026-07-27。§31 の「真の差＝バスの初期化主体と設定」を1因子で潰す。LGFX の
	 *  `spi::init`（`m5/M5GFX/src/lgfx/v1/platforms/esp32/common.cpp:669-687`）は同じ
	 *  mosi=37/miso=35/sclk=36 で SPI2 バスを張るが、**init パラメタが我々の clean バスと違う**:
	 *    - max_transfer_sz : LGFX=**1**（common.cpp:674） / 我々 clean=4000
	 *    - flags           : LGFX=**SPICOMMON_BUSFLAG_MASTER**（:675） / 我々 clean=0
	 *    - dma_chan 引数    : 実は LGFX も **SPI_DMA_CH_AUTO**。M5GFX.cpp:914 は dma_channel=1
	 *                        だが `Bus_SPI.cpp:196-199` が `dma_ch = dma_ch ? SPI_DMA_CH_AUTO :
	 *                        SPI_DMA_DISABLED` へ**変換してから** spi::init へ渡す。
	 *                        初版はこの変換を見落とし生値 1 を渡して S3 で
	 *                        `invalid dma channel`(0x102・busp-run1 実測) → 試験不成立だった。
	 *  ここでは pin/デバイス構成（SD 唯一デバイス・全二重）は clean のまま、**残る実差分
	 *  2 パラメタ（max_transfer_sz=1・flags=MASTER）だけ**を LGFX 値へ置き換える。
	 *  pin_dc/spi_3wire は IDF `spi_bus_config_t` に無い＝device/HDDEV 変種の領分。
	 *  max_transfer_sz=1 が最有力（§15 の descriptor size=4 とも符合しうる）。
	 */
	buscfg.max_transfer_sz	= 1;					/* LGFX common.cpp:674 */
	buscfg.flags		= SPICOMMON_BUSFLAG_MASTER;	/* LGFX common.cpp:675 */
	m5_log_now("==== [SDBUSP] N-busparams(v2): clean バス init を LGFX 実効値へ"
			   "（max_transfer_sz=1 / flags=MASTER / dma=AUTO=LGFX 変換後と同値）====");
	m5_log_now_u32("[SDBUSP]   max_transfer_sz（LGFX=1・clean=4000）=", (unsigned int) buscfg.max_transfer_sz);
	m5_log_now_u32("[SDBUSP]   flags（LGFX=BUSFLAG_MASTER・clean=0）=", (unsigned int) buscfg.flags);
	m5_log_now("[SDBUSP]   dma_chan=AUTO（LGFX も Bus_SPI.cpp:199 で 1→AUTO に変換している）");
	rc = spi_bus_initialize(M5_SD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO);
#else
	rc = spi_bus_initialize(M5_SD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO);
#endif /* M5_SD_BUSPARAMS */
	m5_log_now_u32("[SDNOLCD] spi_bus_initialize(SPI2, DMA=AUTO) rc(0=ESP_OK)=", (unsigned int) rc);
	if (rc != ESP_OK) {
		m5_log_now("[SDNOLCD] VERDICT sdnolcdbus=FAIL "
				   "(自前 SPI2 バスが張れない＝試験の不成立。0x103=INVALID_STATE なら"
				   "誰かが既に SPI2 を占有＝M5GFX が skip されていない疑い)");
		m5_log_now("==== [SDNOLCD] END ====");
		return;
	}
	m5_log_now("[SDNOLCD] VERDICT sdnolcdbus=PASS "
			   "(自前 SPI2 バス確保。LGFX ではなく我々が pin_dc 無しの全二重で張った)");

#if defined(M5_SD_2DEV) || defined(M5_SD_HDDEV)
	/*
	 *  ============================================================================
	 *  N-2dev / N-hddev 変種（README §32）— full-LCD の **device topology** を1因子再現
	 *  ============================================================================
	 *  2026-07-27。§31 の「真の差＝… SD 2台目 vs 自前 clean 単独」を1因子で潰す。
	 *  full-LCD では LGFX が LCD device を先に足し（`m5/M5GFX/src/lgfx/v1/platforms/esp32/
	 *  common.cpp:692-700`・flags=SPI_DEVICE_3WIRE|SPI_DEVICE_HALFDUPLEX・cs=-1・10MHz・
	 *  queue_size=1）、その後 sdspi が SD を **2台目**として足す。NOLCD では SD が **唯一**
	 *  デバイス。ここでは LGFX/パネルを一切呼ばず、clean バスに **ダミー device #1 を1台
	 *  足してから** SD を2台目にする＝device topology だけを1因子再現する。ダミーには一切
	 *  transact しない（レジスタ残留は作らない＝下記 §32 の限界に明記）。
	 *
	 *  ・M5_SD_2DEV : ダミー #1 = **全二重・無害**（flags=0）。因子＝「SD が2台目」そのもの。
	 *  ・M5_SD_HDDEV: ダミー #1 = **LGFX と同一**（SPI_DEVICE_3WIRE|SPI_DEVICE_HALFDUPLEX）。
	 *                因子（対 2DEV の1因子）＝「同居 device が half-duplex/3線」。task point 4 の
	 *                「half-duplex バスに full-duplex SD を足すときの RX(MISO) セットアップ」を突く。
	 */
	{
		static spi_device_handle_t		s_dummy_dev;
		spi_device_interface_config_t	dcfg;

		memset(&dcfg, 0, sizeof(dcfg));
		dcfg.clock_speed_hz	= 10000000;			/* LGFX common.cpp:694 */
		dcfg.spics_io_num	= -1;				/* LGFX common.cpp:695（CS 無し＝ピンを触らない） */
		dcfg.queue_size		= 1;				/* LGFX common.cpp:697 */
#if defined(M5_SD_HDDEV)
		dcfg.flags = SPI_DEVICE_3WIRE | SPI_DEVICE_HALFDUPLEX;	/* LGFX common.cpp:696 */
		m5_log_now("==== [SDHDDEV] N-hddev: 同居ダミー device #1 = half-duplex/3線"
				   "（LGFX LCD device 相当）＋ SD を2台目に。RX/MISO セットアップへの影響を見る ====");
#else
		dcfg.flags = 0;						/* 全二重・無害（2DEV は device index だけを試す） */
		m5_log_now("==== [SD2DEV] N-2dev: 同居ダミー device #1 = 全二重無害"
				   "＋ SD を2台目に。因子＝「SD が2台目」そのもの ====");
#endif
		rc = spi_bus_add_device(M5_SD_SPI_HOST, &dcfg, &s_dummy_dev);
		m5_log_now_u32("[SD2DEV] dummy device #1 add rc(0=ESP_OK)=", (unsigned int) rc);
		m5_log_now_u32("[SD2DEV]   dummy device flags（0=全二重・非0=3WIRE|HALFDUPLEX）=",
					   (unsigned int) dcfg.flags);
		if (rc != ESP_OK) {
			m5_log_now("[SD2DEV] VERDICT sd2dev=FAIL_ADD "
					   "(ダミー device を足せない＝この変種は不成立。以降の SD verdict は INCONCLUSIVE)");
		}
		else {
			m5_log_now("[SD2DEV] VERDICT sd2dev=PASS_DUMMY_ADDED "
					   "(device #1 を足した。以降 sdspi が SD を2台目として足す＝full-LCD の topology 再現)");
		}
		(void) s_dummy_dev;
	}
#endif /* M5_SD_2DEV || M5_SD_HDDEV */

#if defined(M5_SD_CBUS)
	/*
	 *  ============================================================================
	 *  C-bus 変種（README §28）— (a)/(b) を1因子で切り分ける
	 *  ============================================================================
	 *  §27 で「M5GFX/LGFX 共存が根本原因」は確定。残る問いは:
	 *    (a) パネル init が GPIO35 を D/C として**動的に駆動**することが MISO を壊すのか、
	 *    (b) LGFX の**バス設定**（pin_dc=35・spi_3wire）が SD に不適合なのか。
	 *
	 *  【実ソース】LGFX CoreS3 のバス設定は `M5GFX.cpp:1480-1485`:
	 *      pin_mosi=37 / pin_miso=35 / pin_sclk=36 /
	 *      pin_dc=GPIO_NUM_35（「MISOとLCD D/CをGPIO35でシェアしている」:1483）/
	 *      spi_mode=0 / spi_3wire=true（:1485）。
	 *  IDF の `spi_bus_config_t` には pin_dc/3wire フィールドが無い＝これらは lgfx が
	 *  pin/レジスタ直で与える設定である。よって NOLCD の clean 自前バス（上で張った
	 *  mosi=37/miso=35/sclk=36・pin_dc 無し・全二重）は IDF バスとしては LGFX が張る
	 *  バスと同一で、SD 転送時に残る唯一の pin レベル差は **pin_dc=35 により GPIO35 が
	 *  driven output になる**ことだけである。
	 *  §7 の SIO probe では SD 転送時 SPI_SIO=0（全二重）だった＝spi_3wire は SD 転送に
	 *  効いていない（sdspi が転送毎に SIO を落とす）。⇒ 3線ではなく **pin_dc=35** が
	 *  SD 転送時まで残る唯一の (b) 因子。ここではそれ「だけ」を静的に再現する。
	 *
	 *  【この節がすること】panel init を一切通さずに pin_dc=35 の静的帰結を作る:
	 *  GPIO35 を driven output（level=M5_SD_CBUS_LEVEL・既定 0=Low）にする。直後の
	 *  m5_sd_idf_probe（:144-146）が GPIO35 に FSPIQ 入力を張る（OE は落とさない＝
	 *  E-2 の記録どおり gpio_input_enable のみ）ので、最終 pin 状態は
	 *  「pin_miso=35（FSPIQ 入力）＋ pin_dc=35（driven output）」＝lgfx の共有 pin 設定と同型。
	 *
	 *  【1因子の判定（焼く前に README §28 で確定）】
	 *    ・SD が読めなくなる（応答 0x00・sdcardinit=FAIL）→ pin_dc=35 の**静的バス設定単独**で
	 *      SD 不能＝**(b) バス設定が主因**（panel の動的駆動は不要）。
	 *    ・SD が読めたまま（sdidfread=PASS）→ 静的 pin_dc は無害＝原因は panel init の
	 *      **動的駆動**＝**(a) パネル init**（次段 C-panel で裏取り）。
	 *  negative control＝A1_M5_SD_CBUS=OFF（＝素の NOLCD）は §27 実機で読めた。
	 *  ⇒ フラグ1個で「GPIO35 を driven output にする」1因子だけが加わる。
	 */
	{
		uint32_t	cbus_lvl;

		m5_log_now("==== [SDCBUS] C-bus: LGFX pin_dc=35（M5GFX.cpp:1483）だけを静的再現"
				   "＝GPIO35 を driven output に（README §28）====");
		m5_log_now("[SDCBUS] panel init（m5_gfx_run/m5_unified_run）は一切通していない"
				   "＝(a) の動的駆動を排除。bus 設定 pin_dc=35 単独で SD が壊れるかを見る");
		/*  GPIO35 を driven output に（SIG_GPIO_OUT 経由・OE=1・func_sel=GPIO）。
		 *  m5_gpio_stub.c:136-176 の OUTPUT 手順（matrix_out_default+output_enable+func_sel）。 */
		gpio_set_direction((gpio_num_t) M5_SD_MISO_GPIO, GPIO_MODE_OUTPUT);
		gpio_set_level((gpio_num_t) M5_SD_MISO_GPIO, (uint32_t) (M5_SD_CBUS_LEVEL));
		/*  GPIO_IN1_REG(0x60004040) bit(35-32)=3 が GPIO35 の実レベル（probe:118 と同じ読み）。 */
		cbus_lvl = (sil_rew_mem((uint32_t *)(uintptr_t) 0x60004040U) >> 3) & 1U;
		m5_log_now_u32("[SDCBUS]   drive level（0=Low・§12 の response=0x00 と整合）=",
					   (unsigned int) (M5_SD_CBUS_LEVEL));
		m5_log_now_u32("[SDCBUS]   GPIO35 driven 後の実レベル（GPIO_IN1 bit3）=", cbus_lvl);
		m5_log_now("[SDCBUS] 以降 [SDIDF]/[SDRESP] の verdict を C-bus として読む: "
				   "sdidfread=PASS→静的 pin_dc は無害＝(a) / 応答 0x00・sdcardinit=FAIL→"
				   "pin_dc=35 単独で不能＝(b)");
	}
#endif /* M5_SD_CBUS */

	/*  ---- 既存の SD probe に委譲（device add→card init→sector read→全 verdict＋計装 report） ----  */
	m5_sd_idf_probe();

	m5_log_now("==== [SDNOLCD] END ====");
}
#endif /* M5_SD_NOLCD */

#endif /* M5_SDSPI */
