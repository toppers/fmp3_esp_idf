/*
 *  HTTPS(TLS1.2)クライアント（ESP32-S3 / FMP3）
 *
 *  接続済みのlwIP TCPソケットfdの上に Mbed TLS 4.0 のTLS1.2クライアントを載せ、
 *  HTTPS GETを行う。Mbed TLS 4.0はtf-psa-crypto分離世代で MBEDTLS_USE_PSA_CRYPTO
 *  常時ON、乱数はPSA外部RNG(mbedtls_psa_external_get_random → esp_fill_random →
 *  esp_shim_random, WDEV_RND_REG)経由で供給されるため mbedtls_ssl_conf_rng は
 *  不要（4.0では該当APIも無い）。psa_crypto_init()はesp_shim_initialize()で実行済み。
 *
 *  lwIPソケットヘッダ(lwip/sockets.h)はhal_stubのsys/time.h等とmbedtls側で型衝突する
 *  ため本ファイルでは include せず、ソケットの生成・接続はアプリ側(wifi_sta.c)で行い、
 *  接続済みfdを受け取る。送受信は lwip_send/lwip_recv を extern 参照する。
 *
 *  BIOは自前で lwip_send/lwip_recv をラップ。テスト用にサーバ証明書検証はスキップ
 *  (MBEDTLS_SSL_VERIFY_NONE)＝自己署名サーバでも接続可。
 *
 *  build_mbedtls_tls.sh がmbedtls設定(esp_config.h+FS_IO undef)込みでコンパイルし
 *  libmbedtls.a に格納する。
 */
#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include <stdio.h>		/* snprintf */
#include "psa/crypto.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

#if defined(TOPPERS_ESPIDF_SUPPLY)
/*  mbedtls 3.6.x($ESPIDF v5.5.4)は 4.0 と違い PSA外部RNGを既定で使わず、古典的な
 *  f_rng コールバックを mbedtls_ssl_conf_rng() で要求する（未設定だと ssl_setup が
 *  MBEDTLS_ERR_SSL_NO_RNG=-0x7400 を返す）。esp_shim_random(HW RNG)を供給する。 */
#include "esp_shim.h"
static int
https_rng_cb(void *ctx, unsigned char *buf, size_t len)
{
	size_t	i;

	(void) ctx;
	for (i = 0; i < len; ) {
		uint32_t	r = esp_shim_random();
		size_t		n = (len - i < 4U) ? (len - i) : 4U;

		(void) memcpy(&buf[i], &r, n);
		i += n;
	}
	return(0);
}
#endif /* TOPPERS_ESPIDF_SUPPLY */

/*  net_sockets.h を使わないためBIOのエラー定数を自前定義（標準値）。 */
#ifndef MBEDTLS_ERR_NET_SEND_FAILED
#define MBEDTLS_ERR_NET_SEND_FAILED  -0x004E
#endif
#ifndef MBEDTLS_ERR_NET_RECV_FAILED
#define MBEDTLS_ERR_NET_RECV_FAILED  -0x004C
#endif

/*  lwIP送受信/クローズ（lwip/sockets.hを避けextern宣言）。 */
extern int lwip_send(int s, const void *dataptr, size_t size, int flags);
extern int lwip_recv(int s, void *mem, size_t len, int flags);
extern int lwip_close(int s);

/*  BIOコールバック: ctx = &sockfd。ブロッキングソケット前提。 */
static int
bio_send(void *ctx, const unsigned char *buf, size_t len)
{
	int	n = lwip_send(*(int *) ctx, buf, len, 0);
	return (n < 0) ? MBEDTLS_ERR_NET_SEND_FAILED : n;
}

static int
bio_recv(void *ctx, unsigned char *buf, size_t len)
{
	int	n = lwip_recv(*(int *) ctx, buf, len, 0);
	return (n < 0) ? MBEDTLS_ERR_NET_RECV_FAILED : n;	/* 0=対向クローズ */
}

/*
 *  接続済みTCPソケットfd上でHTTPS GETを実行。host=SNI/Hostヘッダ, path=GETパス。
 *  戻り値: 0=成功, 負=失敗。fdは本関数内でcloseする。
 */
int
https_client_run(int sockfd, const char *host, const char *path)
{
	int					ret;
	mbedtls_ssl_context	ssl;
	mbedtls_ssl_config	conf;
	char				req[192];
	unsigned char		buf[576];
	int					total = 0;
#if defined(TOPPERS_ESPIDF_SUPPLY)
	/*  ハンドシェイク所要時間の実測(us)。ソフト/ハード暗号(特にMPI=RSA/ECDHE)の
	 *  比較用。esp_shim_time_us()はSYSTIMER起点(CPUクロック非依存)。この計装は
	 *  ソフト暗号ビルドでも同一に効き、追加ログ1行のみで挙動非変更。 */
	extern int64_t esp_shim_time_us(void);
	int64_t				hs_t0 = 0;
#endif

	syslog(LOG_NOTICE, "https: TLSハンドシェイク開始 (host=%s)", host);
	(void) psa_crypto_init();		/* 冪等（esp_shim_initializeで実行済み） */
	mbedtls_ssl_init(&ssl);
	mbedtls_ssl_config_init(&conf);

	ret = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
									  MBEDTLS_SSL_TRANSPORT_STREAM,
									  MBEDTLS_SSL_PRESET_DEFAULT);
	if (ret != 0) {
		syslog(LOG_NOTICE, "https: config_defaults -0x%04x", (int_t) -ret);
		goto cleanup;
	}
	/*  テスト用: サーバ証明書検証をスキップ（自己署名OK）。 */
	mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
	mbedtls_ssl_conf_min_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2);
	mbedtls_ssl_conf_max_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2);
	/*  4.0では mbedtls_ssl_conf_rng() は無い（PSA外部RNGが供給）。 */
#if defined(TOPPERS_ESPIDF_SUPPLY)
	/*  3.6.x は f_rng コールバックが必須（上記 https_rng_cb 参照）。 */
	mbedtls_ssl_conf_rng(&conf, https_rng_cb, NULL);
#endif

	ret = mbedtls_ssl_setup(&ssl, &conf);
	if (ret != 0) {
		syslog(LOG_NOTICE, "https: ssl_setup -0x%04x", (int_t) -ret);
		goto cleanup;
	}
	(void) mbedtls_ssl_set_hostname(&ssl, host);	/* SNI（VERIFY_NONEなら任意） */
	mbedtls_ssl_set_bio(&ssl, &sockfd, bio_send, bio_recv, NULL);

#if defined(TOPPERS_ESPIDF_SUPPLY)
	hs_t0 = esp_shim_time_us();
#endif
	while ((ret = mbedtls_ssl_handshake(&ssl)) != 0) {
		if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
			syslog(LOG_NOTICE, "https: ハンドシェイク失敗 -0x%04x", (int_t) -ret);
			goto cleanup;
		}
	}
	syslog(LOG_NOTICE, "https: TLSハンドシェイク成功 proto=%s cipher=%s",
		   mbedtls_ssl_get_version(&ssl), mbedtls_ssl_get_ciphersuite(&ssl));
#if defined(TOPPERS_ESPIDF_SUPPLY)
	syslog(LOG_NOTICE, "https: ハンドシェイク所要 %d us",
		   (int_t) (esp_shim_time_us() - hs_t0));
#endif

	/*  HTTPS GET 送信。host/pathはビルド時マクロ(NET_SERVER_IP/NET_HTTP_PATH)
	 *  由来で長さに上限が無いため、無検査strcpy/strcatはreq[192]を超過
	 *  しうる（CWE-120/CWE-787）。snprintfで安全に構築し、切り詰め
	 *  （戻り値がバッファ長以上）を検出したらリクエストを送らずエラー
	 *  終了する。 */
	ret = snprintf(req, sizeof(req),
				   "GET %s HTTP/1.0\r\nHost: %s\r\n"
				   "Connection: close\r\nUser-Agent: ESP32-S3-FMP3\r\n\r\n",
				   path, host);
	if (ret < 0 || (size_t) ret >= sizeof(req)) {
		syslog(LOG_NOTICE, "https: リクエスト生成失敗/切り詰め(len=%d, buf=%d)",
			   ret, (int_t) sizeof(req));
		ret = -1;
		goto cleanup;
	}
	{
		size_t	off = 0, rlen = strlen(req);
		while (off < rlen) {
			ret = mbedtls_ssl_write(&ssl, (const unsigned char *) req + off, rlen - off);
			if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
				continue;
			}
			if (ret < 0) {
				syslog(LOG_NOTICE, "https: ssl_write -0x%04x", (int_t) -ret);
				goto close;
			}
			off += (size_t) ret;
		}
	}

	/*  応答受信（先頭のみbufに保持）。 */
	for (;;) {
		int	room = (int) sizeof(buf) - 1 - total;
		unsigned char	tmp[288];
		size_t	want = (room > 0) ? (size_t) room : sizeof(tmp);
		if (want > sizeof(tmp)) {
			want = sizeof(tmp);
		}
		ret = mbedtls_ssl_read(&ssl, tmp, want);
		if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
			continue;
		}
		if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || ret == 0) {
			break;
		}
		if (ret < 0) {
			syslog(LOG_NOTICE, "https: ssl_read -0x%04x", (int_t) -ret);
			break;
		}
		if (room > 0) {
			int	cp = (ret < room) ? ret : room;
			memcpy(buf + total, tmp, (size_t) cp);
			total += cp;
		}
	}
	if (total > 0) {
		int	i, hdr = -1;
		buf[total] = '\0';
		for (i = 0; i < total && buf[i] != '\r' && buf[i] != '\n'; i++) {
			;
		}
		buf[i] = '\0';
		syslog(LOG_NOTICE, "https: 応答 %d bytes, status: %s", (int_t) total, (char *) buf);
		for (i = 0; i + 3 < total; i++) {
			if (buf[i] == '\r' && buf[i + 1] == '\n' &&
				buf[i + 2] == '\r' && buf[i + 3] == '\n') {
				hdr = i + 4;
				break;
			}
		}
		if (hdr >= 0 && hdr < total) {
			syslog(LOG_NOTICE, "https: 本文先頭: %s", (char *) buf + hdr);
		}
	}

close:
	mbedtls_ssl_close_notify(&ssl);
	ret = 0;
cleanup:
	mbedtls_ssl_free(&ssl);
	mbedtls_ssl_config_free(&conf);
	lwip_close(sockfd);
	return ret;
}
