/*
 *  C++ ランタイム smoke テスト用の最小ヒープ／abort スタブ
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  本テストは実 cxx_runtime.cpp（operator new/delete → esp_shim_malloc/free，
 *  esp_run_init_array）をそのままリンクして検証する。ただし本物の
 *  esp_shim_malloc は esp_shim サブシステム一式（SHIM_LOCK・静的プール・
 *  esp_shim_initialize）を要するため，テストでは同名シンボルを
 *  **SMPセーフな固定アリーナ**で差し替える（写像先の統合検証は 1-4 の実 M5
 *  アプリで行う。ここでは operator new/delete と .init_array 走査の
 *  ロジックそのものを単体検証する）。
 *
 *  アリーナは bump 方式（free は no-op）。bump ポインタの前進は
 *  __atomic_fetch_add（＝Xtensa LX7 の s32c1i にインライン展開される）で
 *  行い，2コア同時確保でも壊れない。テストの確保量は有界（make_shared 1回＋
 *  少量）なので bump で十分。
 */

#include <stddef.h>
#include <stdint.h>

#define ARENA_SIZE	(64U * 1024U)

static uint8_t	arena[ARENA_SIZE] __attribute__((aligned(16)));
static volatile uint32_t arena_off = 0U;

void *
esp_shim_malloc(size_t size)
{
	uint32_t	aligned;
	uint32_t	old;

	if (size == 0U) {
		size = 1U;
	}
	aligned = (uint32_t)((size + 15U) & ~((size_t) 15U));

	/*  SMPセーフな bump（s32c1i にインライン展開される __atomic）。 */
	old = __atomic_fetch_add(&arena_off, aligned, __ATOMIC_SEQ_CST);
	if (old + aligned > ARENA_SIZE) {
		return NULL;		/* アリーナ枯渇（テストでは起きない想定） */
	}
	return (void *)&arena[old];
}

void
esp_shim_free(void *ptr)
{
	(void) ptr;			/* bump アリーナ：free は no-op（有界テスト） */
}

/*  cxx_runtime.cpp の OOM 経路が参照。テストでは到達しない。 */
void
abort(void)
{
	for (;;) {
	}
}

/*
 *  cxx_runtime.cpp の OOM 経路（esp_shim_log_emerg）が参照。テストでは
 *  到達しない bump アリーナのためログ本体は no-op。1-3で追加した
 *  esp_shim_public.h の前方宣言に対応するスタブ（本物は esp_shim.c 側）。
 */
void
esp_shim_log_emerg(const char *format, ...)
{
	(void) format;
}
