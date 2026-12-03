/*
 *  LM-D-4（2026-08-08）: CMake preset `seam-s3-wifi-hwcrypto`
 *  （`-DA1_WPA_HWCRYPTO=ON`）で自動的に `-DHWCRYPTO_SHA_BENCH` が立ち、
 *  本ファイルが有効になる。実機実測: SHA256 39,011 KB/s（HWCRYPTO_SHA=1）。
 *  詳細 非公開作業記録/20260808-lm-d4-hwcrypto-cmake/README.md。
 */
/*
 *  hwcrypto 性能測定用マイクロベンチマーク（SHA256 / AES-256-CBC）。
 *
 *  mbedtls の SHA256 / AES-256-CBC を大きめのバッファに繰り返し適用し、
 *  スループットを syslog へ出力する。HWCRYPTO_SHA_BENCH でのみコンパイル対象
 *  (既定無効・既存 wifi_sta.c の他計測(-DWIFI_THROUGHPUT等)と同じopt-inパターン)。
 *
 *  ソフト暗号ビルド(build_seam_s3_wifi_espidf_esp32s3.sh)・ハード暗号ビルド
 *  (build_seam_s3_wifi_espidf_esp32s3_hwcrypto.sh、HWCRYPTO_SHA/AES/MPI)の双方に
 *  同じ -DHWCRYPTO_SHA_BENCH でリンクし、同一コードでスループットを比較する
 *  (mbedtls_sha256/mbedtls_aes_crypt_cbc の実体が CONFIG_MBEDTLS_HARDWARE_{SHA,AES}
 *  の有無でソフト実装/HWエンジン経由ALT実装に切り替わる。呼び出し側は不変)。
 *  MPI(RSA)はTLSハンドシェイク時間(https_client.cの"ハンドシェイク所要 us")で計測。
 */
#if defined(HWCRYPTO_SHA_BENCH)

#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include "mbedtls/sha256.h"
#include "mbedtls/aes.h"
#include "mbedtls/bignum.h"

extern int64_t esp_shim_time_us(void);

#define BENCH_BUF_LEN   4096
#define BENCH_ITERS     200
#define BENCH_MPI_ITERS 50

void
hwcrypto_sha_bench_run(void)
{
	static unsigned char	buf[BENCH_BUF_LEN];
	static unsigned char	obuf[BENCH_BUF_LEN];
	unsigned char			out[32];
	int64_t					t0, t1;
	int						i;
	long					total_bytes;

	(void) memset(buf, 0x5a, sizeof(buf));

	/*  ---- SHA256 ---- */
	t0 = esp_shim_time_us();
	for (i = 0; i < BENCH_ITERS; i++) {
		(void) mbedtls_sha256(buf, sizeof(buf), out, 0);
	}
	t1 = esp_shim_time_us();
	total_bytes = (long) BENCH_ITERS * BENCH_BUF_LEN;
	syslog(LOG_NOTICE,
		   "hwcrypto_bench: SHA256 %d回x%dB elapsed=%d us throughput=%d KB/s",
		   (int_t) BENCH_ITERS, (int_t) BENCH_BUF_LEN, (int_t) (t1 - t0),
		   (int_t) ((t1 - t0) > 0 ? (total_bytes * 1000 / (long)(t1 - t0)) : 0));

	/*  ---- AES-256-CBC 暗号化 ---- */
	{
		mbedtls_aes_context	aes;
		unsigned char		key[32];
		unsigned char		iv[16];

		(void) memset(key, 0x24, sizeof(key));
		mbedtls_aes_init(&aes);
		if (mbedtls_aes_setkey_enc(&aes, key, 256) == 0) {
			t0 = esp_shim_time_us();
			for (i = 0; i < BENCH_ITERS; i++) {
				(void) memset(iv, 0x11, sizeof(iv));
				(void) mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_ENCRYPT,
											 sizeof(buf), iv, buf, obuf);
			}
			t1 = esp_shim_time_us();
			total_bytes = (long) BENCH_ITERS * BENCH_BUF_LEN;
			syslog(LOG_NOTICE,
				   "hwcrypto_bench: AES256-CBC %d回x%dB elapsed=%d us throughput=%d KB/s",
				   (int_t) BENCH_ITERS, (int_t) BENCH_BUF_LEN, (int_t) (t1 - t0),
				   (int_t) ((t1 - t0) > 0 ? (total_bytes * 1000 / (long)(t1 - t0)) : 0));
		} else {
			syslog(LOG_NOTICE, "hwcrypto_bench: AES setkey失敗");
		}
		mbedtls_aes_free(&aes);
	}

	/*  ---- MPI modexp (RSA-2048コア演算: X^E mod M) ----
	 *  mbedtls_mpi_exp_mod は CONFIG_MBEDTLS_HARDWARE_MPI 有効時
	 *  MBEDTLS_MPI_EXP_MOD_ALT(_FALLBACK) 経由でHW(esp_mpi_exp_mpi_mod_hw_op)へ
	 *  ルーティングされる。ハンドシェイク時間は網路遅延支配で差が見えづらいため、
	 *  RSA/DH/ECDHEの中核であるmodexpを網路無しで直接計測してHW効果を明示する。 */
	{
		mbedtls_mpi	X, E, M, R;
		int			ok = 1;

		mbedtls_mpi_init(&X); mbedtls_mpi_init(&E);
		mbedtls_mpi_init(&M); mbedtls_mpi_init(&R);
		/*  2048bit相当の奇数M(最上位/最下位bitを立てる)、公開指数E=65537、
		 *  底X=固定値。値の暗号学的意味は問わない(演算コストのみ計測)。 */
		ok &= (mbedtls_mpi_lset(&X, 3) == 0);
		ok &= (mbedtls_mpi_shift_l(&X, 700) == 0);  /* Xを大きく */
		ok &= (mbedtls_mpi_set_bit(&X, 0, 1) == 0);
		ok &= (mbedtls_mpi_lset(&E, 65537) == 0);
		ok &= (mbedtls_mpi_lset(&M, 1) == 0);
		ok &= (mbedtls_mpi_shift_l(&M, 2047) == 0);
		ok &= (mbedtls_mpi_set_bit(&M, 0, 1) == 0);   /* 奇数 */
		ok &= (mbedtls_mpi_set_bit(&M, 2046, 1) == 0);
		if (ok) {
			t0 = esp_shim_time_us();
			for (i = 0; i < BENCH_MPI_ITERS; i++) {
				if (mbedtls_mpi_exp_mod(&R, &X, &E, &M, NULL) != 0) {
					ok = 0;
					break;
				}
			}
			t1 = esp_shim_time_us();
			if (ok) {
				syslog(LOG_NOTICE,
					   "hwcrypto_bench: MPI modexp(2048bit,E=65537) %d回 elapsed=%d us (%d us/op)",
					   (int_t) BENCH_MPI_ITERS, (int_t) (t1 - t0),
					   (int_t) ((t1 - t0) / BENCH_MPI_ITERS));
			}
		}
		if (!ok) {
			syslog(LOG_NOTICE, "hwcrypto_bench: MPI modexp セットアップ/演算失敗");
		}
		mbedtls_mpi_free(&X); mbedtls_mpi_free(&E);
		mbedtls_mpi_free(&M); mbedtls_mpi_free(&R);
	}
}

#endif /* HWCRYPTO_SHA_BENCH */
