/*
 *  S3(LX7) mbedtls ハードウェアSHA(CONFIG_MBEDTLS_HARDWARE_SHA)の下請け実装。
 *
 *  esp-idf(submodule) mbedtls/port/sha/core/{esp_sha1,esp_sha256,esp_sha512}.c
 *  （mbedtls SHA1/256/512の *_ALT実装。無改変で流用）が要求する下位関数群
 *  （esp_sha_write_digest_state 等）を、esp-idf本来の
 *  mbedtls/port/sha/core/sha.c + esp_sha_gdma_impl.c の代わりに本ファイルで供給する。
 *
 *  esp-idf本来のsha.c内のDMA経路(esp_sha_dma)はGDMA(crypto_shared_gdma)・
 *  esp_cache・heap_caps等、本ポートが未配線のOS/メモリ管理層に依存するため、
 *  段階1(SHA実現性調査・proof)では意図的に避ける（ミッション指示：
 *  「AESは非DMA(ブロック)版をまず選択」と同じ方針をSHAにも適用）。
 *  esp_sha_dma()は本ファイルでブロックモードのみのフォールバック実装に
 *  差し替える（esp-idf esp_sha_gdma_impl.c内 static
 *  esp_sha_block_mode_fallback() と等価なロジック。DMAディスクリプタ／
 *  GDMAチャネル／ISRは一切使わない）。SHA_DMA_MODE_THRESHOLD(S3=256byte)を
 *  超えるとmbedtls側は esp_sha_dma() を呼ぶが、本実装は常にブロック単位で
 *  SHAハードウェアエンジンを直接駆動する＝ハードウェアアクセラレータ自体は
 *  常時経由する（DMA転送のみソフトウェアコピーで代替）。
 *
 *  clock/reset: esp_crypto_sha_enable_periph_clk()（esp-idf
 *  esp_security/src/esp_crypto_periph_clk.c、無改変で流用）が
 *  SHA_RCC_ATOMIC()経由でperiph_rcc_enter/exit()を呼ぶ。実体は
 *  esp/wifi/hal_src/periph_ctrl.c（既存WiFi/BT移行で確立済みのシム、
 *  esp_os_enter_critical_safe/exit_critical_safeベース）が既に提供済み
 *  ＝新規配線不要。
 *
 *  lock: esp_crypto_sha_aes_lock_acquire/release()（esp-idf
 *  esp_security/src/esp_crypto_lock.c、無改変で流用）は newlib
 *  _lock_t（sys/lock.h）ベース。実体は esp/shim/esp_shim_libc.c の
 *  _lock_acquire/_lock_release（esp_shim_mutex_* 経由、FMP3の本物の
 *  ミューテックス。phy_init.cのs_phy_access_lockと同じ実績パターン）が
 *  既に提供済み＝新規配線不要（NON_OS_BUILDスタブ化は不要、SMP安全な
 *  実ロックがそのまま使える）。
 */
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>

#include "esp_crypto_lock.h"
#include "esp_crypto_periph_clk.h"
#include "hal/sha_hal.h"
#include "hal/sha_types.h"
#include "soc/soc_caps.h"

/*
 * 2026-07-17追記(F-10): 本ファイルはSHAハードウェアレジスタ/HALがESP32-S3固有
 * （sha_hal.h経由でチップ別に差し替わる）。ビルドスクリプト側の選択のみで
 * ゲートされ、ソース側にチップガードが無かった。誤って他チップ向けビルドへ
 * 混入した場合に不正なレジスタアクセスへ静かに繋がることを防ぐため、明示的に
 * ESP32-S3以外でのコンパイルを拒否する。
 */
#if !defined(CONFIG_IDF_TARGET_ESP32S3)
#error "esp_sha_hwcrypto_glue.c is ESP32-S3 only (SHA HW registers/HAL differ per chip)"
#endif

#if defined(TOPPERS_ESPIDF_SUPPLY)
#include <kernel.h>
#include <t_syslog.h>
#endif

/* Return block size (in bytes) for a given SHA type (esp-idf sha.cと同じ表) */
static inline size_t
block_length(esp_sha_type type)
{
	switch (type) {
	case SHA1:
	case SHA2_224:
	case SHA2_256:
		return 64;
#if SOC_SHA_SUPPORT_SHA384
	case SHA2_384:
#endif
#if SOC_SHA_SUPPORT_SHA512
	case SHA2_512:
#endif
#if SOC_SHA_SUPPORT_SHA512_T
	case SHA2_512224:
	case SHA2_512256:
	case SHA2_512T:
#endif
		return 128;
	default:
		return 0;
	}
}

void
esp_sha_write_digest_state(esp_sha_type sha_type, void *digest_state)
{
	sha_hal_write_digest(sha_type, digest_state);
}

void
esp_sha_read_digest_state(esp_sha_type sha_type, void *digest_state)
{
	sha_hal_read_digest(sha_type, digest_state);
}

/*  実機で「HWエンジンが実際に少なくとも一度は使われた」ことを示す
 *  ワンショット証跡ログ（段階1 proof用。スパム防止のため初回のみ）。 */
#if defined(TOPPERS_ESPIDF_SUPPLY)
static bool s_sha_hw_logged;
#endif

/* Enable SHA peripheral and then lock it */
void
esp_sha_acquire_hardware(void)
{
	esp_crypto_sha_aes_lock_acquire();
	esp_crypto_sha_enable_periph_clk(true);
#if defined(TOPPERS_ESPIDF_SUPPLY)
	if (!s_sha_hw_logged) {
		s_sha_hw_logged = true;
		syslog(LOG_NOTICE, "hwcrypto: SHAハードウェアエンジン初回起動(esp_sha_acquire_hardware)");
	}
#endif
}

/* Disable SHA peripheral block and then release it */
void
esp_sha_release_hardware(void)
{
	esp_crypto_sha_enable_periph_clk(false);
	esp_crypto_sha_aes_lock_release();
}

void
esp_sha_set_mode(esp_sha_type sha_type)
{
	sha_hal_wait_idle();
	sha_hal_set_mode(sha_type);
}

void
esp_sha_block(esp_sha_type sha_type, const void *data_block, bool is_first_block)
{
	sha_hal_hash_block(sha_type, data_block, block_length(sha_type) / 4, is_first_block);
}

#if SOC_SHA_SUPPORT_SHA512_T
/*
 *  SHA512/t（可変長SHA-512派生）の初期ハッシュ値算出。esp-idf
 *  mbedtls/port/sha/esp_sha.c の esp_sha_512_t_init_hash() と同一ロジック
 *  （ESP_LOGE呼出しのみ削除、無効tはエラー復帰）。esp_sha512.c
 *  （SHA2_512T時のみ呼ぶ。TLSの標準SHA384/512経路では未到達だが、
 *  リンク時に参照されるため定義が必要）。
 */
int
esp_sha_512_t_init_hash(uint16_t t)
{
	uint32_t	t_string = 0;
	uint8_t		t0, t1, t2, t_len;

	if (t == 384) {
		return -1;
	}
	if (t <= 9) {
		t_string = (uint32_t) ((1 << 23) | ((0x30 + t) << 24));
		t_len = 0x48;
	} else if (t <= 99) {
		t0 = t % 10;
		t1 = (t / 10) % 10;
		t_string = (uint32_t) ((1 << 15) | ((0x30 + t0) << 16) |
					((0x30 + t1) << 24));
		t_len = 0x50;
	} else if (t <= 512) {
		t0 = t % 10;
		t1 = (t / 10) % 10;
		t2 = t / 100;
		t_string = (uint32_t) ((1 << 7) | ((0x30 + t0) << 8) |
					(((0x30 + t1) << 16) + ((0x30 + t2) << 24)));
		t_len = 0x58;
	} else {
		return -1;
	}

	sha_hal_sha512_init_hash(t_string, t_len);
	return 0;
}
#endif /* SOC_SHA_SUPPORT_SHA512_T */

#if SOC_SHA_SUPPORT_DMA
/*
 *  esp_sha_dma()：段階1はDMA不使用のブロックモードのみ。呼び出し元
 *  （esp_sha1/256/512.c）は sha_operation_mode() が SHA_DMA_MODE を返した
 *  ときのみ本関数を呼ぶが、実装はDMAディスクリプタを一切使わず
 *  esp_sha_block() をブロック数分ループするだけ（esp-idf
 *  esp_sha_gdma_impl.c の static esp_sha_block_mode_fallback() と等価）。
 *  正しさはブロックモード経路（256byte未満）と同一のためcorrectnessは
 *  非回帰。GDMAチャネル確保・DMA記述子・キャッシュ同期(esp_cache_msync)
 *  等は不要になる（段階1のスコープ外＝将来のDMA最適化フェーズで追加）。
 */
int
esp_sha_dma(esp_sha_type sha_type, const void *input, uint32_t ilen,
	    const void *buf, uint32_t buf_len, bool is_first_block)
{
	size_t	blk_len = block_length(sha_type);
	int	num_block;
	int	i;

	assert(blk_len != 0);
	num_block = (int) (ilen / blk_len);

	if (buf_len != 0) {
		esp_sha_block(sha_type, buf, is_first_block);
		is_first_block = false;
	}
	for (i = 0; i < num_block; i++) {
		esp_sha_block(sha_type, (const uint8_t *) input + blk_len * i, is_first_block);
		is_first_block = false;
	}
	return 0;
}
#endif /* SOC_SHA_SUPPORT_DMA */
