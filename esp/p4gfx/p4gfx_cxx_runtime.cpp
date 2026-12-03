/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5 M5GFX 用 C++ ランタイム最小セット（段T5）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  出所（申告）
 *  ============================================================================
 *  `m5/compat/cxx_runtime.cpp`（本 repo・S3/LX6 の m5 構成用）の**構成を写した**
 *  改変版である。バイト同一ではない。変えたのは次の 3 点だけ:
 *
 *   1. 確保先を `esp_shim_malloc/free`（S3 の静的アリーナ）から
 *      **newlib の `malloc/free`**（P4 seam の `target_heap`）へ。
 *      P4 seam には `esp/shim` を 1 記号もリンクしていない（段E-seam の設計）。
 *   2. 失敗時の顕在化を `esp_shim_log_emerg` から
 *      `p4shim_puts`（同期出力・`target_fput_log` 直呼び）へ。
 *   3. `abort()` の代わりに**割込み禁止で止める**。P4 seam は newlib の
 *      `abort` 経路（`_exit`）を持たない。
 *
 *  ビルド前提: `-fno-exceptions -fno-rtti -fno-threadsafe-statics -std=gnu++17`
 *
 *  ============================================================================
 *  `.init_array` / `.ctors` について（S3 側と結論が違う）
 *  ============================================================================
 *  S3 側（`m5/compat/cxx_runtime.cpp:93-99`）は「xtensa-esp-elf esp-14.2.0 は
 *  `--enable-initfini-array` が無効なのでコンストラクタが `.ctors` に出る」と
 *  実測して**両方**を走査している。**P4（riscv32-esp-elf）は別のツールチェーンで
 *  あり、同じとは限らない**ので、ここでも**両方**を集約・走査する
 *  （どちらが空かはビルド後に `nm`/`objdump` で数える。段T5 の記録 §5）。
 *
 *  ただし本段の設計では**グローバルコンストラクタに依存しない**——
 *  `p4gfx_api.cpp` は実体を placement new で `p4gfx_init()` の中から構築する。
 *  走査は「上流 M5GFX 側に静的初期化が在った場合に取りこぼさない」ための
 *  保険であり、**空であることを期待している**（そう記録する）。
 */

#include <cstddef>
#include <new>

extern "C" {
#include <stdlib.h>
#include "p4shim.h"
}

extern "C" void	p4gfx_cxx_halt(const char *why);

/*
 *  ----------------------------------------------------------------
 *  停止（-fno-exceptions のため throw できない）
 *  ----------------------------------------------------------------
 *  **黙って nullptr を返して握り潰さない。** 理由を 1 行出してから止める。
 */
extern "C" void
p4gfx_cxx_halt(const char *why)
{
	p4shim_puts(why);
	for (;;) {
		/*  ここへ来たら復帰しない（原因は上の 1 行にある）  */
	}
}

/*
 *  ----------------------------------------------------------------
 *  operator new / delete → newlib ヒープ（P4 seam の target_heap）
 *  ----------------------------------------------------------------
 */
static void *
cxx_alloc(std::size_t size)
{
	/*  size==0 でも 1 バイト確保して一意な非 NULL を返す（規格要件）  */
	if (size == 0U) {
		size = 1U;
	}

	void	*p = malloc(size);

	if (p == nullptr) {
		p4shim_put_kv("P4GFX operator new: out of memory size", (uint32_t) size);
		p4gfx_cxx_halt("P4GFX FATAL: operator new failed");
	}
	return p;
}

void *operator new(std::size_t size)			{ return cxx_alloc(size); }
void *operator new[](std::size_t size)			{ return cxx_alloc(size); }

void *operator new(std::size_t size, const std::nothrow_t &) noexcept
{
	return malloc((size == 0U) ? 1U : size);
}
void *operator new[](std::size_t size, const std::nothrow_t &) noexcept
{
	return malloc((size == 0U) ? 1U : size);
}

void operator delete(void *p) noexcept			{ free(p); }
void operator delete[](void *p) noexcept		{ free(p); }

/*  サイズ付き delete（C++14。GCC 14 は _ZdlPvj/_ZdaPvj を要求する）  */
void operator delete(void *p, std::size_t) noexcept		{ free(p); }
void operator delete[](void *p, std::size_t) noexcept	{ free(p); }

void operator delete(void *p, const std::nothrow_t &) noexcept	{ free(p); }
void operator delete[](void *p, const std::nothrow_t &) noexcept	{ free(p); }

/*
 *  ----------------------------------------------------------------
 *  純粋仮想関数呼び出し・静的初期化ガード
 *  ----------------------------------------------------------------
 *  `-fno-threadsafe-statics` でも `__cxa_pure_virtual` は要る場合がある。
 *  **黙って return しない**（そこへ来た時点で vtable が壊れている）。
 */
extern "C" void
__cxa_pure_virtual(void)
{
	p4gfx_cxx_halt("P4GFX FATAL: __cxa_pure_virtual");
}

extern "C" int
__cxa_atexit(void (*)(void *), void *, void *)
{
	/*
	 *  静的オブジェクトのデストラクタ登録。本 seam は終了しないので
	 *  **登録しない**（0 = 成功として振る舞う）。呼ばれた事実は数える。
	 */
	extern volatile unsigned int	p4gfx_n_cxa_atexit;

	p4gfx_n_cxa_atexit++;
	return 0;
}

volatile unsigned int	p4gfx_n_cxa_atexit = 0U;

/*
 *  ----------------------------------------------------------------
 *  グローバル/静的 C++ コンストラクタ実行（.init_array + .ctors）
 *  ----------------------------------------------------------------
 *  リンカ定義シンボルは `esp/p4gfx/ldfrag/p4_dram_extra.ld` が作る。
 *  **空（start==end）なら何もしない。**
 */
extern "C" {

typedef void (*p4gfx_init_fn_t)(void);

extern p4gfx_init_fn_t	__init_array_start[];
extern p4gfx_init_fn_t	__init_array_end[];
extern p4gfx_init_fn_t	__ctors_start[];
extern p4gfx_init_fn_t	__ctors_end[];

volatile unsigned int	p4gfx_n_init_array = 0U;
volatile unsigned int	p4gfx_n_ctors = 0U;

void
p4gfx_run_init_array(void)
{
	/*  .init_array: 前方（規格順）  */
	for (p4gfx_init_fn_t *p = __init_array_start; p < __init_array_end; ++p) {
		p4gfx_n_init_array++;
		if (*p != nullptr) {
			(*p)();
		}
	}
	/*  .ctors: 後方（GCC の逆順規約。crtend の __do_global_ctors_aux と同じ向き） */
	for (p4gfx_init_fn_t *p = __ctors_end; p-- > __ctors_start; ) {
		p4gfx_n_ctors++;
		if (*p != nullptr) {
			(*p)();
		}
	}
}

} /* extern "C" */
