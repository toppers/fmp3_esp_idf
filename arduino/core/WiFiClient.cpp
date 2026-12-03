/*
 *  Arduino T5 — WiFiClient の顔（C 胴体 ard_net_* への薄い写像）
 *
 *  正本: 非公開作業記録/20260813-arduino-t5/AC.md §2。esp/lwip のヘッダは
 *  include しない（2 層構成の境界）。kernel.h も include しない（C++ TU 規約）。
 */
#include "WiFiClient.h"

#include <string.h>

extern "C" {
	int ard_net_connect(uint32_t ip_nbo, uint16_t port);
	int ard_net_write(int fd, const void *buf, unsigned int len);
	int ard_net_avail(int fd);
	int ard_net_read(int fd, void *buf, unsigned int len);
	int ard_net_wait_avail(int fd, int want, int timeout_ms);
	void ard_net_close(int fd);
}

/*
 *  ドット区切り IPv4 のパーサ（自前——lwip の inet_addr は境界の向こう側）。
 *  厳格: 4 オクテット・各 0..255・数字以外は拒否。成功で true。
 */
static bool
ard_parse_dotted(const char *s, uint32_t *out_nbo)
{
	uint32_t	octet[4];
	int			i;

	if (s == NULL) {
		return false;
	}
	for (i = 0; i < 4; i++) {
		uint32_t	v = 0U;
		int			ndig = 0;

		while (*s >= '0' && *s <= '9') {
			v = v * 10U + (uint32_t) (*s - '0');
			if (v > 255U) {
				return false;
			}
			ndig++;
			s++;
		}
		if (ndig == 0) {
			return false;
		}
		octet[i] = v;
		if (i < 3) {
			if (*s != '.') {
				return false;
			}
			s++;
		}
	}
	if (*s != '\0') {
		return false;
	}
	/*  ネットワークバイトオーダ（先頭オクテットが最下位バイト＝メモリ先頭）  */
	*out_nbo = octet[0] | (octet[1] << 8) | (octet[2] << 16) | (octet[3] << 24);
	return true;
}

int
WiFiClient::connect(IPAddress ip, uint16_t port)
{
	stop();						/* 前の接続が残っていれば閉じる */
	_fd = ard_net_connect(ip.raw(), port);
	_eof = false;
	return (_fd >= 0) ? 1 : 0;
}

int
WiFiClient::connect(const char *dotted, uint16_t port)
{
	uint32_t	nbo;

	if (!ard_parse_dotted(dotted, &nbo)) {
		return 0;				/* 名前解決は無い（LWIP_DNS=0） */
	}
	return connect(IPAddress(nbo), port);
}

uint8_t
WiFiClient::connected(void)
{
	return (uint8_t) ((_fd >= 0 && !_eof) ? 1 : 0);
}

size_t
WiFiClient::write(const uint8_t *buf, size_t len)
{
	int		n;

	if (_fd < 0 || buf == NULL || len == 0U) {
		return 0U;
	}
	n = ard_net_write(_fd, buf, (unsigned int) len);
	return (n > 0) ? (size_t) n : 0U;
}

size_t
WiFiClient::print(const char *s)
{
	if (s == NULL) {
		return 0U;
	}
	return write((const uint8_t *) s, strlen(s));
}

int
WiFiClient::available(void)
{
	return (_fd >= 0) ? ard_net_avail(_fd) : 0;
}

int
WiFiClient::read(void)
{
	uint8_t	c;
	int		n = read(&c, 1U);

	return (n == 1) ? (int) c : -1;
}

int
WiFiClient::read(uint8_t *buf, size_t len)
{
	int		n;

	if (_fd < 0 || buf == NULL || len == 0U) {
		return -1;
	}
	n = ard_net_read(_fd, buf, (unsigned int) len);
	if (n < 0) {
		_eof = true;			/* 対向が閉じた・エラー -> connected() が 0 になる */
	}
	return n;
}

int
WiFiClient::waitAvailable(int want, int timeout_ms)
{
	if (_fd < 0) {
		return 0;
	}
	return ard_net_wait_avail(_fd, want, timeout_ms);
}

void
WiFiClient::stop(void)
{
	if (_fd >= 0) {
		ard_net_close(_fd);
		_fd = -1;
	}
	_eof = false;
}
