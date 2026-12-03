/*
 *  classic ESP32(LX6) ROM newlib syscall stub table 初期化（M5ビルド専用）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ------------------------------------------------------------------
 *  何を解決するか（2026-08-01・実機クラッシュの真因）
 *  ------------------------------------------------------------------
 *  classic ESP32 の ROM は newlib の一部（malloc/free/rand 等）を実装して
 *  いる。ROM 側のこれらの関数は、リエントラント構造体を得るために
 *  **ROMの__getreent stub (0x4000be8c)** を呼び、それは
 *  **syscall_table_ptr_pro/app (0x3ffae024/0x3ffae020)** が指す stub table
 *  の先頭メンバ __getreent を辿る。このポインタが未初期化(NULL)だと
 *  NULL 参照になる。
 *
 *  実機で踏んだ経路（Phase H M3C・Dlight Unit接続後）：
 *    M5.Ex_I2C.begin()（Grove Port A、今回が初アクセス）
 *      → lgfx::v1::i2c::init(0) 内 i2c_context[0].lock()
 *        → 初回のみ xSemaphoreCreateMutex()（mtx==nullptr）
 *          → 内部で ROM 側の malloc 系処理が __getreent を呼ぶ
 *            → ROM __getreent stub(0x4000be8c 付近) → syscall_table_ptr
 *              が NULL → LoadProhibited(EXCCAUSE=28, EXCVADDR=0,
 *              PC=0x4000be94)
 *  In_I2C（内部センサ用・port 1）は本ポートの起動シーケンスで既に何度も
 *  del/new を経ており、xSemaphoreCreateMutex() の初回呼び出しタイミングが
 *  異なる（既に生成済み）ため、この経路を踏んでいなかった。Ex_I2C は
 *  Dlight Unit接続でユニット探索(m5_dlight_begin())が初めて実行される
 *  まで、一度もこの経路を通っていなかった。
 *
 *  単純に「共有 _reent を返すだけの __getreent 関数」を定義しても、リンカが
 *  通常のC呼び出し（明示的に __getreent() と書かれた箇所）は解決するが、
 *  **ROM内部がsyscall_table_ptr経由で直接呼ぶ経路には無関係**——これが今回
 *  見落としていた点（この事実は既に `esp/shim/wifi_stubs.c` の
 *  `esp32_rom_libc_init()` が LX6 の Wi-Fi/BT 経路向けに解決済みだった。
 *  本ファイルはそれと同じ struct レイアウト・同じ初期化方式を、
 *  `esp/shim` をリンクしない M5 専用ビルド向けに複製したもの
 *  （`wifi_stubs.c` 全体をリンクするとWi-Fi専用の他シンボルまで
 *  引き込むため、この部分だけを独立ファイルとして持つ）。
 *
 *  ------------------------------------------------------------------
 *  S3との違い
 *  ------------------------------------------------------------------
 *  S3は`fmp3/arch/xtensa_gcc/esp32s3/chip_rom_libc.c`がカーネル起動
 *  シーケンス（`hardware_init_hook`）に密結合する形で自動初期化される
 *  （per-task _reent・39メンバのretargetable locking版）。LX6の
 *  archにはこの機構が無く、本ファイルはアプリ層（`m5_cores3_demo.c`の
 *  `esp_run_init_array()`直後）から明示的に`m5_rom_libc_esp32_init()`を
 *  呼ぶ方式を取る（単一_reent共有・36ポインタの非retargetable版、
 *  classic ESP32 ROMのレイアウトに一致）。
 *
 *  2026-08-01（LX6+M5+wifi合成構成トライ）：`M5_USE_ESP_SHIM`（合成構成、
 *  esp/shimをリンクする）のときは本ファイルを丸ごとコンパイルしない。
 *  `esp/app/wifi_sta.c`が既に`esp32_rom_libc_init()`
 *  （`esp/shim/wifi_stubs.c`実装、本ファイルと全く同じ`__getreent`/
 *  syscall_table_ptr初期化）を呼んでおり、両方をリンクすると
 *  `__getreent`が多重定義になる（実測：重複定義監査でFAIL）。
 */
#if defined(TOPPERS_LX6_PROCEED_TO_KERNEL) && !defined(M5_USE_ESP_SHIM)

#include <stddef.h>
#include <string.h>

struct _reent;
extern struct _reent *_impure_ptr;
extern struct _reent *_global_impure_ptr;

struct _reent *__getreent(void) { return(_impure_ptr); }

extern void   *esp_shim_malloc(size_t size);
extern void    esp_shim_free(void *ptr);
extern size_t  esp_shim_block_size(void *ptr);
extern void    m5_log_now(const char *msg);

static void *
rl_malloc_r(struct _reent *r, size_t sz)
{
	(void) r;
	return(esp_shim_malloc(sz));
}

static void
rl_free_r(struct _reent *r, void *p)
{
	(void) r;
	esp_shim_free(p);
}

static void *
rl_calloc_r(struct _reent *r, size_t n, size_t sz)
{
	size_t	total = n * sz;
	void	*p;

	(void) r;
	p = esp_shim_malloc(total);
	if (p != NULL) {
		memset(p, 0, total);
	}
	return(p);
}

static void *
rl_realloc_r(struct _reent *r, void *p, size_t sz)
{
	size_t	oldsz;
	void	*newp;

	(void) r;
	if (p == NULL) {
		return(esp_shim_malloc(sz));
	}
	if (sz == 0U) {
		esp_shim_free(p);
		return(NULL);
	}
	oldsz = esp_shim_block_size(p);
	newp = esp_shim_malloc(sz);
	if (newp != NULL) {
		memcpy(newp, p, (oldsz < sz) ? oldsz : sz);
		esp_shim_free(p);
	}
	return(newp);
}

static void
rl_abort(void)
{
	m5_log_now("[ROMLIBC] ROM newlib abort() が呼ばれた");
	for ( ; ; ) {
		/* 停止 */
	}
}

static void rl_lock_noop(void *l)  { (void) l; }
static int  rl_try_noop(void *l)  { (void) l; return(0); }

/*
 *  classic ESP32 ROM の struct syscall_stub_table レイアウト（非
 *  retargetable locking 版・36ポインタ）。参照されるオフセットのみ実体を
 *  張り、未使用フィールドは NULL。順序厳守
 *  （一次情報：`esp/shim/wifi_stubs.c`の同名構造体・同じレイアウトで
 *  LX6のWi-Fi/BT経路では既に実機動作確認済み）。
 */
struct esp32_syscall_stub_table {
	struct _reent *(*f_getreent)(void);
	void *(*f_malloc_r)(struct _reent *, size_t);
	void  (*f_free_r)(struct _reent *, void *);
	void *(*f_realloc_r)(struct _reent *, void *, size_t);
	void *(*f_calloc_r)(struct _reent *, size_t, size_t);
	void  (*f_abort)(void);
	void *pad_system_r, *pad_rename_r, *pad_times_r, *pad_gettimeofday_r;
	void *pad_raise_r, *pad_unlink_r, *pad_link_r, *pad_stat_r, *pad_fstat_r;
	void *pad_sbrk_r, *pad_getpid_r, *pad_kill_r, *pad_exit_r, *pad_close_r;
	void *pad_open_r, *pad_write_r, *pad_lseek_r, *pad_read_r;
	void  (*f_lock_init)(void *);
	void  (*f_lock_init_recursive)(void *);
	void  (*f_lock_close)(void *);
	void  (*f_lock_close_recursive)(void *);
	void  (*f_lock_acquire)(void *);
	void  (*f_lock_acquire_recursive)(void *);
	int   (*f_lock_try_acquire)(void *);
	int   (*f_lock_try_acquire_recursive)(void *);
	void  (*f_lock_release)(void *);
	void  (*f_lock_release_recursive)(void *);
	void *pad_printf_float, *pad_scanf_float;
};

static struct esp32_syscall_stub_table s_rom_stub_table = {
	.f_getreent = __getreent,
	.f_malloc_r = rl_malloc_r,
	.f_free_r = rl_free_r,
	.f_realloc_r = rl_realloc_r,
	.f_calloc_r = rl_calloc_r,
	.f_abort = rl_abort,
	.f_lock_init = rl_lock_noop,
	.f_lock_init_recursive = rl_lock_noop,
	.f_lock_close = rl_lock_noop,
	.f_lock_close_recursive = rl_lock_noop,
	.f_lock_acquire = rl_lock_noop,
	.f_lock_acquire_recursive = rl_lock_noop,
	.f_lock_try_acquire = rl_try_noop,
	.f_lock_try_acquire_recursive = rl_try_noop,
	.f_lock_release = rl_lock_noop,
	.f_lock_release_recursive = rl_lock_noop,
};

/*  syscall_table_ptr_pro/app, _global_impure_ptr は ROM ld の絶対シンボル
 *  （esp-idf/components/esp_rom/esp32/ld/esp32.rom.ld でPROVIDE済み）。 */
extern void *syscall_table_ptr_pro;
extern void *syscall_table_ptr_app;

/*
 *  M5.begin() など ROM newlib を経由し得る処理より前に一度だけ呼ぶこと。
 *  呼び出し元：`m5/app/m5_cores3_demo/m5_cores3_demo.c`の
 *  `esp_run_init_array()`直後（`m5_demo_begin()`より前）。
 */
void
m5_rom_libc_esp32_init(void)
{
	syscall_table_ptr_pro = &s_rom_stub_table;
	syscall_table_ptr_app = &s_rom_stub_table;
	_global_impure_ptr = _impure_ptr;
}

#endif /* TOPPERS_LX6_PROCEED_TO_KERNEL */
