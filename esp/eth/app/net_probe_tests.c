/*
 *  net_probe_tests: lwIP socket/raw API による通信疎通テスト集
 *
 *  ★このディレクトリ(wifi_p4_module/net/)はチップ非依存である。将来のリポジトリ
 *   統合時に共有ディレクトリへ移す想定（net_probe_tests.h の冒頭注記参照）。
 *
 *  出典: esp32_s3 プロジェクト（~/TOPPERS/esp32_s3/wifi/app/wifi_sta.c）の
 *  tcp_client_test / udp_client_test / http_client_test を土台に、接続先を引数で
 *  受ける汎用関数へ整理（2026-07-10 流用）。ping は raw ICMP で新規実装。
 *
 *  依存: lwIP の BSD socket / raw API（lwip/sockets.h 他）と FMP3 の dly_tsk/syslog。
 *  esp-hosted / esp_wifi / チップ固有ヘッダには依存しない。
 */
#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include <stdio.h>

#include "net_probe_tests.h"

#include "lwip/sockets.h"		/* BSD ソケット（lwip_socket/connect/send/recv 等） */
#include "lwip/inet.h"			/* lwip_htons / lwip_ntohs */
#include "lwip/inet_chksum.h"	/* inet_chksum */
#include "lwip/prot/icmp.h"		/* struct icmp_echo_hdr / ICMP_ECHO / ICMP_ER */
#include "lwip/prot/ip4.h"		/* struct ip_hdr / IPH_HL_BYTES */

static const char *TAG = "net_probe";

#define PING_ID          0xAFAFU
#define PING_DATA_LEN    32
#define PING_INTERVAL_US 500000

/*
 *  ---- (c) ping: raw ICMP echo ----
 */
int
net_probe_ping(uint32_t gw_be, int count, uint32_t rcv_tmo_ms, uint64_t (*now_us)(void))
{
	int					s;
	struct sockaddr_in	sa;
	int					tmo = (int) rcv_tmo_ms;		/* NONSTANDARD=int(ms) */
	int					replies = 0;
	int					i;
	uint8_t				sndbuf[sizeof(struct icmp_echo_hdr) + PING_DATA_LEN];
	uint8_t				rcvbuf[128];
	struct icmp_echo_hdr *echo = (struct icmp_echo_hdr *) sndbuf;

	/*  socket レベルのプロトコル定数は lwip/sockets.h の IPPROTO_ICMP を使う
	 *  （lwip/prot/ip.h の内部定数 IP_PROTO_ICMP はここでは可視でない）。値は共に 1。 */
	s = lwip_socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
	if (s < 0) {
		syslog(LOG_NOTICE, "%s: ping: socket失敗 errno=%d", TAG, (int) errno);
		return 0;
	}
	(void) lwip_setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof(tmo));

	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = gw_be;		/* gw はネットワークバイトオーダ */

	for (i = 0; i < count; i++) {
		int		n;
		int		off;
		struct icmp_echo_hdr *rj;
		uint8_t	*pl;
		int		j;
		uint64_t t0 = (now_us != NULL) ? now_us() : 0U;

		/*  ICMP echo 要求を組み立てる（チェックサムは 0 埋め後に計算）。 */
		memset(sndbuf, 0, sizeof(sndbuf));
		ICMPH_TYPE_SET(echo, ICMP_ECHO);
		ICMPH_CODE_SET(echo, 0);
		echo->chksum = 0;
		echo->id     = lwip_htons(PING_ID);
		echo->seqno  = lwip_htons((u16_t) i);
		pl = sndbuf + sizeof(struct icmp_echo_hdr);
		for (j = 0; j < PING_DATA_LEN; j++) {
			pl[j] = (uint8_t) ('a' + (j % 26));
		}
		echo->chksum = inet_chksum(sndbuf, (u16_t) sizeof(sndbuf));

		if (lwip_sendto(s, sndbuf, sizeof(sndbuf), 0,
						(struct sockaddr *) &sa, sizeof(sa)) < 0) {
			syslog(LOG_NOTICE, "%s: ping: sendto失敗 seq=%d errno=%d",
				   TAG, i, (int) errno);
			dly_tsk(PING_INTERVAL_US);
			continue;
		}

		/*  raw ICMP 受信は IP ヘッダを含む。IHL 分だけ読み飛ばす。 */
		n = lwip_recv(s, rcvbuf, sizeof(rcvbuf), 0);
		if (n <= 0) {
			syslog(LOG_NOTICE, "%s: ping: seq=%d 応答なし(n=%d)", TAG, i, (int) n);
			dly_tsk(PING_INTERVAL_US);
			continue;
		}
		off = 0;
		if (n >= (int) sizeof(struct ip_hdr) && (rcvbuf[0] >> 4) == 4) {
			off = IPH_HL_BYTES((struct ip_hdr *) rcvbuf);
		}
		if (n - off < (int) sizeof(struct icmp_echo_hdr)) {
			syslog(LOG_NOTICE, "%s: ping: seq=%d 短すぎる応答(n=%d off=%d)",
				   TAG, i, (int) n, off);
			dly_tsk(PING_INTERVAL_US);
			continue;
		}
		rj = (struct icmp_echo_hdr *) (rcvbuf + off);
		if (ICMPH_TYPE(rj) == ICMP_ER && lwip_ntohs(rj->id) == PING_ID) {
			replies++;
			if (now_us != NULL) {
				uint32_t rtt_us = (uint32_t) (now_us() - t0);
				syslog(LOG_NOTICE, "%s: ping: ★reply seq=%d (bytes=%d) RTT=%u.%03u ms",
					   TAG, (int) lwip_ntohs(rj->seqno), (int) (n - off),
					   (unsigned int) (rtt_us / 1000U), (unsigned int) (rtt_us % 1000U));
			}
			else {
				syslog(LOG_NOTICE, "%s: ping: ★reply seq=%d (bytes=%d)",
					   TAG, (int) lwip_ntohs(rj->seqno), (int) (n - off));
			}
		}
		else {
			syslog(LOG_NOTICE, "%s: ping: seq=%d 予期しない応答 type=%d id=0x%x",
				   TAG, i, (int) ICMPH_TYPE(rj), (unsigned int) lwip_ntohs(rj->id));
		}
		dly_tsk(PING_INTERVAL_US);
	}

	lwip_close(s);
	return replies;
}

/*
 *  ---- (a) UDP エコー ----
 */
int
net_probe_udp_echo(uint32_t server_be, uint16_t port, uint32_t rcv_tmo_ms)
{
	int					s;
	struct sockaddr_in	sa;
	int					tmo = (int) rcv_tmo_ms;
	const char			*msg = "HELLO-FROM-ESP32P4-UDP\n";
	char				buf[128];
	int					n;

	s = lwip_socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) {
		syslog(LOG_NOTICE, "%s: udp: socket失敗 errno=%d", TAG, (int) errno);
		return 0;
	}
	/*  lwipopts LWIP_SO_SNDRCVTIMEO_NONSTANDARD=1 のため SO_RCVTIMEO は int(ミリ秒)。 */
	(void) lwip_setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof(tmo));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = lwip_htons(port);
	sa.sin_addr.s_addr = server_be;

	if (lwip_sendto(s, msg, strlen(msg), 0, (struct sockaddr *) &sa, sizeof(sa)) < 0) {
		syslog(LOG_NOTICE, "%s: udp: sendto失敗 errno=%d", TAG, (int) errno);
		lwip_close(s);
		return 0;
	}
	syslog(LOG_NOTICE, "%s: udp: port %d へ送信", TAG, (int) port);
	n = lwip_recv(s, buf, sizeof(buf) - 1, 0);
	lwip_close(s);
	if (n > 0) {
		buf[n] = '\0';
		syslog(LOG_NOTICE, "%s: udp: ★応答受信(%d): %s", TAG, (int) n, buf);
		return 1;
	}
	syslog(LOG_NOTICE, "%s: udp: 応答なし(n=%d errno=%d)", TAG, (int) n, (int) errno);
	return 0;
}

/*
 *  ---- (b) TCP エコー ----
 */
int
net_probe_tcp_echo(uint32_t server_be, uint16_t port, uint32_t rcv_tmo_ms)
{
	int					s;
	struct sockaddr_in	sa;
	int					tmo = (int) rcv_tmo_ms;
	const char			*msg = "HELLO-FROM-ESP32P4-TCP\n";
	char				buf[128];
	int					n;

	s = lwip_socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) {
		syslog(LOG_NOTICE, "%s: tcp: socket失敗 errno=%d", TAG, (int) errno);
		return 0;
	}
	(void) lwip_setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof(tmo));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = lwip_htons(port);
	sa.sin_addr.s_addr = server_be;

	if (lwip_connect(s, (struct sockaddr *) &sa, sizeof(sa)) != 0) {
		syslog(LOG_NOTICE, "%s: tcp: connect port %d 失敗 errno=%d",
			   TAG, (int) port, (int) errno);
		lwip_close(s);
		return 0;
	}
	{
		int sret = lwip_send(s, msg, strlen(msg), 0);
		syslog(LOG_NOTICE, "%s: tcp: connected port %d, send ret=%d", TAG, (int) port, sret);
	}
	/*  【診断】エコーが戻るまで数回リトライしながら recv する。各試行の n を出す。
	 *  n>0=受信成功 / n==0=対向クローズ / n<0=タイムアウト or エラー。
	 *  HTTP(同じ lwip_recv)は成功するのに TCP echo だけ失敗する原因の切り分け用。 */
	{
		int attempt;
		n = -1;
		for (attempt = 0; attempt < 4; attempt++) {
			n = lwip_recv(s, buf, sizeof(buf) - 1, 0);
			syslog(LOG_NOTICE, "%s: tcp: recv attempt=%d n=%d errno=%d",
				   TAG, attempt, (int) n, (int) errno);
			if (n != 0 && !(n < 0)) {
				break;			/* n>0: 受信成功 */
			}
			if (n == 0) {
				break;			/* 対向クローズ */
			}
			dly_tsk(300000);	/* 0.3s 待って再試行 */
		}
	}
	lwip_close(s);
	if (n > 0) {
		buf[n] = '\0';
		syslog(LOG_NOTICE, "%s: tcp: ★応答受信(%d): %s", TAG, (int) n, buf);
		return 1;
	}
	syslog(LOG_NOTICE, "%s: tcp: 応答なし(最終 n=%d)", TAG, (int) n);
	return 0;
}

/*
 *  ---- (d) HTTP GET ----
 *  HTTP/1.0 + Connection: close で、サーバが応答後に接続を閉じる（recv が 0 を
 *  返す）まで受信ループする。ステータス行・受信バイト数・本文先頭を表示。
 */
int
net_probe_http_get(uint32_t server_be, uint16_t port, const char *path, uint32_t rcv_tmo_ms)
{
	int					s;
	struct sockaddr_in	sa;
	char				req[192];
	char				buf[512];
	char				ipstr[16];
	int					n, total = 0, hdr_end = -1, i;
	int					tmo = (int) rcv_tmo_ms;

	s = lwip_socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) {
		syslog(LOG_NOTICE, "%s: http: socket失敗 errno=%d", TAG, (int) errno);
		return 0;
	}
	(void) lwip_setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof(tmo));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = lwip_htons(port);
	sa.sin_addr.s_addr = server_be;

	/*  Host ヘッダ用に接続先 IP を文字列化（DNS 無しのため IP 直指定）。
	 *  server_be はネットワークバイトオーダなので下位バイトから a.b.c.d。
	 *  lwIP の ntoa 系に依存せず手動整形（移植性優先）。 */
	{
		uint32_t v = server_be;
		int len = 0;
		len += (int) snprintf(ipstr + len, sizeof(ipstr) - len, "%u", (unsigned)(v & 0xffU));
		len += (int) snprintf(ipstr + len, sizeof(ipstr) - len, ".%u", (unsigned)((v >> 8) & 0xffU));
		len += (int) snprintf(ipstr + len, sizeof(ipstr) - len, ".%u", (unsigned)((v >> 16) & 0xffU));
		(void) snprintf(ipstr + len, sizeof(ipstr) - len, ".%u", (unsigned)((v >> 24) & 0xffU));
	}

	if (lwip_connect(s, (struct sockaddr *) &sa, sizeof(sa)) != 0) {
		syslog(LOG_NOTICE, "%s: http: connect %s:%d 失敗 errno=%d",
			   TAG, ipstr, (int) port, (int) errno);
		lwip_close(s);
		return 0;
	}
	/*
	 *  リクエスト行の組立て。
	 *  【2026-07-16 修正（レビュー指摘）】旧実装は req[192] へ無検査の
	 *  strcpy/strcat を並べており、固定部（"GET " + " HTTP/1.0\r\nHost: " +
	 *  ipstr 最大15 + 末尾ヘッダ群）で約88バイト消費するため、path が約103
	 *  バイトを超えるとスタックバッファオーバーランになった。現状の呼出し元は
	 *  NET_HTTP_PATH の既定値 "/" 固定で到達不能だったが、本ファイルは
	 *  「チップ非依存で将来共有ディレクトリへ移す想定」の共通コード（冒頭
	 *  コメント参照）であり、path を外部注入可能にする改修が入れば即座に
	 *  露出する構造的バグのため、snprintf で上限を効かせる形に直した。
	 *  同関数内の ipstr 組立ては元から snprintf を使っており不整合でもあった。
	 */
	{
		int	reqlen = snprintf(req, sizeof(req),
				"GET %s HTTP/1.0\r\nHost: %s\r\n"
				"Connection: close\r\nUser-Agent: ESP32P4-FMP3\r\n\r\n",
				(path != NULL) ? path : "/", ipstr);

		if (reqlen < 0 || (size_t) reqlen >= sizeof(req)) {
			syslog(LOG_NOTICE, "%s: http: request too long (path が長すぎる)", TAG);
			lwip_close(s);
			return 0;
		}
		syslog(LOG_NOTICE, "%s: http: GET http://%s:%d%s",
			   TAG, ipstr, (int) port, (path != NULL) ? path : "/");
		(void) lwip_send(s, req, (size_t) reqlen, 0);
	}

	/*  応答を受信ループ（接続クローズまで）。buf に先頭512バイトのみ保持。 */
	for (;;) {
		char	tmp[256];
		n = lwip_recv(s, tmp, sizeof(tmp), 0);
		if (n <= 0) {
			break;
		}
		if (total < (int) sizeof(buf) - 1) {
			int	cp = n;
			if (total + cp > (int) sizeof(buf) - 1) {
				cp = (int) sizeof(buf) - 1 - total;
			}
			memcpy(buf + total, tmp, cp);
		}
		total += n;
	}
	lwip_close(s);
	if (total <= 0) {
		syslog(LOG_NOTICE, "%s: http: 応答なし", TAG);
		return 0;
	}
	{
		int	blen = total < (int) sizeof(buf) - 1 ? total : (int) sizeof(buf) - 1;
		buf[blen] = '\0';
		/*  ステータス行（最初の CRLF まで）。 */
		for (i = 0; i < blen && buf[i] != '\r' && buf[i] != '\n'; i++) {
			;
		}
		buf[i] = '\0';
		syslog(LOG_NOTICE, "%s: http: ★応答 %d bytes, status: %s", TAG, (int) total, buf);
		/*  ヘッダ終端（\r\n\r\n）を探して本文先頭を表示。 */
		for (i = 0; i + 3 < blen; i++) {
			if (buf[i] == '\r' && buf[i + 1] == '\n' &&
				buf[i + 2] == '\r' && buf[i + 3] == '\n') {
				hdr_end = i + 4;
				break;
			}
		}
		if (hdr_end >= 0 && hdr_end < blen) {
			syslog(LOG_NOTICE, "%s: http: 本文先頭: %s", TAG, buf + hdr_end);
		}
	}
	return 1;
}
