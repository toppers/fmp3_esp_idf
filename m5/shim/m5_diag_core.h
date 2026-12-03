/*
 *  M5 バリアント共通の観測基盤 — 宣言（実体は m5_diag_core.c）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  2026-08-01：`m5/app/m5_display_smoke/m5_diag.c` から分離。
 *  ここに置く宣言は、`m5/shim/m5_kernel_shim.c`・`m5/shim/m5_gpio_stub.c`・
 *  `m5/shim/m5_spi_bus_stub.c`・`m5/shim/m5_idf_stubs.c`・`m5/drivers` 配下・
 *  `m5/util` 配下という、M5バリアントの全アプリで無条件にリンクされるファイル群
 *  から実際に呼ばれている（grep -rn で実測確認済み）。すなわち特定調査専用の
 *  計装ではなく、「呼ばれたのに痕跡を残さない no-op を作らない」という
 *  本プロジェクトの恒久的な安全網である。
 *
 *  投機的な深掘り診断（`m5_spin_cyc_handler`とその配下一式）は
 *  `m5/app/m5_cores3_eval/m5_diag_investigate.c`（旧 m5_diag.c の残り）にある。
 *  こちらは smoke/wifi アプリ専用で、m5_cores3_demo には不要。
 */

#ifndef M5_DIAG_CORE_H
#define M5_DIAG_CORE_H

#include <kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 *  ==================================================================
 *  tick 診断カウンタ（宣言はここ、実体は m5_diag_core.c）
 *  ==================================================================
 *  TOPPERS_M5_TICK_DIAG が未定義のビルド（＝golden 構成、および本マクロを
 *  与えない QEMU ハーネス）では配列自体が存在せず、M5_TD は 0 を返す。
 */
#ifdef TOPPERS_M5_TICK_DIAG
#define M5_TDIAG_NUM		11U
extern volatile uint32_t	_m5_tdiag[M5_TDIAG_NUM];
#define M5_TD(i)	((unsigned int) _m5_tdiag[(i)])
#else /* TOPPERS_M5_TICK_DIAG */
#define M5_TDIAG_TICK		0U
#define M5_TDIAG_SET		1U
#define M5_TDIAG_SET_MISS	2U
#define M5_TDIAG_RESCUE		3U
#define M5_TDIAG_RAISE		4U
#define M5_TDIAG_RAISE_MISS	5U
#define M5_TDIAG_CLEAR		6U
#define M5_TDIAG_LAST_HRT	7U
#define M5_TDIAG_LAST_CMP	8U
#define M5_TDIAG_LAST_CC	9U
#define M5_TDIAG_LAST_SITE	10U
#define M5_TD(i)	0U
#endif /* TOPPERS_M5_TICK_DIAG */

/*  即時出力ログ（m5_log_now / m5_log_now_u32）— 停止位置特定用。
 *  m5_putc_now_ext / m5_uart_stall_count は m5/shim/m5_stub_trace.h が
 *  既に宣言しているのでここでは重複させない。 */
extern void			m5_log_now(const char *msg);
extern void			m5_log_now_u32(const char *msg, unsigned int v);
extern volatile unsigned int	m5_uart_stall;		/* 出力打ち切り回数（sticky） */

/*  到達点マーカ（m5_mark/m5_mark_u32 が更新。周期ハンドラが再出力する）。 */
extern void			m5_mark(const char *tag, unsigned int id);
extern void			m5_mark_u32(const char *tag, unsigned int id, unsigned int v);
/*  出力しない到達点マーカ（ホットパス用。周期ハンドラが最後の id/seq を再出力）。 */
extern void			m5_ckpt_set(unsigned int id);
/*  出力を一切伴わない到達点マーカ（GPIO スタブ等のホットパス用）。 */
extern void			m5_ckpt_set_quiet(unsigned int id);
/*  直近の到達点マーカ（id<<16|seq）。周期ハンドラの [HB]/[SPIN] が読む。 */
extern volatile unsigned int	m5_ckpt_id;
extern volatile unsigned int	m5_ckpt_seq;

/*
 *  割込みが生きているかを直接答えるための計装。
 *  m5_log_now_ps()   … 呼んだ「その場」の PS / INTENABLE を即時出力する
 *                      （タスク文脈から呼ぶこと。ISR 文脈は INTENABLE=0 が正常）。
 *  m5_ps_snapshot()  … PS / INTENABLE と site 番号を大域へ退避するだけ（出力しない）。
 *                      タスクがスピンに入っても、周期ハンドラが最後の退避値を再出力する。
 *  m5_ctr[]          … シムの呼出し回数。周期ハンドラが毎秒ダンプするので、
 *                      「動いていないのか（固着）／回り続けているのか（ライブロック）」
 *                      をタスクへ触れずに弁別できる。
 */
extern void			m5_ps_snapshot(unsigned int site);
/*  最後にタスク文脈で見た PS/INTENABLE/退避元 site。m5_log_now_ps（評価専用）と
 *  m5_ps_snapshot（共有）の両方が書く。周期ハンドラの [HB] が読む。 */
extern volatile unsigned int	m5_ps_task;
extern volatile unsigned int	m5_ie_task;
extern volatile unsigned int	m5_ps_site;
/*  m5_ps_snapshot() の site 番号（どのシムで最後に採った PS かが分かる）。 */
#define M5_PSSITE_MARK		0x01U
#define M5_PSSITE_MALLOC	0x02U
#define M5_PSSITE_SEMTAKE	0x03U
#define M5_PSSITE_YIELD		0x04U
#define M5_PSSITE_DELAY		0x05U
#define M5_PSSITE_TASKPRE	0x06U	/* begin() 直前（タスク文脈・明示） */

extern volatile unsigned int	m5_ctr[];
/*  m5_ctr[] の添字（シム側は extern 宣言だけで参照する）。 */
#define M5_CTR_MALLOC		0	/* esp_shim_malloc（operator new の写像先） */
#define M5_CTR_FREE			1	/* esp_shim_free */
#define M5_CTR_MICROS		2	/* esp_timer_get_time（lgfx micros()/millis()） */
#define M5_CTR_YIELD		3	/* esp_shim_task_yield（lgfx の I2C 完了待ちループ） */
#define M5_CTR_DELAY		4	/* esp_shim_task_delay（vTaskDelay） */
#define M5_CTR_SEMTAKE		5	/* esp_shim_sem_take */
#define M5_CTR_SEMGIVE		6	/* esp_shim_sem_give */
#define M5_CTR_GPIO			7	/* GPIO スタブ */
#define M5_CTR_I2C			8	/* I2C スタブ */
#define M5_CTR_HEAPCAPS		9	/* heap_caps_malloc */
#define M5_CTR_NUM			10

/*  main_task スタックの高水位（実使用量）。m5_ps_snapshot（＝シムの全ホットパス）で
 *  SP の最小/最大を記録するだけ。周期ハンドラの [HB] が読む。 */
extern uint32_t		m5_sp_min;
extern uint32_t		m5_sp_max;

Inline uint32_t
m5_rd_ps(void)
{
	uint32_t	v;
	__asm__ __volatile__ ("rsr %0, ps" : "=a"(v));
	return(v);
}

Inline uint32_t
m5_rd_intenable(void)
{
	uint32_t	v;
	__asm__ __volatile__ ("rsr %0, intenable" : "=a"(v));
	return(v);
}

Inline uint32_t
m5_rd_sp(void)
{
	uint32_t	v;
	__asm__ __volatile__ ("mov %0, a1" : "=a"(v));
	return(v);
}

Inline uint32_t
m5_rd_ccount(void)
{
	uint32_t	v;
	__asm__ __volatile__ ("rsr %0, ccount" : "=a"(v));
	return(v);
}

Inline uint32_t
m5_rd_ccompare0(void)
{
	uint32_t	v;
	__asm__ __volatile__ ("rsr %0, ccompare0" : "=a"(v));
	return(v);
}

/*  観測用複製出力ピン(GPIO17,18)を張る。m5/shim/m5_gpio_stub.c と
 *  m5/shim/m5_psram.c からも呼ばれる（実体は m5_diag_core.c、旧
 *  m5_display_smoke.c から2026-08-01に移動）。 */
extern void			m5_route_u0txd_portc(void);

/*
 *  ==================================================================
 *  1-17：UART に依存しない生存記録（out-of-band 観測、.diag_noinit）
 *  ==================================================================
 *  構造体・実体変数はここで共有する（m5_ckpt_set/m5_mark/m5_ps_snapshot が
 *  更新する）。読み出し・報告（m5_surv_dump_prev 等）とチェックサム・
 *  自己リセットは m5_diag_investigate.c 側にある（評価専用）。
 *
 *  【解く問題】1-16 までの観測は **すべて UART0（Grove Port C 複製出力）という
 *    単一チャネル**を通っている。実機 run では device 時刻 ~11s で
 *    タスク文脈（[WT]）と ISR 文脈（[HB]）が**同時に**途絶し、以後 174s 無音・
 *    リセット無し・例外無し・uart_stall=0 だった。この観測からは
 *      (A) CPU が本当に止まった（両文脈とも進んでいない）
 *      (B) CPU は動いているが**出力チャネルだけ**が壊れた
 *    を**原理的に区別できない**。両者は UART 上では同じ「無音」に見える。
 *
 *  【方式】UART を通さない記録媒体＝**リセットを跨いで残る SRAM**
 *    （`.diag_noinit`、NOLOAD かつ start.S の BSS クリア範囲外）へ、
 *      ・タスク文脈の生存カウンタ（m5_ps_snapshot＝全シムホットパスの合流点）
 *      ・ISR 文脈の生存カウンタ（周期ハンドラ）
 *      ・最終 ckpt id / seq / ccount / 最後に触れた GPIO ピン
 *      ・UART0 と観測ピン GPIO17/18 のレジスタ像（毎秒）
 *    を書き続け、**次回起動時に前回値を読み出す**。これで (A)/(B) が事後に
 *    決着する（判定表は m5_diag_investigate.c の m5_surv_dump_prev のコメント参照）。
 *
 *  【重要な制約：SRAM は電源断で消える】したがって観測手順は必ず
 *    「走らせる → **電源を落とさずにリセット** → 次の起動で読む」でなければ
 *    ならない。ESP-IDF の documented な保証も同じで、`__NOINIT_ATTR` は
 *    "will not be initialized at startup and should keep its value after
 *     **software restart**"（esp-idf/docs/en/api-guides/memory-types.rst:43）
 *    であって power cycle は含まない。CHIP_PU(EN) を落とす外部リセットは
 *    デジタル LDO ごと切るため SRAM は保持されない。よって推奨は
 *    **チップ自身による software reset**（M5_SURV_SELFRESET_SEC、
 *    m5_diag_investigate.c 側）。
 *
 *  【領域が上書きされないことの根拠（実アドレスで確認済み）】
 *    ・本ビルドの `.diag_noinit` は 0x3FCAD1F8（fmp_xip.elf の readelf 実測）。
 *    ・start.S の BSS クリアは [__bss_start, __bss_end) で、__bss_end は
 *      .kernel_bss 終端＝0x3FCAD1F8（esp32s3_xip_m5.ld）。**.diag_noinit は
 *      その外側（後方）**なので 0 クリアされない。
 *    ・ESP-IDF 2nd-stage bootloader が使う最も低い DRAM 番地は
 *      iram_seg = 0x403C8700（bootloader.ld の実定数から算出）＝
 *      DRAM 別名 0x3FCD8700。ROM のスタックは 0x3FCEB710（soc.h:220）。
 *      いずれも 0x3FCAD1F8 より **176KB 以上上**にあり、本領域を踏まない。
 *  ------------------------------------------------------------------
 */

/*  実 seam(XIP) ビルドだけが esp32s3_xip_m5.ld＝`.diag_noinit` 出力セクションを
 *  持つ。QEMU ハーネス（esp32s3_devkitc.ld、SRAM plain）は持たないので、
 *  orphan section を作らないよう通常 .bss へフォールバックする
 *  （diag_recorder.c の DIAG_NOINIT_ATTR と同じ作法）。フォールバック時は
 *  cross-reset 永続性だけが無く、コードパスは完全に同一である。 */
#if defined(TOPPERS_M5_SURV_NOINIT)
#define M5_SURV_ATTR	__attribute__((section(".diag_noinit")))
#else
#define M5_SURV_ATTR
#endif

#define M5_SURV_MAGIC		0x4D355356U		/* "M5SV" */
#define M5_SURV_VERSION		1U
#define M5_SURV_NREG		10U

typedef struct {
	/*  --- ヘッダ（checksum 非対象） --- */
	uint32_t	magic;
	uint32_t	version;
	uint32_t	boot_count;
	/*  --- 高頻度更新（checksum 非対象）---
	 *  ホットパス（GPIO ビットバングは 2us 刻み）から呼ばれるので、
	 *  ここで毎回 checksum を回すことはできない。diag_recorder.c が
	 *  heartbeat を checksum 対象外にしているのと同じ理由・同じ扱い。 */
	uint32_t	task_alive;		/* m5_ps_snapshot 通過回数（タスク文脈） */
	uint32_t	isr_alive;		/* 周期ハンドラ発火回数（ISR 文脈）     */
	uint32_t	ckpt_id;		/* 最終 ckpt id                         */
	uint32_t	ckpt_seq;		/* 最終 ckpt seq                        */
	uint32_t	last_ccount;	/* 最終 ccount（タスク／ISR いずれか）  */
	uint32_t	last_gpio;		/* 最後に触れた GPIO ピン(0x100|pin)    */
	/*  --- ここから 1Hz 更新＝checksum 対象（seal_seq 〜 reg[] まで） --- */
	uint32_t	seal_seq;		/* 封印通番（毎秒 +1）                  */
	uint32_t	seal_ccount;
	uint32_t	hb_count;
	uint32_t	uart_stall;
	uint32_t	gpio_guard;
	uint32_t	ps_task;
	uint32_t	ie_task;
	uint32_t	ps_site;
	uint32_t	reg[M5_SURV_NREG];
	/*  --- checksum（末尾固定・自身は非対象） --- */
	uint32_t	checksum;
} m5_surv_t;

extern m5_surv_t			m5_surv;
extern volatile bool_t		m5_surv_ready;

#ifdef __cplusplus
}
#endif

#endif /* M5_DIAG_CORE_H */
