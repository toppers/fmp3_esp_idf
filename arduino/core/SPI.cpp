/*
 *  Arduino T4 — SPIClass の胴体
 *
 *  正本: 非公開作業記録/20260813-arduino-t4/AC.md §1-§2（転送コアは実測後の
 *  補正 §5 で自前化——下の排除理由コメント参照）。
 *  バス初期化はスタブ spi_bus_initialize()（m5/shim/m5_spi_bus_stub.c、
 *  SPI2 固定・クロック有効化＋GPIO マトリクス配線）、トランザクション設定
 *  （分周・モード）は lgfx spi 名前空間、転送コアは本ファイルの
 *  ard_spi_xfer()（32bit 幅の W0 アクセス）。
 *  lgfx::spi::init() を使わない理由は AC.md 参照（ハンドル表の汚染で
 *  表示初期化と相互破壊する）。kernel.h は include しない（C++ TU 規約）。
 */
#include "SPI.h"

#include <driver/spi_common.h>		/* spi_bus_initialize / spi_bus_config_t */
#include <driver/gpio.h>			/* gpio_reset_pin / gpio_set_* */
#include <soc/spi_reg.h>			/* SPI_W0/MS_DLEN/CMD レジスタ（転送コア用） */

/*  lgfx の転送系のうち**トランザクション設定だけ**を再利用する
 *  （m5/M5GFX/src/lgfx/v1/platforms/esp32/common.cpp。FreqToClockDiv の
 *  分周計算と USER/CLOCK レジスタの全書きが価値）。ヘッダ（common.hpp）は
 *  LGFX 全体の型群を引き込むので、使う 2 本だけ前方宣言する。
 *  vendored で版が固定されているため署名は動かない。
 *
 *  **writeBytes/readBytes は使わない**（2026-08-13 実機切り分けで排除）:
 *  それらは memcpy で SPI W0 バッファへ書くが、src が非アライン（単発
 *  transfer の &b 等）だと memcpy がバイトストアに落ち、W0 はバイト書きを
 *  受け付けず 0 が送信されていた（同一ブートで「lgfx 経由=0x00／32bit
 *  レジスタ直書き=echo 成立」を対で実測。
 *  非公開作業記録/20260813-arduino-t4/logs/t4-diag-run2.txt）。
 *  転送コアは下の ard_spi_xfer()（整列テンポラリ＋32bit アクセス）で持つ。  */
namespace lgfx {
inline namespace v1 {
namespace spi {
	void beginTransaction(int spi_host, uint32_t freq, int spi_mode);
	void endTransaction(int spi_host);
}
}
}

extern "C" void m5_log_now(const char *msg);

/*
 *  ---- ホストとレジスタのチップ差（2026-08-13・LX6 実測作業で追加） ----
 *
 *  【ホスト】バス初期化を受ける m5 スタブが**チップごとに別ファイル**で、
 *  それぞれ 1 ホストに固定されている（host_id 引数は両方とも無視する）:
 *    S3  : m5/shim/m5_spi_bus_stub.c      … SPI2(FSPI)  固定
 *    LX6 : m5/shim/m5_spi_bus_stub_esp32.c … SPI3(VSPI) 固定
 *  ⇒ ファサード側の既定ホストもそれに合わせる。合わせないと
 *  「配線されるのは VSPI・レジスタを叩くのは HSPI」で無音のまま動かない。
 *  どちらも arduino-esp32 の当該チップの既定 `SPI` と一致する
 *  （S3: FSPI=SPI2 / LX6: VSPI=SPI3）。
 *
 *  【レジスタ】転送コアが触る 3 本にチップ差がある。判別式は lgfx
 *  （m5/M5GFX/src/lgfx/v1/platforms/esp32/common.cpp:606-612）と同じ
 *  `SPI_MOSI_DLEN_REG` の有無を使う（S3 系は MS_DLEN 1 本に統合され
 *  MOSI/MISO 別レジスタが無い）。一次情報は esp-idf submodule の
 *  components/soc/<chip>/register/soc/spi_reg.h:
 *
 *    項目          | LX6(esp32)                  | S3(esp32s3)
 *    --------------+-----------------------------+---------------------
 *    W0            | base+0x80                   | base+0x98
 *    転送長        | MOSI_DLEN base+0x28 と       | MS_DLEN base+0x1C
 *                  | MISO_DLEN base+0x2C の 2 本 | の 1 本
 *    起動ビット    | SPI_USR=BIT(18)             | SPI_USR=BIT(24)
 *    設定反映ビット| **無し**                     | SPI_UPDATE=BIT(23)
 *
 *  W0/CMD/USR はマクロ名が同じなのでヘッダが吸収する。分岐が要るのは
 *  「転送長レジスタが 1 本か 2 本か」と「SPI_UPDATE を併せて書くか」の 2 点。
 *  LX6 で MISO_DLEN も書くのは、全二重（SPI_DOUTDIN）では受信長が
 *  MISO_DLEN で決まるため（ESP-IDF の hal/esp32/include/hal/spi_ll.h の
 *  spi_ll_set_mosi_bitlen/spi_ll_set_miso_bitlen も全二重で両方書く）。
 *  lgfx の writeBytes/readBytes は MOSI_DLEN しか書かないが、それらは
 *  そもそも本ファイルでは使っていない（下の排除理由参照）。
 */
/*  チップの判別に `TOPPERS_ESP32_LX6` は使えない——それは
 *  fmp3/arch/xtensa_gcc/esp32/chip_stddef.h（カーネルヘッダ）の中にあり、
 *  本 TU は C++ 規約で kernel.h を include しないため見えない（実測）。
 *  ここでは lgfx が同じ目的で使っているのと同じ `CONFIG_IDF_TARGET_ESP32`
 *  （esp/config/<chip>/sdkconfig.h。soc/spi_reg.h 経由で本 TU に入る）を使う。 */
#if defined(CONFIG_IDF_TARGET_ESP32)
#define ARD_SPI_HOST		SPI3_HOST	/* LX6 スタブが VSPI(SPI3) 固定 */
#define ARD_SPI_PORT		3U			/* REG_SPI_BASE の添字（= host+1） */
#else
#define ARD_SPI_HOST		SPI2_HOST	/* S3 スタブが SPI2 固定（AC.md §1） */
#define ARD_SPI_PORT		2U			/* REG_SPI_BASE の添字（= host+1） */
#endif
#define ARD_SPI_CHUNK		64U			/* W0..W15 バッファ上限 */

/*  転送長の設定と起動（上表の 2 点だけをここで吸収する）  */
#if defined(SPI_MOSI_DLEN_REG)			/* LX6 世代: MOSI/MISO 別レジスタ・UPDATE 無し */
#define ARD_SPI_SET_DLEN(nbits)											\
	do {																\
		WRITE_PERI_REG(SPI_MOSI_DLEN_REG(ARD_SPI_PORT), (nbits) - 1U);	\
		WRITE_PERI_REG(SPI_MISO_DLEN_REG(ARD_SPI_PORT), (nbits) - 1U);	\
	} while (0)
#define ARD_SPI_EXECUTE		SPI_USR
#else									/* S3 世代: MS_DLEN 1 本・USR と UPDATE を同時書き */
#define ARD_SPI_SET_DLEN(nbits)											\
	WRITE_PERI_REG(SPI_MS_DLEN_REG(ARD_SPI_PORT), (nbits) - 1U)
#define ARD_SPI_EXECUTE		(SPI_USR | SPI_UPDATE)
#endif

/*
 *  転送コア（全二重・in-place・len<=64）。
 *  W0..W15 へは**必ず 32bit 幅**でアクセスする（上の排除理由参照）。
 *  CMD への USR|UPDATE 同時書き（S3 のみ。LX6 に UPDATE ビットは無い）は、
 *  切り分け計装で 2 段階イディオム
 *  （UPDATE→完了待ち→USR）と結果・poll 回数とも差が無いことを 4+4 回の
 *  対で実測済み（t4-diag-run2.txt）——単純な方を採る。
 */
static void
ard_spi_xfer(uint8_t *p, size_t len)
{
	uint32_t	tmp[ARD_SPI_CHUNK / 4U];
	size_t		i;
	size_t		nwords = (len + 3U) / 4U;

	for (i = 0U; i < nwords; i++) {
		size_t		base = i * 4U;
		uint32_t	w = 0U;
		size_t		k;

		for (k = 0U; k < 4U && (base + k) < len; k++) {
			w |= ((uint32_t) p[base + k]) << (8U * k);
		}
		tmp[i] = w;
	}
	for (i = 0U; i < nwords; i++) {
		WRITE_PERI_REG(SPI_W0_REG(ARD_SPI_PORT) + i * 4U, tmp[i]);
	}
	ARD_SPI_SET_DLEN((uint32_t) len << 3);
	WRITE_PERI_REG(SPI_CMD_REG(ARD_SPI_PORT), ARD_SPI_EXECUTE);
	while ((READ_PERI_REG(SPI_CMD_REG(ARD_SPI_PORT)) & SPI_USR) != 0U) {
	}
	for (i = 0U; i < nwords; i++) {
		tmp[i] = READ_PERI_REG(SPI_W0_REG(ARD_SPI_PORT) + i * 4U);
	}
	for (i = 0U; i < len; i++) {
		p[i] = (uint8_t) (tmp[i / 4U] >> (8U * (i % 4U)));
	}
}

SPIClass::SPIClass(void)
	: _sck(-1), _miso(-1), _mosi(-1), _ss(-1), _began(false)
{
}

bool
SPIClass::begin(int sck, int miso, int mosi, int ss)
{
	spi_bus_config_t	buscfg;

	/*  memset を使わず全指定（C++ TU で <cstring> を増やさない）  */
	buscfg = {};
	buscfg.mosi_io_num = mosi;
	buscfg.miso_io_num = miso;
	buscfg.sclk_io_num = sck;
	buscfg.quadwp_io_num = -1;
	buscfg.quadhd_io_num = -1;
	buscfg.max_transfer_sz = (int) ARD_SPI_CHUNK;
	buscfg.flags = SPICOMMON_BUSFLAG_MASTER;

	if (spi_bus_initialize(ARD_SPI_HOST, &buscfg, SPI_DMA_DISABLED) != ESP_OK) {
		m5_log_now("[ARD] SPI.begin: spi_bus_initialize FAIL");
		return false;
	}
	_sck = sck;
	_miso = miso;
	_mosi = mosi;
	_ss = ss;
	if (ss >= 0) {
		(void) gpio_set_direction((gpio_num_t) ss, GPIO_MODE_OUTPUT);
		(void) gpio_set_level((gpio_num_t) ss, 1U);
	}
	/*  トランザクション外の transfer も動くよう、既定設定を一度当てておく
	 *  （USER/CLOCK レジスタの全書き。arduino-esp32 も begin 時に既定を当てる）  */
	lgfx::spi::beginTransaction((int) ARD_SPI_HOST, 1000000U, SPI_MODE0);
	lgfx::spi::endTransaction((int) ARD_SPI_HOST);
	_began = true;
	return true;
}

void
SPIClass::end(void)
{
	if (!_began) {
		return;
	}
	/*  配線解除（入力ルーティングも含めて既定へ）。スタブに spi_bus_free の
	 *  実体的な解放は無いので、ピン側から離す。  */
	if (_sck >= 0)  { (void) gpio_reset_pin((gpio_num_t) _sck); }
	if (_miso >= 0) { (void) gpio_reset_pin((gpio_num_t) _miso); }
	if (_mosi >= 0 && _mosi != _miso) { (void) gpio_reset_pin((gpio_num_t) _mosi); }
	if (_ss >= 0)   { (void) gpio_reset_pin((gpio_num_t) _ss); }
	_sck = _miso = _mosi = _ss = -1;
	_began = false;
}

void
SPIClass::beginTransaction(SPISettings s)
{
	/*  LSBFIRST は非対応（AC.md「出さないもの」）。黙って挙動を変えない——
	 *  一度だけ言ってから MSB で続行する。  */
	if (s.bitOrder != MSBFIRST) {
		m5_log_now("[ARD] SPI: LSBFIRST 非対応（MSBFIRST で続行）");
	}
	lgfx::spi::beginTransaction((int) ARD_SPI_HOST, s.clock, (int) s.dataMode);
}

void
SPIClass::endTransaction(void)
{
	lgfx::spi::endTransaction((int) ARD_SPI_HOST);
}

uint8_t
SPIClass::transfer(uint8_t b)
{
	ard_spi_xfer(&b, 1U);
	return b;
}

uint16_t
SPIClass::transfer16(uint16_t w)
{
	uint8_t	buf[2];

	buf[0] = (uint8_t) (w >> 8);	/* MSB バイトから */
	buf[1] = (uint8_t) w;
	ard_spi_xfer(buf, 2U);
	return (uint16_t) (((uint16_t) buf[0] << 8) | buf[1]);
}

void
SPIClass::transfer(void *buf, size_t n)
{
	uint8_t	*p = (uint8_t *) buf;

	while (n > 0U) {
		size_t	chunk = (n > (size_t) ARD_SPI_CHUNK) ? (size_t) ARD_SPI_CHUNK : n;

		ard_spi_xfer(p, chunk);
		p += chunk;
		n -= chunk;
	}
}

SPIClass SPI;
