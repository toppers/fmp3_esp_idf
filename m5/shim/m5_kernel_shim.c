/*
 *  M5（CoreS3）用 esp_shim カーネルラッパ（自己完結・M5 ビルド専用）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ------------------------------------------------------------------
 *  なぜ esp/shim/esp_shim.c を再利用しないか（設計判断・事実）
 *  ------------------------------------------------------------------
 *  M5GFX の compat freertos 経路が要求する esp_shim_* シンボルは，リンカの
 *  undefined 集合（1-5 link probe 実測）で厳密に次の 5 個だけ：
 *    esp_shim_sem_create / esp_shim_sem_take / esp_shim_sem_give
 *    esp_shim_task_delay / esp_shim_task_yield
 *  （esp_shim_mutex_* / queue_* / task_create は S3 経路では未参照＝
 *   Panel_CVBS/EPD の xTaskCreate 等は CONFIG_IDF_TARGET_ESP32 ガードで
 *   S3 では空コンパイルされるため）。
 *
 *  一方 esp/shim/esp_shim.c は Wi-Fi/BT 用の巨大シムで，本 M5 ビルドは
 *  --gc-sections が効かない（1-5 実測）ため，esp_shim.c を丸ごとリンクすると
 *  esp_wifi_* 等の未定義参照を芋づるで引き込む。したがって M5 では上記 5 個の
 *  カーネルラッパだけを自己完結で提供する（写像先の FMP3 サービスコールは
 *  esp_shim.c と同一：sig_sem/twai_sem/pol_sem/dly_tsk/rot_rdq）。
 *
 *  セマフォは esp_shim と同じ「cfg 静的プール割当て」方式。M5 は単一コア・
 *  単一 main_task（SHIM_LOCK 規約）で，唯一の使用箇所 common.cpp:1086 の
 *  相互排他は実質競合しないが，take が count=0 で呼ばれても正しくブロック
 *  できるよう実カーネルセマフォで裏打ちする（「動くふり」を避ける）。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>			/* SIL_PRE_LOC/SIL_LOC_INT/SIL_UNL_INT（64bit アトミック用） */
#include <string.h>		/* 段 C-2 のキュー実装で memcpy/memset を使う */
#include "kernel_cfg.h"

/*
 *  ============================================================================
 *  ISR 文脈からのキュー受信の計数（2026-08-03・H4 の機序確認・診断専用）
 *  ============================================================================
 *  AC = `非公開作業記録/20260803-lx6-sd-h4/AC.md`。
 *
 *  `m5/compat/freertos/queue.h` の `xQueueReceiveFromISR()` が実際に何回呼ばれ、
 *  何回**取り出せずに 0 を返した**かを数える。合成構成（`M5_USE_ESP_SHIM`）では
 *  この関数の写像先が `esp/shim/esp_shim.c` の `esp_shim_queue_recv()` で、
 *  中身は `trcv_dtq`→（E_CTX なら）`prcv_dtq` である。**どちらも
 *  `CHECK_TSKCTX_UNL_MYSTATE`（`fmp3_core/kernel/dataqueue.c:586`）を持つ
 *  タスク文脈専用のサービスコール**なので、ISR から呼べば E_CTX で失敗し、
 *  呼出し側からは「キューが空」と区別が付かない。
 *  ⇒ ESP-IDF の SPI マスタ ISR（`spi_master.c:1066,1070`）は次の転送を
 *    `xQueueReceiveFromISR(trans_queue)` で取り出すので、**取り出せない＝
 *    仕事が無いと判断して割込みを閉じて帰る**——これが H4 の姿と一致するか、
 *    推論ではなく**数えて**確かめる。
 *
 *  変数はここ（m5 構成で常にリンクされる TU）に置く。`esp/shim/esp_shim.c` へは
 *  **置かない**——あちらは golden 5 保護構成がリンクするので、1 バイトでも
 *  触ると保護構成の sha256 が動く。
 */
volatile uint32_t	m5_qrecv_isr_n_call;	/* xQueueReceiveFromISR の呼出し回数     */
volatile uint32_t	m5_qrecv_isr_n_empty;	/* うち 0（取り出せず）を返した回数      */

/*  `M5_AUDIO_STACK_SIZE` は `m5_cores3_eval.h` にあるが、本 TU の include パスに
 *  アプリのディレクトリが無い。値を二重管理しないよう、**cfg と同じ定数名で
 *  ここに再定義せず**、アプリ側と同じ値を使うことだけを約束する。
 *  ⇒ 依存を増やさないため、ここでは**要求サイズの警告だけ**を出す形にした。 */		/* M5_SEM1.. の ID（cfg 生成） */

/*
 *  M5 セマフォ静的プール。m5_cores3_eval.cfg の CRE_SEM(M5_SEM1..4) に対応。
 *  M5GFX S3 経路のセマフォ使用は 1 個（common.cpp のバスロック mutex 相当）だが，
 *  余裕を持って 4 個。枯渇時は NULL を返し syslog で顕在化する。
 */
/*
 *  2026-07-25 実機 p36 で 4 本では足りないと判明（`sem pool exhausted`）。
 *  ESP-IDF の I2S ドライバが tx/rx それぞれに binary semaphore と mutex を要求する。
 *  ⇒ cfg が 12 本用意している構成では 12 本使う。
 *  cfg にスロットが無い構成（QEMU ハーネス等）では従来どおり 4 本のまま
 *  （`M5_SEM12` の有無で判定する。無条件に参照するとビルドが落ちる——
 *   音声タスクで同じ罠を踏んだ）。
 */
/*  UART 直書きのログ（枯渇報告に使う。`#if` の中に入れると構成次第で消える——
 *  実際に QEMU ビルドが `implicit declaration` で落ちた）。 */
extern void	m5_log_now(const char *msg);
extern void	m5_log_now_u32(const char *msg, unsigned int v);

/*
 *  M5_USE_ESP_SHIM（2026-07-28・段階1(a)）: **本 TU の「mini シム」部分を落とす**。
 *
 *  【なぜ】m5＋Wi-Fi の合成構成では `esp/shim/esp_shim.c`（blob の要求を満たす本物の
 *  シム）が同じ名前の関数を定義するので、**36 個のグローバル記号が多重定義になる**
 *  （実測。設計 `非公開作業記録/20260728-cores3-wireless/design.md` §3）。
 *  ⇒ 合成構成では **`esp/shim` を残し、こちら（m5 の mini シム）を落とす**。
 *
 *  **なぜ `#if` であってファイル差し替えでないか**: 本 TU には合成構成でも要る物
 *  （`__atomic_fetch_*_8`＝PSRAM 無音ハングの根治・`rtc_clk_*`・`m5_audio_task_entry`・
 *  `heap_caps_aligned_calloc`）が**同居している**。別ファイルへ複製すると
 *  **根治コードが 2 か所に分かれる**——片方だけ直す事故の型である。
 *  ⇒ 1 か所に保ったまま、落とす側だけを `#if` で消す。
 *  **両方向とも fail-closed**: 消しすぎれば undefined reference、消し足りなければ
 *  multiple definition。どちらもリンカが必ず捕まえる。
 *  マクロ未定義（＝m5 既定・golden）のときは 1 行も変わらない。
 */
#ifndef M5_USE_ESP_SHIM

#ifndef M5_NUM_SEM
#if defined(M5_SEM12)
#define M5_NUM_SEM	12
#else
#define M5_NUM_SEM	4
#endif
#endif

static const ID	m5_sem_id[M5_NUM_SEM] = {
	M5_SEM1, M5_SEM2, M5_SEM3, M5_SEM4,
#if defined(M5_SEM12)
	M5_SEM5, M5_SEM6, M5_SEM7, M5_SEM8,
	M5_SEM9, M5_SEM10, M5_SEM11, M5_SEM12,
#endif
};
static int	m5_sem_used[M5_NUM_SEM];

#endif /* !M5_USE_ESP_SHIM */

/*  FMP3 の待ちタイムアウト（μs 単位 TMO）へ換算（tick=1ms 前提）。構成によっては未使用。 */
static TMO __attribute__((unused))
m5_tick_to_tmo(uint32_t tick)
{
	if (tick == 0xffffffffU) {		/* portMAX_DELAY */
		return(TMO_FEVR);
	}
	if (tick == 0U) {
		return(TMO_POL);
	}
	if (tick > 2000000U) {			/* TMO(μs・32bit) オーバフロー回避 */
		tick = 2000000U;
	}
	return((TMO)(tick * 1000U));
}

/*
 *  1-13：シム呼出し回数カウンタ（m5_cores3_eval.c の m5_ctr[]）。
 *  周期ハンドラが毎秒ダンプする。「どのシムも呼ばない単一箇所での固着」か
 *  「micros()/taskYIELD() のポーリングループを回り続けるライブロック」かを、
 *  スピン中のタスクに触れずに弁別するための計装。
 *  esp_timer_get_time はホットパスなので出力はせず加算のみ（安い）。
 */
extern volatile unsigned int m5_ctr[];
extern void m5_ps_snapshot(unsigned int site);
extern void m5_mark_u32(const char *tag, unsigned int id, unsigned int v);
extern void m5_ckpt_set(unsigned int id);
#define M5_SEM_MARK_MAX		48U
#ifndef M5_USE_ESP_SHIM
static unsigned int	m5_sem_marks;
#endif
#define M5_CTR_MICROS		2
#define M5_CTR_YIELD		3
#define M5_CTR_DELAY		4
#define M5_CTR_SEMTAKE		5
#define M5_CTR_SEMGIVE		6
#define M5_PSSITE_SEMTAKE	0x03U
#define M5_PSSITE_YIELD		0x04U
#define M5_PSSITE_DELAY		0x05U

#ifndef M5_USE_ESP_SHIM	/* 以下は esp/shim が定義する（多重定義になる） */

void *
esp_shim_sem_create(uint32_t max, uint32_t init)
{
	int	i;
	ID	semid = 0;

	for (i = 0; i < M5_NUM_SEM; i++) {
		if (m5_sem_used[i] == 0) {
			m5_sem_used[i] = 1;
			semid = m5_sem_id[i];
			break;
		}
	}
	if (semid == 0) {
		/*
		 *  2026-07-26: **`syslog` から `m5_log_now`（UART 直書き）へ変えた。**
		 *
		 *  【なぜ】実機 p75（SD 構成）で `spi_bus_initialize()` がハングしたとき、
		 *  **このメッセージがログに出なかった**。`syslog` は**ログタスク経由**なので、
		 *  **ハングして logtask が回らないと飲まれる**。
		 *  ⇒ **枯渇の報告が、枯渇が原因のハングでは届かない**という設計上の穴だった。
		 *  「出なかった」を「起きなかった」と読めない状態を自分で作っていた。
		 *  ⇒ 直書きにして**必ず届く**ようにする。
		 *
		 *  併せて**使用数と上限も出す**——「枯渇した」だけでは
		 *  「上限がいくつで、誰が使い切ったのか」が分からない。
		 */
		int	used = 0, k;

		for (k = 0; k < M5_NUM_SEM; k++) {
			if (m5_sem_used[k] != 0) { used++; }
		}
		m5_log_now("[SEM] セマフォプールが枯渇した（NULL を返す）"
				   "——呼び側（ESP-IDF）は NULL に気づかず**永久に待つ**ことがある");
		m5_log_now_u32("[SEM]   上限 M5_NUM_SEM=", (unsigned int) M5_NUM_SEM);
		m5_log_now_u32("[SEM]   使用中=", (unsigned int) used);
		syslog(LOG_ERROR, "m5_shim: sem pool exhausted");
		return(NULL);
	}
	while (pol_sem(semid) == E_OK) ;	/* 再利用時カウントクリア */
	while (init-- > 0U) {
		(void) sig_sem(semid);
	}
	(void) max;							/* 上限は TMAX_MAXSEM に緩和 */
	return((void *)(intptr_t)semid);
}

void
esp_shim_sem_delete(void *sem)
{
	ID	semid = (ID)(intptr_t)sem;
	int	i;

	for (i = 0; i < M5_NUM_SEM; i++) {
		if (m5_sem_id[i] == semid) {
			m5_sem_used[i] = 0;
			break;
		}
	}
}

int32_t
esp_shim_sem_take(void *sem, uint32_t block_time_tick)
{
	ER	er;

	m5_ctr[M5_CTR_SEMTAKE]++;
	m5_ps_snapshot(M5_PSSITE_SEMTAKE);
	/*  lgfx の i2c_context_t::lock() は既定 msec=portMAX_DELAY で呼ぶ
	 *  （common.cpp:1084）。ここが TMO_FEVR の twai_sem になると、対になる
	 *  unlock() を通らない早期 return 経路が一度でもあれば**永久ブロック**する
	 *  （スピンではなくデッドロック＝CPU はアイドル）。入口/出口を必ず出す。 */
	if (m5_sem_marks < M5_SEM_MARK_MAX) {
		m5_sem_marks++;
		m5_mark_u32("[MK] sem_take in  tmo(tick)=", 0x50U,
					(unsigned int) block_time_tick);
	} else {
		m5_ckpt_set(0x50U);		/* 予算超過後は無出力で ckpt だけ更新 */
	}
	er = twai_sem((ID)(intptr_t)sem, m5_tick_to_tmo(block_time_tick));
	if (m5_sem_marks < M5_SEM_MARK_MAX) {
		m5_sem_marks++;
		m5_mark_u32("[MK] sem_take out er=", 0x51U, (unsigned int) er);
	} else {
		m5_ckpt_set(0x51U);
	}
	if (er == E_CTX) {
		/*  ディスパッチ保留文脈では twai_sem が E_CTX（NGKI0181）。
		 *  非ブロッキング取得へフォールバック（esp_shim.c と同型）。 */
		er = pol_sem((ID)(intptr_t)sem);
	}
	return(er == E_OK ? 1 : 0);
}

int32_t
esp_shim_sem_give(void *sem)
{
	m5_ctr[M5_CTR_SEMGIVE]++;
	return(sig_sem((ID)(intptr_t)sem) == E_OK ? 1 : 0);
}

void
esp_shim_task_delay(uint32_t tick)
{
	m5_ctr[M5_CTR_DELAY]++;
	m5_ps_snapshot(M5_PSSITE_DELAY);
	(void) dly_tsk((RELTIM)(tick * 1000U));		/* tick(ms)→μs */
}

void
esp_shim_task_yield(void)
{
	/*  lgfx の I2C 完了待ちは `do { taskYIELD(); } while(…micros()…)` である
	 *  （common.cpp:1306/1347/1688/1832）。ここが毎秒増え続けるなら
	 *  「固着」ではなく「ポーリングを回り続けるライブロック」であり、
	 *  弁別の主役になる。ホットパスなので出力はしない。 */
	m5_ctr[M5_CTR_YIELD]++;
	m5_ps_snapshot(M5_PSSITE_YIELD);
	(void) rot_rdq(TPRI_SELF);
}

#endif /* !M5_USE_ESP_SHIM */

/*
 *  ------------------------------------------------------------------
 *  esp_timer_get_time：単調増加 μs（M5GFX の millis()/micros() の土台）
 *  ------------------------------------------------------------------
 *  重要（1-5 実測）：M5GFX の register 直 I2C は完了待ちを
 *    `while(!done && micros()-ms < 14)` 等の**有限タイムアウト**で回す。
 *    esp_timer_get_time が進まないと QEMU で AXP2101 無応答時に無限ループ＝
 *    ハングする。したがって確実に進む値を返す必要がある。
 *
 *  実装：CCOUNT（CPU サイクルカウンタ）を読み，32bit ラップをソフトウェアで
 *    64bit へ拡張し，CPU 周波数[MHz]で割って μs にする。kernel HRT の Inline
 *    （target_hrt_get_current）は TU を跨ぐと確実にリンクできない実績（1-5 の
 *    get_my_prcidx 参照）があるため使わず，CCOUNT 直読で自己完結させる。
 *    M5 は単一コア・main_task 単一文脈なのでラップ拡張の状態に排他は不要。
 */
#ifndef TOPPERS_S3_CPU_FREQ_MHZ
#define TOPPERS_S3_CPU_FREQ_MHZ	160		/* プロジェクト既定＝160MHz */
#endif

#ifndef M5_USE_ESP_SHIM	/* 合成構成では esp/shim/esp_shim_libc.c が定義する */

static uint32_t	m5_ccount_last;
static uint64_t	m5_ccount_hi;			/* 累積したラップ分（<<32 前の上位） */

int64_t
esp_timer_get_time(void)
{
	uint32_t	now;
	uint64_t	cycles;

	m5_ctr[M5_CTR_MICROS]++;
	__asm__ __volatile__ ("rsr %0, ccount" : "=a"(now));
	if (now < m5_ccount_last) {
		m5_ccount_hi += (uint64_t)1U << 32;		/* 32bit ラップ検出 */
	}
	m5_ccount_last = now;
	cycles = m5_ccount_hi + (uint64_t)now;
	return((int64_t)(cycles / (uint64_t)TOPPERS_S3_CPU_FREQ_MHZ));
}

#endif /* !M5_USE_ESP_SHIM */

/*
 *  ------------------------------------------------------------------
 *  heap_caps_malloc/free：M5GFX の DMA/内部 SRAM 確保写像
 *  ------------------------------------------------------------------
 *  本ポートのヒープは内蔵 SRAM なので MALLOC_CAP_DMA/INTERNAL は自然に満たす。
 *  M5 自己完結ヒープ（m5_heap.c（旧 m5_display_smoke_heap.c） の esp_shim_malloc/free）へ写す。
 */
extern void *esp_shim_malloc(size_t size);
extern void  esp_shim_free(void *ptr);

/*  1-12：到達点マーカ（m5_cores3_eval.c・即時出力）。
 *  reserveDMABuffer（320*2=640B を 2 回）がヒープで止まっていないかを見る。
 *  出力過多で USJ を詰まらせないよう先頭 M5_HEAP_MARK_MAX 回だけ出す。 */
extern void m5_mark_u32(const char *tag, unsigned int id, unsigned int v);
#define M5_HEAP_MARK_MAX	16U
#ifndef M5_USE_ESP_SHIM	/* 合成構成では esp/shim/esp_shim_libc.c が定義する */
static unsigned int	m5_heap_marks;

void *
heap_caps_malloc(size_t size, uint32_t caps)
{
	void	*p;
	bool_t	mark = (m5_heap_marks < M5_HEAP_MARK_MAX);

	(void) caps;		/* 内蔵 SRAM 単一プールなので caps は無視 */
	if (mark) {
		m5_heap_marks++;
		m5_mark_u32("[MK] heap_caps_malloc in  size=", 0x20U, (unsigned int) size);
	}
	p = esp_shim_malloc(size);
	if (mark) {
		m5_mark_u32("[MK] heap_caps_malloc out ptr=", 0x21U, (unsigned int)(uintptr_t) p);
	}
	return(p);
}

void
heap_caps_free(void *ptr)
{
	esp_shim_free(ptr);
}

#endif /* !M5_USE_ESP_SHIM */

/*
 *  ============================================================================
 *  段 C-2: 音声（ESP-IDF I2S ドライバ）が要求するシムの供給
 *  ============================================================================
 *
 *  要求集合は**リンクの実測**で確定した（`非公開作業記録/20260725-audio-estimate/README.md` §9-3）。
 *  推定で足していない。`undefined reference` に出たものだけを供給する。
 *
 *  **なぜ `esp/shim/esp_shim.c` を使わないのか**: m5 ビルドは
 *  `esp_shim.c`（Wi-Fi/BT 用の巨大シム）を**リンクしない**（本ファイル冒頭のコメント参照。
 *  `--gc-sections` が効かないため丸ごと載せられない）。⇒ m5 側で供給する必要がある。
 */

/*
 *  ---- タスクプール（cfg の M5_AUDIO_TSK1/2）----
 *
 *  **cfg にスロットが無い構成でも壊れないようにする。**
 *  QEMU ハーネス（`m5_qemu`）は別の cfg を使い `M5_AUDIO_TSK1/2` を持たないので、
 *  無条件に参照すると `M5_AUDIO_TSK1 undeclared` でビルドが落ちる（実測）。
 *  ⇒ cfg が定義していなければ**プール 0 本**とし、`task_create` は失敗を返す。
 *  「音声を使わない構成では音声タスクを作れない」は正しい振る舞いである。
 */
#if defined(M5_AUDIO_TSK1) && defined(M5_AUDIO_TSK2)
#define M5_AUD_HAVE_POOL	1
#define M5_AUD_NTSK		2
#else
#define M5_AUD_HAVE_POOL	0
#define M5_AUD_NTSK		1		/* 配列を 0 要素にしないためのダミー */
#endif
typedef struct {
	ID			tskid;
	void		(*fn)(void *);
	void		*arg;
	bool_t		used;
	uint32_t	notify;		/* FreeRTOS task notification の値 */
} M5_AUD_TSK;
static M5_AUD_TSK	m5_aud_tsk[M5_AUD_NTSK];

/*  cfg から呼ばれる共通エントリ（exinf = スロット番号）。 */
void
m5_audio_task_entry(EXINF exinf)
{
	M5_AUD_TSK	*t = &m5_aud_tsk[(uint_t) exinf];

	if (t->fn != NULL) {
		t->fn(t->arg);
	}
	/*  FreeRTOS のタスクは vTaskDelete(NULL) で終わるのが作法だが、
	 *  関数リターンで終わった場合もスロットを解放する。 */
	t->used = false;
	(void) ext_tsk();
}

#ifndef M5_USE_ESP_SHIM	/* 合成構成では esp/shim/esp_shim.c が定義する */

/*
 *  2026-08-04（決着・非公開作業記録/20260804-gcsections-dead-fix/）:
 *  この関数（と中の C-2-4 fail-closed 修正）は、**現行の golden 10 構成のどのバイナリにも
 *  入っていない**。「直した」がそのまま「効いている」だと誤読しないこと（A-5 と同型の罠）。
 *
 *  【なぜ】この定義が生きるのは `#ifndef M5_USE_ESP_SHIM`＝非合成 m5 構成のみで、
 *  10 構成中これに該当するのは `seam-s3-m5`（既定 `A1_M5_APP=eval`）だけである。
 *  この関数の唯一の実呼び出し元は M5Unified の `Speaker_Class.cpp`/`Mic_Class.cpp`
 *  （`xTaskCreate` 経由）だが、それらは `-DM5U_WITH_AUDIO=ON` の時しかコンパイルされず、
 *  `seam-s3-m5` は既定で OFF。⇒ 呼び手が 1 つも無いので `--gc-sections` が本関数
 *  （とセットで `esp_shim_task_notify_take`/`give`・`esp_shim_queue_*` 等）を
 *  丸ごと落とす。実測: `.obj` は定義を持つ（`nm` で `T esp_shim_task_create`）が、
 *  `xip/fmp_xip.elf` には 0 件（`logs/02-nm-obj-defined.txt`・`logs/04-final-elf-no-task-create.txt`）。
 *
 *  【死んでいるだけで無意味ではない】`-DM5U_WITH_AUDIO=ON -DA1_M5_AUDIO_PROBE=ON`
 *  （両方 opt-in・golden 10 構成のどれも立てない）で建てると、`Mic_Class.cpp`/
 *  `Speaker_Class.cpp` が実際にこの関数を呼び、`nm` で `xip/fmp_xip.elf` に本関数が
 *  現れることを確認済み（positive control、`logs/08-positive-control-linked.txt`）。
 *  `A1_M5_AUDIO_PROBE` は `非公開作業記録/20260725-audio-estimate/` の実機音声調査で
 *  実際に使われた診断経路であり、将来この非合成パスで音声を使う構成が golden に
 *  加われば、ここが生き点になる。golden を動かさずに「消す」より
 *  「死んでいると書いて残す」を選んだ理由はこれ。
 */
int32_t
esp_shim_task_create(void (*entry)(void *), const char *name,
					 uint32_t stack_size, void *param,
					 uint32_t freertos_prio, void **task_handle)
{
	(void) name; (void) freertos_prio;
#if M5_AUD_HAVE_POOL
	static const ID	tbl[M5_AUD_NTSK] = { M5_AUDIO_TSK1, M5_AUDIO_TSK2 };
	uint_t			i;

	/*  cfg のスタックは 4,096（M5_AUDIO_STACK_SIZE）。M5Unified の要求は
	 *  `1280 + dma_buf_len*4`（既定で約 2.3KB）なので通常は収まる。
	 *  C-2-4（2026-08-03・T-5）: 収まらない要求が来たら**生成しない**（fail-closed）。
	 *  旧実装は警告だけ出して**そのまま生成**していた（コメントは「黙って通さず」と
	 *  書いてあるのに、コードは通していた＝A-5 型の偽の権威）。溢れると実機で
	 *  静かに壊れ、壊れ方が診断不能になる。断れば呼出し側が失敗を見る。 */
	if (stack_size > 4096U) {
		syslog(LOG_ERROR, "m5_shim: audio task stack %u > provided 4096 -> 生成しない (要 cfg 見直し)",
			   (uint_t) stack_size);
		return(0);
	}
	for (i = 0U; i < (uint_t) M5_AUD_NTSK; i++) {
		if (!m5_aud_tsk[i].used) {
			break;
		}
	}
	if (i >= (uint_t) M5_AUD_NTSK) {
		/*  プール枯渇を黙って成功にしない（fail-closed）。 */
		syslog(LOG_NOTICE, "m5_shim: audio task pool exhausted (need >%d)", M5_AUD_NTSK);
		return(0);
	}
	m5_aud_tsk[i].tskid  = tbl[i];
	m5_aud_tsk[i].fn     = entry;
	m5_aud_tsk[i].arg    = param;
	m5_aud_tsk[i].notify = 0U;
	m5_aud_tsk[i].used   = true;
	if (task_handle != NULL) {
		*task_handle = (void *) &m5_aud_tsk[i];
	}
	return((act_tsk(tbl[i]) == E_OK) ? 1 : 0);
#else
	/*  cfg に音声タスクのスロットが無い構成（QEMU ハーネス等）。
	 *  **生成できないのが正しい振る舞い**なので、黙って成功にしない。 */
	(void) entry; (void) stack_size; (void) param; (void) task_handle;
	syslog(LOG_NOTICE, "m5_shim: この構成には音声タスクのスロットが無い（cfg 未定義）");
	return(0);
#endif
}

void
esp_shim_task_delete(void *task_handle)
{
	M5_AUD_TSK	*t = (M5_AUD_TSK *) task_handle;

	if ((t == NULL) || (t == (M5_AUD_TSK *) 0)) {
		/*  NULL = 自タスク  */
		ID	self;

		if (get_tid(&self) == E_OK) {
			uint_t	i;

			for (i = 0U; i < (uint_t) M5_AUD_NTSK; i++) {
				if (m5_aud_tsk[i].used && (m5_aud_tsk[i].tskid == self)) {
					m5_aud_tsk[i].used = false;
					break;
				}
			}
		}
		(void) ext_tsk();
		return;
	}
	t->used = false;
	(void) ter_tsk(t->tskid);
}


#endif /* !M5_USE_ESP_SHIM */

#ifndef M5_USE_ESP_SHIM
/*
 *  2026-08-01（台帳5・実装中に発見）: **合成構成では `#ifdef` を要る**。
 *
 *  【何が起きていたか】この notify 実装（`m5_aud_self`/`esp_shim_task_notify_take`/
 *  `esp_shim_task_notify_give`）は、以前は本ガードの**外**にあり、m5 の全構成
 *  （合成・非合成とも）で無条件にコンパイルされていた。一方、`m5_aud_tsk[]` を
 *  populate する**タスク生成側**（旧 `esp_shim_task_create()`）はこのファイルの
 *  他の箇所で既に `#ifndef M5_USE_ESP_SHIM` に入っており、**合成構成ではコンパイルされない**
 *  （台帳5・`esp_shim_task_create()` の実体が `esp/shim/esp_shim.c` 側へ入れ替わるため）。
 *  ⇒ 合成構成では **`m5_aud_tsk[]` が永久に空のまま**——`m5_aud_self()` は常に `NULL` を
 *  返し、`esp_shim_task_notify_take()` は常に `0` を返す（**通知が届かない**）。
 *  さらに深刻: `esp_shim_task_notify_give(handle)` は `handle` を無条件に
 *  `M5_AUD_TSK*` としてキャストする。合成構成では `handle` は実際には
 *  `esp/shim/esp_shim.c` の `SHIM_AUDIO_TSK`*（別レイアウトの構造体）を指しており、
 *  **型が違う構造体として読み書きする型混同**になっていた（実害の有無は未検証だが、
 *  正しい設計ではない）。
 *
 *  【対処】この notify 実装を本ガード（`#ifndef M5_USE_ESP_SHIM`）の**内側**へ移した。
 *  合成構成での `esp_shim_task_notify_take`/`give` は `esp/shim/esp_shim.c` が
 *  `shim_audio_tsk[]`（＝台帳5で新設した音声専用プール）向けに提供する。
 */

/*
 *  task notification（`ulTaskNotifyTake` / `xTaskNotifyGive` の実体）。
 *  設計は `esp/shim/esp_shim.c` の同名関数と同じ:
 *  値の判定を割込み禁止で行い、**解除してから** `slp_tsk`。
 *  その隙に give が来ても `wup_tsk` が**起床要求をラッチする**ので取りこぼさない。
 *  `slp_tsk`/`wup_tsk` は本ポートの他の場所で使っていないので、ラッチが他を乱さない。
 */
static M5_AUD_TSK *
m5_aud_self(void)
{
	ID		self;
	uint_t	i;

	if (get_tid(&self) != E_OK) {
		return(NULL);
	}
	for (i = 0U; i < (uint_t) M5_AUD_NTSK; i++) {
		if (m5_aud_tsk[i].used && (m5_aud_tsk[i].tskid == self)) {
			return(&m5_aud_tsk[i]);
		}
	}
	return(NULL);
}

uint32_t
esp_shim_task_notify_take(int clear_on_exit, uint32_t timeout_ms)
{
	M5_AUD_TSK	*t = m5_aud_self();
	uint32_t	v;
	ER			er;
	SIL_PRE_LOC;

	if (t == NULL) {
		return(0U);		/*  プール外タスクは通知値を持たない  */
	}
	for (;;) {
		SIL_LOC_INT();
		v = t->notify;
		if (v > 0U) {
			t->notify = (clear_on_exit != 0) ? 0U : (v - 1U);
			SIL_UNL_INT();
			return(v);
		}
		SIL_UNL_INT();
		if (timeout_ms == 0U) {
			return(0U);
		}
		er = (timeout_ms == 0xFFFFFFFFU)
			 ? slp_tsk() : tslp_tsk((RELTIM)(timeout_ms * 1000U));	/* ms→μs */
		if (er == E_TMOUT) {
			SIL_LOC_INT();
			v = t->notify;
			if (v > 0U) {
				t->notify = (clear_on_exit != 0) ? 0U : (v - 1U);
			}
			SIL_UNL_INT();
			return(v);
		}
	}
}

void
esp_shim_task_notify_give(void *task_handle)
{
	M5_AUD_TSK	*t = (M5_AUD_TSK *) task_handle;
	SIL_PRE_LOC;

	if (t == NULL) {
		return;
	}
	SIL_LOC_INT();
	t->notify++;
	SIL_UNL_INT();
	(void) wup_tsk(t->tskid);	/* E_QOVR（既にラッチ済み）は正常 */
}
#endif /* !M5_USE_ESP_SHIM */

/*
 *  ============================================================================
 *  ---- キュー（`m5_que_*`）は**この TU から撤去した**（2026-08-15・BL-G-3 段2）
 *  ============================================================================
 *  【何をしたか】ESP-IDF ドライバ（SPI マスタ・SD・I2S）のキューの写像先を
 *  `m5/compat/freertos/queue.h` で `m5_que_*` → **`esp_shim_ring_*`**
 *  （`esp/shim/esp_shim_ring.c`）へ移し、利用者が 0 になった `m5_que_*` の
 *  実装（`M5_QUE` 型・`m5_que[]`・`M5_QUE_MAX/CAP/ITEM`・`M5QUE_*` マクロ・8 関数）と、
 *  それに乗っていた `#ifndef M5_USE_ESP_SHIM` の `esp_shim_queue_*` の口を消した。
 *
 *  【なぜ】同じ役目（ISR 文脈で受信できるシム所有リング）の実装が 2 本在ると、
 *  片方だけ直す事故が起きる。段1（2026-08-14）で Wi-Fi 系統を
 *  `esp_shim_ring_*` へ移してあり、本段で m5 系統も寄せて **1 本にした**。
 *  意味論差の全数（等価 4・改善 4・退行リスク 4）は
 *  `非公開作業記録/20260814-ring-unification/RESULT.md` §11。
 *
 *  【消えた知見を残す】ここに在った実測の要点だけ引き継ぐ:
 *   ・**SPI マスタは 1 要素 20 バイトを要求する**（`spi_master.c` の
 *     `spi_trans_priv_t` ＝ ポインタ 3 本 12 ＋ `SOC_SPI_SCT_SUPPORTED` の
 *     `uint32_t reserved[2]` 8）。旧実装は `M5_QUE_ITEM=24`（`M5_SDSPI` 時）と
 *     いう**静的上限**でこれを受けており、超えると `create` が NULL を返し、
 *     `spi_bus_add_device()` が `ESP_ERR_NO_MEM`(0x101) になった（2026-07-26・p81）。
 *     `esp_shim_ring_create()` は**ヒープから任意寸法を取る**ので、この上限は無い。
 *   ・旧実装の枠は `M5_QUE_MAX`（`M5_SDSPI` 有 6・無 4）で **m5 専用**だった。
 *     リングの枠は `ESP_SHIM_RING_MAX`（8）で **Wi-Fi/BT と共有**する
 *     ——枠不足は `esp_shim_ring_n_create_fail` に出る（退行リスク R1・実機で見る）。
 *   ・LGFX は `spi_bus_add_device` の失敗を `ESP_LOGW` だけで続行する（**fail-open**）。
 *     ハンドルが NULL のまま描画へ進むので、**失敗はキュー側の計数でしか見えない**。
 *
 *  【`m5_qrecv_isr_n_call`/`_n_empty` は残す】写像先が変わっても
 *  `m5/compat/freertos/queue.h` の `xQueueReceiveFromISR` が数え続ける
 *  （`m5/shim/trace/m5_spi_trace.c` が読む）。実体はこのファイルの冒頭。
 */
/*
 *  【H4（2026-08-03）の教訓はどこへ行ったか】
 *  「ESP-IDF ドライバのキューを FMP3 のデータキュー（`esp_shim_queue_*`）へ
 *  写すと、SPI の ISR が `xQueueReceiveFromISR()` で受け取れず（`trcv_dtq`/
 *  `prcv_dtq` は `CHECK_TSKCTX_UNL_MYSTATE`＝タスク文脈専用）、失敗が『空』と
 *  区別付かない形に畳まれて転送が永久に始まらない」という欠陥の記録は、
 *  写像先そのものの説明として `m5/compat/freertos/queue.h` と
 *  `esp/shim/esp_shim_ring.h` の冒頭に在る。**写像先を戻すときは必ず読むこと。**
 *  実測は `非公開作業記録/20260803-lx6-sd-h4/RESULT.md`。
 */

/*
 *  ============================================================================
 *  `__atomic_fetch_{and,or}_8` の排他（**旧 `m5_que_*` と共有していた設計**）
 *  ============================================================================
 *  【2026-08-14・A-3】このネスト状態と mux の設計は、当時この TU に在った
 *  `m5_que_*` と 64bit アトミックの**両方**を 2 コアで安全にするために入れた。
 *  2026-08-15（BL-G-3 段2）で `m5_que_*` を撤去したので、**現在の利用者は
 *  64bit アトミックだけ**である（`m5_que_mux` も一緒に消した）。
 *  リング側（`esp/shim/esp_shim_ring.c`）は自分の `ring_xcore_acquire()` を持つ。
 *
 *  以下、設計の根拠（1 コアと 2 コアで何が違うか）を残す。
 */
#ifndef TNUM_PRCID
#error "m5_kernel_shim.c: TNUM_PRCID が見えていない（コア数で分岐できない）"
#endif
/*
 *  ============================================================================
 *  A-3（2026-08-14）: 2 コアでも安全にした。上の `#error` は撤去した。
 *  ============================================================================
 *  `esp_shim_m5_ext.c` が 2026-08-08 に採った載せ替え（共有ヘッダ
 *  `esp/shim/esp_shim_xcore_crit.h` の per-core nest/saved 設計）を、
 *  `__atomic_fetch_{and,or}_8` にも適用する
 *  （2026-08-14 時点では `m5_que_*` にも適用していた。2026-08-15 に撤去）。
 *
 *  **ただし M5CRIT とは mux の扱いが違う。ここが本段の設計判断である。**
 *  M5CRIT（`esp_shim_m5_ext.c`）は「両コアが取り合う共有ハードウェア資源」を
 *  守っているわけではないので `mux=NULL`（＝ネスト状態の per-core 化だけ）で
 *  足りた——直したのは B-3 型（割込み禁止状態の退避・復元がコアをまたいで
 *  破損する）だけで、相互排他は「M5 タスクはコア0固定」規約に依存したまま
 *  だった（`非公開作業記録/20260808-m5crit-lx6-xcore-safe/README.md`）。
 *
 *  64bit アトミックが守っているビットマップは**本当に共有された可変状態**であり、
 *  規約ではなく実際の相互排他が要る。⇒ **mux を実際に渡す**。
 *  `esp_shim_xcore_crit_enter(st, mux)` は mux!=NULL なら CAS で所有権を取り、
 *  他コアが保持中は取得できるまでスピンする（同一コアの再入は待たない）。
 *
 *  【状態は 1 つ・mux は資源ごと】ネスト状態（`nest[]`/`saved[]`）は
 *  この TU で 1 実体を共有する（2026-08-14 当時は `m5_que_*` と
 *  `__atomic_fetch_*_8` の 2 者で共有していた）。分けると、内側の区間を
 *  抜けた時点で PS が復元されてしまい、外側の区間が割込み禁止でなくなる
 *  （`esp_shim_xcore_crit.h` 冒頭 (1) と同型の壊れ方）。一方 mux は
 *  「どの資源を守るか」なので**資源ごと**にする（無関係なものを 1 本の
 *  スピンロックに載せない）。
 *
 *  【mux の free 表現】ここで作る mux は本ファイル内で完結しており、
 *  ESP-IDF の `SPINLOCK_INITIALIZER`（owner=0xB33FFFFF）は流れ込まない。
 *  `{0,0}` 初期化＝`esp/bt/stub/.../FreeRTOS.h` の
 *  `portMUX_INITIALIZER_UNLOCKED` と同じ表現で、xcore_crit.h の 2 段 CAS が
 *  両方の free 表現を受けるので安全側で一致する。
 *
 *  【1 コア（TNUM_PRCID<2）はバイト不変】下の `#else` は `SIL_PRE_LOC` /
 *  `SIL_LOC_INT()` / `SIL_UNL_INT()` へそのまま展開する。プリプロセス後の
 *  トークン列が従来と同一になるので、golden 10 構成は 1 バイトも動かない
 *  （matrix 10/10 MATCH で実証する）。
 *
 *  【直していない範囲（正直に）】
 *   ・`memorder` は従来どおり無視する（区間内で完結するため）。
 */
#if TNUM_PRCID >= 2

/*  合成構成では esp/shim/esp_shim.c、非合成では m5/compat/esp_shim_m5_ext.c が
 *  実体を持つ。ここは宣言だけを置く（どちらの構成でも解決する）。 */
extern uint32_t	esp_shim_int_disable(void);
extern void		esp_shim_int_restore(uint32_t state);

#include "esp_shim_xcore_crit.h"

/*  ネスト状態は 1 実体（上のコメント「状態は 1 つ・mux は 2 つ」）。 */
static struct esp_shim_xcore_crit_state	m5_shim_xcore_state =
											ESP_SHIM_XCORE_CRIT_STATE_INIT;
/*  資源ごとの mux。 */
static struct esp_shim_xcore_mux		m5_at64_mux	= { 0U, 0U };

#define M5AT64_PRE_LOC		((void) 0)
#define M5AT64_LOC()		esp_shim_xcore_crit_enter(&m5_shim_xcore_state, \
													  &m5_at64_mux)
#define M5AT64_UNL()		esp_shim_xcore_crit_exit(&m5_shim_xcore_state, \
													 &m5_at64_mux)

#else /* TNUM_PRCID >= 2 */

/*  1 コア: 従来と**同じトークン列**へ展開する（バイト不変のため）。 */
#define M5AT64_PRE_LOC		SIL_PRE_LOC
#define M5AT64_LOC()		SIL_LOC_INT()
#define M5AT64_UNL()		SIL_UNL_INT()

#endif /* TNUM_PRCID >= 2 */


/*  ---- heap（I2S の DMA バッファ確保）---- */
#ifndef M5_USE_ESP_SHIM	/* 合成構成では esp/shim/esp_shim.c が定義する */

void *
heap_caps_calloc(size_t n, size_t size, uint32_t caps)
{
	void	*p;

	(void) caps;		/* 内蔵 SRAM 単一プールなので caps は無視 */
	p = esp_shim_malloc(n * size);
	if (p != NULL) {
		memset(p, 0, n * size);
	}
	return(p);
}


#endif /* !M5_USE_ESP_SHIM */

void *
heap_caps_aligned_calloc(size_t align, size_t n, size_t size, uint32_t caps)
{
	/*  `esp_shim_malloc` の整列保証を確かめていないので、
	 *  **要求整列より大きく取って自前で切り上げる**。
	 *  元ポインタを捨てるので free できない——I2S はチャネル寿命中
	 *  保持し続ける（`i2s_free_dma_desc` は `free` を呼ぶが、本ポートの
	 *  `esp_shim_free` は単一プールで解放しない実装）。
	 *  **ここは「解放しない」ことを承知の上での実装である**と明記しておく。 */
	size_t	total = (n * size) + align;
	void	*raw;

	(void) caps;
	raw = esp_shim_malloc(total);
	if (raw == NULL) { return(NULL); }
	{
		uintptr_t	a = (uintptr_t) raw;
		uintptr_t	aligned = (a + (uintptr_t)(align - 1U)) & ~(uintptr_t)(align - 1U);

		memset((void *) aligned, 0, n * size);
		return((void *) aligned);
	}
}

/*
 *  ---- RTC クロック校正の**大声で失敗するスタブ** ----
 *
 *  **IDF の `rtc_clk.c` を持ち込まない。** 本プロジェクトはクロック周りで
 *  実機事故の履歴がある（`CLAUDE.md`「CPU クロックが 80MHz PLL から XTAL/2 へ
 *  低下したまま復帰しない不具合」／BT では **IDF の rtc_clk を直接使うと実機で
 *  ハングし vendored 版に戻した**——`build_bt_hal_lib_espidf_esp32s3.sh` 冒頭）。
 *
 *  **なぜスタブで足りるか（実測）**: I2S の既定クロック源は **PLL_F160M**
 *  （他は XTAL / PLL_D2）で、RTC 校正が要る源（LP_SLOW / RC_FAST / XTAL32K）は
 *  **選ばれない**。⇒ これらは**死んだ分岐**である。
 *
 *  **ただし「死んでいる」は前提であって保証ではない。** もし呼ばれたら
 *  前提が崩れているので、**黙って嘘の値を返さず syslog で叫ぶ**。
 *  0 を返すのは「明らかに使えない値」だからである（周波数 0 は成立しない）。
 */
uint32_t
rtc_clk_cal(uint32_t cal_clk, uint32_t slowclk_cycles)
{
	(void) cal_clk; (void) slowclk_cycles;
	syslog(LOG_ERROR, "m5_shim: rtc_clk_cal が呼ばれた＝I2S が RTC 系クロックを"
			 "選んだ。設計の前提（PLL_F160M のみ）が崩れている");
	return(0U);
}

uint32_t
rtc_clk_freq_cal(uint32_t cal_val)
{
	(void) cal_val;
	syslog(LOG_ERROR, "m5_shim: rtc_clk_freq_cal が呼ばれた（前提が崩れている）");
	return(0U);
}

void
esp_clk_slowclk_cal_set(uint32_t value)
{
	(void) value;
	syslog(LOG_ERROR, "m5_shim: esp_clk_slowclk_cal_set が呼ばれた（前提が崩れている）");
}

/*
 *  ---- 64bit アトミック（`__atomic_fetch_and_8` / `__atomic_fetch_or_8`）----
 *
 *  【なぜ要るか】ESP-IDF の I2S ドライバが 64bit のビット操作をアトミックに行う
 *  （チャネル占有ビットマップ）。**Xtensa は 64bit のアトミック命令を持たない**ので
 *  コンパイラが libatomic の関数版を呼ぶ。しかし本ツールチェーンに
 *  **libatomic が無い**（実測: `cannot find -latomic`）。⇒ 自前で供給する。
 *
 *  **割込み禁止で実装するのは、m5 構成が単一コアだから**である。
 *  **SMP で使うなら成立しない。** m5 が複数コアで動くようになったら
 *  `s32c1i`（Xtensa の compare-and-swap）を使う実装へ差し替えること。
 *  `memorder` は無視する（割込み禁止区間なので順序は保たれる）。
 *
 *  ============================================================================
 *  2026-07-28 修正 — **実機で発火した欠陥**（`part5h.md` に実測あり）
 *  ============================================================================
 *  【旧実装の欠陥】以前は `loc_cpu()` / `unl_cpu()`（FMP3 の**カーネル
 *  サービスコール**）で囲んでいた。この 2 つは**対称ではない**（逆アセンブル実測）:
 *
 *      loc_cpu : if (PS.INTLEVEL != 0) { 何もしない }  else { rsil 15 }
 *      unl_cpu : if (PS.INTLEVEL == 0 || p_locspn != NULL) { 何もしない }
 *                else { **rsil 0** }        ← **保存値へ戻すのではなく 0 へ落とす**
 *
 *  ⇒ **`PS.INTLEVEL = 15` の文脈から呼ぶと、ロックは no-op なのに
 *     アンロックだけが効いて INTLEVEL が 15 → 0 へ落ちる。**
 *  これは TOPPERS の仕様どおりの `unl_cpu()`（＝「CPU ロック解除」）であって
 *  `unl_cpu()` のバグではない。**バグは「保存/復元が要る場所でロック解除 API を
 *  使ったこと」**である。
 *
 *  【実機で確認した因果連鎖（`part5h.md` §3）】
 *      esp_psram_impl_enable()            ← PSRAM 初期化（カーネル起動前）
 *        → esp_gpio_reserve()             ← IDF
 *          → __atomic_fetch_or_8()        ← ここ（本関数）
 *            → unl_cpu() → rsil 0         ← PS.INTLEVEL が 15 → 0
 *      …以降ずっと INTLEVEL=0 のまま…
 *      → config_int() の enable_int(5) が INTENABLE へ 0x60 を書く
 *         （0x40 = CORE_INTENABLE_INIT = tick/INT6 が同時に許可される）
 *      → INTLEVEL=0 なので保留中の INT6（CCOMPARE0=0・CCOUNT 進行中）が即発火
 *      → Level-1 の入口は `target_hrt_initialize()` がまだ書いていない（ROM 既定）
 *      → 要因が下がらず**無音ハング**（例外 0・panic 0・決定論的）
 *
 *  【対処】TOPPERS 標準の **SIL 全割込みロック**（`core_sil.h` の
 *  `TOPPERS_disint()`/`TOPPERS_enaint()`）へ差し替える。
 *    ・**カーネル非依存**（サービスコールを呼ばない）＝**カーネル起動前でも正しい**
 *    ・**旧 PS を丸ごと復元**する（`wsr.ps`）＝INTLEVEL を壊さない＝**ネスト安全**
 *    ・**ISR 文脈でも成立する**（`loc_cpu()` は非タスク文脈で E_CTX を返すだけで
 *      **排他がゼロ**になっていた）
 *
 *  Fable レビュー #2（m5-2、`非公開作業記録/20260727-fable-review/README.md:56-61`）が
 *  指摘した「`loc_cpu`/`unl_cpu` への非ネスト安全な写像」と**同型の欠陥**である。
 *  ただしレビューが名指ししたのは `portENTER_CRITICAL_SAFE`/`_ISR` マクロで、
 *  **この 2 関数は挙げられていなかった＝別インスタンス**（レビューの見落とし）。
 *  またレビューが挙げた帰結（ISR で排他ゼロ）とも**違う帰結**で発火した。
 *
 *  フェーズ1 1-5（2026-08-06）: 上の「SMPで使うなら成立しない」は
 *  段11（統合レビュー）が正しく位置を特定していたが、実際に検査する `#error`
 *  が無かった（コメントのみ＝黙って2コアビルドが通る）。`m5_que_*` と
 *  同じ前提の上に立っているので同じ trip-wire を張った。
 *
 *  ------------------------------------------------------------------
 *  A-3（2026-08-14）: 2 コアでも**原子性が成立する**実装にした
 *  ------------------------------------------------------------------
 *  上の `#error`（フェーズ1 1-5）と、`ESP_SHIM_XCORE_NOTLINKED` による
 *  迂回（フェーズ3 段3-3）は撤去した。**前提そのもの（実体が自コア割込み
 *  禁止だけ）が成立しなくなった**ためである。
 *
 *  **`memorder` を無視できる根拠が変わった点に注意**。1 コアでは「割込み禁止
 *  区間なので順序は保たれる」で足りたが、2 コアではそれでは足りない
 *  （他コアは止まらない）。2 コア分岐では
 *    ・`esp_shim_xcore_crit_enter(..., &m5_at64_mux)` が **CAS(`s32c1i`) で
 *      所有権を取り、他コアが持っている間はスピンして待つ**
 *    ・`xtensa_core_cas()` は `"memory"` clobber を持ち、解放側は
 *      `memw` を撃ってから owner を落とす（`esp_shim_xcore_crit.h`）
 *  ので、区間内の read-modify-write は**両コアに対して不可分**になる。
 *  ⇒ per-core 化だけでは原子性は満たせない、という判断で mux を渡している
 *    （M5CRIT（`m5/compat/esp_shim_m5_ext.c`）は mux=NULL のままで、
 *     あちらが直したのは B-3 型だけである。**同じ載せ替えでも保証の範囲が
 *     違う**ので、同じ言葉で書かないこと）。
 *
 *  【`s32c1i` で 64bit を直接やらない理由】Xtensa の CAS は 32bit 幅しかない。
 *  64bit を 2 語の CAS ループで組むと ABA と語間の裂けが入るので、
 *  「32bit CAS で作った再入可能スピンロック＋自コア割込み禁止」で
 *  64bit の RMW を囲む形にした（ESP-IDF の `spinlock_acquire` と同型）。
 *
 *  【カーネル起動前でも正しい】この 2 関数は `esp_psram_impl_enable()` から
 *  カーネル起動前に呼ばれ得る（上の因果連鎖）。`esp_shim_xcore_crit_*` は
 *  サービスコールを呼ばず `rsil`/`s32c1i`/`wsr.ps` しか使わないので、
 *  この性質は 2 コア分岐でも保たれる。
 */
unsigned long long
__atomic_fetch_and_8(volatile void *ptr, unsigned long long val, int memorder)
{
	volatile unsigned long long	*p = (volatile unsigned long long *) ptr;
	unsigned long long			old;
	M5AT64_PRE_LOC;

	(void) memorder;
	M5AT64_LOC();
	old = *p;
	*p = old & val;
	M5AT64_UNL();
	return(old);
}

unsigned long long
__atomic_fetch_or_8(volatile void *ptr, unsigned long long val, int memorder)
{
	volatile unsigned long long	*p = (volatile unsigned long long *) ptr;
	unsigned long long			old;
	M5AT64_PRE_LOC;

	(void) memorder;
	M5AT64_LOC();
	old = *p;
	*p = old | val;
	M5AT64_UNL();
	return(old);
}

#if defined(M5_SDSPI)
/*  既定ビルドを**バイト不変**に保つため、SD 構成のときだけコンパイルする。
 *  35 run 比較してきた基準（a9076851…）を動かさない。 */
/*
 *  ============================================================================
 *  microSD（ESP-IDF SPI/SD）が要求するシムの供給（2026-07-26）
 *  ============================================================================
 *  要求集合は**リンクの実測**で確定した（`.steading` ではなく
 *  `非公開作業記録/20260726-cores3-microsd/SPI-MASTER-SIZING.md`）。
 *  **リンカが名を挙げたものだけ**を供給している。推定で足していない。
 */

/*
 *  フェーズ1 1-6（2026-08-06）: `m5/compat/freertos/portmacro.h:35-39` が
 *  同名 `xPortGetCoreID` を `static inline`（実コアIDを返す。
 *  `esp_shim_get_core_id()`→`get_pid()`経由）で既に提供している。本節の
 *  旧実装（常に0を返す非static強シンボル）は**別実装**であり、どちらが
 *  実際に呼ばれるかは呼出し側TUが`portmacro.h`を経由するか否かで割れる
 *  （事前生成 `.a`＝ESP-IDF実ヘッダでコンパイル済みのため`portmacro.h`を
 *  通らず、常にこの非staticシンボルへリンクされる）。
 *
 *  【実測】`esp/lib/i2s_esp32s3_espidf/libi2s.a`／
 *  `esp/lib/sdspi_esp32_espidf/libsdspi.a` が`xPortGetCoreID`へ未定義参照を
 *  持ち（`nm`実測）、`seam-s3-m5-factory`の最終ELFでは本節の「常に0」実装
 *  へリンクされている。1コアの現状は結果的に正しい値（コアは常に0）だが、
 *  2コア化すると**コア1をコア0と誤認する**（プロジェクトが繰り返し踏んだ
 *  「同名シンボルの多重実装」型、`portmacro.h`側コメント参照）。
 *
 *  【対処】重複実装を消し、`portmacro.h`と同じ真の実装
 *  （`esp_shim_get_core_id()`）へ一本化する。宣言はこのTUでは見えないので
 *  ここで前方宣言する（`esp_shim.h`丸ごとincludeは多重定義を誘発するため
 *  避ける——本ファイル冒頭のコメント・随所の`#ifndef M5_USE_ESP_SHIM`参照）。
 */
extern int32_t	esp_shim_get_core_id(void);

int	xPortGetCoreID(void);
int
xPortGetCoreID(void)
{
	return((int) esp_shim_get_core_id());
}

/*  割込みが割り当てられたCPU番号。本ポートは`xPortGetCoreID`と同じ値を返す
 *  （割込みハンドラは登録したコア上で動くという前提はXtensa割込みマトリクス
 *  の性質上常に成立するので、実行中コアIDをそのまま返してよい）。 */
int	esp_intr_get_cpu(void *handle);
int
esp_intr_get_cpu(void *handle)
{
	(void) handle;
	return((int) esp_shim_get_core_id());
}

/*
 *  そのポインタが PSRAM 上かどうか。
 *  **PSRAM を有効にしていない構成では常に false** が正しい。
 *  有効な構成（A1_M5_PSRAM=ON）では窓 0x3C000000-0x3E000000 を見るが、
 *  **我々の DROM(0x3C100000) もその窓に居る**ので、番地だけでは区別できない。
 *  ⇒ **保守的に false を返す**（「PSRAM ではない」と答える方が安全側:
 *  呼び側は DMA 可否の判断に使うので、内蔵 SRAM 扱いにしておく）。
 *  これは割り切りである。PSRAM をヒープへ繋ぐ段で見直すこと。
 */
bool_t	esp_ptr_external_ram(const void *p);
bool_t
esp_ptr_external_ram(const void *p)
{
	(void) p;
	return(false);
}

/*
 *  確保済みブロックのサイズ。本ポートのアリーナはヘッダに size を持つ
 *  （`m5_heap.c（旧 m5_display_smoke_heap.c）` の `m5_block_t`）。正確に返せる。
 */
extern size_t	esp_shim_block_size(void *ptr);
size_t	heap_caps_get_allocated_size(void *ptr);
size_t
heap_caps_get_allocated_size(void *ptr)
{
	return(esp_shim_block_size(ptr));
}

#endif /* M5_SDSPI */

/*
 *  RTC GPIO。
 *  当初（2026-07-26）は `sdspi_host.c`（A1_M5_SDSPI 専用）が「そのピンは
 *  RTC GPIO か」を尋ねる用途だけを想定し `#if defined(M5_SDSPI)` の内側に
 *  置いていたが、2026-08-01（Phase H M2C・LX6横展開）で common.cpp の
 *  ピン退避/復元経路（`lgfx::v1::pinMode`）が **M5_SDSPI と無関係に**
 *  同じ関数群を要求することが判明した（LX6 は `SOC_GPIO_SUPPORT_RTC_INDEPENDENT`
 *  が定義されないため common.cpp:432 の分岐が実行時コードとして残る。S3 は
 *  同マクロ=1 でこの分岐が丸ごとコンパイル時に消えるため、この呼び出しは
 *  これまで顕在化しなかった）。⇒ **既定ビルド（A1_M5_SDSPI=OFF）でも必要**
 *  なので M5_SDSPI ガードの外（無条件）へ出した。
 *
 *  CoreS3 の SD ピン（CLK36/MOSI37/MISO35/CS4）は **どれも RTC GPIO ではない**
 *  （S3 の RTC GPIO は GPIO0-21）。**GPIO4 だけは RTC 範囲に入る**が、
 *  本ポートは RTC IO を一切使っていないので**解除の必要が無い**。
 *  ⇒ `is_valid` は false を返し、`deinit` は何もしない。
 *  **IDF の `rtc_io.c` を入れない**理由: それを入れると `rtc_io_desc` /
 *  `rtc_io_num_map` / `io_mux_force_disable_lp_io_clock` …と
 *  **RTC IO のサブシステム一式**を引き込む（実測）。2 関数のために払う代償が大きい。
 */
bool_t	rtc_gpio_is_valid_gpio(int gpio_num);
bool_t
rtc_gpio_is_valid_gpio(int gpio_num)
{
	(void) gpio_num;
	return(false);
}

int	rtc_gpio_deinit(int gpio_num);
int
rtc_gpio_deinit(int gpio_num)
{
	(void) gpio_num;
	return(0);			/* ESP_OK */
}

/*
 *  2026-08-01（Phase H M2C）：LX6版 spi_bus_stub 導入に伴い M5GFX common.cpp の
 *  ピン退避/復元経路（rtc_gpio_pulldown_x / pullup_x）と M5Unified の
 *  Power/Speaker/Mic_Class（rtc_gpio_init 含む）がリンク要求するようになった分。
 *  上の 2 関数と**同じ理由**（本ポートは RTC IO 機能を一切使わない＝Deep Sleep
 *  wake-hold も RTC ドメインの pull 保持も設定しない）で no-op が安全。
 *  classic ESP32 の GPIO32/33（Core Basic のバックライト/RST）は S3と異なり
 *  RTC_GPIO 範囲（0,2,4,12-15,25-27,32-39）に入るが、no-op が安全な理由は
 *  「RTC_GPIOかどうか」ではなく「RTC hold/pull機能を使う経路（deep sleepの
 *  wake配線等）がこのポートに無い」ことなので、対象ピンがRTC範囲に入るか
 *  どうかによらず成立する。
 */
int	rtc_gpio_pulldown_dis(int gpio_num);
int
rtc_gpio_pulldown_dis(int gpio_num)
{
	(void) gpio_num;
	return(0);			/* ESP_OK */
}

int	rtc_gpio_pulldown_en(int gpio_num);
int
rtc_gpio_pulldown_en(int gpio_num)
{
	(void) gpio_num;
	return(0);			/* ESP_OK */
}

int	rtc_gpio_pullup_dis(int gpio_num);
int
rtc_gpio_pullup_dis(int gpio_num)
{
	(void) gpio_num;
	return(0);			/* ESP_OK */
}

int	rtc_gpio_pullup_en(int gpio_num);
int
rtc_gpio_pullup_en(int gpio_num)
{
	(void) gpio_num;
	return(0);			/* ESP_OK */
}

int	rtc_gpio_init(int gpio_num);
int
rtc_gpio_init(int gpio_num)
{
	(void) gpio_num;
	return(0);			/* ESP_OK */
}

#if defined(M5_SDSPI)
/*
 *  SD（ESP-IDF SPI/SD）が追加で要求したもの（リンカが名を挙げたものだけ・2026-07-26）。
 */

/*
 *  `esp_intr_alloc()`（フィルタ無し版）。
 *  `esp/shim/esp_shim_intr.c` は**意図的に定義していない**
 *  （intrstatus フィルタ付きの `esp_intr_alloc_intrstatus()` だけを提供する方針）。
 *  IDF の `spi_master.c` はフィルタ無し版を呼ぶので、**フィルタを NULL にして委譲する**。
 *  「無いから作る」ではなく「**同じ物にフィルタ無しで入る口**を開ける」だけである。
 */
extern int	esp_intr_alloc_intrstatus(int source, int flags, uint32_t intrstatus_reg,
									  uint32_t intrstatus_mask, void (*handler)(void *),
									  void *arg, void **ret_handle);
extern int	esp_intr_disable(void *handle);

/*
 *  2026-07-26（実機 p80 で**原因を突き止めた**）: `ESP_INTR_FLAG_INTRDISABLED`
 *  を尊重する。これが無いと **系全体が死ぬ**。
 *
 *  【突き止めた経路（すべて実測）】
 *    p79/p80: `spi_bus_add_device` → `spi_master_init_driver` の中で
 *             `esp_intr_alloc(…, flags | ESP_INTR_FLAG_INTRDISABLED, spi_intr, host, …)`
 *             （`spi_master.c:331`）→ **ret=0 で返る**
 *             → `spi_hal_init()` に**入って戻らない**（`<-` が出ない）
 *             → `[HB] alive` が **0 行**＝tick も UART も止まる
 *
 *  【なぜ死ぬか】`spi_hal_init()`（`hal/spi_hal.c`）は IDF のコメントどおり
 *  **意図的に「転送完了」割込みを立てる**:
 *      spi_ll_enable_int(hw);   // ペリフェラル側の割込み許可
 *      spi_ll_set_int_stat(hw); // 要因を立てる
 *  IDF は「`ESP_INTR_FLAG_INTRDISABLED` で確保したので**まだ飛ばない**」ことを
 *  前提にしている（コメントに明記されている）。
 *  ところが `esp/shim/esp_shim_intr.c` の `esp_intr_alloc_intrstatus()` は
 *  **`flags` のうち IRAM(0x400) と SHARED(0x200) しか見ておらず**、
 *  `p->enabled = true` と `ena_int()` で **無条件に CPU 線を有効化する**。
 *  ⇒ 立てた瞬間に `spi_intr(host)` が**半分しか初期化されていない host** に対して
 *    走る（`bus_driver_ctx[host_id]` はまだ NULL、デバイスは未登録）。
 *    SPI の割込みは**レベル**なので要因が落ちず **storm** になり、tick も UART も死ぬ。
 *
 *  【なぜここで直すか】`esp_shim_intr.c` を直すのが**意味論としては正しい**が、
 *  あのファイルは **m5 既定ビルドにも入っている**（`build.ninja` で実測: golden 4 構成は
 *  0 件・m5 は 5 件）。触れば表示 A 等級の既定ビルドの基準 sha が動き、
 *  **表示の非退行を別途実機で確かめる必要が出る**。
 *  ⇒ まず `M5_SDSPI` 限定のこの口で直す（**1 度に 1 つだけ変える**）。
 *  `esp_shim_intr.c` 側の穴は**残っている**——INTRDISABLED を渡す他の IDF 呼び出し
 *  （現状 m5 では無い）が現れたら同じ事故になる。恒久対処は `非公開作業記録` に残す。
 *
 *  【この順序（確保→即無効化）が安全な理由】確保した時点では
 *  **ペリフェラル側の割込み許可がまだ 0**（`spi_ll_enable_int` は後で `spi_hal_init` が
 *  立てる）。⇒ 窓の間に要因が立つことはない。タスク文脈でしか呼ばれない。
 */
#define M5_ESP_INTR_FLAG_INTRDISABLED	(1 << 11)	/* esp_intr_alloc.h:43 と同値 */

unsigned int	m5_intr_alloc_n_disabled_honored;	/* 効いた回数（0 なら効いていない） */

int	esp_intr_alloc(int source, int flags, void (*handler)(void *), void *arg, void **ret_handle);
int
esp_intr_alloc(int source, int flags, void (*handler)(void *), void *arg, void **ret_handle)
{
	int		er;
	void	*h = NULL;

	er = esp_intr_alloc_intrstatus(source, flags, 0U, 0U, handler, arg, &h);
	if (ret_handle != NULL) {
		*ret_handle = h;
	}
	if ((er == 0) && ((flags & M5_ESP_INTR_FLAG_INTRDISABLED) != 0) && (h != NULL)) {
		(void) esp_intr_disable(h);
		m5_intr_alloc_n_disabled_honored++;
		m5_log_now_u32("[INTR] ESP_INTR_FLAG_INTRDISABLED を尊重して即無効化した source=",
					   (unsigned int) source);
	}
	else if ((flags & M5_ESP_INTR_FLAG_INTRDISABLED) != 0) {
		/*  黙って落とさない。「尊重したつもり」を「尊重した」と読まないため。 */
		m5_log_now_u32("[INTR] INTRDISABLED を尊重**できなかった**（er/handle を見よ）"
					   " source=", (unsigned int) source);
		m5_log_now_u32("[INTR]   er=", (unsigned int) er);
		m5_log_now_u32("[INTR]   handle=", (unsigned int)(uintptr_t) h);
	}
	return(er);
}

/*
 *  ============================================================================
 *  案 A（`M5_SDSPI`）で**リンカが名を挙げた**もの（2026-07-26・p84）
 *  ============================================================================
 *  推測で足していない。`ld` の undefined reference を 1 件ずつ潰した:
 *
 *    libsdspi.a(sd_spi_master.o)      : esp_ptr_dma_ext_capable / heap_caps_aligned_alloc
 *                                      esp_shim_queue_send / esp_shim_time_us
 *    libsdspi.a(sd_sdspi_host.o)      : esp_shim_time_us / esp_log_buffer_hex_internal
 *    libsdspi.a(sd_sdspi_transaction.o): _lock_acquire / _lock_release
 *
 *  `esp_shim_queue_send` と `esp_shim_time_us` は名前だけ見ると既存に見えるが、
 *  実体は **`esp/shim/esp_shim.c`** に在り、**m5 構成はあのファイルをリンクしない**
 *  （`build.ninja` 実測: golden 4 構成のみが持つ）。⇒ m5 側に用意する必要がある。
 *  「同じ名前がどこかに在る」を「使える」と読まないこと。
 */

/*
 *  ---- esp_shim_time_us / esp_shim_queue_send / esp_shim_queue_msg_waiting ----
 *  段4（2026-08-02・M5_SDSPI×M5_USE_ESP_SHIM 合成構成で新規に踏んだ）:
 *    この3関数を無条件で定義すると、合成構成（M5_USE_ESP_SHIM、SD+Wi-Fi/BT
 *    シム同居）では **`esp/shim/esp_shim.c` が持つ同名の実体と多重定義になる**
 *    （実測: `a1_xip_build` の重複定義監査が
 *    `esp_shim_queue_msg_waiting/esp_shim_queue_send/esp_shim_time_us
 *    esp_shim.o m5_kernel_shim.o` で FAIL。`seam-lx6-m5-factory` に
 *    `A1_M5_SDSPI=ON` を初めて足したときに顕在化。それ以前は M5_SDSPI=ON は
 *    M5_USE_ESP_SHIM を伴わない m5_cores3_eval 等でしか使われておらず、
 *    この組み合わせ自体が新規だった）。
 *    ⇒ `esp_shim_queue_create`/`esp_shim_queue_recv`（上、624〜772行の
 *    `#ifndef M5_USE_ESP_SHIM` ブロック）と**同じ作法**で、合成構成では
 *    このファイルの実装を落とし `esp/shim/esp_shim.c` 側（SHIM_DTQ 経由の
 *    本実装）に委ねる。`esp_shim.c` はカーネル HRT ベースの
 *    `esp_shim_time_us()` と、BT/Wi-Fi で実績のある `esp_shim_queue_send()`
 *    （固定プール枯渇時のブロッキング契約まで作り込み済み）を既に持つ。
 *  `_lock_acquire`/`_lock_release`（この少し下）も同じ理由で
 *    `esp/shim/esp_shim_libc.c` 側（本物の mutex 実装）に委ねる。
 */
#ifndef M5_USE_ESP_SHIM

int64_t	esp_shim_time_us(void);
int64_t
esp_shim_time_us(void)
{
	return((int64_t) esp_timer_get_time());
}

#endif /* !M5_USE_ESP_SHIM */

/*  ---- heap_caps_aligned_alloc: 既存の aligned_calloc（:684）と同じ流儀 ---- */
void	*heap_caps_aligned_alloc(size_t align, size_t size, uint32_t caps);
void *
heap_caps_aligned_alloc(size_t align, size_t size, uint32_t caps)
{
	size_t	total = size + align;
	void	*raw;

	(void) caps;			/* 内蔵 SRAM 単一プールなので caps は無視 */
	if (align == 0U) { return(NULL); }
	raw = esp_shim_malloc(total);
	if (raw == NULL) { return(NULL); }
	/*  元ポインタを捨てるので free できない（既存 aligned_calloc と同じ承知の上）。 */
	return((void *)(((uintptr_t) raw + (uintptr_t)(align - 1U))
					& ~(uintptr_t)(align - 1U)));
}

/*
 *  ---- esp_ptr_dma_ext_capable: **保守的に false** ----
 *  本構成は PSRAM をヒープに繋いでいない（`A1_M5_PSRAM` は別 opt-in で、
 *  繋いでもいない）。⇒ 外部 RAM を DMA するポインタは存在しない。
 *  false は「外部 RAM ではない」＝ドライバに**内蔵 RAM 用の経路**を選ばせる。
 *  もし将来 PSRAM をヒープに繋いだら**ここが嘘になる**——その時に直すこと。
 */
bool_t	esp_ptr_dma_ext_capable(const void *p);
bool_t
esp_ptr_dma_ext_capable(const void *p)
{
	(void) p;
	return(false);
}

/*  ---- esp_log_buffer_hex_internal: ESP_LOG_BUFFER_HEX の実体。何もしない ---- */
void	esp_log_buffer_hex_internal(const char *tag, const void *buffer,
									uint16_t buff_len, int level);
void
esp_log_buffer_hex_internal(const char *tag, const void *buffer,
							uint16_t buff_len, int level)
{
	(void) tag; (void) buffer; (void) buff_len; (void) level;
}

/*
 *  ---- _lock_acquire / _lock_release ----
 *  `sdspi_transaction.c:18,98,183` が **SD トランザクション全体**を囲む
 *  排他に使う（`static _lock_t s_lock;`）。
 *
 *  `loc_cpu()` で実装してはいけない——区間は**ミリ秒級**（SD の応答待ちを含む）
 *  なので、その間割込みを止めると **tick が死ぬ**（p79/p80 で実際に系全体を殺した型）。
 *
 *  本構成では SD を触るのは `m5_sd_idf_probe()` の**単一タスクだけ**なので、
 *  排他は実際には要らない。⇒ **何もしない実装**にする。
 *  ただし「要らない」は前提であって保証ではない。**黙って無視すると、
 *  将来 2 タスクが同時に触ったときに「たまに壊れる」形で出る**。
 *  ⇒ **深さを数えて、入れ子／競合が起きたら大声で言う**。
 *  これは「no-op だが検出はする」設計であって、「安全だと仮定した」ではない。
 *
 *  段4：合成構成（M5_USE_ESP_SHIM）では `esp/shim/esp_shim_libc.c` が本物の
 *    mutex ベース実装を既に持つ（多重定義になるため、上と同じ理由で
 *    `!M5_USE_ESP_SHIM` の中でだけこの no-op 版を定義する）。
 */
#ifndef M5_USE_ESP_SHIM

static int	m5_sd_lock_depth;
unsigned int	m5_sd_lock_contention;		/* 0 でなければ前提が崩れている */

void	_lock_acquire(void *lock);
void
_lock_acquire(void *lock)
{
	SIL_PRE_LOC;

	(void) lock;
	SIL_LOC_INT();
	m5_sd_lock_depth++;
	if (m5_sd_lock_depth > 1) {
		m5_sd_lock_contention++;
	}
	SIL_UNL_INT();
	if (m5_sd_lock_contention != 0U) {
		m5_log_now_u32("[MK] _lock_acquire が入れ子／競合した（no-op 実装の前提が"
					   "崩れている。単一タスクのはずだった）depth=",
					   (unsigned int) m5_sd_lock_depth);
	}
}

void	_lock_release(void *lock);
void
_lock_release(void *lock)
{
	SIL_PRE_LOC;

	(void) lock;
	SIL_LOC_INT();
	if (m5_sd_lock_depth > 0) { m5_sd_lock_depth--; }
	SIL_UNL_INT();
}

#endif /* !M5_USE_ESP_SHIM */

/*  `m5_que_msg_waiting` はここに在った（キューに溜まっている件数）。
 *  2026-08-15（BL-G-3 段2）で `m5_que_*` 一式とともに撤去した。
 *  今の写像先は `esp_shim_ring_msg_waiting`（`esp/shim/esp_shim_ring.c`）。 */

#if defined(TOPPERS_ESP32_LX6)
/*
 *  ============================================================================
 *  esp_clk_tree_{lp_slow,lp_fast,rc_fast,rc_fast_d256,xtal32k}_get_freq_hz
 *  ============================================================================
 *  2026-08-02（段0・LX6移植・Task 3c、実リンクで判明）。
 *
 *  【なぜ要るか】classic ESP32 の `esp_hw_support/port/esp32/esp_clk_tree.c` の
 *  `esp_clk_tree_src_get_freq_hz()`（本物・無改変でリンクする）は `clk_src` 引数の
 *  switch で全クロック源を扱う1関数であり、リンカは**実行時に選ばれる枝ではなく
 *  静的に参照される全枝**を要求する。この5関数（本来
 *  `esp_hw_support/port/esp_clk_tree_common.c` が提供）は RTC_SLOW/RTC_FAST/
 *  RC_FAST/RC_FAST_D256/XTAL32K の各枝が呼ぶ。
 *
 *  【なぜ本物(`esp_clk_tree_common.c`)を使わないか】実測（Task 3c）: この5関数の
 *  本物の実装は `regi2c_ctrl_read_reg_mask`（`regi2c_ctrl.c`）→
 *  `rtc_clk_cal`/`rtc_clk_freq_cal`（`rtc_time.c`）→ `esp_clk_slowclk_cal_set`
 *  （`esp_clk.c`）→ `rtc_clk_8m_enable`（`rtc_clk.c`）→
 *  `esp_sleep_sub_mode_config`/`_dump_config`/`_force_disable`（sleep サブシステム
 *  一式）と芋づる式に依存が伸びる。RTC IO を避けた前掲の `rtc_gpio_is_valid_gpio`
 *  等と**同じ理由**（「2〜5関数のために巨大サブシステムを引き込まない」）で、
 *  本物ではなくここで直接シムする。
 *
 *  【本当に安全か（当て推量ではない根拠）】classic ESP32 の SPI2/SPI3 は
 *  クロック源選択（clock mux）を持たず、`spi_master.c`（IDF本物）は
 *  `SDSPI_HOST_DEFAULT()`/`spi_bus_config_t` 経由で常に
 *  `SPI_CLK_SRC_DEFAULT = SOC_MOD_CLK_APB`（`soc/clk_tree_defs.h`）を渡す。
 *  ⇒ `esp_clk_tree_src_get_freq_hz()` の呼び出しは**常に `SOC_MOD_CLK_APB` 枝**
 *  （`clk_hal_apb_get_freq_hz()`。本物のまま `clk_tree_hal.c` をリンクしている）
 *  だけが実行され、この5関数の枝は**本ポートの呼び出しパターンでは到達しない**。
 *  リンカが要求するのは静的参照のみで、実行時に呼ばれることは無い。
 *
 *  【fail-closed】「呼ばれない」という前提が崩れた場合に**沈黙しない**よう、
 *  大声でログを出してから明らかにおかしい値（0）を返す
 *  （`esp_clk_tree_src_get_freq_hz` は `freq_value==0` を `ESP_FAIL` にする
 *  ガードを持つので、万一到達しても「変な値で成功したふりをする」にはならない）。
 */
static uint32_t
m5_clk_tree_dead_branch(const char *fn)
{
	m5_log_now("[MK] esp_clk_tree_* の到達しないはずの枝が呼ばれた（fn=下記参照）"
			   "＝SPI_CLK_SRC_DEFAULT=APB 前提が崩れている。0 を返し ESP_FAIL にする");
	m5_log_now(fn);
	return(0U);
}

uint32_t	esp_clk_tree_lp_slow_get_freq_hz(int precision);
uint32_t
esp_clk_tree_lp_slow_get_freq_hz(int precision)
{
	(void) precision;
	return(m5_clk_tree_dead_branch("esp_clk_tree_lp_slow_get_freq_hz"));
}

uint32_t	esp_clk_tree_lp_fast_get_freq_hz(int precision);
uint32_t
esp_clk_tree_lp_fast_get_freq_hz(int precision)
{
	(void) precision;
	return(m5_clk_tree_dead_branch("esp_clk_tree_lp_fast_get_freq_hz"));
}

uint32_t	esp_clk_tree_rc_fast_get_freq_hz(int precision);
uint32_t
esp_clk_tree_rc_fast_get_freq_hz(int precision)
{
	(void) precision;
	return(m5_clk_tree_dead_branch("esp_clk_tree_rc_fast_get_freq_hz"));
}

uint32_t	esp_clk_tree_rc_fast_d256_get_freq_hz(int precision);
uint32_t
esp_clk_tree_rc_fast_d256_get_freq_hz(int precision)
{
	(void) precision;
	return(m5_clk_tree_dead_branch("esp_clk_tree_rc_fast_d256_get_freq_hz"));
}

uint32_t	esp_clk_tree_xtal32k_get_freq_hz(int precision);
uint32_t
esp_clk_tree_xtal32k_get_freq_hz(int precision)
{
	(void) precision;
	return(m5_clk_tree_dead_branch("esp_clk_tree_xtal32k_get_freq_hz"));
}
#endif /* TOPPERS_ESP32_LX6 */

/*
 *  ============================================================================
 *  spi_flash_cache_enabled()
 *  ============================================================================
 *  2026-08-02（Task 3d・Task 4 attempt 2の実リンクで判明）。
 *
 *  【なぜ要るか】`spi_master.c`（`esp-idf/components/esp_driver_spi/src/gpspi/
 *  spi_master.c`）の `check_trans_valid()`（`libsdspi.a` 経由でリンクされる。
 *  Task 1で導入済み）は次の形をしている（`spi_master.c:1160-1162`）:
 *      if (esp_ptr_external_ram(trans_desc->tx_buffer)
 *          || esp_ptr_external_ram(trans_desc->rx_buffer)) {
 *          SPI_CHECK(spi_flash_cache_enabled(), ...);
 *      }
 *  demo アプリ（Task 3c 検証時）では SD probe 自体が呼ばれず `--gc-sections` で
 *  捨てられていたが、eval アプリ（`A1_M5_APP=eval`・`A1_M5_SDSPI=ON`）で
 *  SD probe が実際に走ることでリンクに現れた（Task 4 attempt 2）。
 *
 *  【なぜ安全にstub化できるか（Task 3d 実装時に自分で確認した根拠）】
 *  `spi_flash_cache_enabled()` が呼ばれるのは tx/rx バッファが PSRAM 上に
 *  ある場合だけ。本ポートの `esp_ptr_external_ram()`（本ファイル上の
 *  スタブ、直上参照）は**常に false を返す**ので、この if 自体が本ポートでは
 *  恒常的に成立しない——`m5_sdcard_idf.c` の実際のバッファ配置を云々するより
 *  前の段階で、判定関数そのものが false 固定という、より強い意味で dead
 *  branch である。
 *  念のため `m5_sdcard_idf.c`（Task 4 が SD probe に使うセクタ読み出し
 *  バッファの実体）も確認した: `m5_sd_b0a`/`m5_sd_b0b`/`m5_sd_b1`
 *  （`m5/drivers/m5_sdcard_idf.c:141-143`）はいずれも
 *  `static uint8_t buf[512] __attribute__((aligned(4)))` というファイル
 *  スコープの静的配列であり、`ps_malloc`/`heap_caps_malloc(...
 *  MALLOC_CAP_SPIRAM...)` 等の PSRAM 確保は一切使っていない（grep で
 *  確認済み・ヒットなし）。`sdmmc_read_sectors()` へはこれらのポインタを
 *  そのまま渡している（同ファイル:668,677,680）ので、trans_desc の
 *  tx/rx バッファが PSRAM になることはない。
 *  Task 3cの`esp_clk_tree_*`スタブ群と同じ性質（リンカが要求するだけで
 *  実行時には到達しない）。
 *
 *  【スコープ】この関数はチップに依存しない一般の M5_SDSPI 要求なので
 *  （呼び出し元 `spi_master.c` は esp32/esp32s3 共通コード）、
 *  `TOPPERS_ESP32_LX6` ガードの外・`M5_SDSPI` の中に置く。
 *
 *  戻り値は「到達しない」前提なので意味を持たないが、`true` を返しておく
 *  （`SPI_CHECK` は偽なら ESP_ERR_INVALID_STATE で早期 return するだけで、
 *  他に副作用は無い）。
 */
bool_t	spi_flash_cache_enabled(void);
bool_t
spi_flash_cache_enabled(void)
{
	return(true);
}

#endif /* M5_SDSPI */
