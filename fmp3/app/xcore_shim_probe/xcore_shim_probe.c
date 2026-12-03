/*
 *  クロスコア `SHIM_LOCK` 排他の probe（本体）
 *
 *  段12。判定表は 非公開作業記録/20260805-dcre-stage12-shim-lock/AC.md の 2 節。
 *
 *  本 probe は**本物の esp/shim/esp_shim.c をリンクする**（AC 0-3 の道 (a)）。
 *  replica ではないので、ここで壊れるなら壊れているのは製品のシムである。
 *
 *  検出の考え方（段10 と同じ形）:
 *   - 各コアは自分の印（core id 由来のバイト）をブロック全体へ書き、
 *     しばらく他の仕事をしてから読み返す。**他コアの印が読めたら重なり**である
 *     ＝自由リストが壊れて同じ領域が 2 度配られた、の直接証拠。
 *   - `esp_shim_malloc` が NULL を返した回数も数える（枯渇と破壊の区別のため）。
 *   - ハングもあり得るのでハートビートを出す。
 */

#include <kernel.h>
#include <t_syslog.h>
#include "xcore_shim_probe.h"

/*  esp/shim/esp_shim.h を include せず、使う 3 本だけを宣言する
 *  （probe を IDF のヘッダ世界から切り離すため）  */
extern void	*esp_shim_malloc(size_t size);
extern void	 esp_shim_free(void *ptr);
extern void	 esp_shim_heap_init_once(void);

/*
 *  `diag_event` は自前で置かない: `fmp3/target/esp32s3_devkitc_gcc/diag_recorder.c`
 *  が実体を持っており（libfmp3.a 経由）、スタブを書くと multiple definition に
 *  なる（実測）。**本物の診断経路がそのまま使われる。**
 */

/*
 *  esp_shim.cfg が CRE_TSK する タイマタスクの実体。
 *  本 probe はタイマ（G6）を叩かないので、起動しても何もしない実体を置く。
 *  esp_timer_shim.c を丸ごとリンクすると IDF のタイマ世界を引き込むため。
 */
void	esp_timer_shim_task(intptr_t exinf);
void
esp_timer_shim_task(intptr_t exinf)
{
	(void) exinf;
	(void) slp_tsk();
}

/*
 *  newlib の syscall スタブ。本ポートは OS レス相当でこれらを提供しないため、
 *  libc を引くと未定義になる（m5/shim/m5_libcxx_glue.c:234-258 と同じ顔ぶれ）。
 *  probe は stdio を使わないので、すべて最小の実体でよい。
 */
int		_close(int fd);
int		_fstat(int fd, void *st);
int		_getpid(void);
int		_kill(int pid, int sig);
int		_lseek(int fd, int off, int whence);
int		_read(int fd, void *buf, unsigned int n);
int		_write(int fd, const void *buf, unsigned int n);
void	_exit(int st);
void   *_sbrk(int incr);

int _close(int fd) { (void) fd; return(-1); }
int _fstat(int fd, void *st) { (void) fd; (void) st; return(-1); }
int _getpid(void) { return(1); }
int _kill(int pid, int sig) { (void) pid; (void) sig; return(-1); }
int _lseek(int fd, int off, int whence)
{ (void) fd; (void) off; (void) whence; return(-1); }
int _read(int fd, void *buf, unsigned int n)
{ (void) fd; (void) buf; (void) n; return(0); }
int _write(int fd, const void *buf, unsigned int n)
{ (void) fd; (void) buf; return((int) n); }
void _exit(int st) { (void) st; for (;;) { } }

/*  newlib malloc 用の最小アリーナ（本 probe は esp_shim ヒープを叩くので
 *  ここは newlib 内部が使うだけ。m5_libcxx_glue.c:155 と同じバンプ形）  */
static unsigned char	xs_sbrk_arena[4096];
static unsigned int		xs_sbrk_top;
void *
_sbrk(int incr)
{
	unsigned int	prev = xs_sbrk_top;

	if ((incr < 0) || ((prev + (unsigned int) incr) > sizeof(xs_sbrk_arena))) {
		return((void *) -1);
	}
	xs_sbrk_top = prev + (unsigned int) incr;
	return((void *) &xs_sbrk_arena[prev]);
}

/*  ---- 記録（全部 volatile。2 コアで共有する） ---- */
static volatile uint_t	n_alloc[2];		/*  確保できた回数  */
static volatile uint_t	n_null[2];		/*  NULL が返った回数  */
static volatile uint_t	n_corrupt[2];	/*  読み返しで他コアの印を見た回数  */
static volatile uint_t	n_done[2];		/*  完走した周回数  */
static volatile bool_t	fin[2];			/*  作業を終えた  */

/*  各コアの印（0 と 1 で区別できる非 0 の値） */
#define MARK(core)		((unsigned char)(0xA1U + (core)))

/*
 *  ---- クロスコア排他（XSHIM_LOCK=1 のときだけ実体を持つ） ----
 *
 *  段10 の xtensa_newlib_locks.c と**同じ形**（自コア割込み禁止 → CAS →
 *  再入深度）。新しいプリミティブは作らない。この順序が chip_kernel_impl.h の
 *  core_cas の不変条件 (a)（PS.INTLEVEL=15 の下でのみ CAS）を自然に満たす。
 *
 *  本 probe では**呼出し側で囲う**（esp_shim.c を改変せずに、
 *  「クロスコア排他が在れば直る」ことを先に示すため）。
 *  esp_shim.c 本体への適用は、この実演が済んでから行う。
 */
#if XSHIM_LOCK
#include <xtensa_cas.h>		/* 2026-08-06（フェーズ1 1-3）: CAS実体を1本化 */

static volatile uint32_t	xs_word;	/*  0=空き、それ以外=保持者+1  */
static uint32_t				xs_depth;
static uint32_t				xs_saved;

static bool_t
xs_cas(volatile uint32_t *p, uint32_t cmp, uint32_t newv)
{
	return xtensa_core_cas(p, cmp, newv);
}

static uint32_t
xs_me(void)
{
	uint32_t	id;

	Asm("rsr.prid %0" : "=a"(id));
	return(id | 1U);
}

static void
xs_acquire(void)
{
	uint32_t	me = xs_me();
	uint32_t	ps;

	/*  先に自コアを閉じる（core_cas の不変条件 (a)）  */
	Asm("rsil %0, 15" : "=a"(ps) :: "memory");
	if (xs_word == me) {
		xs_depth++;				/*  同一コアからの再入  */
		Asm("wsr.ps %0; rsync" :: "a"(ps) : "memory");
		return;
	}
	while (!xs_cas(&xs_word, 0U, me)) {
		/*  他コアが保持中。自コアは閉じたままスピンする  */
	}
	xs_depth = 1U;
	xs_saved = ps;
}

static void
xs_release(void)
{
	uint32_t	ps;

	if (xs_depth > 1U) {
		xs_depth--;
		return;
	}
	ps = xs_saved;
	xs_depth = 0U;
	Asm("memw" ::: "memory");
	xs_word = 0U;
	Asm("wsr.ps %0; rsync" :: "a"(ps) : "memory");
}
#define XS_LOCK()		xs_acquire()
#define XS_UNLOCK()		xs_release()
#else
#define XS_LOCK()		((void) 0)
#define XS_UNLOCK()		((void) 0)
#endif /* XSHIM_LOCK */

/*  疑似乱数（コアごとに種を変える。実行順を揃えないため）  */
static uint32_t
lcg(uint32_t *s)
{
	*s = (*s * 1103515245U) + 12345U;
	return((*s >> 16) & 0x7fffU);
}

/*
 *  1 コア分の作業。core は 0（PRC1）か 1（PRC2）。
 */
static void
hammer(uint_t core)
{
	void		*blk[XSHIM_NBLK];
	uint32_t	 sz[XSHIM_NBLK];
	uint32_t	 seed = 0x1234U + (core * 0x5678U);
	uint_t		 r, i, j;
	unsigned char	mark = MARK(core);

	for (r = 0U; r < XSHIM_ROUNDS; r++) {
		/*  確保して自分の印で埋める  */
		for (i = 0U; i < XSHIM_NBLK; i++) {
			sz[i] = XSHIM_MINSZ
					+ (lcg(&seed) % (XSHIM_MAXSZ - XSHIM_MINSZ + 1U));
			XS_LOCK();
			blk[i] = esp_shim_malloc((size_t) sz[i]);
			XS_UNLOCK();
			if (blk[i] == NULL) {
				n_null[core]++;
				continue;
			}
			n_alloc[core]++;
			for (j = 0U; j < sz[i]; j++) {
				((unsigned char *) blk[i])[j] = mark;
			}
		}

		/*  他コアと重なる窓を作る（ここで相手が走る）  */
		for (i = 0U; i < 200U; i++) {
			Asm("nop" ::: "memory");
		}

		/*  読み返して検証 → 解放  */
		for (i = 0U; i < XSHIM_NBLK; i++) {
			if (blk[i] == NULL) {
				continue;
			}
			for (j = 0U; j < sz[i]; j++) {
				if (((unsigned char *) blk[i])[j] != mark) {
					n_corrupt[core]++;
					break;
				}
			}
			XS_LOCK();
			esp_shim_free(blk[i]);
			XS_UNLOCK();
		}
		n_done[core] = r + 1U;

		if (((r + 1U) % 50U) == 0U) {
			syslog_2(LOG_NOTICE, "XSHIM hb core=%d round=%d",
					 (int_t)(core + 1U), (int_t)(r + 1U));
		}
	}
	fin[core] = true;
}

static uint_t	n_pass, n_fail;

static void
judge(const char *name, bool_t ok)
{
	if (ok) {
		n_pass++;
		syslog_1(LOG_NOTICE, "XSHIM %s=PASS", name);
	}
	else {
		n_fail++;
		syslog_1(LOG_NOTICE, "XSHIM %s=FAIL", name);
	}
}

/*  PRC1: ヒープ初期化 → 自分の作業 → 相手を待って報告  */
void
task_core1(EXINF exinf)
{
	volatile uint_t	spin;

	(void) exinf;
	esp_shim_heap_init_once();

	syslog_2(LOG_NOTICE, "XSHIM probe start (lock=%d single=%d)",
			 (int_t) XSHIM_LOCK, (int_t) XSHIM_SINGLE);

	hammer(0U);

	/*  相手の完走を有界で待つ（終わらなければハングとして報告する）  */
	for (spin = 0U; (spin < 20000000U) && !fin[1]; spin++) {
	}

	syslog_2(LOG_NOTICE, "XSHIM core1 alloc=%d corrupt=%d",
			 n_alloc[0], n_corrupt[0]);
	syslog_2(LOG_NOTICE, "XSHIM core2 alloc=%d corrupt=%d",
			 n_alloc[1], n_corrupt[1]);
	syslog_2(LOG_NOTICE, "XSHIM null core1=%d core2=%d",
			 n_null[0], n_null[1]);
	syslog_2(LOG_NOTICE, "XSHIM done core1=%d core2=%d",
			 n_done[0], n_done[1]);

	judge("core1_complete", (bool_t)(n_done[0] == XSHIM_ROUNDS));
#if XSHIM_SINGLE
	judge("core2_idle", (bool_t)(n_done[1] == 0U));
#else
	judge("core2_complete", (bool_t)(fin[1] && (n_done[1] == XSHIM_ROUNDS)));
#endif
	judge("no_corruption",
		  (bool_t)((n_corrupt[0] == 0U) && (n_corrupt[1] == 0U)));
	judge("no_null", (bool_t)((n_null[0] == 0U) && (n_null[1] == 0U)));

	if (n_fail == 0U) {
		syslog_1(LOG_NOTICE, "XSHIM_RESULT ALL=PASS pass=%d", n_pass);
	}
	else {
		syslog_2(LOG_NOTICE, "XSHIM_RESULT ALL=FAIL pass=%d fail=%d",
				 n_pass, n_fail);
	}
	syslog_0(LOG_NOTICE, "XSHIM probe end");
	(void) slp_tsk();
}

/*  PRC2: 相手（PRC1）がヒープを初期化するのを待ってから作業する  */
void
task_core2(EXINF exinf)
{
	volatile uint_t	spin;

	(void) exinf;
#if XSHIM_SINGLE
	/*  positive control: PRC2 は働かない＝競合が起きない  */
	syslog_0(LOG_NOTICE, "XSHIM core2 idle (positive control)");
#else
	/*  PRC1 の heap_init_once より後に走り始めるための短い待ち  */
	for (spin = 0U; spin < 200000U; spin++) {
	}
	hammer(1U);
#endif
	(void) slp_tsk();
}
