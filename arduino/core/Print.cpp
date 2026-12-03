/*
 *  Arduino T1 — Print の実装（数値の自前基数変換。printf 非依存）
 *
 *  Arduino 純正 Print.cpp と同じ設計: 32 桁のローカルバッファへ
 *  下位桁から詰め、末尾から write する。改行は "\r\n"（Arduino 純正と同じ）。
 */
#include "Print.h"

size_t
Print::write(const uint8_t *buffer, size_t size)
{
	size_t	n = 0;

	if (buffer == NULL) {
		return 0;
	}
	while (size--) {
		if (write(*buffer++) != 1) {
			break;
		}
		n++;
	}
	return n;
}

size_t
Print::printNumber(unsigned long n, uint8_t base)
{
	/*  BIN の 32 桁 + 終端が最大  */
	char	buf[8 * sizeof(long) + 1];
	char	*str = &buf[sizeof(buf) - 1];

	*str = '\0';
	if (base < 2) {
		base = 10;
	}
	do {
		char c = (char)(n % base);

		n /= base;
		*--str = (c < 10) ? (char)(c + '0') : (char)(c + 'A' - 10);
	} while (n != 0);

	return write(str);
}

size_t
Print::print(long n, int base)
{
	if (base == DEC && n < 0) {
		size_t t = write((uint8_t) '-');

		return printNumber((unsigned long) (-n), DEC) + t;
	}
	return printNumber((unsigned long) n, (uint8_t) base);
}

size_t
Print::print(unsigned long n, int base)
{
	return printNumber(n, (uint8_t) base);
}

size_t
Print::print(double number, int digits)
{
	size_t	n = 0;

	/*  Arduino 純正 printFloat と同じ簡易実装（NaN/Inf/オーバーフローの扱いも同じ）  */
	if (number != number) {			/* NaN */
		return write("nan");
	}
	if (number > 4294967040.0 || number < -4294967040.0) {
		return write("ovf");
	}
	if (number < 0.0) {
		n += write((uint8_t) '-');
		number = -number;
	}

	double rounding = 0.5;
	for (int i = 0; i < digits; i++) {
		rounding /= 10.0;
	}
	number += rounding;

	unsigned long int_part = (unsigned long) number;
	double remainder = number - (double) int_part;

	n += printNumber(int_part, 10);
	if (digits > 0) {
		n += write((uint8_t) '.');
	}
	while (digits-- > 0) {
		remainder *= 10.0;
		unsigned int d = (unsigned int) remainder;

		n += printNumber(d, 10);
		remainder -= (double) d;
	}
	return n;
}

size_t
Print::println(void)
{
	return write("\r\n");
}
