/*
 *  mbedtls ユーザ設定オーバーライド（MBEDTLS_USER_CONFIG_FILE で取り込む）。
 *  esp_config.h の末尾で include されるため、esp_config.h/sdkconfig.h の設定を
 *  上書きできる。
 *
 *  組込み(freestanding/newlib)環境ではファイルシステムが無く、x509_crt.c の
 *  MBEDTLS_FS_IO 経路が <sys/stat.h> を要求してコンパイルできない（sdkconfig.h が
 *  CONFIG_MBEDTLS_FS_IO=1 を定義しているため既定で有効になる）。TLSクライアントは
 *  証明書をメモリバッファからパースするので FS_IO は不要。ここで無効化する。
 */
#undef MBEDTLS_FS_IO
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C

/*
 *  TLSクライアント専用にする。sdkconfig.h は SSL_SRV_C も有効化するが、サーバ側
 *  (ssl_tls12_server.c)はビルドしないため ssl_tls.c が
 *  mbedtls_ssl_handshake_server_step を未解決参照する。SRVを無効化して回避。
 */
#undef MBEDTLS_SSL_SRV_C

/*
 *  時刻機能を無効化（組込みで _gettimeofday スタブが無く、証明書有効期限検証も
 *  VERIFY_NONE でスキップするため不要）。
 */
#undef MBEDTLS_HAVE_TIME
#undef MBEDTLS_HAVE_TIME_DATE
/*  3.6.x(ESP-IDF port esp_config.h)は CONFIG_MBEDTLS_HAVE_TIME 時に
 *  MBEDTLS_PLATFORM_MS_TIME_ALT も定義する。HAVE_TIMEを上で無効化するので
 *  MS_TIME_ALTも外さないと check_config.h が「前提不足」で#errorになる
 *  (undefは無定義でも無害＝4.0.0ベースライン非回帰)。 */
#undef MBEDTLS_PLATFORM_MS_TIME_ALT

/*  SSL I/Oバッファ縮小（RAM節約。多くのサーバで8KB受信で足りる）。 */
#undef MBEDTLS_SSL_IN_CONTENT_LEN
#define MBEDTLS_SSL_IN_CONTENT_LEN 8192
