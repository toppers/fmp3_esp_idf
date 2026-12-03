/*
 *  Arduino T4 — TwoWire の胴体（m5::I2C_Class への写像）
 *
 *  正本: 非公開作業記録/20260813-arduino-t4/AC.md §2（意味論の宣言）。
 *  I2C_Class の start/restart/write/read/stop が TwoWire のトランザクション
 *  意味論と 1:1 に対応する（調査は AC.md §1）。kernel.h は include しない
 *  （m5 の C++ TU 規約）。
 */
#include "Wire.h"

#include <utility/I2C_Class.hpp>	/* m5::I2C_Class / In_I2C / Ex_I2C */

/*  CoreS3 の既定ピン（他ボードは begin(sda, scl) で明示すること）  */
#define ARD_WIRE0_SDA	2		/* Port A */
#define ARD_WIRE0_SCL	1
#define ARD_WIRE1_SDA	12		/* 内蔵バス */
#define ARD_WIRE1_SCL	11

TwoWire::TwoWire(uint8_t port)
	: _i2c((port == 0U) ? m5::Ex_I2C : m5::In_I2C),
	  _port(port),
	  _freq(100000U),
	  _pendingNoStop(false),
	  _txAddr(0U), _txLen(0U), _txOverflow(false),
	  _rxLen(0U), _rxPos(0U)
{
}

bool
TwoWire::begin(int sda, int scl)
{
	if (sda < 0) {
		sda = (_port == 0U) ? ARD_WIRE0_SDA : ARD_WIRE1_SDA;
	}
	if (scl < 0) {
		scl = (_port == 0U) ? ARD_WIRE0_SCL : ARD_WIRE1_SCL;
	}
	/*  I2C_Class::begin() はペリフェラルクロック有効化まで行う
	 *  （Ex_I2C の I2C_EXT0 クロック問題の解決を DLIGHT 作業で実測済み・
	 *  M5.begin() の実行有無に依存しない）。  */
	return _i2c.begin((i2c_port_t) _port, sda, scl);
}

void
TwoWire::end(void)
{
	if (_pendingNoStop) {
		(void) _i2c.stop();
		_pendingNoStop = false;
	}
}

void
TwoWire::setClock(uint32_t freq)
{
	_freq = freq;
}

void
TwoWire::beginTransmission(uint8_t addr)
{
	_txAddr = addr;
	_txLen = 0U;
	_txOverflow = false;
}

size_t
TwoWire::write(uint8_t b)
{
	if (_txLen >= (uint8_t) ARD_WIRE_BUFFER_LENGTH) {
		_txOverflow = true;
		return 0U;
	}
	_txBuf[_txLen++] = b;
	return 1U;
}

size_t
TwoWire::write(const uint8_t *buf, size_t n)
{
	size_t	i;

	for (i = 0U; i < n; i++) {
		if (write(buf[i]) == 0U) {
			break;
		}
	}
	return i;
}

uint8_t
TwoWire::endTransmission(bool sendStop)
{
	bool	ok;

	if (_txOverflow) {
		return 1U;
	}
	/*
	 *  エラーの遅延検出（2026-08-13 実測 run1 の W-3/W-4 FAIL の修正）:
	 *  胴体（lgfx i2c）は ACK 待ちを次操作まで持ち越す（wait_ack_stage）ため、
	 *  存在しないアドレスでも start() は true を返し、NACK は後続の
	 *  write()/stop() で表面化する。M5 自身の存在判定 scanID() も
	 *  「start && stop」で書かれている——stop 失敗＝アドレス NACK が作法。
	 *  帰結: 2（アドレス NACK）と 3（データ NACK）の完全な区別は保証しない
	 *  （write 失敗は 3 に寄せるが、遅延検出のためアドレス NACK が 3 で
	 *  出ることがある）。走査（データなし）では正しく 2 が返る。
	 */
	ok = _pendingNoStop ? _i2c.restart(_txAddr, false, _freq)
						: _i2c.start(_txAddr, false, _freq);
	_pendingNoStop = false;
	if (!ok) {
		(void) _i2c.stop();
		return 2U;			/* アドレス NACK（即時に判った場合） */
	}
	if (_txLen > 0U && !_i2c.write(_txBuf, _txLen)) {
		(void) _i2c.stop();
		return 3U;			/* データ NACK（アドレス NACK の遅延表面化を含む） */
	}
	if (sendStop) {
		return _i2c.stop() ? 0U : 2U;	/* stop で表面化した NACK＝アドレス NACK */
	}
	_pendingNoStop = true;	/* 次の start は repeated-start にする */
	return 0U;
}

uint8_t
TwoWire::requestFrom(uint8_t addr, uint8_t len, bool sendStop)
{
	bool	ok;

	if (len > (uint8_t) ARD_WIRE_BUFFER_LENGTH) {
		len = (uint8_t) ARD_WIRE_BUFFER_LENGTH;
	}
	_rxLen = 0U;
	_rxPos = 0U;
	ok = _pendingNoStop ? _i2c.restart(addr, true, _freq)
						: _i2c.start(addr, true, _freq);
	_pendingNoStop = false;
	if (!ok) {
		(void) _i2c.stop();
		return 0U;
	}
	ok = (len == 0U) || _i2c.read(_rxBuf, len, true);	/* 末尾 NACK */
	if (sendStop) {
		(void) _i2c.stop();
	}
	else {
		_pendingNoStop = true;
	}
	if (!ok) {
		return 0U;
	}
	_rxLen = len;
	return len;
}

int
TwoWire::available(void)
{
	return (int) (_rxLen - _rxPos);
}

int
TwoWire::read(void)
{
	if (_rxPos >= _rxLen) {
		return -1;
	}
	return (int) _rxBuf[_rxPos++];
}

int
TwoWire::peek(void)
{
	if (_rxPos >= _rxLen) {
		return -1;
	}
	return (int) _rxBuf[_rxPos];
}

void
TwoWire::flush(void)
{
	_rxLen = 0U;
	_rxPos = 0U;
	_txLen = 0U;
	_txOverflow = false;
}

TwoWire Wire(0U);
TwoWire Wire1(1U);
