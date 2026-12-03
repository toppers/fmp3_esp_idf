/*
 *  M5 表示スモーク（段階1/1-4）— 自己完結ヒープ＋abort（operator new/delete 写像先）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  なぜ本ファイルが要るか（1-4 の実測に基づく判断・design.md §3 からの逸脱と理由）：
 *    cxx_runtime.cpp の operator new/delete は esp_shim_malloc/esp_shim_free へ写る。
 *    design.md §3 は「写像先は既存 esp_shim ヒープ」を想定していたが、実 esp_shim ヒープ
 *    （esp/shim/esp_shim.c）は 2211 行あり、psa/crypto（mbedtls）・Wi-Fi 静的プール・
 *    diag_recorder 等 Wi-Fi サブシステム一式へ依存する。これを **Wi-Fi 非リンクの M5
 *    構成**に持ち込むと不適当な依存を大量に引き込む。かつ esp_shim.c は seam-s3-wifi/
 *    seam-s3-ble の golden に含まれるため、ヒープを切り出す改変は golden を壊すリスクが
 *    ある（本作業の不可触制約）。
 *    → 1-4 では M5 構成専用の自己完結ヒープをここに置く（内蔵SRAM上の静的アリーナ、
 *      first-fit、free で結合）。実 esp_shim ヒープとの統合（Wi-Fi 非依存な形でヒープを
 *      切り出す）は後続課題（1-5 以降）。1-3 の shim_arena.c（bump・free=no-op）より
 *      正しく、delete が実際に領域を回収する。
 *
 *  SMP 注意：本ヒープはコア間排他を持たない（グローバルロック無し）。M5 系タスクは
 *    コア0固定（SHIM_LOCK 規約、design.md §2）かつ本アプリは PRC1 の 1 タスクのみなので
 *    競合は起きない。多コアから同時確保する用途には使わないこと。
 *
 *  2026-08-05（段14）追記：**上の但し書きの前提は崩れた。**
 *    段13 が `seam-s3-m5` を `TNUM_PRCID=2` で起動し、コア1 でアプリタスクが走ることを
 *    実機で実証したため、「本アプリは PRC1 の 1 タスクのみ」は成り立たない。
 *    ⇒ 段14 でコア間排他（CAS スピンロック）を足した。**下の「段14」節を参照。**
 *    上の 3 行は当時の事実として**消さずに残す**（2026-08-05 まで正しかった）。
 *    排他は **`M5_HEAP_XCORE_LOCK` かつ `TNUM_PRCID >= 2` のときだけ**効く（既定 OFF）。
 *      ⇒ **既定のままでは依然として排他が無い。**多コアで使うなら opt-in すること。
 *    実証: NC は実機で `LoadProhibited`（結合走査で `next` が他コアのペイロード
 *    `0xc0c0c0c0` に化けていた）、FIX は 3000 周で両コア `corrupt=0`。
 *    記録: `非公開作業記録/20260805-dcre-stage14-m5heap-lock/RESULT.md`
 */

#include <stddef.h>
#include <stdint.h>

/*  ヒープサイズ（内蔵SRAM .bss 上）。M5 スモークの確保量は小さいが、実 M5GFX の
 *  ラインバッファ/フォント確保を見据えて 32KB 確保しておく。 */
/*
 *  2026-07-26: **実測に基づいて縮める**。既定は 16KiB。
 *  実測（p51・`free` の橋渡しを入れた後）: **high-water = 0x2450 = 9,296 バイト**。
 *  ⇒ 32KiB は **3.5 倍の過剰**だった。16KiB でも実測の 1.76 倍ある。
 *  縮めすぎは**黙って壊れない**——`[HEAP-M5] malloc 失敗(枯渇)回数` が
 *  そのまま検出器になる（実際、橋渡しを入れる前は 2 と出ていた）。
 *  なぜ縮めるか: DRAM が 276,224 バイトしかなく、無線を載せるには
 *  **252,839 バイト足りない**（`非公開作業記録/20260726-cores3-wireless-psram/README.md`）。
 *  机上で削れるものを実機の前に削る。
 */
#ifndef M5_HEAP_SIZE
#define M5_HEAP_SIZE	(16U * 1024U)
#endif

/*
 *  ヘッダは 16 バイト（2026-07-21 修正）。
 *    修正前は next/size/free の 12 バイトで、アリーナ先頭が 16B 整列でも
 *    **ペイロードの実効整列は 4B** にしかならなかった（ヘッダ 12B ぶんずれる。
 *    size を 16B 単位へ丸めていたので「ずれ幅は常に 12」＝どのブロックも 4B 整列）。
 *    にもかかわらず下の丸め処理には「16 バイト整列」というコメントが付いており、
 *    コメントが実態と食い違っていた。
 *    対処として pad を 1 ワード足してヘッダを 16B にし、**コメントどおり
 *    ペイロードが本当に 16B 整列する**ようにした（コメント側を 4B へ直すのでは
 *    なく実装側を合わせた）。理由：
 *      * operator new の写像先なので、C++ 的には最低でも alignof(max_align_t)
 *        （Xtensa では 8）を満たすべきで、4B は規格上の潜在バグである
 *        （long long/double を含む型を new した場合。Xtensa LX7 は
 *         非整列でもトラップしないため現行バグではない）。
 *      * 段階1では DMA を使わない方針（_cfg.dma_channel=0＝CPU FIFO 経路）だが、
 *        将来 DMA バッファを本ヒープから取る場合の 16B 要件を先に満たしておく。
 *    コストは 1 ブロックあたり 4 バイト（32KB アリーナに対し無視できる）。
 */
typedef struct m5_block {
	struct m5_block   *next;	/* 次ブロック（アドレス昇順） */
	uint32_t			size;	/* ペイロードバイト数（ヘッダ除く） */
	uint32_t			free;	/* 1=空き, 0=使用中 */
	uint32_t			pad;	/* ヘッダを 16B にしペイロードを 16B 整列させる */
} m5_block_t;

#define M5_HDR	((uint32_t) sizeof(m5_block_t))

/*
 *  M5_USE_ESP_SHIM（2026-07-28・段階1(a)・設計 (H-β)）: **自己完結ヒープを畳む**。
 *
 *  【なぜ】m5＋Wi-Fi の合成構成では `esp/shim` が `esp_shim_malloc`/`esp_shim_free`/
 *  `abort` を定義するので多重定義になる。かつ**ヒープを 2 つ持つ意味が無い**——
 *  記憶域が 1 つなら枯渇検出器も 1 つで済み、「どちらのヒープが枯れたか」という
 *  余計な場合分けが消える（設計 §3-1 の (H-β)）。
 *  ⇒ 合成構成では `m5_heap`(16,384 B) を落とし、`esp/shim` の `heap_area` に一本化する。
 *
 *  本ファイル冒頭の但し書き（「実 esp_shim ヒープとの統合は後続課題（1-5 以降）」）は
 *  **ここで果たされる**。
 */
#ifndef M5_USE_ESP_SHIM

static uint8_t		m5_heap[M5_HEAP_SIZE] __attribute__((aligned(16)));
static m5_block_t   *m5_head = NULL;

/*
 *  ------------------------------------------------------------------
 *  S5（2026-07-21）：high-water 計装
 *  ------------------------------------------------------------------
 *  【なぜ要るか】段階1 では OOM か否かを abort() が呼ばれたときにしか読めなかった。
 *    ＝**枯渇しなかった run では余裕がどれだけあったのか全く分からない**。
 *    実機 run の回数が厳しく制限されている（AXP2101 再初期化を伴うため原則 2 回）
 *    以上、「今回は落ちなかった」ではなく「ピークで何バイト使い、何バイト余った」を
 *    1 run で持ち帰らなければならない。
 *
 *  このヒープ（esp_shim_malloc / operator new の写像先・32KB）は
 *    m5_libcxx_glue.c の `_sbrk` アリーナ（newlib malloc 用・32KB）とは
 *    **完全に別のアリーナ**である。両方を別々に報告する（混同禁止。
 *    CONTINUATION.md §5-4）。
 *
 *  used は「ヘッダ込みで確保に取られたバイト数」。分割の都合で丸めが入るので、
 *  要求バイト数の総和とは一致しない（一致させると実際の消費を過小評価する）。
 */
static uint32_t		m5_heap_used;		/* 現在使用中（ヘッダ込み） */
static uint32_t		m5_heap_used_hw;	/* そのピーク＝high-water */
static uint32_t		m5_heap_nalloc;		/* 確保成功回数 */
static uint32_t		m5_heap_nfail;		/* 確保失敗（枯渇）回数 */
static uint32_t		m5_heap_nfree;		/* 解放回数 */

/*
 *  ==========================================================================
 *  段14（2026-08-05）: コア間排他（H6）
 *  ==========================================================================
 *  AC: 非公開作業記録/20260805-dcre-stage14-m5heap-lock/AC.md
 *
 *  本ファイル冒頭の但し書き（「本ヒープはコア間排他を持たない…多コアから同時確保
 *  する用途には使わないこと」）は **2026-08-05 まで正しかった**。段13 が
 *  `seam-s3-m5` を `TNUM_PRCID=2` で起動し、**コア1 でアプリタスクが走ることを
 *  実機で実証した**ため、「本アプリは PRC1 の 1 タスクのみ」という前提が崩れた。
 *  ⇒ 但し書きは消さない（当時の事実として残す）。ここで**前提が崩れた日付と
 *    何を足したか**を書く。
 *
 *  形は段12（`esp/shim/esp_shim.c` の `SHIM_LOCK`）と同一:
 *    自コア割込み禁止（`PS.INTLEVEL=15`）→ CAS スピンロック → 解放は逆順。
 *  この順序が `core_cas` の不変条件（`chip_kernel_impl.h:91-108`: SCOMPARE1 を
 *  退避していないので呼出しは全割込みマスク下でなければならない）を満たす。
 *
 *  **臨界区間はフリーリストの操作だけに絞る。**計装（`m5_mark_u32` →
 *    `m5_log_now` → UART/USJ への 1 文字出力）は**外に置く**。
 *    理由: ロックを保持したまま UART へ出すと、保持側が割込みを閉じたまま
 *    数百 µs〜ms 級で滞留し、(a) 他コアのスピン待ちが伸び、(b) tick を落としうる。
 *    これは「速いから」ではなく「**割込みを閉じている時間の上限**」の問題である。
 *
 *  **`abort()` にはロックを掛けない**（意図的）。abort は既に死んでいる経路で、
 *    もしロック保持中のコアが死んでいたら abort 自身が永久にスピンして
 *    **最後の診断出力すら出なくなる**。診断が読めないことの方が害が大きい。
 *  `m5_heap_contains()` は範囲比較のみでリストを歩かないので不要。
 *  `esp_shim_block_size()` は呼出し側が所有する確保済みブロックのヘッダを
 *    1 語読むだけ。結合は空きブロックしか触らないので競合しない。
 *
 *  2 段ゲート（段10・段12 と同じ作法）: `M5_HEAP_XCORE_LOCK` かつ
 *  `TNUM_PRCID >= 2`。既定 OFF ⇒ golden 10 構成はバイト不変。
 *
 *  フェーズ1 1-1/1-2（2026-08-06）: fail-closed 検査を足す。
 *  【1-2】`TNUM_PRCID` を見る `#if` は素通り（`#if 未定義マクロ`は0として通る）
 *  し得る。供給源は `-DTNUM_PRCID=${A1_PRC_NUM}`（CMakeLists.txt の
 *  `seam_common`）のみで、本ファイルはここまで `<stddef.h>`/`<stdint.h>` しか
 *  include していないため見えていなければ検査自体が黙って素通りする
 *  （esp_shim_ring.c:34-36 と同型の穴）。
 *  【1-1】段15 は 2 コアなら `A1_M5_HEAP_XCORE_LOCK` を既定 ONにするが、それは
 *  CMake 変数の既定値であって本ファイルの保証ではない。明示的に OFF を渡された
 *  場合は段15 の `message(WARNING)` が出るが、警告は**ビルドを止めない**。
 *  本ゲートは合成構成（`M5_USE_ESP_SHIM`）では到達しない（その場合の排他責務は
 *  `esp/shim/esp_shim.c` の `SHIM_LOCK` 側にあり、そちらに同型の検査を追加済み）。
 */
#ifndef TNUM_PRCID
#error "m5_heap.c: TNUM_PRCID が見えていない（クロスコア排他の要否を検査できない）"
#endif
#if (TNUM_PRCID >= 2) && !defined(M5_HEAP_XCORE_LOCK) && !defined(ESP_SHIM_ALLOW_XCORE_UNSAFE)
#error "m5_heap.c: 2コアなのにM5_HEAP_XCORE_LOCKが無効(自前ヒープがクロスコア非安全のまま)。NC/意図的ならESP_SHIM_ALLOW_XCORE_UNSAFEを渡すこと"
#endif
#if defined(M5_HEAP_XCORE_LOCK) && (TNUM_PRCID >= 2)

#include <sil.h>
#include <xtensa_cas.h>		/* 2026-08-06（フェーズ1 1-3）: CAS実体を1本化 */

static volatile uint32_t	m5_heap_lock_word;	/* 0=空き / 非0=保持者 */

Inline bool_t
m5_heap_cas(volatile uint32_t *p, uint32_t cmp, uint32_t newv)
{
	return xtensa_core_cas(p, cmp, newv);
}

Inline uint32_t
m5_heap_acquire(void)
{
	uint32_t	ps, me;

	Asm("rsr.prid %0" : "=a"(me));
	me |= 1U;					/*  0 は「空き」なので必ず非 0 にする  */
	ps = TOPPERS_disint();		/*  先に自コアを閉じる（不変条件）  */
	while (!m5_heap_cas(&m5_heap_lock_word, 0U, me)) {
		/*  他コアが保持中。保持側は割込みを閉じているので待ちは有界  */
	}
	return(ps);
}

Inline void
m5_heap_release(uint32_t ps)
{
	Asm("memw" ::: "memory");
	m5_heap_lock_word = 0U;
	TOPPERS_enaint(ps);
}

#define M5_HEAP_LOCK()		uint32_t m5_heap_lock_ = m5_heap_acquire()
#define M5_HEAP_UNLOCK()	m5_heap_release(m5_heap_lock_)

#else /* 1 コア、または opt-in していない ＝ 従来どおり排他なし */

#define M5_HEAP_LOCK()		do { } while (0)
#define M5_HEAP_UNLOCK()	do { } while (0)

#endif

static void
m5_heap_init(void)
{
	m5_head = (m5_block_t *) (void *) m5_heap;
	m5_head->next = NULL;
	m5_head->size = M5_HEAP_SIZE - M5_HDR;
	m5_head->free = 1U;
}

/*
 *  1-13：operator new の写像先はここ（cxx_runtime.cpp → esp_shim_malloc）。
 *  1-12 の `[MK] heap_caps_malloc` は heap_caps_malloc しか見ておらず、
 *  `[Autodetect]` 直後に走る `new Panel_M5StackCoreS3` / `new Light_M5StackCoreS3` /
 *  `new Touch_M5StackCoreS3` は**素通り**していた（実機ログに heap マーカが
 *  1 行も無いのはこのため）。ここに入口/出口ブラケットを足す。
 */
extern void m5_mark_u32(const char *tag, unsigned int id, unsigned int v);
extern void m5_ps_snapshot(unsigned int site);
extern volatile unsigned int m5_ctr[];
#define M5_CTR_MALLOC		0
#define M5_CTR_FREE			1
#define M5_PSSITE_MALLOC	0x02U
#define M5_MALLOC_MARK_MAX	32U
static unsigned int	m5_malloc_marks;

void *
esp_shim_malloc(size_t size)
{
	m5_block_t *b;
	uint32_t	need;
	int			mark;

	m5_ctr[M5_CTR_MALLOC]++;
	m5_ps_snapshot(M5_PSSITE_MALLOC);
	mark = (m5_malloc_marks < M5_MALLOC_MARK_MAX);
	if (mark) {
		m5_malloc_marks++;
		m5_mark_u32("[MK] esp_shim_malloc in  size=", 0x40U, (unsigned int) size);
	}

	/*  段14: ここからリストを触る。`m5_heap_init()` も臨界区間の中へ入れる
	 *  （両コアが同時に初回確保へ来ると二重初期化でリストが壊れるため）。
	 *  **文の順序は元のまま**にする。ロックが no-op のときに元とバイト同一で
	 *    なければならない（判定 7）。実際、最初は size 判定と順序を入れ替えて
	 *    しまい `s3-m5` の golden を動かした（RESULT 6 節）。 */
	M5_HEAP_LOCK();
	if (m5_head == NULL) {
		m5_heap_init();
	}
	if (size == 0U) {
		size = 1U;
	}
	/*  確保量を 16 バイト単位へ切り上げる。ヘッダも 16B なので、アリーナ先頭が
	 *  16B 整列であることと合わせて全ペイロードが 16B 整列になる。 */
	need = (uint32_t) ((size + 15U) & ~((size_t) 15U));

	for (b = m5_head; b != NULL; b = b->next) {
		if ((b->free != 0U) && (b->size >= need)) {
			/*  ヘッダ＋最小ペイロードが残るなら分割する。 */
			if (b->size >= (need + M5_HDR + 16U)) {
				m5_block_t *nb = (m5_block_t *) (void *)
					((uint8_t *) b + M5_HDR + need);
				nb->next = b->next;
				nb->size = b->size - need - M5_HDR;
				nb->free = 1U;
				b->next = nb;
				b->size = need;
			}
			b->free = 0U;
			/*  S5 high-water：分割後の b->size が実際に取られたペイロード。 */
			m5_heap_nalloc++;
			m5_heap_used += b->size + M5_HDR;
			if (m5_heap_used > m5_heap_used_hw) {
				m5_heap_used_hw = m5_heap_used;
			}
			/*  段14: **ロックを離してから**計装する（保持中に UART へ出さない）。
			 *  b は既にこの呼出しの所有物なので、解放後に番地を計算してよい。
			 *  一時変数を導入しない——no-op 時に元とバイト同一にするため。 */
			M5_HEAP_UNLOCK();
			if (mark) {
				m5_mark_u32("[MK] esp_shim_malloc out ptr=", 0x41U,
							(unsigned int)(uintptr_t)((uint8_t *) b + M5_HDR));
			}
			return (void *) ((uint8_t *) b + M5_HDR);
		}
	}
	m5_heap_nfail++;		/* S5：枯渇は「黙って NULL」にしない（後で必ず報告） */
	M5_HEAP_UNLOCK();
	if (mark) {
		m5_mark_u32("[MK] esp_shim_malloc out ptr=", 0x41U, 0U);	/* 0=枯渇 */
	}
	return NULL;	/* 枯渇 */
}

void
esp_shim_free(void *ptr)
{
	m5_block_t *b;
	m5_block_t *p;

	if (ptr == NULL) {
		return;
	}
	m5_ctr[M5_CTR_FREE]++;
	if (m5_malloc_marks < M5_MALLOC_MARK_MAX) {
		m5_malloc_marks++;
		m5_mark_u32("[MK] esp_shim_free in  ptr=", 0x42U,
					(unsigned int)(uintptr_t) ptr);
	}
	b = (m5_block_t *) (void *) ((uint8_t *) ptr - M5_HDR);

	/*  段14: ヘッダの読み書きと結合走査が臨界区間（計装は上で済ませてある）。 */
	M5_HEAP_LOCK();
	if (b->free == 0U) {			/* 二重 free で下振れさせない */
		m5_heap_nfree++;
		if (m5_heap_used >= (b->size + M5_HDR)) {
			m5_heap_used -= b->size + M5_HDR;
		}
		else {
			m5_heap_used = 0U;
		}
	}
	b->free = 1U;

	/*  隣接する空きブロックを結合（アドレス昇順リストを1回走査）。 */
	for (p = m5_head; p != NULL; p = p->next) {
		while ((p->free != 0U) && (p->next != NULL) && (p->next->free != 0U)) {
			p->size += M5_HDR + p->next->size;
			p->next = p->next->next;
		}
	}
	M5_HEAP_UNLOCK();
}

/*
 *  cxx_runtime.cpp の OOM 経路（operator new 失敗）が呼ぶ abort。
 *  ここで提供しておくことで newlib の abort（_exit/_kill/_getpid を要求）を
 *  リンクに引き込まない（seam XIP は -nostdlib）。
 *
 *  1-11：従来は**無音 spin**（for(;;){}）だった。operator new の OOM・
 *    __cxa_pure_virtual・std::terminate はいずれもここへ落ちるため、
 *    「M5GFX が黙って止まる」症状の有力な着地点でありながら、それを
 *    区別する手段が無かった。target_fput_log 直（logtask 非経由＝即時）で
 *    到達を宣言してから停止する。
 *    ヒープ統計も添える：枯渇なら OOM が原因だと 1 行で確定できる。
 */
extern void	m5_log_now(const char *msg);
extern void	m5_log_now_u32(const char *msg, unsigned int v);

/*
 *  S5：M5 ヒープ（esp_shim_malloc = operator new の写像先・32KB）の一括報告。
 *
 *  これは `_sbrk` アリーナ（m5_libcxx_glue.c・newlib malloc 用・32KB）とは
 *    **別アリーナ**である。両方を採るために m5_sbrk_report() も併せて呼ぶこと。
 *
 *  「余裕」は high-water からではなく **arena - high-water** で読む。
 *  nfail>0 なら high-water は「実際に必要だった量」を**下回っている**（枯渇して
 *  確保できなかった分は計上されない）ので、その場合の余裕には意味が無い。
 *  そのことも 1 行で出す（沈黙にしない）。
 */
void
m5_heap_report(const char *tag)
{
	m5_block_t	*b;
	uint32_t	 used = 0U, freed = 0U, largest = 0U, nblk = 0U;

	m5_log_now(tag);
	/*  段14: 走査中に他コアが結合すると next が付け替わるので臨界区間にする。
	 *  出力は走査の外（ロックを持ったまま UART へ出さない）。 */
	M5_HEAP_LOCK();
	for (b = m5_head; b != NULL; b = b->next) {
		nblk++;
		if (b->free != 0U) {
			freed += b->size;
			if (b->size > largest) {
				largest = b->size;
			}
		}
		else {
			used += b->size;
		}
	}
	M5_HEAP_UNLOCK();
	m5_log_now_u32("[HEAP-M5] arena バイト=            ", (unsigned int) M5_HEAP_SIZE);
	m5_log_now_u32("[HEAP-M5] high-water(ピーク使用)=  ", (unsigned int) m5_heap_used_hw);
	m5_log_now_u32("[HEAP-M5] 余裕 = arena - HW =      ",
				   (unsigned int) (M5_HEAP_SIZE - m5_heap_used_hw));
	m5_log_now_u32("[HEAP-M5] 現在使用中(走査値)=      ", (unsigned int) used);
	m5_log_now_u32("[HEAP-M5] 現在空き合計(走査値)=    ", (unsigned int) freed);
	m5_log_now_u32("[HEAP-M5] 最大連続空き=            ", (unsigned int) largest);
	m5_log_now_u32("[HEAP-M5] ブロック数=              ", (unsigned int) nblk);
	m5_log_now_u32("[HEAP-M5] malloc 成功回数=         ", (unsigned int) m5_heap_nalloc);
	m5_log_now_u32("[HEAP-M5] free 回数=               ", (unsigned int) m5_heap_nfree);
	m5_log_now_u32("[HEAP-M5] malloc 失敗(枯渇)回数= ", (unsigned int) m5_heap_nfail);
	m5_log_now((m5_heap_nfail == 0U)
			   ? "[HEAP-M5] → 枯渇なし。上の余裕はそのまま読んでよい"
			   : "[HEAP-M5] → 枯渇あり。HW は必要量を下回るので余裕は無意味（増量が要る）");
}

void
abort(void)
{
	m5_block_t	*b;
	uint32_t	 used = 0U, freed = 0U, largest = 0U, nblk = 0U;

	m5_log_now("*** ABORT *** （operator new OOM / __cxa_pure_virtual / std::terminate）");

	/*  ヒープ状態を添えて OOM か否かを判別可能にする（read-only 走査）。 */
	for (b = m5_head; b != NULL; b = b->next) {
		nblk++;
		if (b->free != 0U) {
			freed += b->size;
			if (b->size > largest) {
				largest = b->size;
			}
		}
		else {
			used += b->size;
		}
	}
	m5_log_now_u32("*** ABORT *** heap 使用中バイト=",       (unsigned int) used);
	m5_log_now_u32("*** ABORT *** heap 空きバイト合計=",     (unsigned int) freed);
	m5_log_now_u32("*** ABORT *** heap 最大連続空き(0近い=OOM)=", (unsigned int) largest);
	m5_log_now_u32("*** ABORT *** heap ブロック数=",         (unsigned int) nblk);
	/*  S5：high-water と枯渇回数も添える。abort に落ちた run では
	 *  m5_heap_report() まで到達できないので、ここで出さないと永久に読めない。 */
	m5_log_now_u32("*** ABORT *** heap high-water=",         (unsigned int) m5_heap_used_hw);
	m5_log_now_u32("*** ABORT *** heap malloc 失敗回数=",    (unsigned int) m5_heap_nfail);
	m5_log_now_u32("*** ABORT *** 呼出し元(戻りアドレス)=",
				   (unsigned int) (uintptr_t) __builtin_return_address(0));
	m5_log_now("*** ABORT *** 停止します（以降ログは出ません）");

	for (;;) {
		/*  停止。 */
	}
}

/*
 *  アリーナの範囲判定（2026-07-26 追加）。
 *
 *  【なぜ要るか】`heap_caps_malloc`/`heap_caps_calloc`/`heap_caps_aligned_calloc` は
 *  **このアリーナ**から返すのに、ESP-IDF のドライバ（`esp_driver_i2s` 等）は
 *  解放に**素の `free()`** を使う。素の `free` は **newlib のもの**へ解決される
 *  （`fmp_xip.map` で `libc_a-malloc.o` から来ていることを実測）。
 *  ⇒ **アリーナのポインタが newlib のヒープへ渡っている。**
 *    ・アリーナは回収されない（`free 回数=5` に対し `malloc 回数=156`）
 *    ・newlib 側は他人のポインタの手前を chunk ヘッダとして解釈する＝**未定義動作**
 *  ⇒ 番地の範囲で**どちらのヒープのものか**を判定できるようにする。
 *  魔法数ではなく**実体の配列の範囲**なので、誤判定の余地が無い。
 */
int	m5_heap_contains(const void *p);
int
m5_heap_contains(const void *p)
{
	const uint8_t	*q = (const uint8_t *) p;

	return((q >= &m5_heap[0]) && (q < &m5_heap[M5_HEAP_SIZE]) ? 1 : 0);
}

/*
 *  段14（判定 2 = 競合密度）用の素の読み出し口。
 *  `m5_heap_report()` では**測れない**——あれは 12 行の UART 出力を伴うので、
 *    「初期化区間と定常区間で何回確保したか」を細かく刻むと出力が観測を汚す。
 *  カウンタ 2 本を返すだけ。**報告器ではなく計器**である。
 *  opt-in（`M5_HEAP_DENSITY_PROBE`）＝既定では 1 バイトも増えない。
 */
#ifdef M5_HEAP_DENSITY_PROBE
void	m5_heap_counts(unsigned int *nalloc, unsigned int *nfree);
void
m5_heap_counts(unsigned int *nalloc, unsigned int *nfree)
{
	if (nalloc != NULL) {
		*nalloc = (unsigned int) m5_heap_nalloc;
	}
	if (nfree != NULL) {
		*nfree = (unsigned int) m5_heap_nfree;
	}
}
#endif /* M5_HEAP_DENSITY_PROBE */

/*
 *  確保済みブロックのペイロードサイズを返す（2026-07-26。当初はSD/SPI用に
 *  `#if defined(M5_SDSPI)`限定だったが、2026-08-01にclassic ESP32のROM
 *  newlib stub table（realloc実装、m5_rom_libc_esp32.c）からも無条件で
 *  必要になったため、ガードを外し常時提供する。実装自体はSDSPI固有の何にも
 *  依存していない自前アリーナの汎用関数）。
 *  `heap_caps_get_allocated_size()`（ESP-IDF の SD/SPI が使う）のため。
 *  ヘッダに size を持っているので**正確に答えられる**——推定値を返さない。
 */
size_t	esp_shim_block_size(void *ptr);
size_t
esp_shim_block_size(void *ptr)
{
	const m5_block_t	*b;

	if ((ptr == NULL) || !m5_heap_contains(ptr)) {
		return(0U);
	}
	b = (const m5_block_t *) (void *) ((uint8_t *) ptr - M5_HDR);
	return((size_t) b->size);
}

#else /* M5_USE_ESP_SHIM ＝ esp/shim の heap_area に一本化した構成 */

/*
 *  合成構成での代替。**「それらしい値」を返さない**——
 *  分からないものは分からないと言い、呼ばれたら syslog で顕在化させる。
 */
#include <t_syslog.h>

int	m5_heap_contains(const void *p);
int
m5_heap_contains(const void *p)
{
	(void) p;
	/*  自前アリーナが存在しないので、どのポインタも「アリーナ内」ではない。 */
	return(0);
}

void	m5_heap_report(const char *tag);
void
m5_heap_report(const char *tag)
{
	syslog(LOG_NOTICE, "%s 合成構成では esp/shim の heap_area に一本化した"
			"（m5 自前アリーナは無い）。使用量は ESP_SHIM_HEAP_STATS で読むこと", tag);
}

/*
 *  `heap_caps_get_allocated_size()`（m5_kernel_shim.c）の写像先。
 *  `esp/shim` の `heap_area` はブロックヘッダを外へ公開していないので
 *  **正確な値を返せない**。⇒ 0 を返し、**呼ばれたことを叫ぶ**。
 *  段階1(a) では音声・SD を積まないので、この経路は通らない見込みである
 *  （通ったら前提が崩れているので、そう分かるようにしてある）。
 */
size_t	esp_shim_block_size(void *ptr);
size_t
esp_shim_block_size(void *ptr)
{
	(void) ptr;
	syslog(LOG_ERROR, "m5_heap: esp_shim_block_size が呼ばれた＝"
			"合成構成では正確な値を返せない（0 を返す）。設計の前提が崩れている");
	return((size_t) 0);
}

#endif /* !M5_USE_ESP_SHIM */
