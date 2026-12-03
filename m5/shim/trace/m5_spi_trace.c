/*
 *  ============================================================================
 *  `spi_bus_initialize()` が**どこまで進んだか**を直書きで追う（`A1_M5_SDSPI` 限定）
 *  ============================================================================
 *  2026-07-26。
 *
 *  【なぜ要るか】実機 p75/p76 で `spi_bus_initialize()` がハングした。
 *  **本命を 2 つ立てて 2 つとも外した**（gdma がリンクされていない説／セマフォ枯渇説）。
 *  ⇒ **推測を並べるのをやめ、「どこまで進んだか」を測る。**
 *
 *  【やり方】IDF のソースは**書き換えない**。`-Wl,--wrap=` で
 *  `spi_bus_initialize()` が呼ぶ関数を包み、**入口と出口を UART へ直書き**する。
 *  `syslog` は使わない——ハング中は logtask が回らず**飲まれる**（p75 で実証）。
 *
 *  包む順は `spi_common.c` の実行順に対応する:
 *    spicommon_periph_claim → heap_caps_malloc(ctx) → spicommon_dma_chan_alloc
 *    → spi_bus_init_lock → esp_intr_alloc → …
 *  **出口が出ない関数が犯人**である。
 */
#if defined(M5_SDSPI)

#include <kernel.h>
#include <stdint.h>
#include <stddef.h>
/*
 *  構造体の**オフセットを手で数えない**ために本物のヘッダを引く。
 *  本セッションで `spi_trans_priv_t` を「ポインタ 3 本＝12」と数えかけ、
 *  実測が **20** だった（`SOC_SPI_SCT_SUPPORTED` の予約 2 語）。同じ轍を踏まない。
 */
#include "sd_protocol_types.h"
/*
 *  SIO probe（2026-07-27）：GPSPI2 の SPI_USER_REG を SD 転送時に読む。
 *  番地・ビット位置は名前から推測せず**実ヘッダで確認**した:
 *    - SPI_USER_REG(i) = REG_SPI_BASE(i)+0x10  … soc/spi_reg.h:197
 *    - SPI_SIO         = BIT(17)               … soc/spi_reg.h:254-257（USER レジスタの field）
 *    - REG_SPI_BASE(2) = DR_REG_SPI2_BASE = 0x60024000 … soc/soc.h:36（index 2＝GPSPI2）
 *    - REG_READ        = volatile ロードのみ（書込み無し＝read-only）… soc/soc.h:55
 *  ⇒ SPI_USER_REG(2) = 0x60024010。index 2 は m5_spi_bus_stub.c:172 の SPI2 と一致。
 */
#include <soc/soc.h>			/* REG_READ, REG_SPI_BASE */
#include <soc/spi_reg.h>		/* SPI_USER_REG, SPI_SIO, SPI_MISC_REG, SPI_CLOCK_REG, SPI_CK_IDLE_EDGE, SPI_CK_OUT_EDGE */

/*
 *  SDPHASE probe（2026-07-27・README §20）：GPSPI2 の **SPI 位相**（CPOL/CPHA）を
 *  SD 転送時に read-only で読む。SD SPI は mode0（CPOL=0/CPHA=0）のはず。ずれていないか。
 *  番地・ビット位置は名前から推測せず**実ヘッダで確認**した（出典＝ファイル:行）:
 *    - SPI_MISC_REG(i)   = REG_SPI_BASE(i)+0x20  … soc/spi_reg.h:419（⇒ SPI_MISC_REG(2)=0x60024020）
 *    - SPI_CK_IDLE_EDGE  = BIT(29)  … soc/spi_reg.h:433-439（SPI_MISC の field ＝ CPOL）
 *    - SPI_CK_OUT_EDGE   = BIT(9)   … soc/spi_reg.h:290-296（SPI_USER の field ＝ CPHA）
 *    - SPI_CLOCK_REG(i)  = REG_SPI_BASE(i)+0xC   … soc/spi_reg.h:160（分周・参考。⇒ SPI_CLOCK_REG(2)=0x6002400C）
 *  CPOL/CPHA→レジスタの対応は IDF の spi_ll_master_set_mode で確認（推測でない）:
 *    mode0: misc.ck_idle_edge=0 かつ user.ck_out_edge=0
 *    … esp-idf/components/hal/esp32s3/include/hal/spi_ll.h:575-591
 *  `timing_conf.miso_delay` は S3 では**レジスタ化されていない**＝読めない（不可）。
 *    根拠: spi_ll_set_miso_delay() が S3 では**空関数（no-op）** … 同 spi_ll.h:887-889。
 *    ⇒ SDPHASE では miso_delay を「N/A（S3 は空関数・読むべきレジスタが無い）」と明示する。
 *  すべて REG_READ（volatile ロードのみ＝read-only）。SPI 転送を起動するのは
 *    SPI_CMD_REG の SPI_USR **書込み**であって MISC/USER/CLOCK の**読み**には副作用が無い。
 */

/*
 *  SDIN probe（2026-07-27）：GPIO マトリクスの**入力側**を SD 転送時に読む。
 *  SIO 仮説は反証済み（SIO=0・全二重・MISO を GPIO35(FSPIQ) から読むつもり）なのに
 *  `response[0]=0`（パッド High なのに 0 をクロックイン）＝**入力経路が壊れている**。
 *  ⇒ 「GPIO マトリクスの入力結線」を実レジスタで確かめる（README §7 次の一手）。
 *
 *  番地・ビット位置は名前から推測せず**実ヘッダで確認**した（出典＝ファイル:行）:
 *    - FSPIQ_IN_IDX = 102（MISO=Q 線の入力信号 index）… soc/gpio_sig_map.h:187
 *    - FSPID_IN_IDX = 103（MOSI=D 線の入力信号 index）… soc/gpio_sig_map.h:189
 *    - GPIO_FUNC102_IN_SEL_CFG_REG = DR_REG_GPIO_BASE+0x2EC = 0x600042EC … soc/gpio_reg.h:4709
 *    - GPIO_FUNC103_IN_SEL_CFG_REG = DR_REG_GPIO_BASE+0x2F0 = 0x600042F0 … soc/gpio_reg.h:4729
 *        ・GPIO_FUNCn_IN_SEL  = bits[5:0]（結線元 GPIO 番号。mask 0x3F）… soc/gpio_reg.h:4722-4727
 *        ・GPIO_SIGn_IN_SEL   = BIT(7)（1=GPIO マトリクス経由 / 0=IO_MUX 直結）… soc/gpio_reg.h:4712
 *        ・GPIO_FUNCn_IN_INV_SEL = BIT(6)（入力極性反転）… soc/gpio_reg.h:4718
 *        ・GPIO_MATRIX_CONST_ZERO_INPUT = 0x3C(=60)、CONST_ONE_INPUT = 0x38(=56)
 *          … soc/gpio_pins.h:13-14（結線元がこの値なら定数入力＝未結線）
 *    - IO_MUX_GPIO35_REG = REG_IO_MUX_BASE+0x90 = 0x60009090 … soc/io_mux_reg.h:125,357
 *        ・FUN_IE = BIT(9)（入力イネーブル。0 なら入力パス無効）… soc/io_mux_reg.h:52-55
 *        ・MCU_SEL = bits[14:12]（IO_MUX の機能選択）… soc/io_mux_reg.h:62-65
 *    - GPIO_ENABLE1_REG = DR_REG_GPIO_BASE+0x2C = 0x6000402C（GPIO32-48 の出力 EN）… soc/gpio_reg.h:133
 *    - GPIO_IN1_REG     = DR_REG_GPIO_BASE+0x40 = 0x60004040（GPIO32-48 の入力値）… soc/gpio_reg.h:173
 *        ・GPIO35 は 32-48 レジスタの bit(35-32)=BIT(3)
 *    - REG_READ = volatile ロードのみ（書込み無し＝read-only）… soc/soc.h:55
 *  ⇒ すべて純粋ロード。SPI 転送を起動するのは SPI_CMD_REG の SPI_USR **書込み**であって
 *     GPIO/IO_MUX レジスタの**読み**には副作用が無い（観測は状態機械を動かさない）。
 */
#include <soc/gpio_reg.h>		/* GPIO_FUNC102/103_IN_SEL_CFG_REG, GPIO_ENABLE1_REG, GPIO_IN1_REG, GPIO_FUNCn_IN_SEL, GPIO_SIGn_IN_SEL */
#include <soc/io_mux_reg.h>		/* IO_MUX_GPIO35_REG, FUN_IE, MCU_SEL_S, MCU_SEL_V */
#include <soc/gpio_pins.h>		/* GPIO_MATRIX_CONST_ZERO_INPUT / _ONE_INPUT */

/*
 *  D-1/D-3 probe（2026-07-27・README §13-D／§14）：GDMA RX descriptor の完了状態と
 *  GPIO35 の実入力レベルを SD 転送の**直前・直後**に read-only で読む。
 *  番地・構造体レイアウト・ビット位置は名前から推測せず**本物のヘッダを引く**
 *  （オフセット手計算の罠を回避＝本 TU が既に踏んだ轍・上記 spi_trans_priv_t の件）。出典:
 *    - spi_bus_get_dma_ctx(host_id)  … 宣言 esp_private/spi_common_internal.h:296／
 *        実体 esp_driver_spi/src/gpspi/spi_common.c:963-971（`return bus_ctx[host_id]->dma_ctx;`
 *        ＝**純粋な getter・MMIO 書込み無し**＝read-only）。
 *    - spi_dma_ctx_t.dmadesc_rx       … spi_common_internal.h:81（RX descriptor 配列先頭）
 *    - spi_dma_desc_t = dma_descriptor_align4_t（S3 AHB-GDMA v1）… spi_common_internal.h:35
 *    - struct dma_descriptor_s.dw0{size:12,length:12,rsv:4,err_eof:1,rsv:1,suc_eof:1,owner:1}
 *        … hal/dma_types.h:21-33。RX 完了(EOF)で HW が **length=実書込みバイト数**を writeback し
 *        **owner→0(CPU)**。setup 時は spi_common.c:337-346 が RX で size のみ設定・length 未設定・
 *        owner=1(DMA)＝「owner==1 のまま」は**その転送で RX writeback が起きていない**印。
 *    - SPI2_HOST=1（GPSPI2＝SD/LCD バス）… hal/spi_types.h:23、m5_sdcard_idf.c:48。
 *  dma_ctx→dmadesc_rx へのアクセスは純ロードのみ（volatile 経由で強制ロード）。descriptor は
 *    bus init 時に確保され番地固定・内部 SRAM。polling_transmit は同期完了なので __real_ 復帰時に
 *    RX writeback は済んでおり、次転送の spi_dma_reset まで値は残る（spi_master.c:750-757）。
 */
#include "esp_private/spi_common_internal.h"	/* spi_bus_get_dma_ctx, spi_dma_ctx_t, spi_dma_desc_t, SPI2_HOST */

/*
 *  [SDGDMA] probe（2026-07-27・README §36）：GDMA **チャネルレジスタ層**の 2状態 diff。
 *  §35 で SPI2 レジスタ層はほぼ出尽くした（CTRL 復元は F3・MISC は CS スロットの正当差・
 *  DMA_CONF 残差はスレーブ専用）。次の本命＝LGFX が `Bus_SPI.cpp:219-226` の
 *  `search_dma_out_ch(peri_sel)` で SPI2 接続の GDMA out ch を特定し **OUT_LINK 等を生レジスタで
 *  駆動**する（`*_spi_dma_out_link_reg = DMA_OUTLINK_START_CH0 | addr`＝Bus_SPI.cpp:946-953,987）。
 *  spi_master 所有の同じチャネル（対）への raw 操作の残留は SPI2 dump に写らない＝ここを写す。
 *
 *  番地・チャネル stride・ビット位置は名前から推測せず**実ヘッダで確認**した（出典＝ファイル:行。
 *  すべて esp-idf/components/soc/esp32s3/…）:
 *    - DR_REG_GDMA_BASE = 0x6003F000 … register/soc/reg_base.h:56
 *    - S3 の AHB GDMA は **5 チャネル**（SOC_GDMA_PAIRS_PER_GROUP=5）… include/soc/soc_caps.h:170
 *    - チャネル stride = **0xC0**（IN_CONF0: CH0=+0x0/CH1=+0xC0/CH2=+0x180/CH3=+0x240/CH4=+0x300
 *      … register/soc/gdma_reg.h:15,1047,2080,3113,4146。_Static_assert で全 ch を強制）
 *    - IN 側（ch 内 offset）: IN_CONF0 +0x00(gdma_reg.h:15)/IN_CONF1 +0x04(:49)/
 *      IN_INT_RAW +0x08(:71)/INFIFO_STATUS +0x18(:334)/IN_LINK +0x20(:434)/IN_STATE +0x24(:475)/
 *      IN_SUC_EOF_DES_ADDR +0x28(:495)/IN_DSCR +0x30(:513)/IN_PERI_SEL +0x48(:554)
 *    - OUT 側: OUT_CONF0 +0x60(:563)/OUT_CONF1 +0x64(:605)/OUT_INT_RAW +0x68(:620)/
 *      OUTFIFO_STATUS +0x78(:830)/OUT_LINK +0x80(:924)/OUT_STATE +0x84(:958)/
 *      OUT_EOF_DES_ADDR +0x88(:978)/OUT_DSCR +0x90(:996)/OUT_PERI_SEL +0xA8(:1037)
 *    - PERI_SEL の sel field = bits[5:0]・default 0x3F=未割当（GDMA_LL_INVALID_PERIPH_ID＝
 *      hal/esp32s3/include/hal/gdma_ll.h:30）。**SPI2 = 0**（gdma_reg.h:556 の記述
 *      「0:SPI2. 1:SPI3. …」および include/soc/gdma_channel.h:11
 *      `SOC_GDMA_TRIG_PERIPH_SPI2 (0)`。LGFX も同値で探索＝common.cpp:346-347 コメント）
 *
 *  read-safe の根拠（read で状態が変わる語を避ける・gdma_reg.h の属性表記で確認）:
 *    gdma_reg.h に **RC（read-clear）属性の語は 1 つも無い**（出現する属性は
 *    RO / R/W / R/W/SC / R/WTC/SS / WO / WT のみ＝grep で全数確認）。
 *    - IN_INT_RAW/OUT_INT_RAW の各 bit は **R/WTC/SS**（read 可・**write-1-to-clear**・HW set）
 *      ＝読みでは変化しない（クリアは書込みのみ）… gdma_reg.h:72-146,620-679
 *    - INFIFO_STATUS/OUTFIFO_STATUS/IN_STATE/OUT_STATE の *_DES_ADDR と *_DSCR は RO
 *    - CONF/LINK/PERI_SEL は R/W（LINK の start/stop/restart は R/W/SC＝**書くと**自己クリア。
 *      読みは無害）
 *    - 読まない語: IN_INT_CLR/OUT_INT_CLR（WO・クリアレジスタ）、IN_POP/OUT_PUSH
 *      （FIFO pop/push は **bit12/bit9 への書込み**で起きる＝gdma_reg.h:421-433,911-923。
 *      書かなければ無害だが、誤解を避けるため読み自体をしない）
 *  GDMA 未クロック時の読みを避けるガード: SYSTEM_PERIP_CLK_EN1_REG(0x600C001C) の
 *    SYSTEM_DMA_CLK_EN(bit6)・SYSTEM_PERIP_RST_EN1_REG(0x600C0024) の SYSTEM_DMA_RST(bit6)
 *    … register/soc/system_reg.h:299,324-329,561,586-591。SYSTEM レジスタは常時クロック・R/W。
 *    未クロック／リセット中なら ch dump を skip（読みに行かない）。
 *    実際は両構成とも SD bus init が SPI_DMA_CH_AUTO で gdma_new_ahb_channel を通る
 *    （NOLCD 側も m5_sdcard_idf.c:581-583）＝probe 到達時は clocked のはず＝ガードは保険。
 */
/*
 *  2026-08-02（段0・LX6移植）: 下記4本はGDMA専用ヘッダ（classic ESP32は
 *  SOC_GDMA_SUPPORTED=0でGDMAを持たず、同名ヘッダがclassicのesp-idfに
 *  存在するとは限らない）。includeの時点でLX6ビルドを壊さないようS3限定にする
 *  （対応する利用箇所＝[SDGDMA] probeも同じガードでS3限定・下記参照）。
 */
#if !defined(TOPPERS_ESP32_LX6)
#include <soc/gdma_reg.h>		/* GDMA_*_CHn_REG（番地の _Static_assert 用） */
#include <soc/system_reg.h>		/* SYSTEM_PERIP_CLK_EN1/RST_EN1, SYSTEM_DMA_CLK_EN/RST */
#include <soc/gdma_channel.h>	/* SOC_GDMA_TRIG_PERIPH_SPI2 (=0) */
#include <soc/soc_caps.h>		/* SOC_GDMA_PAIRS_PER_GROUP (=5) */
#endif /* !TOPPERS_ESP32_LX6 */

#define M5_SDIN_GPIO35_BIT	BIT(3)	/* GPIO35 は *1_REG(GPIO32-48) の bit(35-32)=3 */

#define M5_SIO_SPI_IDX	2		/* GPSPI2（CoreS3 の SPI2＝SD/LCD） */

extern void	m5_log_now(const char *msg);
extern void	m5_log_now_u32(const char *msg, unsigned int v);

/*
 *  **出力を有界にする**（2026-07-26 追記・p77 の次段）。
 *
 *  ここから包む `beginTransaction` / `writeBytes` / `readBytes` /
 *  `spi_device_acquire_bus` は **描画のたびに呼ばれる**。無条件に UART へ書くと
 *  **観測が対象を動かす**——本セッションで既に踏んだ型である
 *  （4096 回の空ループを挟んだせいで `micraw` が別の結論を名乗った）。
 *  ⇒ **各関数の最初の数回だけ**出す。ハングの位置を知るにはそれで足りる
 *  （止まる箇所は「入口が出て出口が出ない」ので、1 回目で分かる）。
 *
 *  上限に達した回数も数えておく——「静かになった」を「呼ばれていない」と
 *  読み違えないため。
 */
static int
tr_take(unsigned int *ctr, unsigned int lim)
{
	(*ctr)++;
	return(*ctr <= lim);
}

/*  host_id → spi_bus_lock_t*（`spi_bus_lock_get_by_id` の wrap で覚える。
 *  H4 診断で lock.status を読むのに使う。詳細は下の「spi_bus_lock の状態機械」節）。 */
static void	*tr_lock_of_host[4];

/*  ---- spicommon_periph_claim ---- */
extern int	__real_spicommon_periph_claim(int host, const char *source);
int	__wrap_spicommon_periph_claim(int host, const char *source);
int
__wrap_spicommon_periph_claim(int host, const char *source)
{
	int	r;

	m5_log_now("[SPITR] -> spicommon_periph_claim");
	r = __real_spicommon_periph_claim(host, source);
	m5_log_now_u32("[SPITR] <- spicommon_periph_claim ret=", (unsigned int) r);
	return(r);
}

/*  ---- spicommon_dma_chan_alloc ---- */
extern int	__real_spicommon_dma_chan_alloc(int host_id, int dma_chan, void *out_ctx);
int	__wrap_spicommon_dma_chan_alloc(int host_id, int dma_chan, void *out_ctx);
int
__wrap_spicommon_dma_chan_alloc(int host_id, int dma_chan, void *out_ctx)
{
	int	r;

	m5_log_now_u32("[SPITR] -> spicommon_dma_chan_alloc dma_chan=", (unsigned int) dma_chan);
	r = __real_spicommon_dma_chan_alloc(host_id, dma_chan, out_ctx);
	m5_log_now_u32("[SPITR] <- spicommon_dma_chan_alloc ret=", (unsigned int) r);
	return(r);
}

/*  ---- spi_bus_init_lock ---- */
extern int	__real_spi_bus_init_lock(void *out_lock, const void *config);
int	__wrap_spi_bus_init_lock(void *out_lock, const void *config);
int
__wrap_spi_bus_init_lock(void *out_lock, const void *config)
{
	int	r;

	m5_log_now("[SPITR] -> spi_bus_init_lock");
	r = __real_spi_bus_init_lock(out_lock, config);
	m5_log_now_u32("[SPITR] <- spi_bus_init_lock ret=", (unsigned int) r);
	return(r);
}

/*
 *  ---- gdma_new_ahb_channel（DMA 確保の実体） ----
 *  2026-08-02（段0・LX6移植）: classic ESP32はGDMAを持たず
 *  `gdma_new_ahb_channel`自体が存在しない（CMakeLists.txtの
 *  `--wrap=gdma_new_ahb_channel`もS3限定化済み）。LX6でこの関数を
 *  コンパイルしたままだと`__real_gdma_new_ahb_channel`が未解決参照になる
 *  ためS3限定にする。
 */
#if !defined(TOPPERS_ESP32_LX6)
extern int	__real_gdma_new_ahb_channel(const void *config, void **ret_chan);
int	__wrap_gdma_new_ahb_channel(const void *config, void **ret_chan);
int
__wrap_gdma_new_ahb_channel(const void *config, void **ret_chan)
{
	int	r;

	m5_log_now("[SPITR] -> gdma_new_ahb_channel");
	r = __real_gdma_new_ahb_channel(config, ret_chan);
	m5_log_now_u32("[SPITR] <- gdma_new_ahb_channel ret=", (unsigned int) r);
	return(r);
}
#endif /* !TOPPERS_ESP32_LX6 */

/*  ---- esp_intr_alloc（本ポートはフィルタ付きへ委譲している） ---- */
extern int	__real_esp_intr_alloc(int source, int flags, void (*h)(void *), void *arg,
								  void **ret_handle);
int	__wrap_esp_intr_alloc(int source, int flags, void (*h)(void *), void *arg,
						  void **ret_handle);
int
__wrap_esp_intr_alloc(int source, int flags, void (*h)(void *), void *arg, void **ret_handle)
{
	int	r;

	m5_log_now_u32("[SPITR] -> esp_intr_alloc source=", (unsigned int) source);
	r = __real_esp_intr_alloc(source, flags, h, arg, ret_handle);
	m5_log_now_u32("[SPITR] <- esp_intr_alloc ret=", (unsigned int) r);
	return(r);
}

/*
 *  `spi_bus_initialize` 自身も包む——**そもそも入っているか**を確かめる。
 *  p75/p76 では「M5GFX::init_impl で止まった」までしか分かっておらず、
 *  **`spi_bus_initialize` に入ったかすら確かめていなかった**。
 *  「入っていない」なら犯人はもっと手前である。前提を測る。
 */
extern int	__real_spi_bus_initialize(int host_id, const void *bus_config, int dma_chan);
int	__wrap_spi_bus_initialize(int host_id, const void *bus_config, int dma_chan);
int
__wrap_spi_bus_initialize(int host_id, const void *bus_config, int dma_chan)
{
	int	r;

	m5_log_now_u32("[SPITR] ==> spi_bus_initialize host=", (unsigned int) host_id);
	m5_log_now_u32("[SPITR]     dma_chan=", (unsigned int) dma_chan);
	r = __real_spi_bus_initialize(host_id, bus_config, dma_chan);
	m5_log_now_u32("[SPITR] <== spi_bus_initialize ret=", (unsigned int) r);
	return(r);
}

/*
 *  ============================================================================
 *  ここから下は p77 の**次の一手**（2026-07-26）
 *  ============================================================================
 *  p77 で分かったこと: `spi_bus_initialize` は **ESP_OK で返っている**。
 *  ⇒ ハングは**その後**、まだ `M5GFX::init_impl` の中である。
 *
 *  `M5GFX/src/lgfx/v1/platforms/esp32/common.cpp` を読んで、
 *  `spi_bus_initialize` の**直後に何が呼ばれるか**を確かめた（推測ではない）:
 *
 *      spi::init(...)                                    common.cpp:667-712
 *        ├ spi_bus_initialize(...)                       :687  ← p77 で OK 確認済み
 *        └ spi_bus_add_device(host, &devcfg, &handle)     :698  ← 次の容疑者
 *
 *      spi::beginTransaction(host)                       common.cpp:825-838
 *        └ spi_device_acquire_bus(handle, portMAX_DELAY)  :831  ← 最有力
 *
 *  `spi_device_acquire_bus` に **portMAX_DELAY（無限待ち）** が渡されている。
 *  以前はここが**我々のスタブで即 ESP_OK** だった。案 A で **IDF の本物**に
 *  差し替えた結果、`spi_bus_lock_acquire_start()` が
 *  **セマフォで永久に待つ**経路が生きている。これはハングの形と一致する。
 *
 *  ただし**一致は証拠ではない**。だから測る——「入口が出て出口が出ない」関数を探す。
 */

/*  ---- spi_bus_add_device（spi::init の後半・1 回しか呼ばれない） ---- */
extern int	__real_spi_bus_add_device(int host_id, const void *dev_config, void **handle);
int	__wrap_spi_bus_add_device(int host_id, const void *dev_config, void **handle);
int
__wrap_spi_bus_add_device(int host_id, const void *dev_config, void **handle)
{
	int	r;

	m5_log_now_u32("[SPITR] ==> spi_bus_add_device host=", (unsigned int) host_id);
	r = __real_spi_bus_add_device(host_id, dev_config, handle);
	m5_log_now_u32("[SPITR] <== spi_bus_add_device ret=", (unsigned int) r);
	m5_log_now_u32("[SPITR]     handle=",
				   (unsigned int)(uintptr_t)((handle != NULL) ? *handle : NULL));
	return(r);
}

/*  ---- spi_bus_lock_register_dev（spi_bus_add_device の中） ---- */
extern int	__real_spi_bus_lock_register_dev(void *lock, void *config, void **out_dev);
int	__wrap_spi_bus_lock_register_dev(void *lock, void *config, void **out_dev);
int
__wrap_spi_bus_lock_register_dev(void *lock, void *config, void **out_dev)
{
	int	r;

	m5_log_now("[SPITR]   -> spi_bus_lock_register_dev");
	r = __real_spi_bus_lock_register_dev(lock, config, out_dev);
	m5_log_now_u32("[SPITR]   <- spi_bus_lock_register_dev ret=", (unsigned int) r);
	return(r);
}

/*
 *  ---- spi_device_acquire_bus（最有力・portMAX_DELAY で呼ばれる） ----
 *  `wait` の値も出す。0xffffffff なら**無限待ち**である＝止まったら永久に戻らない。
 */
static unsigned int	n_acq;
extern int	__real_spi_device_acquire_bus(void *device, unsigned int wait);
int	__wrap_spi_device_acquire_bus(void *device, unsigned int wait);
int
__wrap_spi_device_acquire_bus(void *device, unsigned int wait)
{
	int				r;
	unsigned int	seq = n_acq + 1U;
	int				say = tr_take(&n_acq, 4U);

	if (say) {
		m5_log_now_u32("[SPITR] ==> spi_device_acquire_bus #", seq);
		m5_log_now_u32("[SPITR]     wait=（0xffffffff は**無限待ち**）", wait);
	}
	r = __real_spi_device_acquire_bus(device, wait);
	if (say) {
		m5_log_now_u32("[SPITR] <== spi_device_acquire_bus ret=", (unsigned int) r);
	}
	return(r);
}

/*  ---- spi_bus_lock_acquire_start（acquire_bus の中で実際に待つところ） ---- */
static unsigned int	n_lacq;
extern int	__real_spi_bus_lock_acquire_start(void *dev_handle, unsigned int wait);
int	__wrap_spi_bus_lock_acquire_start(void *dev_handle, unsigned int wait);
int
__wrap_spi_bus_lock_acquire_start(void *dev_handle, unsigned int wait)
{
	int				r;
	unsigned int	seq = n_lacq + 1U;
	int				say = tr_take(&n_lacq, 4U);

	if (say) {
		m5_log_now_u32("[SPITR]   -> spi_bus_lock_acquire_start #", seq);
	}
	r = __real_spi_bus_lock_acquire_start(dev_handle, wait);
	if (say) {
		m5_log_now_u32("[SPITR]   <- spi_bus_lock_acquire_start ret=", (unsigned int) r);
	}
	return(r);
}

/*
 *  ---- LovyanGFX 側（これが出れば spi::init は**返っている**） ----
 *  C++ の名前修飾は **ELF から実測**した（推測で書いていない）:
 *      _ZN4lgfx2v13spi16beginTransactionEi  = lgfx::v1::spi::beginTransaction(int)
 *      _ZN4lgfx2v13spi10writeBytesEiPKhj    = lgfx::v1::spi::writeBytes(int, unsigned char const*, unsigned int)
 *      _ZN4lgfx2v13spi9readBytesEiPhj       = lgfx::v1::spi::readBytes(int, unsigned char*, unsigned int)
 *  いずれも戻り値 void・引数はすべてスカラなので、C から包んでも ABI が壊れない
 *  （`spi::init` は戻り値が `cpp::result<void,error_t>` なので**包まない**——
 *   非自明な戻り値型を C の宣言で包むと ABI が合わず、**別のバグを自作する**）。
 */
static unsigned int	n_begintr;
extern void	__real__ZN4lgfx2v13spi16beginTransactionEi(int spi_host);
void	__wrap__ZN4lgfx2v13spi16beginTransactionEi(int spi_host);
void
__wrap__ZN4lgfx2v13spi16beginTransactionEi(int spi_host)
{
	unsigned int	seq = n_begintr + 1U;
	int				say = tr_take(&n_begintr, 4U);

	if (say) {
		m5_log_now_u32("[SPITR] ==> lgfx spi::beginTransaction #", seq);
		m5_log_now_u32("[SPITR]     host=", (unsigned int) spi_host);
	}
	__real__ZN4lgfx2v13spi16beginTransactionEi(spi_host);
	if (say) {
		m5_log_now_u32("[SPITR] <== lgfx spi::beginTransaction 戻った #", seq);
	}
}

static unsigned int	n_wb;
extern void	__real__ZN4lgfx2v13spi10writeBytesEiPKhj(int spi_host, const unsigned char *data,
													 unsigned int len);
void	__wrap__ZN4lgfx2v13spi10writeBytesEiPKhj(int spi_host, const unsigned char *data,
												 unsigned int len);
void
__wrap__ZN4lgfx2v13spi10writeBytesEiPKhj(int spi_host, const unsigned char *data,
										 unsigned int len)
{
	unsigned int	seq = n_wb + 1U;
	int				say = tr_take(&n_wb, 4U);

	if (say) {
		m5_log_now_u32("[SPITR] ==> lgfx spi::writeBytes #", seq);
		m5_log_now_u32("[SPITR]     len=", len);
	}
	__real__ZN4lgfx2v13spi10writeBytesEiPKhj(spi_host, data, len);
	if (say) {
		m5_log_now_u32("[SPITR] <== lgfx spi::writeBytes 戻った #", seq);
	}
}

static unsigned int	n_rb;
extern void	__real__ZN4lgfx2v13spi9readBytesEiPhj(int spi_host, unsigned char *data,
												  unsigned int len);
void	__wrap__ZN4lgfx2v13spi9readBytesEiPhj(int spi_host, unsigned char *data,
											  unsigned int len);
void
__wrap__ZN4lgfx2v13spi9readBytesEiPhj(int spi_host, unsigned char *data, unsigned int len)
{
	unsigned int	seq = n_rb + 1U;
	int				say = tr_take(&n_rb, 4U);

	if (say) {
		m5_log_now_u32("[SPITR] ==> lgfx spi::readBytes #", seq);
		m5_log_now_u32("[SPITR]     len=", len);
	}
	__real__ZN4lgfx2v13spi9readBytesEiPhj(spi_host, data, len);
	if (say) {
		m5_log_now_u32("[SPITR] <== lgfx spi::readBytes 戻った #", seq);
	}
}

/*
 *  ============================================================================
 *  p78 で分かった「止まる区間」を挟む観測（2026-07-26）
 *  ============================================================================
 *  既知良好 run（`build/quiet-run/s6c-run1.log`）と p78 を突き合わせて、
 *  **止まる区間が確定した**（実機を増やさずログの比較だけで分かった）:
 *
 *      [MK] sem_take ×13（I2C・autodetect）      ← 両者まったく同じ
 *      [MK] spi_bus_initialize in  #0x2          ← 良好版: LGFX の spi::init
 *      ...                                          （案 A では**この行が出ない**）
 *
 *  `__wrap_spi_bus_initialize` は**呼ぶ前に**入口を書くので、
 *  **入口が出ない＝LGFX はそこへ到達していない。**
 *  ⇒ 止まるのは「13 回目の I2C」と「LGFX の spi_bus_initialize」の**間**である。
 *
 *  【その区間の構造】
 *      M5GFX::init_impl                 ← 既に包んである（[BEGIN] -> P1 が出た）
 *        ├ autodetect（I2C ×13）        ← ここは通った
 *        └ LGFX_Device::init_impl       ← ここを包む（境界を 2 つに割る）
 *             └ Panel/Bus init → spi::init → spi_bus_initialize
 *
 *  `Bus_SPI::init` / `Panel_Device::initBus` は**仮想関数で vtable 経由**に
 *  呼ばれるため **`--wrap` では捕まらない**（包んでも出ないのを「通っていない」と
 *  誤読するところだった）。`LGFX_Device::init_impl` は M5GFX::init_impl から
 *  **修飾付きで直接**呼ばれるので捕まる。
 */
static unsigned int	n_devinit;
extern int	__real__ZN4lgfx2v111LGFX_Device9init_implEbb(void *self, int use_reset,
														 int use_clear);
int	__wrap__ZN4lgfx2v111LGFX_Device9init_implEbb(void *self, int use_reset, int use_clear);
int
__wrap__ZN4lgfx2v111LGFX_Device9init_implEbb(void *self, int use_reset, int use_clear)
{
	int	r;

	n_devinit++;
	m5_log_now("[SPITR] ==> LGFX_Device::init_impl（autodetect は通った）");
	r = __real__ZN4lgfx2v111LGFX_Device9init_implEbb(self, use_reset, use_clear);
	m5_log_now_u32("[SPITR] <== LGFX_Device::init_impl ret=", (unsigned int) r);
	return(r);
}

/*
 *  ============================================================================
 *  p79 で分かった窓を**二分**する（2026-07-26）
 *  ============================================================================
 *  p79 実測: `spi_bus_add_device` に**入って戻らない**。最後に出たのは
 *      [SPITR] -> esp_intr_alloc source=0x00000015
 *      [SPITR] <- esp_intr_alloc ret=0x00000000     ← ESP_OK で返っている
 *  そして **`[HB] alive` が 1 行も出ない**（p78 では 5 行出ていた）
 *  ⇒ **システム全体が死ぬ**。セマフォ待ちではなく**ハードな停止**である。
 *
 *  IDF のソースを読んで、`esp_intr_alloc` の**直後**に何があるか確かめた
 *  （`esp_driver_spi/src/gpspi/spi_master.c:338-349`）:
 *
 *      SPI_MASTER_PERI_CLOCK_ATOMIC() { spi_ll_enable_clock(host_id, true); }  :338
 *      spi_hal_init(&host->hal, host_id);                                      :340
 *      spi_hal_config_io_default_level(...);                                   :341
 *      lock = spi_bus_lock_get_by_id(host_id);                                 :346
 *      spi_bus_lock_set_bg_control(lock, ...);                                 :347
 *      spi_bus_register_destroy_func(host_id, ...);                            :348
 *
 *  `PERIPH_RCC_ATOMIC` は `periph_rcc_enter/exit` を呼ぶが、これは
 *  **我々のシムでは空関数**（`m5/shim/m5_idf_stubs.c:51`）＝止まりようがない（否定済み）。
 *
 *  `spi_ll_enable_clock` と `spi_hal_config_io_default_level` は
 *  **static inline でシンボルが無い**＝`--wrap` では捕まえられない。
 *  ⇒ **捕まえられる 4 本で挟み、出ない側に犯人を追い込む**:
 *     `spi_hal_init` が出なければ、間にある `spi_ll_enable_clock`（＝**共有の
 *     ペリフェラルクロック許可レジスタへの read-modify-write**）が犯人である。
 *     UART や TIMG のクロック許可ビットを巻き込めば
 *     「出力が止まり tick も止まる」＝**今見えている像そのもの**になる。
 *     ただしこれは**推測**。だから測る。
 */
extern int	__real_spi_hal_init(void *hal, int host_id);
int	__wrap_spi_hal_init(void *hal, int host_id);
int
__wrap_spi_hal_init(void *hal, int host_id)
{
	int	r;

	m5_log_now("[SPITR]   -> spi_hal_init（ここが出れば spi_ll_enable_clock は通った）");
	r = __real_spi_hal_init(hal, host_id);
	m5_log_now("[SPITR]   <- spi_hal_init 戻った");
	return(r);
}

extern void	*__real_spi_bus_lock_get_by_id(int host_id);
void	*__wrap_spi_bus_lock_get_by_id(int host_id);
void *
__wrap_spi_bus_lock_get_by_id(int host_id)
{
	void	*p;

	m5_log_now("[SPITR]   -> spi_bus_lock_get_by_id");
	p = __real_spi_bus_lock_get_by_id(host_id);
	m5_log_now_u32("[SPITR]   <- spi_bus_lock_get_by_id lock=", (unsigned int)(uintptr_t) p);
	/*  2026-08-03: どの host の lock かを覚えておく（H4 診断で status を読むため）。 */
	if ((host_id >= 0) && (host_id < 4)) {
		tr_lock_of_host[host_id] = p;
	}
	return(p);
}

extern void	__real_spi_bus_lock_set_bg_control(void *lock, void *en, void *dis, void *arg);
void	__wrap_spi_bus_lock_set_bg_control(void *lock, void *en, void *dis, void *arg);
void
__wrap_spi_bus_lock_set_bg_control(void *lock, void *en, void *dis, void *arg)
{
	m5_log_now("[SPITR]   -> spi_bus_lock_set_bg_control");
	__real_spi_bus_lock_set_bg_control(lock, en, dis, arg);
	m5_log_now("[SPITR]   <- spi_bus_lock_set_bg_control 戻った");
}

extern int	__real_spi_bus_register_destroy_func(int host_id, void *f, void *arg);
int	__wrap_spi_bus_register_destroy_func(int host_id, void *f, void *arg);
int
__wrap_spi_bus_register_destroy_func(int host_id, void *f, void *arg)
{
	int	r;

	m5_log_now("[SPITR]   -> spi_bus_register_destroy_func");
	r = __real_spi_bus_register_destroy_func(host_id, f, arg);
	m5_log_now_u32("[SPITR]   <- spi_bus_register_destroy_func ret=", (unsigned int) r);
	return(r);
}

/*
 *  ============================================================================
 *  [SDXFER] spi_device_transmit の入口/出口（2026-08-02・Task 4b・診断専用）
 *  ============================================================================
 *  【なぜ要るか】Task 4 attempt 4 の実機ログでは、CMD58(OCR) 応答後
 *  `[MK] heap_caps_malloc out ptr=...` を最後に沈黙する（60秒/120秒とも同じ地点）。
 *  `esp-idf/components/esp_driver_sdspi/src/sdspi_host.c:start_command_read_blocks`
 *  を読むと、コマンド本体(6byte)の送受信は `spi_device_polling_transmit`
 *  （ここまでの全コマンド＝CMD0/CMD8/CMD5/ACMD41/CMD58 で実績あり＝polling
 *  自体は正常に機能している）が、**データブロック本体の受信だけ**は
 *  `spi_device_transmit`（sdspi_host.c:824 付近。キュー投入＋ISR完了待ちの
 *  `xQueueReceive(handle->ret_queue, ..., portMAX_DELAY)`＝ソフトウェア
 *  タイムアウトが無い＝brief の H1/H2 が想定した poll_data_token/poll_busy の
 *  ソフト・タイムアウトループとは**別の関数**）を使う。このバスでこの関数が
 *  呼ばれるのは CID(CMD10)/CSD(CMD9) 読み出しが**今回が初めて**
 *  （それ以前は全コマンドが R1/R7 のみでポーリング関数しか経由しない）。
 *  ⇒ 入口だけ出て出口が出なければ、真の犯人はここ（H4：割込み駆動転送の
 *  完了待ちが永久に還らない）。上限つき（先頭 8 回。CID+CSD で足りる）。
 */
static unsigned int	n_sdxfer;
extern int	__real_spi_device_transmit(void *handle, void *trans_desc);

/*
 *  ============================================================================
 *  2026-08-03: H4 を「沈黙」から「状態ダンプ」へ変える（AC = 非公開作業記録/20260803-lx6-sd-h4/AC.md）
 *  ============================================================================
 *  【なぜ要るか】上の [SDXFER] 計装は「入口は出る／出口は出ない」ところまでは
 *  示したが、**なぜ還らないか**は 1 ビットも語らない。永久待ちの中では
 *  UART へ何も書けないので、待ち方を分解して**時間切れを作らないと何も測れない**。
 *
 *  【何をしたか】IDF の `spi_device_transmit`（`spi_master.c:1334-1351`）は
 *      queue_trans(portMAX_DELAY) → get_trans_result(portMAX_DELAY)
 *  の 2 段である。同じ 2 段をここで呼び直し、**1 段目の完了待ちにだけ 500ms の
 *  上限**を付けた。時間切れになったら状態を出し、**その後は従来どおり無限に待つ**。
 *  ⇒ 挙動は変えていない（H4 が直るわけではない）。観測を足しただけである。
 *
 *  【何を出すか】仮説 H4-a/b/c を**分ける**のに要る最小限:
 *    - Xtensa INTENABLE / INTERRUPT（rsr。チップ非依存＝LX6/S3 とも同じ命令）
 *      … 「要因が上がっているか」と「その線が開いているか」を分ける
 *    - esp_shim_intr の slot 別 source / CPU 線 / n_isr / n_call
 *      … 「ISR が起動したか」と「フィルタを抜けて IDF の handler を呼んだか」を分ける
 *  線番号は**推測せず実測を出す**（「スロット1・線13 のはず」と書かない）。
 */
extern int			spi_device_queue_trans(void *handle, void *trans_desc,
										   uint32_t ticks_to_wait);
extern int			spi_device_get_trans_result(void *handle, void **trans_desc,
												uint32_t ticks_to_wait);
extern volatile uint32_t	esp_shim_intr_n_isr[];
extern volatile uint32_t	esp_shim_intr_n_call[];
extern int			esp_shim_intr_slot_info(int idx, int *source, uint32_t *n_isr,
											uint32_t *n_call);
extern int			esp_shim_intr_cpu_line_of(int idx);
extern int			esp_shim_intr_nslot(void);
/*  ISR 文脈からのキュー受信の計数（実体 m5/shim/m5_kernel_shim.c、
 *  加算は m5/compat/freertos/queue.h の xQueueReceiveFromISR）。 */
extern volatile uint32_t	m5_qrecv_isr_n_call;
extern volatile uint32_t	m5_qrecv_isr_n_empty;

#define SDXFER_WAIT_MS		500U		/* 1 段目の上限（tick=1ms。compat/freertos/FreeRTOS.h:64） */
#define SDXFER_FOREVER		0xFFFFFFFFU	/* = portMAX_DELAY */

/*
 *  ============================================================================
 *  spi_bus_lock の状態機械を数える（2026-08-03・H4 第2段）
 *  ============================================================================
 *  【なぜ要るか】第1段（run2）で **`xQueueReceiveFromISR` の呼出し回数が 0** と
 *  出た。ISR は起動し（n_isr=1）IDF の `spi_intr` も呼ばれている（n_call=1）のに、
 *  次の転送を取り出す行まで**到達していない**。`spi_master.c:1040-1080` を読むと、
 *  そこへ至る道は spi_bus_lock の状態機械（`bg_entry` → `bg_check_dev_acq` →
 *  `bg_check_dev_req` → `xQueueReceiveFromISR` → `bg_exit`）だけである。
 *  ⇒ **どの分岐で折り返したか**を数える。推測で分岐を決めない。
 *
 *  併せて `spi_bus_lock_t.status`（構造体の**先頭**メンバ・
 *  `esp_hw_support/spi_bus_lock.c` の `struct spi_bus_lock_t`）を読む。
 *  ビット割当は同ファイル 163-183 行:
 *      REQ  = bit 0-9 / PEND = bit 10-19 / LOCK = bit 20-29
 *  status が 0 なら「要求が立っていない」、REQ が立っていれば「立っているのに
 *  取りに行っていない」——**この 1 語で分岐が決まる**。
 *  opaque 構造体の先頭を直読みしている。オフセットは**ヘッダではなく実装**に
 *    依存するので、IDF を上げるときは必ず確認し直すこと（診断専用コード）。
 */
static volatile uint32_t	n_bgentry, n_bgentry_true;
static volatile uint32_t	n_bgexit, n_bgexit_wip, n_bgexit_true;
static volatile uint32_t	n_bgacq, n_bgacq_true;
static volatile uint32_t	n_bgreqchk, n_bgreqchk_true;
static volatile uint32_t	n_bgrequest;
static volatile uint32_t	st_at_bgentry;		/* 初回 bg_entry で見た status   */
static volatile uint32_t	st_at_bgrequest_before;	/* 初回 bg_request の直前 status */
static volatile uint32_t	st_at_bgrequest_after;	/* 同・直後                      */
static volatile uint32_t	st_seen_nonzero;	/* これまでに見た status の OR    */

static uint32_t
tr_lock_status(void *lock)
{
	return((lock != NULL) ? *(volatile uint32_t *) lock : 0xDEADBEEFU);
}

extern int	__real_spi_bus_lock_bg_entry(void *lock);
int	__wrap_spi_bus_lock_bg_entry(void *lock);
int
__wrap_spi_bus_lock_bg_entry(void *lock)
{
	uint32_t	st = tr_lock_status(lock);
	int			r;

	if (n_bgentry == 0U) {
		st_at_bgentry = st;
	}
	st_seen_nonzero |= st;
	n_bgentry++;
	r = __real_spi_bus_lock_bg_entry(lock);
	if (r) {
		n_bgentry_true++;
	}
	return(r);
}

extern int	__real_spi_bus_lock_bg_exit(void *lock, int wip, void *do_yield);
int	__wrap_spi_bus_lock_bg_exit(void *lock, int wip, void *do_yield);
int
__wrap_spi_bus_lock_bg_exit(void *lock, int wip, void *do_yield)
{
	int	r;

	n_bgexit++;
	if (wip) {
		n_bgexit_wip++;
	}
	r = __real_spi_bus_lock_bg_exit(lock, wip, do_yield);
	if (r) {
		n_bgexit_true++;
	}
	return(r);
}

extern int	__real_spi_bus_lock_bg_check_dev_acq(void *lock, void **out_dev);
int	__wrap_spi_bus_lock_bg_check_dev_acq(void *lock, void **out_dev);
int
__wrap_spi_bus_lock_bg_check_dev_acq(void *lock, void **out_dev)
{
	int	r;

	n_bgacq++;
	r = __real_spi_bus_lock_bg_check_dev_acq(lock, out_dev);
	if (r) {
		n_bgacq_true++;		/* true = 「BG は降りてタスクへ譲れ」＝仕事なし */
	}
	return(r);
}

extern int	__real_spi_bus_lock_bg_check_dev_req(void *dev_lock);
int	__wrap_spi_bus_lock_bg_check_dev_req(void *dev_lock);
int
__wrap_spi_bus_lock_bg_check_dev_req(void *dev_lock)
{
	int	r;

	n_bgreqchk++;
	r = __real_spi_bus_lock_bg_check_dev_req(dev_lock);
	if (r) {
		n_bgreqchk_true++;
	}
	return(r);
}

extern int	__real_spi_bus_lock_bg_request(void *dev_handle);
int	__wrap_spi_bus_lock_bg_request(void *dev_handle);
int
__wrap_spi_bus_lock_bg_request(void *dev_handle)
{
	int			r;
	/*  spi_bus_lock_dev_t の 2 番目のメンバが parent（同ファイルの struct 定義）。 */
	void		*lock = (dev_handle != NULL) ? ((void **) dev_handle)[1] : NULL;

	if (n_bgrequest == 0U) {
		st_at_bgrequest_before = tr_lock_status(lock);
	}
	n_bgrequest++;
	r = __real_spi_bus_lock_bg_request(dev_handle);
	if (n_bgrequest == 1U) {
		st_at_bgrequest_after = tr_lock_status(lock);
	}
	st_seen_nonzero |= tr_lock_status(lock);
	return(r);
}

static void
sdxfer_dump_state(const char *tag)
{
	uint32_t	intenable = 0U;
	uint32_t	interrupt = 0U;
	int			i;
	int			nslot = esp_shim_intr_nslot();

	Asm("rsr.intenable %0" : "=a"(intenable));
	Asm("rsr.interrupt %0" : "=a"(interrupt));

	m5_log_now(tag);
	/*
	 *  2026-08-03: ISR 文脈からのキュー受信が**成立しているか**を数で見る。
	 *  n_call > 0 かつ n_empty == n_call なら、SPI マスタ ISR は次の転送を
	 *  一度も取り出せていない（＝仕事が無いと誤判断して帰っている）。
	 */
	m5_log_now_u32("[SDXFER]   xQueueReceiveFromISR 呼出し回数=",
				   (unsigned int) m5_qrecv_isr_n_call);
	m5_log_now_u32("[SDXFER]   うち取り出せなかった回数（同数なら全敗）=",
				   (unsigned int) m5_qrecv_isr_n_empty);
	/*  spi_bus_lock の状態機械（どの分岐で折り返したか）。 */
	m5_log_now_u32("[SDXFER]   lock.status いま（REQ=bit0-9/PEND=10-19/LOCK=20-29）=",
				   (unsigned int) tr_lock_status(tr_lock_of_host[1]));
	m5_log_now_u32("[SDXFER]   lock.acquiring_dev=",
				   (tr_lock_of_host[1] != NULL)
				   ? (unsigned int)(uintptr_t)(((void **) tr_lock_of_host[1])[1]) : 0U);
	m5_log_now_u32("[SDXFER]   status これまでの OR=", (unsigned int) st_seen_nonzero);
	m5_log_now_u32("[SDXFER]   bg_request 回数=", (unsigned int) n_bgrequest);
	m5_log_now_u32("[SDXFER]     初回 bg_request 直前 status=", (unsigned int) st_at_bgrequest_before);
	m5_log_now_u32("[SDXFER]     初回 bg_request 直後 status=", (unsigned int) st_at_bgrequest_after);
	m5_log_now_u32("[SDXFER]   bg_entry 回数=", (unsigned int) n_bgentry);
	m5_log_now_u32("[SDXFER]     うち true（＝新規にISR入場）=", (unsigned int) n_bgentry_true);
	m5_log_now_u32("[SDXFER]     初回 bg_entry で見た status=", (unsigned int) st_at_bgentry);
	m5_log_now_u32("[SDXFER]   bg_check_dev_acq 回数=", (unsigned int) n_bgacq);
	m5_log_now_u32("[SDXFER]     うち true（＝仕事なし・タスクへ譲る）=", (unsigned int) n_bgacq_true);
	m5_log_now_u32("[SDXFER]   bg_check_dev_req 回数=", (unsigned int) n_bgreqchk);
	m5_log_now_u32("[SDXFER]     うち true（＝要求あり）=", (unsigned int) n_bgreqchk_true);
	m5_log_now_u32("[SDXFER]   bg_exit 回数=", (unsigned int) n_bgexit);
	m5_log_now_u32("[SDXFER]     うち wip=true=", (unsigned int) n_bgexit_wip);
	m5_log_now_u32("[SDXFER]     うち true（＝ISR を出てよい）=", (unsigned int) n_bgexit_true);
	m5_log_now_u32("[SDXFER]   INTENABLE（線を開けているか。bit n = 線 n）=", (unsigned int) intenable);
	m5_log_now_u32("[SDXFER]   INTERRUPT（要因が上がっているか・pending）=", (unsigned int) interrupt);
	for (i = 0; i < nslot; i++) {
		int			src = -1;
		uint32_t	dummy_isr = 0U;
		uint32_t	dummy_call = 0U;
		int			used = esp_shim_intr_slot_info(i, &src, &dummy_isr, &dummy_call);

		m5_log_now_u32("[SDXFER]   slot #", (unsigned int) i);
		m5_log_now_u32("[SDXFER]     in_use（0なら未確保）=", (unsigned int) used);
		m5_log_now_u32("[SDXFER]     source（SPI2=0x1e / SPI3=0x1f）=", (unsigned int) src);
		m5_log_now_u32("[SDXFER]     cpu_line（実測。推測値ではない）=",
					   (unsigned int) esp_shim_intr_cpu_line_of(i));
		/*  カウンタは配列を直接読む（slot_info は in_use でないと書かないため）。 */
		m5_log_now_u32("[SDXFER]     n_isr（ISR が起動した回数）=",
					   (unsigned int) esp_shim_intr_n_isr[i]);
		m5_log_now_u32("[SDXFER]     n_call（IDF の handler を呼んだ回数）=",
					   (unsigned int) esp_shim_intr_n_call[i]);
	}
}

int	__wrap_spi_device_transmit(void *handle, void *trans_desc);
int
__wrap_spi_device_transmit(void *handle, void *trans_desc)
{
	int				r;
	void			*ret_trans = NULL;
	unsigned int	seq = n_sdxfer + 1U;
	int				say = tr_take(&n_sdxfer, 8U);

	if (say) {
		m5_log_now_u32("[SDXFER] ==> spi_device_transmit（出口が出なければ H4 確定）#", seq);
	}

	r = spi_device_queue_trans(handle, trans_desc, SDXFER_FOREVER);
	if (r != 0) {
		/*  ここで失敗するなら H4 は「完了待ち」ではない——黙って通さない。 */
		m5_log_now_u32("[SDXFER] queue_trans が失敗した（H4 は完了待ちではない）ret=",
					   (unsigned int) r);
		return(r);
	}

	r = spi_device_get_trans_result(handle, &ret_trans, SDXFER_WAIT_MS);
	if (r != 0) {
		sdxfer_dump_state("[SDXFER] 500ms 待っても完了通知が来ない（H4 再現）");
		/*  観測したら、あとは従来と同じ無限待ちへ戻す（挙動を変えない）。 */
		r = spi_device_get_trans_result(handle, &ret_trans, SDXFER_FOREVER);
		sdxfer_dump_state("[SDXFER] 無限待ちから戻った（＝遅れて完了した）");
	}

	if (say) {
		m5_log_now_u32("[SDXFER] <== spi_device_transmit ret=", (unsigned int) r);
	}
	return(r);
}

/*
 *  ============================================================================
 *  SD コマンドの**応答ワードそのもの**を見る（2026-07-26・p86）
 *  ============================================================================
 *  【なぜ必要か】p84/p85 で `sdmmc_card_init` が **CMD8** で落ちた:
 *      E (0) sdmmc_sd: sdmmc_init_sd_if_cond: send_if_cond (1) returned 0x108
 *  `sdmmc_cmd.c:87-105` を読むと、落ちる条件が**厳密に分かる**:
 *      esp_err_t err = sdmmc_send_cmd(card, &cmd);
 *      if (err != ESP_OK) { return err; }          ← ここは**通っている**
 *      uint8_t response = cmd.response[0] & 0xff;
 *      if (response != 0xaa) { return ESP_ERR_INVALID_RESPONSE; }  ← ここで落ちた
 *  ⇒ **転送は成功していて、R7 のエコーバック 0xAA が合わない**だけである。
 *  これは「カードが応答しない」ではない。**ずれ**か**別解釈**の匂いである。
 *
 *  【なぜ IDF の DEBUG ログでは駄目だったか（実測）】
 *  `LOG_LOCAL_LEVEL=4` でライブラリを作り直したが（`libsdspi.a` 379,054→399,634B と
 *  サイズで効果は確認）、**実機に DEBUG 行が 1 つも出なかった**。
 *  原因は `esp_log_level.h:84` の `_ESP_LOG_ENABLED` が
 *  **`esp_log_get_level_master()` による実行時ゲート**を持つこと。
 *  ⇒ コンパイル時の水準を上げても**実行時に落とされる**。
 *  だから IDF のログに頼らず**自分で直書きする**（`m5_log_now`＝飲まれない）。
 *
 *  上限つき（先頭 24 コマンド）。SD の初期化は 20 コマンド程度なので足りる。
 */
static unsigned int	n_sdcmd;
extern int	__real_sdspi_host_do_transaction(int handle, sdmmc_command_t *cmdinfo);
int	__wrap_sdspi_host_do_transaction(int handle, sdmmc_command_t *cmdinfo);
int
__wrap_sdspi_host_do_transaction(int handle, sdmmc_command_t *cmdinfo)
{
	int				r;
	unsigned int	seq = n_sdcmd + 1U;
	int				say = tr_take(&n_sdcmd, 24U);
#if !defined(TOPPERS_ESP32_LX6)
	unsigned int	user_before = 0U;
	/*  SDIN probe（2026-07-27）：転送直前の GPIO マトリクス入力側スナップショット。 */
	unsigned int	fspiq_cfg = 0U;		/* GPIO_FUNC102_IN_SEL_CFG_REG（MISO=Q 線） */
	unsigned int	fspid_cfg = 0U;		/* GPIO_FUNC103_IN_SEL_CFG_REG（MOSI=D 線・参考） */
	unsigned int	iomux35 = 0U;		/* IO_MUX_GPIO35_REG */
	unsigned int	gpio_en1 = 0U;		/* GPIO_ENABLE1_REG（出力 EN） */
	unsigned int	gpio_in1 = 0U;		/* GPIO_IN1_REG（GPIO が見ている入力値） */
	unsigned int	misc_before = 0U;	/* SDPHASE: SPI_MISC_REG(2)（CPOL=ck_idle_edge） */

	/*
	 *  2026-08-02（段0・LX6移植）: 以下[SIO]/[SDPHASE]/[SDIN] probeはS3固有の
	 *  GPIOマトリクス信号番号（FSPIQ_IN_IDX=102等）・`SPI_MISC_REG`（classic
	 *  ESP32のsoc/spi_reg.hには存在しない）に依存する診断専用コード。
	 *  classic ESP32はS3と信号結線が異なるためS3限定にする（実測：
	 *  `SPI_MISC_REG`が未定義関数呼出し扱いでコンパイルエラー）。
	 *
	 *  SIO probe（2026-07-27・観測だけ）：SD 転送の**直前**に GPSPI2 の
	 *  SPI_USER_REG(2) を読む。read-only＝転送は起動しない（起動は SPI_CMD_REG の
	 *  SPI_USR ビット**書込み**。USER レジスタの読みには副作用が無い）。
	 *  AC = `非公開作業記録/20260727-cores3-sio-probe/README.md`。
	 */
	if (say) {
		user_before = REG_READ(SPI_USER_REG(M5_SIO_SPI_IDX));
		/*
		 *  SDIN probe（README §8）：GPIO マトリクスの**入力結線**を転送直前に読む。
		 *  すべて REG_READ（純粋ロード＝read-only）。GPIO マトリクス/IO_MUX の結線は
		 *  静的なので転送前後で不変——直前 1 回で足りる。
		 */
		fspiq_cfg = REG_READ(GPIO_FUNC102_IN_SEL_CFG_REG);
		fspid_cfg = REG_READ(GPIO_FUNC103_IN_SEL_CFG_REG);
		iomux35   = REG_READ(IO_MUX_GPIO35_REG);
		gpio_en1  = REG_READ(GPIO_ENABLE1_REG);
		gpio_in1  = REG_READ(GPIO_IN1_REG);
		/*  SDPHASE（README §20）：CPOL は SPI_MISC の ck_idle_edge。転送直前を読む。 */
		misc_before = REG_READ(SPI_MISC_REG(M5_SIO_SPI_IDX));
	}
#endif /* !TOPPERS_ESP32_LX6 */
	r = __real_sdspi_host_do_transaction(handle, cmdinfo);
#if !defined(TOPPERS_ESP32_LX6)
	if (say) {
		/*  転送**直後**＝IDF の spi_master/sdspi が実際に使った USER 設定が残る。 */
		unsigned int	user_after = REG_READ(SPI_USER_REG(M5_SIO_SPI_IDX));

		m5_log_now_u32("[SIO] probe #", seq);
		m5_log_now_u32("[SIO]   USER_REG(2) before=", user_before);
		m5_log_now_u32("[SIO]   SPI_SIO before=",
					   (user_before & SPI_SIO) ? 1U : 0U);
		m5_log_now_u32("[SIO]   USER_REG(2) after =", user_after);
		m5_log_now_u32("[SIO]   SPI_SIO after =",
					   (user_after & SPI_SIO) ? 1U : 0U);

		/*
		 *  SDPHASE probe 出力（README §20・判定表はそちら）。
		 *  CPOL=SPI_MISC.ck_idle_edge(bit29)・CPHA=SPI_USER.ck_out_edge(bit9)。
		 *  SD は mode0（CPOL=0/CPHA=0）が期待値。転送**直後**の MISC/CLOCK＝IDF が
		 *  実際に使った設定。CPHA は [SIO] で読んだ user_before/after を再利用。
		 */
		{
			unsigned int	misc_after  = REG_READ(SPI_MISC_REG(M5_SIO_SPI_IDX));
			unsigned int	clock_after = REG_READ(SPI_CLOCK_REG(M5_SIO_SPI_IDX));

			m5_log_now_u32("[SDPHASE] probe #", seq);
			m5_log_now_u32("[SDPHASE]   MISC(2) before=", misc_before);
			m5_log_now_u32("[SDPHASE]   MISC(2) after =", misc_after);
			m5_log_now_u32("[SDPHASE]   CPOL(ck_idle_edge bit29) before（mode0期待=0）=",
						   (misc_before & SPI_CK_IDLE_EDGE) ? 1U : 0U);
			m5_log_now_u32("[SDPHASE]   CPOL(ck_idle_edge bit29) after （mode0期待=0）=",
						   (misc_after & SPI_CK_IDLE_EDGE) ? 1U : 0U);
			m5_log_now_u32("[SDPHASE]   CPHA(ck_out_edge bit9) before（mode0期待=0）=",
						   (user_before & SPI_CK_OUT_EDGE) ? 1U : 0U);
			m5_log_now_u32("[SDPHASE]   CPHA(ck_out_edge bit9) after （mode0期待=0）=",
						   (user_after & SPI_CK_OUT_EDGE) ? 1U : 0U);
			m5_log_now_u32("[SDPHASE]   CLOCK(2) raw after（分周・参考）=", clock_after);
			/*  miso_delay は S3 では空関数（spi_ll.h:887-889）＝読むべきレジスタ無し。 */
			m5_log_now("[SDPHASE]   miso_delay=N/A（S3 は spi_ll_set_miso_delay が空関数）");
		}

		/*
		 *  SDIN probe 出力（README §8・判定表はそちら）。
		 *  絶対値ではなく**関係**を出す：spiq の結線元 GPIO 番号が 35 か・
		 *  定数 0(0x3C) か、matrix 経由か、GPIO35 の FUN_IE、出力 EN、入力値。
		 */
		m5_log_now_u32("[SDIN] probe #", seq);
		/*  --- MISO=FSPIQ_IN(idx102) の入力結線 --- */
		m5_log_now_u32("[SDIN]   FUNC102(spiq_in) cfg=", fspiq_cfg);
		m5_log_now_u32("[SDIN]   spiq 結線元GPIO（35=OK / 0x3C=定数0=未結線）=",
					   fspiq_cfg & GPIO_FUNC102_IN_SEL);
		m5_log_now_u32("[SDIN]   spiq via_matrix(SIG_IN_SEL)=",
					   (fspiq_cfg & GPIO_SIG102_IN_SEL) ? 1U : 0U);
		m5_log_now_u32("[SDIN]   spiq in_inv=",
					   (fspiq_cfg & GPIO_FUNC102_IN_INV_SEL) ? 1U : 0U);
		/*  --- GPIO35 の IO_MUX（入力イネーブル・機能選択） --- */
		m5_log_now_u32("[SDIN]   IO_MUX_GPIO35 raw=", iomux35);
		m5_log_now_u32("[SDIN]   GPIO35 FUN_IE（0=入力無効=原因 / 1=入力有効）=",
					   (iomux35 & FUN_IE) ? 1U : 0U);
		m5_log_now_u32("[SDIN]   GPIO35 MCU_SEL=",
					   (iomux35 >> MCU_SEL_S) & MCU_SEL_V);
		/*  --- GPIO35 の出力ドライブ状態（D/C=出力のまま残っていないか） --- */
		m5_log_now_u32("[SDIN]   GPIO35 out_en（1=出力driveされている）=",
					   (gpio_en1 & M5_SDIN_GPIO35_BIT) ? 1U : 0U);
		/*  --- GPIO ブロックが実際に見ている GPIO35 のレベル（パッド High と一致するか） --- */
		m5_log_now_u32("[SDIN]   GPIO35 in_val（GPIO が見る現レベル）=",
					   (gpio_in1 & M5_SDIN_GPIO35_BIT) ? 1U : 0U);
		/*  --- 参考：MOSI=FSPID_IN(idx103) の入力結線（MISO だけ壊れか両方か） --- */
		m5_log_now_u32("[SDIN]   FUNC103(spid_in) cfg=", fspid_cfg);
		m5_log_now_u32("[SDIN]   spid 結線元GPIO=",
					   fspid_cfg & GPIO_FUNC103_IN_SEL);
	}
#endif /* !TOPPERS_ESP32_LX6 */
	if (say && (cmdinfo != NULL)) {
		m5_log_now_u32("[SDCMD] #", seq);
		m5_log_now_u32("[SDCMD]   opcode（CMD8=8・CMD0=0・ACMD41=41）=",
					   (unsigned int) cmdinfo->opcode);
		m5_log_now_u32("[SDCMD]   arg=", (unsigned int) cmdinfo->arg);
		m5_log_now_u32("[SDCMD]   do_transaction の戻り値=", (unsigned int) r);
		m5_log_now_u32("[SDCMD]   cmd.error=", (unsigned int) cmdinfo->error);
		/*
		 *  CMD8 の R7 はここに入る。`sdmmc_cmd.c` は
		 *  **`response[0] & 0xff` が 0xAA であること**だけを見る。
		 *  4 語すべて出す——どこかに 0xAA が居れば**ずれ**だと分かるし、
		 *  居なければ**カードが別のことを言っている**と分かる。
		 *  「1 語だけ見て無い」で結論しない。
		 */
		m5_log_now_u32("[SDCMD]   response[0]（CMD8 は下位 8bit が 0xaa のはず）=",
					   (unsigned int) cmdinfo->response[0]);
		m5_log_now_u32("[SDCMD]   response[1]=", (unsigned int) cmdinfo->response[1]);
		m5_log_now_u32("[SDCMD]   response[2]=", (unsigned int) cmdinfo->response[2]);
		m5_log_now_u32("[SDCMD]   response[3]=", (unsigned int) cmdinfo->response[3]);
		m5_log_now_u32("[SDCMD]   flags=", (unsigned int) cmdinfo->flags);
	}
	return(r);
}

/*
 *  ============================================================================
 *  [SDRESP] 応答窓の生 hex dump（2026-07-27・README §11・2レビュー統合の次の一手）
 *  ============================================================================
 *  【なぜ do_transaction では無く start_command を包むか — 引継ぎ前提の訂正】
 *  SD 応答が入る生バッファは `sdspi_host_do_transaction` の**スタックローカル**
 *  `WORD_ALIGNED_ATTR sdspi_hw_cmd_t hw_cmd`（sdspi_transaction.c:100）である。
 *  do_transaction が返った後はそのスタックフレームが巻き戻り、生バイトは失われる。
 *  cmdinfo には**解釈済み**の値しか残らない（R1 は cmdinfo->response[0]=hw_cmd.r1、
 *  R7 は bswap32(hw_cmd.response[0])＝transaction.c:161-173）。
 *  ⇒ 「__real_sdspi_host_do_transaction 復帰後に生バッファを読む」は**フレーム消滅で
 *     不可能**。生バッファは `sdspi_host_start_command(handle, sdspi_hw_cmd_t *cmd, ...)`
 *     （sdspi_host.c:481・非 static・外部シンボル＝nm で T・包める）に**ポインタで**渡される。
 *     start_command が返った直後なら呼び元 do_transaction の hw_cmd はまだ生きており、
 *     cmd はその生バッファを指す＝ここが唯一の観測点。
 *
 *  【生バッファに何が入るか — ソース根拠】
 *  start_command_default（sdspi_host.c:553・static＝--wrap では包めない）が
 *      spi_transaction_t t = { .tx_buffer = cmd, .rx_buffer = cmd, ... }（:576-577）
 *  で**同一バッファ**を送受信に使う⇒受信 MISO バイトが cmd に上書きされる。その後
 *  shift_cmd_response(cmd, cmd_size)（:595・実体:694-714）が先頭から MSB=0 の最初の
 *  バイト（＝R1）を探し &cmd->r1 へ詰め直す（NCR 分の左詰め）。
 *  ⇒ start_command 復帰後、cmd は「受信ストリーム（応答有りなら一部 shift 済み）」を保持する。
 *  CMD52 の TIMEOUT(0x107) は shift が MSB=0 を見つけられず ESP_ERR_NOT_FOUND→TIMEOUT を返す
 *    経路（:595-598）＝shift 前の生ストリーム（全 0xff）がそのまま残る。
 *
 *  【バイト割付（出典＝sdspi_private.h の sdspi_hw_cmd_t:52-68）】
 *    off 0     : cmd_index:6 / transmission_bit:1 / start_bit:1（送信時）
 *    off 1..4  : arguments[4]
 *    off 5     : stop_bit:1 / crc7:7            … ここまで SDSPI_CMD_SIZE=6（:70）
 *    off 6     : ncr（dead byte・0xff 期待）
 *    off 7     : r1（R1 応答）
 *    off 8..23 : response[4]（4 byte 境界・:64-65）
 *  受信では off0..5 も MISO で上書きされる＝コマンド送信中に線が拾った値（通常 0xff）。
 *  NORSP CMD0 は start_command が **cmd->r1=0x00 を強制**する（sdspi_host.c:588-592）ので
 *    off7 の 0x00 は**カード由来とは限らない**——off0..6 の生バイトが線の実挙動をより正直に示す。
 *
 *  【何を出すか】cmd を不透明バイト列として先頭 16 バイトを 4 語で dump（各語は
 *  アドレス昇順で b[i]<<24|... と詰めるので、印字 hex が左→右で off 昇順に読める）。
 *  off はバイト位置であって構造体フィールドのオフセット手計算ではない（誤カウント罠を回避）。
 *  これで CMD52(全 FF＝カード無応答・線 idle High)／CMD0・CMD8(応答窓が 全 00／ビットシフト／
 *    部分)をコマンド別に一発判別できる＝「値が 0x00 に化ける」機序を直接見る（README §10 の次の一手）。
 *  opcode は off0 が受信で上書きされる前＝__real_ の**前**に退避する
 *    （cmd_index=off0&0x3F。make_hw_cmd が byte0=0x40|opcode を書く＝transaction.c:30-32）。
 *  flags は引数そのもの（応答型を示す・sdspi_private.h:83-92）。
 *
 *  read-only：cmd への書込みは一切しない（純ロードのみ）。逆アセンブルで確認する。
 *  有界：先頭 24 コマンドのみ（tr_take＝既存 [SDCMD] と同量。観測が対象を動かさない）。
 *  __real_ の signature は scalar/pointer のみ＝C から包んでも ABI が壊れない
 *    （sdspi_dev_handle_t=int / esp_err_t=int / uint32_t=unsigned int を確認済み）。
 */
static unsigned int	n_sdresp;
extern int	__real_sdspi_host_start_command(int handle, void *cmd, void *data,
											 unsigned int data_size, int flags);
int	__wrap_sdspi_host_start_command(int handle, void *cmd, void *data,
									 unsigned int data_size, int flags);
int
__wrap_sdspi_host_start_command(int handle, void *cmd, void *data,
								unsigned int data_size, int flags)
{
	int								r;
	unsigned int					seq = n_sdresp + 1U;
	int								say = tr_take(&n_sdresp, 24U);
	const volatile unsigned char	*b = (const volatile unsigned char *) cmd;
	unsigned int					opcode = 0U;
	unsigned int					lvl_before = 0U;	/* D-3: GPIO35 実レベル（__real_ 前） */

	/*  off0 は受信で上書きされる＝__real_ の**前**に退避する。 */
	if (say && (cmd != NULL)) {
		opcode = (unsigned int)(b[0] & 0x3FU);	/* cmd_index=bits[5:0]（make_hw_cmd: byte0=0x40|opcode） */
	}
	/*
	 *  D-3（README §14）：転送の**直前**に GPIO35(=GPIO_IN1 bit3) の実入力レベルを読む。
	 *  純ロード（REG_READ）＝read-only。「MISO=0 を読んだ」説の直接検証用（転送中に線が Low へ
	 *  引かれるか、High のまま＝捕捉側かを before/after で見る）。
	 */
	if (say) {
		lvl_before = (REG_READ(GPIO_IN1_REG) & M5_SDIN_GPIO35_BIT) ? 1U : 0U;
	}
#if !defined(TOPPERS_ESP32_LX6)
	/*
	 *  2026-08-02（段0・LX6移植）: 本ブロック（[SDREGS] probe、直後の [SDGDMA] probe
	 *  も含め下までS3限定）は、レジスタ番地の期待値をS3実ヘッダの値で
	 *  _Static_assertしている（コメント中「全て S3 実ヘッダに実在」参照）。
	 *  classic ESP32はSPI2/GPIO/IO_MUXの番地がS3と異なるため
	 *  （実測：素のLX6ビルドで`_Static_assert`が全滅・番地不一致で失敗）、
	 *  診断専用コードとしてS3限定にする（SD機能自体には無関係）。
	 */
	if (say && (seq <= 3U)) {
		/*
		 *  [SDREGS]（README §34・2026-07-27）: **2状態レジスタ差分** probe。
		 *
		 *  【なぜ】§33 で静的なバス/デバイス因子は全滅（NOLCD にどう寄せても読める）。
		 *  残る容疑は **LGFX が実行時に SPI2/GPIO マトリクスへ残すもの**（生レジスタ書きの
		 *  残留・LCD トランザクション残留・GPIO35 のペリフェラル制御 OE）。⇒ 推測をやめ、
		 *  (A) full-LCD（0x00 で失敗）と (B) NOLCD（読める）の**両方で同一形式の dump** を
		 *  取り、語ごとに diff する。差があった語＝残留候補。差が無ければ SPI2 レジスタ層は
		 *  無罪＝GDMA/matrix 側へ。
		 *
		 *  【タイミング】__real_ の**直前**＝sdspi の per-transaction 設定（__real_ 内の
		 *  spi_device_polling_transmit → setup_device）が走る**前**。ここに見えるのは
		 *  「直前までに誰かが残した状態」＝残留そのもの。
		 *
		 *  【番地・存在は実ヘッダで確認（名前から推測しない）。全て S3 実ヘッダに実在＝
		 *   置換ゼロ。出典 = esp-idf/components/soc/esp32s3/register/soc/...】
		 *    SPI2 base = DR_REG_SPI2_BASE = 0x60024000 … reg_base.h:38（REG_SPI_BASE(2)=soc.h:36）
		 *    SPI_CMD_REG      +0x00 … spi_reg.h:15      SPI_ADDR_REG     +0x04 … spi_reg.h:38
		 *    SPI_CTRL_REG     +0x08 … spi_reg.h:46      SPI_CLOCK_REG    +0x0C … spi_reg.h:160
		 *    SPI_USER_REG     +0x10 … spi_reg.h:197     SPI_USER1_REG    +0x14 … spi_reg.h:347
		 *    SPI_USER2_REG    +0x18 … spi_reg.h:385     SPI_MS_DLEN_REG  +0x1C … spi_reg.h:408
		 *    SPI_MISC_REG     +0x20 … spi_reg.h:419     SPI_DIN_MODE_REG +0x24 … spi_reg.h:540
		 *    SPI_DIN_NUM_REG  +0x28 … spi_reg.h:613     SPI_DOUT_MODE_REG+0x2C … spi_reg.h:671
		 *    SPI_DMA_CONF_REG +0x30 … spi_reg.h:745     SPI_DMA_INT_ENA_REG +0x34 … spi_reg.h:823
		 *    SPI_SLAVE_REG    +0xE0 … spi_reg.h:1615    SPI_SLAVE1_REG   +0xE4 … spi_reg.h:1693
		 *    SPI_CLK_GATE_REG +0xE8 … spi_reg.h:1713
		 *    GPIO_FUNC35_OUT_SEL_CFG_REG = 0x600045E0 … gpio_reg.h:8699
		 *      （OUT_SEL=bits[8:0] 既定 0x100=simple GPIO out・OUT_INV=bit9・
		 *        OEN_SEL=bit10（0=ペリフェラルが OE を制御・1=GPIO_ENABLE が制御）・
		 *        OEN_INV=bit11 … gpio_reg.h:8700-8723。ペリフェラル制御 OE なら
		 *        GPIO_ENABLE=0 でも転送中だけ駆動され得る＝§33 容疑 3 の要）
		 *    IO_MUX_GPIO35_REG = 0x60009090 … io_mux_reg.h:125,357（FUN_IE=bit9/MCU_SEL=bits[14:12]）
		 *    GPIO_ENABLE1_REG  = 0x6000402C … gpio_reg.h:133（GPIO32-48 の出力 EN・bit3=GPIO35）
		 *
		 *  read-only: ラベル表→REG_READ 相当の volatile ロードのみ（l32i）。SPI 転送を
		 *    起動するのは SPI_CMD_REG の SPI_USR **書込み**であって読みには副作用が無い。
		 *    W/FIFO・INT_CLR 系は読まない。逆アセンブルで MMIO へのストアが無いことを確認する。
		 *  有界: 最初の 3 コマンドのみ（22 行×3。既存 tr_take の n_sdresp に相乗り）。
		 *    diff には CMD0/CMD8 の probe があれば足りる。
		 *  ラベル中の番地表記の誤記防止: _Static_assert で実ヘッダのマクロ値と照合。
		 */
		static const struct {
			const char		*label;
			unsigned int	addr;
		} sdregs_tbl[] = {
			{ "[SDREGS]   SPI_CMD        (0x60024000)=", SPI_CMD_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_ADDR       (0x60024004)=", SPI_ADDR_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_CTRL       (0x60024008)=", SPI_CTRL_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_CLOCK      (0x6002400c)=", SPI_CLOCK_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_USER       (0x60024010)=", SPI_USER_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_USER1      (0x60024014)=", SPI_USER1_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_USER2      (0x60024018)=", SPI_USER2_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_MS_DLEN    (0x6002401c)=", SPI_MS_DLEN_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_MISC       (0x60024020)=", SPI_MISC_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_DIN_MODE   (0x60024024)=", SPI_DIN_MODE_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_DIN_NUM    (0x60024028)=", SPI_DIN_NUM_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_DOUT_MODE  (0x6002402c)=", SPI_DOUT_MODE_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_DMA_CONF   (0x60024030)=", SPI_DMA_CONF_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_DMA_INT_ENA(0x60024034)=", SPI_DMA_INT_ENA_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_SLAVE      (0x600240e0)=", SPI_SLAVE_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_SLAVE1     (0x600240e4)=", SPI_SLAVE1_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   SPI_CLK_GATE   (0x600240e8)=", SPI_CLK_GATE_REG(M5_SIO_SPI_IDX) },
			{ "[SDREGS]   GPIO_FUNC35_OUT_SEL_CFG(0x600045e0 OUT_SEL[8:0]/OUTINV b9/OENSEL b10/OENINV b11)=",
			  GPIO_FUNC35_OUT_SEL_CFG_REG },
			{ "[SDREGS]   IO_MUX_GPIO35  (0x60009090 FUN_IE b9/MCU_SEL[14:12])=",
			  IO_MUX_GPIO35_REG },
			{ "[SDREGS]   GPIO_ENABLE1   (0x6000402c bit3=GPIO35)=",
			  GPIO_ENABLE1_REG },
		};
		unsigned int	ri;

		/*  ラベルの番地と実ヘッダのマクロ値の一致をコンパイル時に強制（誤記＝ビルド失敗） */
		_Static_assert(SPI_CMD_REG(M5_SIO_SPI_IDX)         == 0x60024000U, "SDREGS addr");
		_Static_assert(SPI_ADDR_REG(M5_SIO_SPI_IDX)        == 0x60024004U, "SDREGS addr");
		_Static_assert(SPI_CTRL_REG(M5_SIO_SPI_IDX)        == 0x60024008U, "SDREGS addr");
		_Static_assert(SPI_CLOCK_REG(M5_SIO_SPI_IDX)       == 0x6002400CU, "SDREGS addr");
		_Static_assert(SPI_USER_REG(M5_SIO_SPI_IDX)        == 0x60024010U, "SDREGS addr");
		_Static_assert(SPI_USER1_REG(M5_SIO_SPI_IDX)       == 0x60024014U, "SDREGS addr");
		_Static_assert(SPI_USER2_REG(M5_SIO_SPI_IDX)       == 0x60024018U, "SDREGS addr");
		_Static_assert(SPI_MS_DLEN_REG(M5_SIO_SPI_IDX)     == 0x6002401CU, "SDREGS addr");
		_Static_assert(SPI_MISC_REG(M5_SIO_SPI_IDX)        == 0x60024020U, "SDREGS addr");
		_Static_assert(SPI_DIN_MODE_REG(M5_SIO_SPI_IDX)    == 0x60024024U, "SDREGS addr");
		_Static_assert(SPI_DIN_NUM_REG(M5_SIO_SPI_IDX)     == 0x60024028U, "SDREGS addr");
		_Static_assert(SPI_DOUT_MODE_REG(M5_SIO_SPI_IDX)   == 0x6002402CU, "SDREGS addr");
		_Static_assert(SPI_DMA_CONF_REG(M5_SIO_SPI_IDX)    == 0x60024030U, "SDREGS addr");
		_Static_assert(SPI_DMA_INT_ENA_REG(M5_SIO_SPI_IDX) == 0x60024034U, "SDREGS addr");
		_Static_assert(SPI_SLAVE_REG(M5_SIO_SPI_IDX)       == 0x600240E0U, "SDREGS addr");
		_Static_assert(SPI_SLAVE1_REG(M5_SIO_SPI_IDX)      == 0x600240E4U, "SDREGS addr");
		_Static_assert(SPI_CLK_GATE_REG(M5_SIO_SPI_IDX)    == 0x600240E8U, "SDREGS addr");
		_Static_assert(GPIO_FUNC35_OUT_SEL_CFG_REG         == 0x600045E0U, "SDREGS addr");
		_Static_assert(IO_MUX_GPIO35_REG                   == 0x60009090U, "SDREGS addr");
		_Static_assert(GPIO_ENABLE1_REG                    == 0x6000402CU, "SDREGS addr");

		m5_log_now_u32("[SDREGS] probe #", seq);
		m5_log_now_u32("[SDREGS]   opcode（CMD番号・__real_前＝残留観測）=", opcode);
		for (ri = 0U; ri < (unsigned int)(sizeof(sdregs_tbl) / sizeof(sdregs_tbl[0])); ri++) {
			m5_log_now_u32(sdregs_tbl[ri].label,
						   *(const volatile unsigned int *)(uintptr_t) sdregs_tbl[ri].addr);
		}
	}
	/*
	 *  2026-08-02（段0・LX6移植）: 以下 [SDGDMA] probeもGDMA専用ヘッダ・
	 *  レジスタに依存する（外側の#ifで既にS3限定・ファイル冒頭のinclude参照）。
	 */
	if (say && (seq <= 2U)) {
		/*
		 *  [SDGDMA]（README §36・2026-07-27）: **GDMA チャネルレジスタ層の 2状態 diff** probe。
		 *  番地・stride・SPI2=0・read-safe の根拠は本ファイル冒頭の include コメント（出典つき）。
		 *
		 *  【2 段構成（出力量を抑える）】
		 *    段1: 全 5 ch の IN_PERI_SEL/OUT_PERI_SEL（10 語）＝どの ch が SPI2 に繋がるか
		 *    段2: sel[5:0]==0(SPI2) の ch だけ IN/OUT 主要 16 語を詳細 dump（最大 2 ch）
		 *  1 probe ≒ 10+16×hit 語（hit=1 なら 26 語）・最初の 2 コマンドのみ（tr_take 相乗り）。
		 *
		 *  【タイミング】[SDREGS] と同じく __real_ の**直前**＝sdspi の per-transaction 処理が
		 *  走る前の「誰かが残した状態」＝残留そのもの。
		 *  read-only: 全て volatile ロード（l32i）のみ。逆アセンブルで MMIO ストア無しを確認する。
		 */
		static const char	*const gdma_in_peri_lbl[5] = {
			"[SDGDMA]   ch0 IN_PERI_SEL (0x6003f048 sel[5:0] 0=SPI2/0x3f=未割当)=",
			"[SDGDMA]   ch1 IN_PERI_SEL (0x6003f108)=",
			"[SDGDMA]   ch2 IN_PERI_SEL (0x6003f1c8)=",
			"[SDGDMA]   ch3 IN_PERI_SEL (0x6003f288)=",
			"[SDGDMA]   ch4 IN_PERI_SEL (0x6003f348)=",
		};
		static const char	*const gdma_out_peri_lbl[5] = {
			"[SDGDMA]   ch0 OUT_PERI_SEL(0x6003f0a8 sel[5:0] 0=SPI2/0x3f=未割当)=",
			"[SDGDMA]   ch1 OUT_PERI_SEL(0x6003f168)=",
			"[SDGDMA]   ch2 OUT_PERI_SEL(0x6003f228)=",
			"[SDGDMA]   ch3 OUT_PERI_SEL(0x6003f2e8)=",
			"[SDGDMA]   ch4 OUT_PERI_SEL(0x6003f3a8)=",
		};
		/*  ch 内 offset（ch base = 0x6003F000 + ch*0xC0。_Static_assert で全て強制） */
		static const struct {
			const char		*label;
			unsigned int	off;
		} gdma_det_tbl[] = {
			{ "[SDGDMA]     IN_CONF0     (+0x00)=",							0x00U },
			{ "[SDGDMA]     IN_CONF1     (+0x04)=",							0x04U },
			{ "[SDGDMA]     IN_INT_RAW   (+0x08 b0=in_done/b1=in_suc_eof)=",	0x08U },
			{ "[SDGDMA]     INFIFO_STATUS(+0x18)=",							0x18U },
			{ "[SDGDMA]     IN_LINK      (+0x20 addr[19:0]/stop b21/start b22/park b24)=",	0x20U },
			{ "[SDGDMA]     IN_STATE     (+0x24 dscr_addr[17:0]/state[22:20])=",	0x24U },
			{ "[SDGDMA]     IN_SUC_EOF_DES_ADDR(+0x28)=",					0x28U },
			{ "[SDGDMA]     IN_DSCR      (+0x30 現在desc)=",					0x30U },
			{ "[SDGDMA]     OUT_CONF0    (+0x60)=",							0x60U },
			{ "[SDGDMA]     OUT_CONF1    (+0x64)=",							0x64U },
			{ "[SDGDMA]     OUT_INT_RAW  (+0x68 b0=out_done/b1=out_eof/b3=total_eof)=",	0x68U },
			{ "[SDGDMA]     OUTFIFO_STATUS(+0x78)=",							0x78U },
			{ "[SDGDMA]     OUT_LINK     (+0x80 addr[19:0]/stop b20/start b21/park b23 LGFX生書き先)=",	0x80U },
			{ "[SDGDMA]     OUT_STATE    (+0x84 dscr_addr[17:0]/state[22:20])=",	0x84U },
			{ "[SDGDMA]     OUT_EOF_DES_ADDR(+0x88)=",						0x88U },
			{ "[SDGDMA]     OUT_DSCR     (+0x90 現在desc)=",					0x90U },
		};
		unsigned int	gclk, grst, gch, gi, in_sel, out_sel, ndet = 0U, nhit = 0U;

		/*  番地の誤記防止: ラベル/stride と実ヘッダのマクロ値の一致をコンパイル時に強制 */
		_Static_assert(DR_REG_GDMA_BASE == 0x6003F000U, "SDGDMA base");
		_Static_assert(SOC_GDMA_PAIRS_PER_GROUP == 5, "SDGDMA nch");
		_Static_assert(SOC_GDMA_TRIG_PERIPH_SPI2 == 0, "SDGDMA SPI2 sel");
		/*  stride 0xC0（IN_CONF0 の全 ch と PERI_SEL の全 ch で確認） */
		_Static_assert(GDMA_IN_CONF0_CH0_REG == DR_REG_GDMA_BASE + 0x000U, "SDGDMA stride");
		_Static_assert(GDMA_IN_CONF0_CH1_REG == DR_REG_GDMA_BASE + 0x0C0U, "SDGDMA stride");
		_Static_assert(GDMA_IN_CONF0_CH2_REG == DR_REG_GDMA_BASE + 0x180U, "SDGDMA stride");
		_Static_assert(GDMA_IN_CONF0_CH3_REG == DR_REG_GDMA_BASE + 0x240U, "SDGDMA stride");
		_Static_assert(GDMA_IN_CONF0_CH4_REG == DR_REG_GDMA_BASE + 0x300U, "SDGDMA stride");
		_Static_assert(GDMA_IN_PERI_SEL_CH0_REG  == 0x6003F048U, "SDGDMA addr");
		_Static_assert(GDMA_IN_PERI_SEL_CH1_REG  == 0x6003F108U, "SDGDMA addr");
		_Static_assert(GDMA_IN_PERI_SEL_CH2_REG  == 0x6003F1C8U, "SDGDMA addr");
		_Static_assert(GDMA_IN_PERI_SEL_CH3_REG  == 0x6003F288U, "SDGDMA addr");
		_Static_assert(GDMA_IN_PERI_SEL_CH4_REG  == 0x6003F348U, "SDGDMA addr");
		_Static_assert(GDMA_OUT_PERI_SEL_CH0_REG == 0x6003F0A8U, "SDGDMA addr");
		_Static_assert(GDMA_OUT_PERI_SEL_CH1_REG == 0x6003F168U, "SDGDMA addr");
		_Static_assert(GDMA_OUT_PERI_SEL_CH2_REG == 0x6003F228U, "SDGDMA addr");
		_Static_assert(GDMA_OUT_PERI_SEL_CH3_REG == 0x6003F2E8U, "SDGDMA addr");
		_Static_assert(GDMA_OUT_PERI_SEL_CH4_REG == 0x6003F3A8U, "SDGDMA addr");
		/*  詳細表の ch 内 offset（CH0 マクロで全 16 語を確認） */
		_Static_assert(GDMA_IN_CONF0_CH0_REG          == DR_REG_GDMA_BASE + 0x00U, "SDGDMA off");
		_Static_assert(GDMA_IN_CONF1_CH0_REG          == DR_REG_GDMA_BASE + 0x04U, "SDGDMA off");
		_Static_assert(GDMA_IN_INT_RAW_CH0_REG        == DR_REG_GDMA_BASE + 0x08U, "SDGDMA off");
		_Static_assert(GDMA_INFIFO_STATUS_CH0_REG     == DR_REG_GDMA_BASE + 0x18U, "SDGDMA off");
		_Static_assert(GDMA_IN_LINK_CH0_REG           == DR_REG_GDMA_BASE + 0x20U, "SDGDMA off");
		_Static_assert(GDMA_IN_STATE_CH0_REG          == DR_REG_GDMA_BASE + 0x24U, "SDGDMA off");
		_Static_assert(GDMA_IN_SUC_EOF_DES_ADDR_CH0_REG == DR_REG_GDMA_BASE + 0x28U, "SDGDMA off");
		_Static_assert(GDMA_IN_DSCR_CH0_REG           == DR_REG_GDMA_BASE + 0x30U, "SDGDMA off");
		_Static_assert(GDMA_OUT_CONF0_CH0_REG         == DR_REG_GDMA_BASE + 0x60U, "SDGDMA off");
		_Static_assert(GDMA_OUT_CONF1_CH0_REG         == DR_REG_GDMA_BASE + 0x64U, "SDGDMA off");
		_Static_assert(GDMA_OUT_INT_RAW_CH0_REG       == DR_REG_GDMA_BASE + 0x68U, "SDGDMA off");
		_Static_assert(GDMA_OUTFIFO_STATUS_CH0_REG    == DR_REG_GDMA_BASE + 0x78U, "SDGDMA off");
		_Static_assert(GDMA_OUT_LINK_CH0_REG          == DR_REG_GDMA_BASE + 0x80U, "SDGDMA off");
		_Static_assert(GDMA_OUT_STATE_CH0_REG         == DR_REG_GDMA_BASE + 0x84U, "SDGDMA off");
		_Static_assert(GDMA_OUT_EOF_DES_ADDR_CH0_REG  == DR_REG_GDMA_BASE + 0x88U, "SDGDMA off");
		_Static_assert(GDMA_OUT_DSCR_CH0_REG          == DR_REG_GDMA_BASE + 0x90U, "SDGDMA off");
		/*  CH4（最終 ch）でも stride×offset の合成が合うことを点検 */
		_Static_assert(GDMA_OUT_DSCR_CH4_REG          == DR_REG_GDMA_BASE + 4U * 0xC0U + 0x90U,
					   "SDGDMA off");
		_Static_assert(SYSTEM_PERIP_CLK_EN1_REG == 0x600C001CU, "SDGDMA sys");
		_Static_assert(SYSTEM_PERIP_RST_EN1_REG == 0x600C0024U, "SDGDMA sys");
		_Static_assert(SYSTEM_DMA_CLK_EN == (1U << 6), "SDGDMA sys");
		_Static_assert(SYSTEM_DMA_RST    == (1U << 6), "SDGDMA sys");

		m5_log_now_u32("[SDGDMA] probe #", seq);
		m5_log_now_u32("[SDGDMA]   opcode（CMD番号・__real_前＝残留観測）=", opcode);
		/*  GDMA 未クロック/リセット中の読みを避けるガード（SYSTEM 側は常時クロック） */
		gclk = *(const volatile unsigned int *)(uintptr_t) SYSTEM_PERIP_CLK_EN1_REG;
		grst = *(const volatile unsigned int *)(uintptr_t) SYSTEM_PERIP_RST_EN1_REG;
		m5_log_now_u32("[SDGDMA]   SYSTEM_PERIP_CLK_EN1(0x600c001c b6=GDMA clk)=", gclk);
		m5_log_now_u32("[SDGDMA]   SYSTEM_PERIP_RST_EN1(0x600c0024 b6=GDMA rst)=", grst);
		if (((gclk & SYSTEM_DMA_CLK_EN) == 0U) || ((grst & SYSTEM_DMA_RST) != 0U)) {
			m5_log_now("[SDGDMA]   GDMA 未クロック/リセット中＝ch レジスタは読まない(skip)");
		} else {
			for (gch = 0U; gch < 5U; gch++) {
				unsigned int	chbase = (unsigned int) DR_REG_GDMA_BASE + gch * 0xC0U;

				/*  段1: PERI_SEL（IN +0x48／OUT +0xA8）。sel[5:0]==0 が SPI2。 */
				in_sel  = *(const volatile unsigned int *)(uintptr_t)(chbase + 0x48U);
				out_sel = *(const volatile unsigned int *)(uintptr_t)(chbase + 0xA8U);
				m5_log_now_u32(gdma_in_peri_lbl[gch],  in_sel);
				m5_log_now_u32(gdma_out_peri_lbl[gch], out_sel);
				if (((in_sel & 0x3FU) == (unsigned int) SOC_GDMA_TRIG_PERIPH_SPI2)
					|| ((out_sel & 0x3FU) == (unsigned int) SOC_GDMA_TRIG_PERIPH_SPI2)) {
					nhit++;
					/*  段2: SPI2 接続 ch のみ詳細（最大 2 ch＝出力有界。超過は count で報告） */
					if (ndet < 2U) {
						ndet++;
						m5_log_now_u32("[SDGDMA]   -- SPI2接続 ch 詳細 ch=", gch);
						for (gi = 0U;
							 gi < (unsigned int)(sizeof(gdma_det_tbl) / sizeof(gdma_det_tbl[0]));
							 gi++) {
							m5_log_now_u32(gdma_det_tbl[gi].label,
										   *(const volatile unsigned int *)(uintptr_t)
											   (chbase + gdma_det_tbl[gi].off));
						}
					}
				}
			}
			m5_log_now_u32("[SDGDMA]   SPI2接続 ch 数（詳細は最大2ch）=", nhit);
		}
	}
#endif /* !TOPPERS_ESP32_LX6 */
	r = __real_sdspi_host_start_command(handle, cmd, data, data_size, flags);
	if (say) {
		/*
		 *  [SDW]（README §16・2026-07-27）：polling FIFO 経路の受信データレジスタ
		 *  SPI_W0..W4 を __real_ の**直後**に read-only dump する。
		 *
		 *  【なぜ】§15 で `dmadesc_rx[0]` は stale（owner 一度も 0 にならず・size=4≠cmd 長・
		 *  全コマンド同一）と判明＝この SD 応答転送に**使われていない**。SD 小転送
		 *  (CMD0=15/CMD8=19/CMD52=16B ≤ FIFO 64B=`SOC_SPI_MAXIMUM_BUFFER_SIZE`) は
		 *  **CPU FIFO 経路**（SPI_W データレジスタ＝`spi_dev_t.data_buf[16]`）を通る公算が高い。
		 *
		 *  【W が受信データを持つ根拠（ソースで裏取り・推測しない）】
		 *    - polling 完了 `spi_post_trans`（spi_master.c:859-865）は
		 *      **`!bus_attr->dma_enabled` の時だけ** `spi_hal_fetch_result` を呼ぶ（:863-864）。
		 *    - `spi_hal_fetch_result`（spi_hal_iram.c:256-263）は
		 *      `spi_ll_read_buffer(hal->hw, rcv_buffer, rx_bitlen)`（:262）で **W レジスタ→cmd** へコピー。
		 *    - `spi_ll_read_buffer`（spi_ll.h:490-501）は `hw->data_buf[x/32]` を読む＝W レジスタ。
		 *    - `data_buf[16]`（spi_struct.h:364）は `SPI_W0_REG(i)=REG_SPI_BASE(i)+0x98`（spi_reg.h:1487・
		 *      W1..W4 は各 +4）にマップ。⇒ SPI_W0_REG(2)=0x60024098。
		 *    ⇒ **dma_enabled=FALSE（FIFO 経路）なら W に受信 MISO が入り、fetch_result が
		 *      それを cmd へコピーする**。§15 の stale descriptor は FIFO 経路と整合。
		 *    ⇒ **dma_enabled=TRUE（DMA 経路）なら W は RX に使われず**（spi_new_trans:833-838 で
		 *      TX/RX とも DMA、post_trans は fetch_result を呼ばない）＝W は前回 FIFO 転送の stale。
		 *      この場合 [SDW] は応答を持たない＝§16 判定表の「FIFO 経路でない」側。
		 *
		 *  【タイミング（start_command 復帰直後で W が保持されているか）】
		 *    CMD0/CMD8/CMD52 は R1B 無し＝`poll_busy` 不発（§13-1/§14）＝start_command 内の
		 *    SPI 転送は主コマンド 1 回のみ。W を次に上書きするのは**次コマンドの**
		 *    `spi_new_trans`→`spi_hal_push_tx_buffer`（spi_master.c:837）であり、start_command
		 *    復帰後・本 wrap 内には SPI 転送が無い（[SDLVL]/[SDDMA] も純ロードのみ）。
		 *    ⇒ FIFO 経路なら W はここでまだ最後の転送結果を保持している。
		 *    不確実性: dma_enabled が実機で TRUE か FALSE かはソースだけでは決まらない
		 *      （M5GFX は SPI_DMA_CH_AUTO で init＝TRUE のはず）。だが §15 の stale descriptor が
		 *      FIFO 経路（=FALSE 相当の実挙動）を示唆する。本 probe はこの二択を実測で決める。
		 *
		 *  純ロードのみ（REG_READ＝volatile ロード・soc.h:55）。W レジスタへの書込みは一切
		 *    しない（SPI 転送を起動するのは SPI_CMD_REG の SPI_USR 書込みであって W の読みには
		 *    副作用が無い）。逆アセンブルで W 番地へのストアが無いことを確認する。
		 */
		unsigned int	w0 = REG_READ(SPI_W0_REG(M5_SIO_SPI_IDX));
		unsigned int	w1 = REG_READ(SPI_W1_REG(M5_SIO_SPI_IDX));
		unsigned int	w2 = REG_READ(SPI_W2_REG(M5_SIO_SPI_IDX));
		unsigned int	w3 = REG_READ(SPI_W3_REG(M5_SIO_SPI_IDX));
		unsigned int	w4 = REG_READ(SPI_W4_REG(M5_SIO_SPI_IDX));

		m5_log_now_u32("[SDW] probe #", seq);
		m5_log_now_u32("[SDW]   opcode（CMD番号）=", opcode);
		/*  W は little-endian（byte0=bits[7:0]）。[SDRESP] の byte-address 順とはバイト
		 *  スワップ関係。全FF→0xffffffff / 全00→0x00000000 の粗判定は順序不変。 */
		m5_log_now_u32("[SDW]   SPI_W0(0x60024098・LE:byte0=bit7:0)=", w0);
		m5_log_now_u32("[SDW]   SPI_W1(0x6002409c)=", w1);
		m5_log_now_u32("[SDW]   SPI_W2(0x600240a0)=", w2);
		m5_log_now_u32("[SDW]   SPI_W3(0x600240a4)=", w3);
		m5_log_now_u32("[SDW]   SPI_W4(0x600240a8)=", w4);
	}
	if (say) {
		/*  D-3：転送**直後**の GPIO35 レベル。before と比較。opcode 併記。 */
		unsigned int	lvl_after = (REG_READ(GPIO_IN1_REG) & M5_SDIN_GPIO35_BIT) ? 1U : 0U;

		m5_log_now_u32("[SDLVL] probe #", seq);
		m5_log_now_u32("[SDLVL]   opcode（CMD番号）=", opcode);
		m5_log_now_u32("[SDLVL]   GPIO35 level before __real_（1=High/0=Low）=", lvl_before);
		m5_log_now_u32("[SDLVL]   GPIO35 level after  __real_（1=High/0=Low）=", lvl_after);
	}
	if (say) {
		/*
		 *  D-1（README §14）：SPI2 の GDMA RX descriptor 完了状態を read-only 読取。
		 *  spi_bus_get_dma_ctx は純 getter（上記出典）。descriptor へのアクセスは volatile 経由の
		 *  純ロードのみ（cmd/MMIO への書込みは一切しない・逆アセンブルで確認する）。
		 *  length（RX 実書込みバイト数）と owner でコマンド別の RX 挙動を弁別する:
		 *    CMD52 で owner==1/length==0 かつ CMD0/8 で owner==0/length>0 → 「CMD52 だけ RX 不発」
		 *    ＝非対称は DMA 側。両方 owner==0/length>0 かつ CMD0/8 の中身が 0 → 「実 0 を書いた」＝物理側。
		 */
		const spi_dma_ctx_t				*dma_ctx = spi_bus_get_dma_ctx(SPI2_HOST);
		const volatile spi_dma_desc_t	*rxd =
			(dma_ctx != NULL) ? (const volatile spi_dma_desc_t *) dma_ctx->dmadesc_rx : NULL;

		m5_log_now_u32("[SDDMA] probe #", seq);
		m5_log_now_u32("[SDDMA]   opcode（CMD番号）=", opcode);
		if (rxd == NULL) {
			/*  bus 未 init／DMA 無し＝descriptor に触れない（INCONCLUSIVE・危ういポインタ追跡を避ける）。 */
			m5_log_now_u32("[SDDMA]   dma_ctx=NULL または dmadesc_rx=NULL（DMA 経路を読めない）=",
						   (unsigned int)(uintptr_t) dma_ctx);
		} else {
			/*  raw は dw0 の先頭 4 バイトを char 経由でアドレス昇順に読む（cross-check 用・
			 *  char ポインタは strict-aliasing 例外）。個別 field は struct から読む
			 *  （ビット位置を手で割らない＝hal/dma_types.h に委ねる）。すべて純ロード。 */
			const volatile unsigned char	*db = (const volatile unsigned char *) rxd;

			m5_log_now_u32("[SDDMA]   rxdesc dw0 raw（LE:b3b2b1b0）=",
						   ((unsigned int) db[3] << 24) | ((unsigned int) db[2] << 16)
						 | ((unsigned int) db[1] <<  8) |  (unsigned int) db[0]);
			m5_log_now_u32("[SDDMA]   size（buf 割当・bytes）=", (unsigned int) rxd->dw0.size);
			m5_log_now_u32("[SDDMA]   length（RX 実書込みバイト数）=",
						   (unsigned int) rxd->dw0.length);
			m5_log_now_u32("[SDDMA]   owner（0=CPU=RX writeback済 / 1=DMA=未完了）=",
						   (unsigned int) rxd->dw0.owner);
			m5_log_now_u32("[SDDMA]   suc_eof=", (unsigned int) rxd->dw0.suc_eof);
			m5_log_now_u32("[SDDMA]   err_eof=", (unsigned int) rxd->dw0.err_eof);
			m5_log_now_u32("[SDDMA]   buffer（=cmd を指すはず）=",
						   (unsigned int)(uintptr_t) rxd->buffer);
		}
	}
	if (say && (cmd != NULL)) {
		/*  アドレス昇順で 4 バイトを 1 語へ（印字 hex の左端＝低位アドレス b[i]）。純ロードのみ。 */
		unsigned int	w0 = ((unsigned int) b[0]  << 24) | ((unsigned int) b[1]  << 16)
						   | ((unsigned int) b[2]  <<  8) |  (unsigned int) b[3];
		unsigned int	w1 = ((unsigned int) b[4]  << 24) | ((unsigned int) b[5]  << 16)
						   | ((unsigned int) b[6]  <<  8) |  (unsigned int) b[7];
		unsigned int	w2 = ((unsigned int) b[8]  << 24) | ((unsigned int) b[9]  << 16)
						   | ((unsigned int) b[10] <<  8) |  (unsigned int) b[11];
		unsigned int	w3 = ((unsigned int) b[12] << 24) | ((unsigned int) b[13] << 16)
						   | ((unsigned int) b[14] <<  8) |  (unsigned int) b[15];

		m5_log_now_u32("[SDRESP] probe #", seq);
		m5_log_now_u32("[SDRESP]   opcode（CMD番号・__real_前に退避）=", opcode);
		m5_log_now_u32("[SDRESP]   flags（R1=0x4 / R7=0x100 / NORSP=0x200・sdspi_private.h:83-92）=",
					   (unsigned int) flags);
		m5_log_now_u32("[SDRESP]   rc（0=OK / 0x107=TIMEOUT）=", (unsigned int) r);
		/*  生応答窓 16B：off6=ncr / off7=r1 / off8..=response（sdspi_private.h:52-68）。 */
		m5_log_now_u32("[SDRESP]   buf[0..3]  cmd echo(通常FF)=", w0);
		m5_log_now_u32("[SDRESP]   buf[4..7]  ncr@6/r1@7=", w1);
		m5_log_now_u32("[SDRESP]   buf[8..11] response[0]=", w2);
		m5_log_now_u32("[SDRESP]   buf[12..15]response[1]=", w3);
	}
	return(r);
}

/*
 *  呼ばれた回数の合計を後から出せるようにする。
 *  「静かになった」を「呼ばれていない」と読み違えないため——
 *  上限で黙っているだけかもしれない。
 */
void	m5_spi_trace_report(void);
void
m5_spi_trace_report(void)
{
	m5_log_now("==== [SPITR] 呼び出し回数の合計（上限で黙った分も含む）====");
	m5_log_now_u32("[SPITR] spi_device_acquire_bus     =", n_acq);
	m5_log_now_u32("[SPITR] spi_bus_lock_acquire_start =", n_lacq);
	m5_log_now_u32("[SPITR] lgfx spi::beginTransaction =", n_begintr);
	m5_log_now_u32("[SPITR] lgfx spi::writeBytes       =", n_wb);
	m5_log_now_u32("[SPITR] lgfx spi::readBytes        =", n_rb);
	m5_log_now_u32("[SPITR] LGFX_Device::init_impl      =", n_devinit);
	m5_log_now_u32("[SPITR] sdspi_host_start_command    =", n_sdresp);
	m5_log_now_u32("[SPITR] spi_device_transmit         =", n_sdxfer);
	m5_log_now("==== [SPITR] END ====");
}

#endif /* M5_SDSPI */
