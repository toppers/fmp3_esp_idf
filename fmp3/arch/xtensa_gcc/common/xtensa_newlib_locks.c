/*
 *  newlib の malloc/free をコア間で排他する（Xtensa・FMP3 SMP 用）
 *
 *  段10（AC: 非公開作業記録/20260805-dcre-stage10-xcore-lock/AC.md）。
 *  設計の手本は P4 の `esp32_p4/wifi_p4_module/os_adapter/fmp3_newlib_locks.c`
 *  （RISC-V。AMO ＋ ローカル割込み禁止 ＋ 再入深度）。本ファイルはそれを
 *  Xtensa（`s32c1i`）へ移したものである。
 *
 *  ============================================================
 *  なぜ要るか（実測 2026-08-05。推測ではない）
 *  ============================================================
 *  本ツールチェーンの newlib は malloc の臨界区間を
 *      `__malloc_lock` → `__retarget_lock_acquire_recursive`
 *  へ委譲するが、**その実体は `entry a1,32; retw.n` ＝完全な no-op** である
 *  （逆アセンブル実測）。⇒ 排他は「弱い」のではなく **無い**。
 *
 *  1 コア構成では割込み禁止すら要らない（プリエンプションはあるが、
 *  malloc の臨界区間で切り替わっても壊れない…わけではないが、本ポートの
 *  1 コア構成は現に壊れていない）。**2 コアにした瞬間に壊れる**ことを
 *  `fmp3/app/xcore_malloc_probe` で実演した（N-1）:
 *      4 run 中 3 run がハング、1 run が `_free_r`（nano-mallocr.c:478）での
 *      LoadStoreError。freelist のリンク欄に他コアのデータパターンが入っていた。
 *      同じ probe を 1 コアで走らせると 200 周回を完走する（positive control）。
 *
 *  ============================================================
 *  `core_cas()` の不変条件を満たすこと（chip_kernel_impl.h 91-108）
 *  ============================================================
 *  `s32c1i` は `SCOMPARE1` を使うが、本ポートはその退避をしていない。
 *  そのためヘッダに「新規呼出しを足すなら、必ず
 *    (a) PS.INTLEVEL=15 か (b) 割込みエントリの INTENABLE=0
 *  の文脈であることを確認せよ」という**不変条件**が明記されている。
 *
 *  本ファイルは **CAS の前に必ず `SIL_LOC_INT()`（＝`rsil 15`）を実行する**
 *  ことで (a) を満たす。⇒ 判定 2 `xmlk_invariant` は
 *  **逆アセンブルで `rsil ...,15` が `s32c1i` より前に在ること**で確認する。
 *
 *  ============================================================
 *  有効化の条件
 *  ============================================================
 *  - `TNUM_PRCID >= 2` のときだけ実体を持つ（1 コア構成では**空の翻訳単位**）。
 *  - さらにビルド側の opt-in（`A1_XCORE_MALLOC_LOCK`）でのみリンクされる。
 *    2 段にした理由は RESULT.md の「AC からの逸脱」に書いた。要点は
 *    **現在 2 コアの構成（seam-*-smp）は malloc を 1 バイトもリンクしない**ので、
 *    そこへ本ファイルを無条件に足すと **機能上の利得ゼロで golden が動く**こと。
 */

#include <kernel_impl.h>

#if TNUM_PRCID >= 2

#include <sil.h>
#include <stdint.h>

struct _reent;
typedef struct __lock *	_LOCK_T_COMPAT;

/*
 *  ロック語（0=空き、非 0=取得者の PRID+1）。
 *  内蔵 SRAM（.bss）に置くこと＝コア間コヒーレント（design.md 0 節）。
 */
static volatile uint32_t	xnl_lock_word;
static uint32_t				xnl_lock_depth;
static uint32_t				xnl_saved_ps;

/*
 *  CAS。2026-08-06（フェーズ1 1-3）: 実体を `xtensa_cas.h` の
 *  `xtensa_core_cas()` へ1本化した（カーネル内部シンボルへ依存しない、
 *  という本ファイルの既存方針が、そのまま共有ヘッダの設置条件でもある）。
 */
#include <xtensa_cas.h>

static inline bool_t
xnl_cas(volatile uint32_t *p, uint32_t cmp, uint32_t newv)
{
	return xtensa_core_cas(p, cmp, newv);
}

static inline uint32_t
xnl_me(void)
{
	uint32_t	id;

	Asm("rsr.prid %0" : "=a"(id));
	return(id + 1U);			/*  0 を「空き」に使うので必ず非 0 にする  */
}

/*
 *  取得（再入可能）
 *
 *  順序は P4 と同じ: **ローカル割込み禁止 → CAS**。
 *  この順序でなければ `core_cas` の不変条件 (a) を満たせない。
 */
static void
xnl_acquire(void)
{
	uint32_t	me = xnl_me();
	uint32_t	saved;
	SIL_PRE_LOC;

	SIL_LOC_INT();				/*  rsil 15。ここから自コアの割込みは止まる  */
	saved = TOPPERS_locked;

	if (xnl_lock_word == me) {
		/*  同一コアからの再入: 深度だけ増やす（PS は最初の取得時のものを保つ）  */
		xnl_lock_depth++;
		SIL_UNL_INT();
		return;
	}

	while (!xnl_cas(&xnl_lock_word, 0U, me)) {
		/*
		 *  他コアが保持中。**自コアの割込みは止めたまま**回す（P4 と同じ）。
		 *  保持側も割込み禁止で走っているので、待ちは有界である。
		 */
	}
	xnl_lock_depth = 1U;
	xnl_saved_ps = saved;		/*  最外周の PS を憶えておく  */
}

static void
xnl_release(void)
{
	SIL_PRE_LOC;

	if (xnl_lock_depth > 1U) {
		xnl_lock_depth--;
		return;
	}
	xnl_lock_depth = 0U;
	TOPPERS_locked = xnl_saved_ps;
	Asm("memw" ::: "memory");
	xnl_lock_word = 0U;
	SIL_UNL_INT();				/*  最外周でのみ PS を戻す  */
}

/*
 *  ============================================================
 *  リンク時差替え（`--wrap`）
 *  ============================================================
 *  libc の `__malloc_lock` / `__retarget_lock_*_recursive` は
 *  **weak ではない強シンボル** なので同名で上書きすると multiple definition に
 *  なる（P4 が RISC-V で実測。本ポートでも `nm` で `T` を確認済み）。
 *  ⇒ `--wrap` で呼出し側を差し替える。
 *
 *  どちらの層を wrap するかはビルド側のマクロで選ぶ（両方を実測して決める）:
 *    XNL_WRAP_LAYER=1 … `__malloc_lock` / `__malloc_unlock`（malloc だけ）
 *    XNL_WRAP_LAYER=2 … `__retarget_lock_{acquire,release}_recursive`
 *                        （malloc に加え stdio 等 retarget lock 全般）
 */
#ifndef XNL_WRAP_LAYER
#define XNL_WRAP_LAYER	1
#endif

#if XNL_WRAP_LAYER == 1

void	__wrap___malloc_lock(struct _reent *r);
void	__wrap___malloc_unlock(struct _reent *r);

void
__wrap___malloc_lock(struct _reent *r)
{
	(void) r;
	xnl_acquire();
}

void
__wrap___malloc_unlock(struct _reent *r)
{
	(void) r;
	xnl_release();
}

#elif XNL_WRAP_LAYER == 2

void	__wrap___retarget_lock_acquire_recursive(_LOCK_T_COMPAT lock);
void	__wrap___retarget_lock_release_recursive(_LOCK_T_COMPAT lock);

void
__wrap___retarget_lock_acquire_recursive(_LOCK_T_COMPAT lock)
{
	(void) lock;
	xnl_acquire();
}

void
__wrap___retarget_lock_release_recursive(_LOCK_T_COMPAT lock)
{
	(void) lock;
	xnl_release();
}

#else
#error XNL_WRAP_LAYER は 1 か 2
#endif

/*
 *  再入の検査に使う（判定 6 `xmlk_reentrant`）。
 *  試験用の読み出し口であって、排他の一部ではない。
 */
uint32_t
xnl_probe_depth(void)
{
	return(xnl_lock_depth);
}

#endif /* TNUM_PRCID >= 2 */
