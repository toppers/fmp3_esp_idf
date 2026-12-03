/*
 *  ============================================================================
 *  `i2s_channel_write` の計装（2026-07-26・段 S-4）
 *  ============================================================================
 *
 *  【なぜ要るか】スピーカのデータ線 DOUT(13) が **0/4096 で静止**している。
 *  ハード側の前提は 5 つとも実測で潰した（`RESULT-S1-B1.md` §5）:
 *    配線 `out_sel[13]=30` ／ 出力許可 `GPIO_ENABLE bit13=1` ／ BCK・WS はトグル ／
 *    音量を最大にしても不変 ／ AW88298 は I2C で ACK。
 *  波形の素（`Speaker_Class::_default_tone_wav`）も **非ゼロ**であることを
 *  ELF から確認済み（`{177,219,246,255,…}` の正弦 16 バイト。実機不要で分かった）。
 *
 *  ⇒ 残る境界は 1 つ: **ドライバへ入る時点でデータが 0 か否か**。
 *    ・非ゼロで入っているなら、失っているのは **I2S/GDMA より下**
 *    ・0 で入っているなら、0 にしているのは **M5Unified の混合〜我々のシム**
 *  推測で選ばず、**境界で測る**。
 *
 *  実装は `-Wl,--wrap=i2s_channel_write`。**libi2s.a も M5Unified も書き換えない。**
 */
#include <kernel.h>
#include <stddef.h>
#include <stdint.h>

typedef int	esp_err_t_local;

extern esp_err_t_local	__real_i2s_channel_write(void *handle, const void *src,
												 size_t size, size_t *bytes_written,
												 uint32_t timeout_ms);

/*  診断カウンタ（外から読む）。 */
volatile uint32_t	m5_i2s_wr_calls;		/* 呼出し回数                     */
volatile uint32_t	m5_i2s_wr_bytes;		/* 要求バイト数の累計             */
volatile uint32_t	m5_i2s_wr_written;		/* 実際に書けたバイト数の累計     */
volatile uint32_t	m5_i2s_wr_nonzero;		/* 非ゼロだったバイト数の累計    */
volatile uint32_t	m5_i2s_wr_err;			/* 非 0 の戻り値を返した回数      */

esp_err_t_local	__wrap_i2s_channel_write(void *handle, const void *src,
										 size_t size, size_t *bytes_written,
										 uint32_t timeout_ms);
esp_err_t_local
__wrap_i2s_channel_write(void *handle, const void *src, size_t size,
						 size_t *bytes_written, uint32_t timeout_ms)
{
	esp_err_t_local	r;
	size_t			w = 0U;

	m5_i2s_wr_calls++;
	m5_i2s_wr_bytes += (uint32_t) size;

	/*  **渡された中身**を数える。先頭だけでなく全部見る（先頭が無音なだけ、を
	 *  「全部 0」と読み違えないため）。ただし 4KiB を超える呼出しは先頭 4KiB に留める
	 *  （割込み文脈ではないが、長時間の走査で音が途切れるのを避ける）。 */
	if (src != NULL) {
		const uint8_t	*p = (const uint8_t *) src;
		size_t			n = (size > 4096U) ? 4096U : size;
		size_t			i;

		for (i = 0U; i < n; i++) {
			if (p[i] != 0U) { m5_i2s_wr_nonzero++; }
		}
	}

	r = __real_i2s_channel_write(handle, src, size, &w, timeout_ms);
	m5_i2s_wr_written += (uint32_t) w;
	if (r != 0) { m5_i2s_wr_err++; }
	if (bytes_written != NULL) { *bytes_written = w; }
	return(r);
}
