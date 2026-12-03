/*
 *  Arduino T1 — Print（出力の抽象。Arduino 純正の API 面のサブセット）
 *
 *  数値の文字列化は Arduino 純正と同じく**自前の基数変換**で行い、
 *  printf 系に依存しない（本ポートは newlib stdio を避ける方針
 *  ＝docs/status.md の LM-W-3。printf は過去にクラッシュ実績がある）。
 *
 *  T1 の範囲: write / print / println（文字列・整数・浮動小数）。
 *  Stream（read 系）は T1 では出さない（AC.md「出さないもの」参照）。
 */
#ifndef ARDUINO_T1_PRINT_H
#define ARDUINO_T1_PRINT_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define DEC 10
#define HEX 16
#define OCT 8
#define BIN 2

class Print {
public:
	virtual ~Print() {}

	/*  派生が実装する 1 バイト出力。戻り値は書けたバイト数（0 or 1）。  */
	virtual size_t write(uint8_t c) = 0;

	virtual size_t write(const uint8_t *buffer, size_t size);
	size_t write(const char *str)
	{
		if (str == NULL) {
			return 0;
		}
		return write((const uint8_t *) str, strlen(str));
	}

	size_t print(const char *s) { return write(s); }
	size_t print(char c) { return write((uint8_t) c); }
	size_t print(int n, int base = DEC) { return print((long) n, base); }
	size_t print(unsigned int n, int base = DEC) { return print((unsigned long) n, base); }
	size_t print(long n, int base = DEC);
	size_t print(unsigned long n, int base = DEC);
	size_t print(double n, int digits = 2);

	size_t println(void);
	size_t println(const char *s) { return print(s) + println(); }
	size_t println(char c) { return print(c) + println(); }
	size_t println(int n, int base = DEC) { return print(n, base) + println(); }
	size_t println(unsigned int n, int base = DEC) { return print(n, base) + println(); }
	size_t println(long n, int base = DEC) { return print(n, base) + println(); }
	size_t println(unsigned long n, int base = DEC) { return print(n, base) + println(); }
	size_t println(double n, int digits = 2) { return print(n, digits) + println(); }

private:
	size_t printNumber(unsigned long n, uint8_t base);
};

#endif /* ARDUINO_T1_PRINT_H */
