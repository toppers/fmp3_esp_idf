/*
 *  クロスコア malloc 排他の probe（本体）
 *
 *  段10 N-1（AC: 非公開作業記録/20260805-dcre-stage10-xcore-lock/AC.md）。
 *
 *  【何を確かめるか】
 *  本ポートの newlib malloc/free は **コア間で無保護**である（実測 2026-08-05）:
 *    (1) `__malloc_lock`/`__malloc_unlock` のリターゲットが repo に 1 つも無い
 *        （grep ヒット 0）⇒ newlib の freelist は排他されていない
 *    (2) `_sbrk`（m5/shim/m5_libcxx_glue.c:155）はバンプアロケータで、
 *        `m5_sbrk_top` の更新に一切のロックが無い
 *  本 probe はこの 2 つを**そのままの形で**持ち（下の `_sbrk` は m5 版の写し・
 *  無保護のまま）、2 コアから malloc/free を叩いて壊れるかを見る。
 *
 *  【判定器を疑うための positive control】
 *  「壊れた」が本物か probe 自身の誤りかを分けるため、`XMLK_SINGLE=1` で
 *  PRC2 の作業を止めた腕を用意した。**競合が無いのに落ちるなら、
 *  落ちているのは probe である。**
 *
 *  【出力規約】段9 の dynisr_probe に合わせる。
 *    判定 1 行 = "XMLK <判定名>=PASS|FAIL"、最後に "XMLK_RESULT ALL=..."。
 *    進捗 = "XMLK hb core=N round=M"（ハングと実行中を分けるため）。
 *    syslog の可変引数は 5 個上限。ここでは 3 個までしか使わない。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>
#include <stdlib.h>
#include <stddef.h>
#include <sys/types.h>
#include <reent.h>
#include "xcore_malloc_probe.h"

/*
 *  ============================================================
 *  _sbrk（newlib malloc の下地）— m5/shim/m5_libcxx_glue.c:155 の写し
 *  ============================================================
 *  **無保護のまま**にしてある。m5 の実物がそうだからである
 *  （`m5_sbrk_top` の更新に排他が無い）。ここに勝手にロックを足すと
 *  「実物では壊れるのに probe では壊れない」という**偽の安心**を作る。
 *
 *  アリーナ直後に番兵（guard）を置き、はみ出しを検出できるようにした。
 */
static unsigned char	xmlk_arena[XMLK_ARENA_SIZE] __attribute__((aligned(8)));
static unsigned char	xmlk_guard[XMLK_GUARD_SIZE];
static size_t			xmlk_sbrk_top;
static volatile uint_t	xmlk_sbrk_ncall;
static volatile uint_t	xmlk_sbrk_nfail;

void *
_sbrk(ptrdiff_t incr)
{
	size_t	prev = xmlk_sbrk_top;

	xmlk_sbrk_ncall++;
	if (incr < 0) {
		return((void *) -1);			/*  縮小は受け付けない（m5 版と同じ）  */
	}
	if (prev + (size_t) incr > XMLK_ARENA_SIZE) {
		xmlk_sbrk_nfail++;
		return((void *) -1);			/*  アリーナ枯渇  */
	}
	xmlk_sbrk_top = prev + (size_t) incr;
	return((void *) &xmlk_arena[prev]);
}

/*
 *  newlib の syscall スタブ（最小限）。
 *  手本: m5/shim/m5_libcxx_glue.c:234-258。ここでは stdout も黙殺する
 *  （本 probe の出力は syslog を使うため。stdio を動かすとアリーナを食う）。
 */
ssize_t	_write(int fd, const void *buf, size_t count)
{ (void) fd; (void) buf; return((ssize_t) count); }

ssize_t	_read(int fd, void *buf, size_t count)
{ (void) fd; (void) buf; (void) count; return(0); }

int		_close(int fd)						{ (void) fd; return(-1); }
int		_lseek(int fd, int o, int w)		{ (void) fd; (void) o; (void) w; return(-1); }
int		_fstat(int fd, void *st)			{ (void) fd; (void) st; return(-1); }

/*
 *  `__getreent`（newlib が「今のスレッドの _reent」を引く口）
 *
 *  **weak** にしてある。S3 は `fmp3/arch/xtensa_gcc/esp32s3/chip_rom_libc.c` が
 *  強い実体を持つのでそちらが勝つ。LX6（esp32）は arch 層に `chip_rom_libc.c` が
 *  無く、実体は `m5/shim/m5_rom_libc_esp32.c` にあるが **smp seam 構成は m5 を
 *  リンクしない**ため未定義参照になる（実測: `undefined reference to __getreent`）。
 *  ⇒ probe 側で最小の実体を weak で供給する。
 *
 *  **両コアが同じ `_reent` を共有する**のは意図どおりである——本 probe が
 *  試しているのは「1 つのヒープを 2 コアで叩く」ことだからである。
 */
static struct _reent	xmlk_reent;

struct _reent *__getreent(void) __attribute__((weak));
struct _reent *
__getreent(void)
{
	return(&xmlk_reent);
}

/*
 *  ============================================================
 *  ロック（N-2 用の枠。XMLK_LOCK=0 の本フェーズでは何もしない）
 *  ============================================================
 *  中身は N-2 で入れる。ここで空にしてあるのは意図であって未完成ではない。
 */
/*
 *  ロックは probe の中には無い。実体は
 *    `fmp3/arch/xtensa_gcc/common/xtensa_newlib_locks.c` に在り、
 *    `--wrap` で **newlib の内側**（`_malloc_r`/`_free_r` の臨界区間）へ
 *    差し込まれる。⇒ probe 側の malloc/free 呼出しは**素のまま**でよい。
 *  これは重要な性質である: アプリが「ロックを取る」ことを覚える必要がない。
 */
#define XMLK_ENTER()	do { } while (0)
#define XMLK_LEAVE()	do { } while (0)

#if XMLK_LOCK
/*
 *  再入の検査（判定 6 `xmlk_reentrant`）。
 *  `--wrap` が効いているので、ここでの `__malloc_lock` 呼出しは
 *  `__wrap___malloc_lock`（層 1）または `__malloc_lock` 経由で
 *  `__wrap___retarget_lock_acquire_recursive`（層 2）へ届く。
 *  どちらの層でも「同一コアから 2 回取れて、2 回返すと 0 に戻る」ことを見る。
 */
extern uint32_t	xnl_probe_depth(void);
extern void		__malloc_lock(struct _reent *r);
extern void		__malloc_unlock(struct _reent *r);

static bool_t
reentrancy_ok(void)
{
	uint32_t	d0, d1, d2, d3, d4;

	d0 = xnl_probe_depth();			/*  0 のはず  */
	__malloc_lock(NULL);
	d1 = xnl_probe_depth();			/*  1  */
	__malloc_lock(NULL);
	d2 = xnl_probe_depth();			/*  2（再入）  */
	__malloc_unlock(NULL);
	d3 = xnl_probe_depth();			/*  1  */
	__malloc_unlock(NULL);
	d4 = xnl_probe_depth();			/*  0（最外周で解放）  */

	syslog_3(LOG_NOTICE, "XMLK depth %d->%d->%d", (int_t) d0, (int_t) d1, (int_t) d2);
	syslog_2(LOG_NOTICE, "XMLK depth ->%d->%d", (int_t) d3, (int_t) d4);

	return((bool_t)((d0 == 0U) && (d1 == 1U) && (d2 == 2U)
					&& (d3 == 1U) && (d4 == 0U)));
}
#endif /* XMLK_LOCK */

/*
 *  ============================================================
 *  観測量
 *  ============================================================
 */
typedef struct {
	volatile uint_t	n_alloc;		/*  malloc が非 NULL を返した回数  */
	volatile uint_t	n_null;			/*  malloc が NULL を返した回数  */
	volatile uint_t	n_corrupt;		/*  検証でパターンが壊れていた回数  */
	volatile uint_t	n_overlap;		/*  相手コアのパターンが見えた回数（内数）  */
	volatile uint_t	round;			/*  進捗（ハートビート用）  */
	volatile bool_t	done;			/*  周回を終えた  */
} XMLK_STAT;

static XMLK_STAT	stat1, stat2;

/*  乱数（コアごとに独立。ROM rand() は使わない＝ROM 経路の交絡を避ける）  */
static uint32_t
lcg(uint32_t *s)
{
	*s = (*s * 1103515245U) + 12345U;
	return((*s >> 16) & 0x7fffU);
}

/*  競合の窓を広げるための短い足踏み（サービスコールを呼ばない）  */
static void
spin_a_bit(uint_t n)
{
	volatile uint_t	i;

	for (i = 0U; i < n; i++) {
	}
}

/*
 *  1 コア分の作業本体。
 *
 *  各ブロックへ「自分のコア印」を敷き詰め、少し待ってから読み返す。
 *  読み返しで壊れていれば、**そのブロックは他コアと重なっていた**
 *  （＝ freelist か _sbrk が壊れた）ことになる。
 *  相手コアの印が見えた場合は `n_overlap` にも数える（重なりの直接証拠）。
 */
static void
work(uint_t core, XMLK_STAT *st)
{
	void		*blk[XMLK_NBLK];
	size_t		sz[XMLK_NBLK];
	uint32_t	seed = 0x1234U + core;
	uint8_t		mine = (uint8_t)(0xA0U + core);
	uint8_t		other = (uint8_t)(0xA0U + ((core == 1U) ? 2U : 1U));
	uint_t		r, i, j;

	for (r = 0U; r < XMLK_ROUNDS; r++) {
		st->round = r;

		for (i = 0U; i < XMLK_NBLK; i++) {
			sz[i] = XMLK_MINSZ
					+ (size_t)(lcg(&seed) % (XMLK_MAXSZ - XMLK_MINSZ + 1U));
			XMLK_ENTER();
			blk[i] = malloc(sz[i]);
			XMLK_LEAVE();
			if (blk[i] == NULL) {
				st->n_null++;
			}
			else {
				st->n_alloc++;
				for (j = 0U; j < sz[i]; j++) {
					((uint8_t *) blk[i])[j] = mine;
				}
			}
		}

		/*  競合の窓を広げる（相手コアが同じ領域を触る余地を作る）  */
		spin_a_bit(200U);

		for (i = 0U; i < XMLK_NBLK; i++) {
			if (blk[i] != NULL) {
				bool_t	bad = false;
				bool_t	sawother = false;

				for (j = 0U; j < sz[i]; j++) {
					uint8_t	v = ((uint8_t *) blk[i])[j];

					if (v != mine) {
						bad = true;
						if (v == other) {
							sawother = true;
						}
					}
				}
				if (bad) {
					st->n_corrupt++;
					if (sawother) {
						st->n_overlap++;
					}
				}
				XMLK_ENTER();
				free(blk[i]);
				XMLK_LEAVE();
			}
		}

		if ((r % 50U) == 0U) {
			syslog_2(LOG_NOTICE, "XMLK hb core=%d round=%d",
					 (int_t) core, (int_t) r);
		}
	}
	st->done = true;
}

/*
 *  番兵の検査（_sbrk がアリーナをはみ出していないか）
 */
static bool_t
guard_intact(void)
{
	uint_t	i;

	for (i = 0U; i < XMLK_GUARD_SIZE; i++) {
		if (xmlk_guard[i] != (unsigned char) XMLK_GUARD_BYTE) {
			return(false);
		}
	}
	return(true);
}

static uint_t	n_pass, n_fail;

static void
judge(const char *name, bool_t ok)
{
	if (ok) {
		n_pass++;
		syslog_1(LOG_NOTICE, "XMLK %s=PASS", (intptr_t) name);
	}
	else {
		n_fail++;
		syslog_1(LOG_NOTICE, "XMLK %s=FAIL", (intptr_t) name);
	}
}

/*
 *  PRC2 側。作業して done を立てるだけ（報告は PRC1 が行う）。
 */
void
task_core2(EXINF exinf)
{
	(void) exinf;
#if XMLK_SINGLE
	/*  positive control: 競合を作らない。働かないことが仕様である  */
	syslog_0(LOG_NOTICE, "XMLK core2 idle (XMLK_SINGLE=1: positive control)");
	stat2.done = true;
#else
	work(2U, &stat2);
#endif
	(void) slp_tsk();
}

/*
 *  PRC1 側。自分の作業のあと、core2 の完了を**有界で**待って報告する。
 */
void
task_core1(EXINF exinf)
{
	uint_t	waited = 0U;
	bool_t	core2_finished;

	(void) exinf;

	{
		uint_t	i;

		for (i = 0U; i < XMLK_GUARD_SIZE; i++) {
			xmlk_guard[i] = (unsigned char) XMLK_GUARD_BYTE;
		}
	}

	syslog_2(LOG_NOTICE, "XMLK probe start (lock=%d single=%d)",
			 (int_t) XMLK_LOCK, (int_t) XMLK_SINGLE);
	syslog_2(LOG_NOTICE, "XMLK cfg rounds=%d nblk=%d",
			 (int_t) XMLK_ROUNDS, (int_t) XMLK_NBLK);

	work(1U, &stat1);

	/*  core2 を有界で待つ（終わらなければハング＝それ自体が観測）  */
	while (!stat2.done && (waited < 600U)) {
		(void) dly_tsk(10U);
		waited++;
	}
	core2_finished = stat2.done;

	syslog_3(LOG_NOTICE, "XMLK core1 alloc=%d null=%d corrupt=%d",
			 (int_t) stat1.n_alloc, (int_t) stat1.n_null,
			 (int_t) stat1.n_corrupt);
	syslog_3(LOG_NOTICE, "XMLK core2 alloc=%d null=%d corrupt=%d",
			 (int_t) stat2.n_alloc, (int_t) stat2.n_null,
			 (int_t) stat2.n_corrupt);
	syslog_2(LOG_NOTICE, "XMLK overlap core1=%d core2=%d",
			 (int_t) stat1.n_overlap, (int_t) stat2.n_overlap);
	syslog_3(LOG_NOTICE, "XMLK sbrk ncall=%d nfail=%d top=%d",
			 (int_t) xmlk_sbrk_ncall, (int_t) xmlk_sbrk_nfail,
			 (int_t) xmlk_sbrk_top);
	syslog_2(LOG_NOTICE, "XMLK progress core1=%d core2=%d",
			 (int_t) stat1.round, (int_t) stat2.round);

	/*
	 *  判定（これは「壊れていないこと」を PASS とする向きである。
	 *  N-1 では **FAIL が出ることを期待している**）
	 */
	judge("xmlk_core2_finished", core2_finished);
	judge("xmlk_no_corrupt",
		  (bool_t)((stat1.n_corrupt == 0U) && (stat2.n_corrupt == 0U)));
	judge("xmlk_no_null",
		  (bool_t)((stat1.n_null == 0U) && (stat2.n_null == 0U)));
	judge("xmlk_guard_intact", guard_intact());
#if XMLK_LOCK
	judge("xmlk_reentrant", reentrancy_ok());
#endif

	/*
	 *  段11 判定2（`h3_exposure`）: ROM newlib のバンプアロケータが
	 *  **この 2 コア run で実際に踏まれたか**を観測する。
	 *  静的な呼び出しグラフでは辿れない（ROM の syscall stub table 経由）ので
	 *  実行時に数えるしかない。既定では計装ごと消える。
	 */
#ifdef CHIP_ROM_LIBC_PROBE
	{
		extern size_t	chip_rom_libc_bump_used(void);
		extern uint32_t	chip_rom_libc_bump_ncall(void);
		extern uint32_t	chip_rom_libc_bump_prid(uint_t i);

		syslog_2(LOG_NOTICE, "XMLK rombump ncall=%d used=%d",
				 (int_t) chip_rom_libc_bump_ncall(),
				 (int_t) chip_rom_libc_bump_used());
		syslog_2(LOG_NOTICE, "XMLK rombump prid0=0x%x prid1=0x%x",
				 (int_t) chip_rom_libc_bump_prid(0U),
				 (int_t) chip_rom_libc_bump_prid(1U));

		/*
		 *  positive control: 意図的に 1 回踏み、検出器が発火することを示す。
		 *  これが出なければ、上の ncall=0 は「踏まれなかった」の証拠にならない。
		 */
#ifdef CHIP_ROM_LIBC_SELFTEST
		{
			extern void	chip_rom_libc_bump_selftest(void);

			syslog_0(LOG_NOTICE, "XMLK rombump selftest: 意図的に 1 回踏む");
			chip_rom_libc_bump_selftest();
			syslog_2(LOG_NOTICE, "XMLK rombump after-selftest ncall=%d used=%d",
					 (int_t) chip_rom_libc_bump_ncall(),
					 (int_t) chip_rom_libc_bump_used());
		}
#endif /* CHIP_ROM_LIBC_SELFTEST */
	}
#endif /* CHIP_ROM_LIBC_PROBE */

	if (n_fail == 0U) {
		syslog_1(LOG_NOTICE, "XMLK_RESULT ALL=PASS pass=%d", (int_t) n_pass);
	}
	else {
		syslog_2(LOG_NOTICE, "XMLK_RESULT ALL=FAIL pass=%d fail=%d",
				 (int_t) n_pass, (int_t) n_fail);
	}
	syslog_0(LOG_NOTICE, "XMLK probe end");

	(void) slp_tsk();
}
