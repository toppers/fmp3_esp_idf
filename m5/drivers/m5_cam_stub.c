/*
 *  ============================================================================
 *  カメラ抜き構成用のスタブ（`A1_M5_WITH_CAM=OFF` のとき `m5_cam_capture.c`
 *  の**代わりに**リンクする）
 *  ============================================================================
 *  2026-07-26。目的は **DRAM を空けること**であって、機能を削ることではない。
 *
 *  【なぜ要るか】CoreS3 で無線を動かすには DRAM が足りない
 *  （`非公開作業記録/20260726-cores3-wireless-psram/README.md`）。
 *  PSRAM は **efuse で非搭載と確定**したので、**削る以外に道が無い**。
 *  `m5_cam_capture.c` が持つ静的バッファは実測で:
 *      `frame_buf`   = **153,600** バイト（320×240×2）
 *      `cam_dma_buf` = **15,360** バイト
 *  ⇒ **合わせて 168,960 バイト**。これが最大の削り代である。
 *
 *  【なぜスタブ差し替えか】`m5_sensors.cpp` には `m5_cam_*` の参照が
 *  **63 箇所・7 つの塊**に散っている。`#if` で囲むのは**壊しやすい**——
 *  本セッションでは「カメラ段の順序を変えただけで唯一の GATE が落ちた」
 *  という事故を既に起こしている。
 *  ⇒ **呼び出し側を 1 行も触らない**この形にした。
 *  足りない関数があればリンクエラーで出る＝**fail-closed**。
 *
 *  **この構成では、カメラ関係の判定はすべて「不成立」になるのが正しい。**
 *  「カメラが壊れた」ではなく「カメラを積んでいない構成」である。
 *  ⇒ 数値は**呼び側が異常と分かる値**（0 / NULL）を返す。
 *  間違っても「それらしい値」を返さないこと——**偽の PASS を作る**。
 */
#include <kernel.h>
#include <stdint.h>
#include <stdbool.h>

/*  `m5_cam_capture.c` と同じ定義（呼び側が中身を読むため形だけ合わせる）。
 *  2026-07-27 修正: 旧版は `first2[2]`+`pad[8]` という**古いレイアウト**で、
 *  実物（`first4[4]`/`us_push`/…/`sig_off[8]`/`n_rearm`）と**ずれていた**
 *  ——「同じ定義」というこのコメント自体が虚偽だった。呼び側の `st` は
 *  未初期化スタックなので、埋め残した `us_push` のゴミと `nframe=0` の組で
 *  `us_push / nframe` が**ゼロ除算例外**になり得た。実物と同じ並びに直す。 */
struct cam_stream_stat {
	uint32_t	nframe;
	uint32_t	nchunk;
	uint32_t	n_late;
	uint32_t	n_badframe;
	uint32_t	us_total;
	uint8_t		first4[4];
	uint32_t	us_push;
	uint32_t	us_push_max;
	uint32_t	hb_prints;
	uint32_t	n_hwhalf;
	uint32_t	n_swhalf;
	uint32_t	n_idx[4];
	uint16_t	sig_off[8];		/* 0xFFFF = 署名無し（＝捕捉していない） */
	uint32_t	n_rearm;
};

extern void	m5_log_now(const char *msg);

/*  一度だけ「積んでいない」と言う（毎回言うとログが埋まる）。 */
static bool	said;

static void
say_once(void)
{
	if (!said) {
		said = true;
		m5_log_now("[CAM] この構成はカメラを積んでいない"
				   "（A1_M5_WITH_CAM=OFF）。カメラ関係の判定はすべて**不成立**が正しい");
	}
}

void	m5_cam_capture_try(void);
void
m5_cam_capture_try(void)
{
	say_once();
}

const uint8_t	*m5_cam_frame_buf(void);
const uint8_t *
m5_cam_frame_buf(void)
{
	say_once();
	return(NULL);			/* NULL を返す。ダミーのバッファは渡さない */
}

unsigned int	m5_cam_frame_w(void);
unsigned int
m5_cam_frame_w(void)
{
	say_once();
	return(0U);
}

unsigned int	m5_cam_frame_h(void);
unsigned int
m5_cam_frame_h(void)
{
	say_once();
	return(0U);
}

unsigned int	m5_cam_grab_for_display(bool colorbar_on);
unsigned int
m5_cam_grab_for_display(bool colorbar_on)
{
	(void) colorbar_on;
	say_once();
	return(0U);				/* 0 バイト捕捉＝呼び側は失敗として扱う */
}

unsigned int	m5_cam_last_start_vsync(void);
unsigned int
m5_cam_last_start_vsync(void)
{
	return(0U);
}

unsigned int	m5_cam_last_vsync_spin(void);
unsigned int
m5_cam_last_vsync_spin(void)
{
	return(0U);
}

void	m5_cam_stream_chunks(unsigned int nframes, bool colorbar_on,
							 void (*on_chunk)(unsigned int y0, const uint8_t *p,
											  unsigned int lines),
							 struct cam_stream_stat *st);
void
m5_cam_stream_chunks(unsigned int nframes, bool colorbar_on,
					 void (*on_chunk)(unsigned int y0, const uint8_t *p,
									  unsigned int lines),
					 struct cam_stream_stat *st)
{
	(void) nframes; (void) colorbar_on; (void) on_chunk;
	say_once();
	if (st != NULL) {
		/*  全欠を埋める（呼び側の `st` は未初期化スタック。1 つでも残すと
		 *  ゴミが「観測値」の顔でログに出る）。値は「捕捉していない」を意味する
		 *  0 / 0xFFFF のみ。 */
		st->nframe = 0U; st->nchunk = 0U; st->n_late = 0U;
		st->n_badframe = 0U; st->us_total = 0U;
		st->first4[0] = 0U; st->first4[1] = 0U;
		st->first4[2] = 0U; st->first4[3] = 0U;
		st->us_push = 0U; st->us_push_max = 0U; st->hb_prints = 0U;
		st->n_hwhalf = 0U; st->n_swhalf = 0U; st->n_rearm = 0U;
		for (unsigned int i = 0U; i < 4U; i++) { st->n_idx[i] = 0U; }
		for (unsigned int i = 0U; i < 8U; i++) { st->sig_off[i] = 0xFFFFU; }
	}
}

void	m5_cam_stream_off_after_display(void);
void
m5_cam_stream_off_after_display(void)
{
}

unsigned int	m5_cam_grab_fast(bool colorbar_on);
unsigned int
m5_cam_grab_fast(bool colorbar_on)
{
	(void) colorbar_on;
	say_once();
	return(0U);
}
