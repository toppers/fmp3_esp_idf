/*
 *  Arduino T5 — WiFiClient の C 胴体（lwIP ソケットの薄いラッパ）
 *
 *  正本: 非公開作業記録/20260813-arduino-t5/AC.md。
 *  _seam_wifi_srcs 側（lwip の include が届く側）。C++ の顔（WiFiClient.cpp）へは
 *  extern "C" の ard_net_* だけを見せる。作法は esp/app/wifi_sta.c の
 *  tcp_client_test()（実機実証済み）と同じ lwip_* API。
 */
#include <kernel.h>
#include <stdint.h>
#include <string.h>

#include "lwip/sockets.h"
#include "lwip/errno.h"		/* errno（wifi_sta.c:23 と同じ作法） */

/*
 *  接続（ブロッキング）。ip_nbo はネットワークバイトオーダの IPv4。
 *  戻り値: 成功=fd(>=0) / 失敗=-1。
 *  閉ポートは RST で即失敗する。未到達 IP は SYN 再送で長く待ちうる
 *  （AC.md §3 の N-4 が閉ポートを使う理由）。
 */
int
ard_net_connect(uint32_t ip_nbo, uint16_t port)
{
	int					s;
	struct sockaddr_in	sa;

	s = lwip_socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) {
		return -1;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_len = sizeof(sa);
	sa.sin_port = lwip_htons(port);
	sa.sin_addr.s_addr = ip_nbo;
	if (lwip_connect(s, (struct sockaddr *) &sa, sizeof(sa)) != 0) {
		(void) lwip_close(s);
		return -1;
	}
	return s;
}

int
ard_net_write(int fd, const void *buf, unsigned int len)
{
	if (fd < 0) {
		return -1;
	}
	return (int) lwip_send(fd, buf, (size_t) len, 0);
}

/*
 *  受信可能バイト数。
 *
 *  **FIONREAD は使えない**（使おうとして run1 で踏んだ。AC.md §5）:
 *  lwIP の `lwip_ioctl` は `case FIONREAD:` 自体が
 *  `#if LWIP_SO_RCVBUF || LWIP_FIONREAD_LINUXMODE` の中に在り
 *  （esp-idf/components/lwip/lwip/src/api/sockets.c:3838）、本ポートの
 *  `esp/wifi/net/port/include/lwipopts.h` はどちらも定義していない（既定 0）。
 *  ⇒ ioctl は ENOSYS で失敗し、常に「0 バイトある」に見えていた
 *  （run1: available=0 なのに直後の read が 16 バイト読めた）。
 *  lwipopts.h は golden 構成にリンクされるので触らない。
 *  代わりに **MSG_PEEK|MSG_DONTWAIT の覗き見**で数える。
 *  制限: 一度に数えられるのは ARD_NET_PEEK_MAX バイトまで
 *  （Arduino の available() は「今すぐ読める量」であり、上限つきでよい）。
 */
#define ARD_NET_PEEK_MAX	128

int
ard_net_avail(int fd)
{
	char	peek[ARD_NET_PEEK_MAX];
	int		n;

	if (fd < 0) {
		return 0;
	}
	n = lwip_recv(fd, peek, sizeof(peek), MSG_PEEK | MSG_DONTWAIT);
	return (n > 0) ? n : 0;		/* 0=今は無い・EOF・エラーも 0 に畳む */
}

/*  ノンブロッキング受信。戻り値: 受信数 / 0=今は無い / -1=切断・エラー。  */
int
ard_net_read(int fd, void *buf, unsigned int len)
{
	int	n;

	if (fd < 0) {
		return -1;
	}
	n = (int) lwip_recv(fd, buf, (size_t) len, MSG_DONTWAIT);
	if (n > 0) {
		return n;
	}
	if (n == 0) {
		return -1;				/* 対向が閉じた（EOF） */
	}
	return (errno == EWOULDBLOCK || errno == EAGAIN) ? 0 : -1;
}

/*
 *  len バイト溜まる（か対向が閉じる・タイムアウトする）まで待つ。
 *  probe を delay 非依存にするための待ち口。戻り値: その時点の avail。
 */
int
ard_net_wait_avail(int fd, int want, int timeout_ms)
{
	int	waited;

	for (waited = 0; waited < timeout_ms; waited += 10) {
		if (ard_net_avail(fd) >= want) {
			break;
		}
		dly_tsk(10000);			/* 10ms */
	}
	return ard_net_avail(fd);
}

void
ard_net_close(int fd)
{
	if (fd >= 0) {
		(void) lwip_close(fd);
	}
}
