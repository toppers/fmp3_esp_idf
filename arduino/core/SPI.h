/*
 *  Arduino T4 ファサード — SPI（マスタ）
 *
 *  胴体（正本 非公開作業記録/20260813-arduino-t4/AC.md §1、LX6 差分は
 *  非公開作業記録/20260813-arduino-lx6/AC.md §2）:
 *    - バス初期化 = m5 スタブ spi_bus_initialize() の直呼び。
 *      **ホストはチップで決まる**（S3=SPI2/FSPI・LX6=SPI3/VSPI。スタブが
 *      チップごとに別ファイルで、それぞれそのホストに固定されている）。
 *      lgfx::spi::init() は使わない——デバイスハンドル表を汚して表示初期化と
 *      相互破壊するため。
 *    - 転送系 = lgfx spi 名前空間（beginTransaction/endTransaction/readBytes）。
 *      readBytes は全二重転送（送りながら同じバッファへ受ける）＝
 *      Arduino transfer() の意味論そのもの。
 *
 *  制約（AC.md「出さないもの」）:
 *    - ホストは 1 本のみ（S3=SPI2/FSPI・LX6=SPI3/VSPI。いずれも
 *      arduino-esp32 の当該チップの既定 `SPI` と一致する）。
 *    - 1 回の transfer は 64 バイトまでを内部分割（lgfx の W0 バッファ上限）。
 *    - MSBFIRST のみ（LSBFIRST 指定は無視して MSB で動く）。DMA なし。
 *    - タスク文脈からのみ。
 *    - 表示とバスを共有する（begin がピン配線を引き直す）。表示利用中の
 *      再配線は表示を壊す——表示側の再初期化で回復する。
 */
#ifndef ARDUINO_T4_SPI_H
#define ARDUINO_T4_SPI_H

#include <stdint.h>
#include <stddef.h>

#ifndef __cplusplus
#error "SPI.h は C++ 専用（SPIClass を提供する）"
#endif

#ifndef LSBFIRST
#define LSBFIRST	0
#endif
#ifndef MSBFIRST
#define MSBFIRST	1
#endif

#define SPI_MODE0	0
#define SPI_MODE1	1
#define SPI_MODE2	2
#define SPI_MODE3	3

class SPISettings {
public:
	SPISettings(void) : clock(1000000U), bitOrder(MSBFIRST), dataMode(SPI_MODE0) {}
	SPISettings(uint32_t clk, uint8_t order, uint8_t mode)
		: clock(clk), bitOrder(order), dataMode(mode) {}
	uint32_t	clock;
	uint8_t		bitOrder;
	uint8_t		dataMode;
};

class SPIClass {
public:
	SPIClass(void);

	/*  ss>=0 は GPIO 出力 HIGH に置くだけ（自動 CS 制御はしない＝arduino-esp32 と同じ）  */
	bool begin(int sck, int miso, int mosi, int ss = -1);
	void end(void);

	void beginTransaction(SPISettings s);
	void endTransaction(void);

	uint8_t transfer(uint8_t b);
	uint16_t transfer16(uint16_t w);		/* MSB バイトから送る */
	void transfer(void *buf, size_t n);		/* 全二重・in-place */

private:
	int		_sck, _miso, _mosi, _ss;
	bool	_began;
};

extern SPIClass SPI;

#endif /* ARDUINO_T4_SPI_H */
