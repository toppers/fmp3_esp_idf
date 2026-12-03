/*
 *  Arduino T4 ファサード — Wire（I2C マスタ）
 *
 *  方針（非公開作業記録/20260805-arduino-p4-scope/DECISION.md §1）:
 *    「API の顔は Arduino 純正、実装の胴体は既存資産」。
 *    胴体は m5::I2C_Class（本ポートで内蔵バス 9 デバイス実証済み・ポーリング）。
 *    意味論の宣言と射程は 非公開作業記録/20260813-arduino-t4/AC.md が正本。
 *
 *  写像:
 *    Wire  = m5::Ex_I2C（port0・Port A。CoreS3 既定 SDA=G2/SCL=G1）
 *    Wire1 = m5::In_I2C（port1・内蔵バス。CoreS3 既定 SDA=G12/SCL=G11）
 *    （M5Unified の Arduino 環境での慣例と同じ向き）
 *
 *  制約:
 *    - タスク文脈からのみ（排他なし・ポーリング）。スレーブモードは出さない。
 *    - begin() の既定ピンは CoreS3 の値。他ボードではピンを明示すること。
 */
#ifndef ARDUINO_T4_WIRE_H
#define ARDUINO_T4_WIRE_H

#include <stdint.h>
#include <stddef.h>

#ifndef __cplusplus
#error "Wire.h は C++ 専用（TwoWire クラスを提供する）"
#endif

namespace m5 { class I2C_Class; }

#define ARD_WIRE_BUFFER_LENGTH	128		/* arduino-esp32 と同値 */

class TwoWire {
public:
	explicit TwoWire(uint8_t port);

	/*  sda/scl 省略時はポート別の CoreS3 既定（上のヘッダコメント参照）  */
	bool begin(int sda = -1, int scl = -1);
	void end(void);
	void setClock(uint32_t freq);

	void beginTransmission(uint8_t addr);
	/*  0=成功 / 1=データ長超過 / 2=アドレス NACK / 3=データ NACK / 4=その他  */
	uint8_t endTransmission(bool sendStop = true);
	size_t write(uint8_t b);
	size_t write(const uint8_t *buf, size_t n);

	/*  戻り値=実際に読めたバイト数（アドレス NACK なら 0）  */
	uint8_t requestFrom(uint8_t addr, uint8_t len, bool sendStop = true);
	int available(void);
	int read(void);
	int peek(void);
	void flush(void);

private:
	m5::I2C_Class	&_i2c;
	uint8_t			_port;
	uint32_t		_freq;
	bool			_pendingNoStop;		/* endTransmission(false) の後か */
	uint8_t			_txAddr;
	uint8_t			_txLen;
	bool			_txOverflow;
	uint8_t			_txBuf[ARD_WIRE_BUFFER_LENGTH];
	uint8_t			_rxLen;
	uint8_t			_rxPos;
	uint8_t			_rxBuf[ARD_WIRE_BUFFER_LENGTH];
};

extern TwoWire Wire;	/* port0 = Port A（外部 Grove） */
extern TwoWire Wire1;	/* port1 = 内蔵バス */

#endif /* ARDUINO_T4_WIRE_H */
