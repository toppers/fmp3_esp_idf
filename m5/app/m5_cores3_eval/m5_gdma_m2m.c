/*
 *  TOPPERS/FMP3 ESP32-S3 移植 — GDMA memory-to-memory ブリングアップ（G-1）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  ============================================================================
 *  設計メモ（2026-07-22）— 設計本文 非公開作業記録/20260722-gdma-design/README.md §4
 *  AC は同 §4 の AC-G1〜G7（実装前に commit 済: 9ebc404）
 *  ============================================================================
 *
 *  【なぜ M2M なのか — ブリングアップの乗り物】
 *  カメラや audio で GDMA を初めて動かすと、失敗したときに
 *  「割込みシムが悪いのか／GDMA 設定が悪いのか／センサや I2S が悪いのか」が
 *  **切り分けられない**。本プロジェクトが繰り返し払ってきた代償はここにある。
 *
 *  GDMA の **M2M（メモリ間転送）** は
 *    - **外部ハードウェアを一切必要とせず**
 *    - 結果が **memcmp でバイト検証でき**
 *    - G-1 が要求する要素（チャネル確保／ディスクリプタ／**intrstatus 経由の
 *      EOF 割込み**／enable・disable・free）を**全部通る**
 *  S3 の GDMA が M2M を持つことは実測で確認済み:
 *    `gdma_ll.h:70` GDMA_LL_AHB_M2M_CAPABLE_PAIR_MASK 0x1F（pair 0〜4 が M2M 可）
 *    `gdma_ll.h:365` in.conf0.mem_trans_en = (periph == GDMA_TRIG_PERIPH_M2M)
 *
 *  【レジスタ番地・ビット（すべて一次情報で確定。推測しない）】
 *    reg_base.h              DR_REG_GDMA_BASE = 0x6003F000
 *      （リンカも PROVIDE(GDMA=0x6003F000)。esp32s3.peripherals.ld:40）
 *    gdma_reg.h  チャネル間隔 = 0xC0（IN_CONF0_CH0=+0x00 / CH1=+0xC0。:15,:1047）
 *      +0x00 IN_CONF0   : IN_RST=BIT(0)(:44)  MEM_TRANS_EN=BIT(4)(:18)
 *      +0x08 IN_INT_RAW / +0x0C IN_INT_ST / +0x10 IN_INT_ENA / +0x14 IN_INT_CLR
 *            IN_SUC_EOF = BIT(1)（:136,199,261,323）
 *      +0x20 IN_LINK    : INLINK_ADDR=[19:0](:470)  INLINK_START=BIT(22)(:450)
 *      +0x48 IN_PERI_SEL: PERI_IN_SEL=[5:0](:558)
 *      +0x60 OUT_CONF0  : OUT_RST=BIT(0)(:600)
 *      +0x80 OUT_LINK   : OUTLINK_ADDR=[19:0](:953) OUTLINK_START=BIT(21)(:940)
 *      +0xA8 OUT_PERI_SEL: PERI_OUT_SEL=[5:0](:1042)
 *      +0x3C8 MISC_CONF : GDMA_CLK_EN=BIT(4)(:5217)
 *    system_reg.h SYSTEM_PERIP_CLK_EN1_REG=+0x1C(:299) SYSTEM_DMA_CLK_EN=BIT(6)(:326)
 *                 SYSTEM_PERIP_RST_EN1_REG=+0x24(:561) SYSTEM_DMA_RST=BIT(6)(:588)
 *    interrupts.h ETS_DMA_IN_CH0_INTR_SOURCE = 66（LCD_CAM=24 からの連番。
 *                 MAP レジスタ 0x108 = 66*4 で検算済）
 *
 *  【ディスクリプタ】hal/dma_types.h:21-33（12 バイト・4 バイト境界）
 *    dw0: size[11:0] / length[23:12] / err_eof[28] / suc_eof[30] / owner[31]
 *    owner=1 が「DMA が所有」。転送完了で DMA が 0 に落とす。
 *
 *  【INLINK_ADDR が 20bit しかない件】
 *  ディスクリプタ番地の下位 20bit だけを書く。上位は「内蔵 SRAM のどこか」で
 *  暗黙に決まる。⇒ **ディスクリプタとバッファは内蔵 SRAM に置く必要がある**
 *  （`static` 変数なので .bss＝内蔵 SRAM に載る。PSRAM は使わない）。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>

#include <stdint.h>
#include <string.h>

#include "m5_gdma_guard.h"		/* m5_gdma_ch0_snapshot/restore（2026-08-01 に m5/drivers/ へ分離） */

extern void m5_log_now(const char *msg);
extern void m5_log_now_u32(const char *msg, unsigned int v);

/*  G-1 割込みシム（esp/shim/esp_shim_intr.c）。 */
struct intr_handle_data_t;
extern int esp_intr_alloc_intrstatus(int source, int flags,
									 uint32_t intrstatusreg, uint32_t intrstatusmask,
									 void (*handler)(void *), void *arg,
									 struct intr_handle_data_t **ret_handle);
extern int esp_intr_disable(struct intr_handle_data_t *handle);
extern int esp_intr_enable(struct intr_handle_data_t *handle);
extern int esp_intr_free(struct intr_handle_data_t *handle);
extern volatile uint32_t esp_shim_intr_n_isr[];
extern volatile uint32_t esp_shim_intr_n_call[];
/*  ISR 入口。AC-G4 でタスク文脈から直接呼んでフィルタ判定を試す。 */
extern void esp_shim_intr_isr(intptr_t exinf);
/*
 *  2026-07-26: **スロット番号を決め打ちしないための口**（`esp_shim_intr.c`）。
 *  【なぜ要るか】案 A（`A1_M5_SDSPI`）では IDF の SPI マスタが
 *  **スロット 0（＝CPU 線 4）を恒久的に占有**する。以降の確保が 1 つずつずれるので、
 *  `esp_shim_intr_n_isr[1]` や `esp_shim_intr_isr(1)` のような決め打ちは
 *  **別スロットを見る／叩く**ことになり、実機で `filter_pass=FAIL_ALWAYS_REJECTS` と
 *  `chain=FAIL_ONLY_ONE` を出した（p82/p83 で 3 run 再現）。
 *  あれは**機能の退行ではなく試験の決め打ちが原因**だった。
 */
extern int esp_shim_intr_slot_of_source(int source);
extern int esp_shim_intr_cpu_line_of(int idx);

/*  ---- レジスタ（上記の一次情報どおり） ---- */
#define GDMA_BASE				0x6003F000U
#define GDMA_CH_STRIDE			0xC0U
#define GDMA_R(ch, off)			((uint32_t *)(uintptr_t)(GDMA_BASE + (ch) * GDMA_CH_STRIDE + (off)))
#define GDMA_MISC_CONF			((uint32_t *)(uintptr_t)(GDMA_BASE + 0x3C8U))

#define OFF_IN_CONF0			0x00U
#define OFF_IN_INT_RAW			0x08U
#define OFF_IN_INT_ST			0x0CU
#define OFF_IN_INT_ENA			0x10U
#define OFF_IN_INT_CLR			0x14U
#define OFF_IN_LINK				0x20U
#define OFF_IN_PERI_SEL			0x48U
#define OFF_OUT_CONF0			0x60U
#define OFF_OUT_LINK			0x80U
#define OFF_OUT_PERI_SEL		0xA8U

#define BIT_IN_RST				(1U << 0)
#define BIT_MEM_TRANS_EN		(1U << 4)
#define BIT_IN_SUC_EOF			(1U << 1)
#define BIT_INLINK_START		(1U << 22)
#define BIT_OUT_RST				(1U << 0)
#define BIT_OUTLINK_START		(1U << 21)
#define BIT_GDMA_CLK_EN			(1U << 4)
#define LINK_ADDR_MASK			0x000FFFFFU

#define SYS_PERIP_CLK_EN1		((uint32_t *)(uintptr_t)0x600C001CU)
#define SYS_PERIP_RST_EN1		((uint32_t *)(uintptr_t)0x600C0024U)
#define SYS_DMA_BIT				(1U << 6)

/*  ETS_DMA_IN_CH0_INTR_SOURCE（interrupts.h。MAP=0x108=66*4 で検算済） */
#define ETS_DMA_IN_CH0_SRC		66

#define M2M_CH					0U			/* pair 0（M2M 可能） */
#define M2M_PERI_SEL			0U			/* M2M では任意の有効 ID でよい */
#define M2M_LEN					256U

/*  ディスクリプタとバッファは内蔵 SRAM（.bss）に置く。INLINK_ADDR が
 *  20bit しか無いため PSRAM には置けない。 */
struct m2m_desc {
	uint32_t	dw0;
	void		*buffer;
	void		*next;
} __attribute__((aligned(4)));

static struct m2m_desc	m2m_tx_desc __attribute__((aligned(4)));
static struct m2m_desc	m2m_rx_desc __attribute__((aligned(4)));
static uint8_t			m2m_src[M2M_LEN] __attribute__((aligned(4)));
static uint8_t			m2m_dst[M2M_LEN] __attribute__((aligned(4)));

/*  EOF ISR が触るもの（volatile。ISR とタスクで共有する）。 */
static volatile uint32_t	m2m_eof_count;
static volatile uint32_t	m2m_nc_count;		/* negative control 用 */

/*  dw0 の組み立て（hal/dma_types.h:21-33 のビット配置） */
#define DESC_DW0(size, len, eof, owner)	\
	(((uint32_t)(size) & 0xFFFU) | (((uint32_t)(len) & 0xFFFU) << 12) \
	 | ((uint32_t)(eof) << 30) | ((uint32_t)(owner) << 31))

/*
 *  AC-G6：同一 intno（線 4）への CRE_ISR 多重登録を実演するための記録。
 *
 *  「両方呼ばれた」だけでは**順序**が分からないので、各 ISR が自分の ID を
 *  この配列へ**追記**する。並びを見れば isrpri 昇順かどうかが分かる。
 *    1 = esp_shim_intr_isr 経由（EOF ハンドラ。isrpri=1）
 *    2 = m5_chain_probe_isr（シムと無関係な独立関数。isrpri=2）
 */
#define CHAIN_SEQ_MAX	8
static volatile uint32_t	m2m_chain_seq[CHAIN_SEQ_MAX];
static volatile uint32_t	m2m_chain_n;

static void
chain_seq_put(uint32_t id)
{
	if (m2m_chain_n < (uint32_t) CHAIN_SEQ_MAX) {
		m2m_chain_seq[m2m_chain_n] = id;
		m2m_chain_n++;
	}
}

/*  AC-G8：レイテンシ計測用（CCOUNT の生値。単位変換は判定側で行う）。 */
static volatile uint32_t	m2m_ccount_start;
static volatile uint32_t	m2m_ccount_isr;

static inline uint32_t
read_ccount(void)
{
	uint32_t	v;

	Asm("rsr.ccount %0" : "=a"(v));
	return(v);
}

/*
 *  AC-G6c：**シムとは無関係な独立関数**として cfg から直接登録される 2 本目の ISR。
 *  シムの中に置くと「シムが内部で呼んでいるだけ」という抜け道が残るので、
 *  FMP3 のディスパッチが本当に 2 本呼んでいることを示すためにここに置く。
 *  要因クリアはしない（1 本目の EOF ハンドラが既にやっている）。
 */
void
m5_chain_probe_isr(intptr_t exinf)
{
	(void) exinf;
	chain_seq_put(2U);
}

static void
m2m_eof_isr(void *arg)
{
	(void) arg;
	/*  AC-G8：ISR 入口の CCOUNT を最初に採る（後段の処理を含めない）。 */
	if (m2m_eof_count == 0U) {
		m2m_ccount_isr = read_ccount();
	}
	/*  要因クリアを先に打つ（レベル割込みなので、クリアしないと戻った瞬間に再入する）。 */
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_CLR), BIT_IN_SUC_EOF);
	m2m_eof_count++;
	chain_seq_put(1U);		/* AC-G6：1 本目（isrpri=1）として記録 */
}

/*  negative control 用のハンドラ。**呼ばれてはいけない**。 */
static void
m2m_never_isr(void *arg)
{
	(void) arg;
	m2m_nc_count++;
}

/*
 *  m5_gdma_ch0_snapshot()/m5_gdma_ch0_restore()（ch0 の一時退避/復元。
 *  §38 の事故修正）は 2026-08-01 に `m5/drivers/m5_gdma_guard.c` へ分離した
 *  （`m5_cam_capture.c` の `m5_cam_capture_try()` からも呼ばれるため。
 *  中身は不変、宣言は本ファイル冒頭の `m5_gdma_guard.h` 経由）。
 */

/*
 *  GDMA を M2M で 1 回転送し、AC-G1〜G7 を判定する。
 */
void
m5_gdma_m2m_bringup(void)
{
	struct intr_handle_data_t	*h_eof = NULL;
	struct intr_handle_data_t	*h_nc = NULL;
	unsigned int				i;
	int							rc;
	uint32_t					spin;
	uint32_t					isr_before, call_before;

	m5_log_now("==== [GDMA] M2M ブリングアップ BEGIN ====");

#if defined(M5_SDSPI)
	/*  §38: ch0 は SPI2(SD/LCD) の持ち物。**借りる前に撮る**（上のコメント参照）。 */
	m5_gdma_ch0_snapshot();
#endif

	/*  ---- 1. GDMA のクロックとリセット ---- */
	sil_wrw_mem(SYS_PERIP_CLK_EN1,
				sil_rew_mem(SYS_PERIP_CLK_EN1) | SYS_DMA_BIT);
	sil_wrw_mem(SYS_PERIP_RST_EN1,
				sil_rew_mem(SYS_PERIP_RST_EN1) & ~SYS_DMA_BIT);
	sil_wrw_mem(GDMA_MISC_CONF,
				sil_rew_mem(GDMA_MISC_CONF) | BIT_GDMA_CLK_EN);
	m5_log_now_u32("[GDMA] MISC_CONF=", (unsigned int) sil_rew_mem(GDMA_MISC_CONF));

	/*  ---- 2. チャネルのリセット（RST を 1→0 でパルス） ---- */
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_CONF0),
				sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_CONF0)) | BIT_IN_RST);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_CONF0),
				sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_CONF0)) & ~BIT_IN_RST);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_CONF0),
				sil_rew_mem(GDMA_R(M2M_CH, OFF_OUT_CONF0)) | BIT_OUT_RST);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_CONF0),
				sil_rew_mem(GDMA_R(M2M_CH, OFF_OUT_CONF0)) & ~BIT_OUT_RST);

	/*  ---- 3. M2M モード（これが本転送の要）---- */
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_PERI_SEL),  M2M_PERI_SEL);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_PERI_SEL), M2M_PERI_SEL);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_CONF0),
				sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_CONF0)) | BIT_MEM_TRANS_EN);
	m5_log_now_u32("[GDMA] IN_CONF0(MEM_TRANS_EN=bit4)=",
				   (unsigned int) sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_CONF0)));

	/*  ---- 4. バッファとディスクリプタ ---- */
	for (i = 0U; i < M2M_LEN; i++) {
		m2m_src[i] = (uint8_t)(i ^ 0x5AU);		/* 定数でない模様を入れる */
		m2m_dst[i] = 0U;
	}
	m2m_tx_desc.dw0    = DESC_DW0(M2M_LEN, M2M_LEN, 1U, 1U);	/* 送信は length 有効 */
	m2m_tx_desc.buffer = m2m_src;
	m2m_tx_desc.next   = NULL;
	m2m_rx_desc.dw0    = DESC_DW0(M2M_LEN, 0U, 0U, 1U);			/* 受信は length を DMA が書く */
	m2m_rx_desc.buffer = m2m_dst;
	m2m_rx_desc.next   = NULL;

	/*  ---- 5. EOF 割込みをシム経由で確保（これが G-1 の本題）---- */
	m2m_eof_count = 0U;
	m2m_nc_count  = 0U;
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_CLR), 0xFFFFFFFFU);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_ENA), BIT_IN_SUC_EOF);

	rc = esp_intr_alloc_intrstatus(ETS_DMA_IN_CH0_SRC + (int) M2M_CH, 0,
								   (uint32_t)(uintptr_t) GDMA_R(M2M_CH, OFF_IN_INT_ST),
								   BIT_IN_SUC_EOF,
								   m2m_eof_isr, NULL, &h_eof);
	m5_log_now_u32("[GDMA] esp_intr_alloc_intrstatus rc=", (unsigned int) rc);
	if (rc != 0) {
		m5_log_now("[GDMA] VERDICT g1=FAIL_INTR_ALLOC");
#if defined(M5_SDSPI)
		/*  §38: **この早期 return でも ch0 を返す**（既に MEM_TRANS_EN を立てている）。
		 *  出口が 2 つある関数で片方だけ後始末する、は今回直したのと同じ型のバグ。 */
		m5_gdma_ch0_restore();
#endif
		return;
	}

	/*
	 *  AC-G4 negative control（2026-07-22 設計変更。下記の事故を受けて）
	 *
	 *  【初版の誤りと、実機で起きたこと】
	 *  初版は「同じソース(66) に、決して一致しないマスクのスロットをもう 1 本張り、
	 *  そのハンドラが呼ばれないこと」を NC にした。**これは構造的に不可能**である:
	 *  **割込みマトリクスの MAP レジスタは 1 ソースにつき CPU 線を 1 本しか保持
	 *    できない。** 2 本目の確保が source 66 の配線を線4→線8（NC スロット）へ
	 *    **上書き**し、EOF がフィルタで弾かれて**要因がクリアされないまま
	 *    レベル割込みが storm**、タスクが飢餓に陥って run が完走しなかった
	 *    （`build/g1m2m/s6c-run1.log`。`source=66 -> CPU線=4` が 1 回だけ記録され、
	 *     2 本目の syslog は logtask 飢餓で出力すらされていない）。
	 *
	 *  【正しい NC 設計】
	 *  1 ソース 1 線という制約は変えられないので、**ハードウェアの配線を奪わずに
	 *  フィルタ判定そのものを試す**。別ソース（DMA_IN_CH2＝本構成で誰も使わない）に
	 *  スロットを張り、ISR 入口 `esp_shim_intr_isr()` を**タスク文脈から直接呼ぶ**。
	 *    - 一致しないマスク → `n_isr` は増えるが `n_call` は増えない（弾かれる）
	 *    - 一致するマスク   → `n_call` も増える（通る）
	 *  **両方向を見る**ので「常に弾く」実装でも「常に通す」実装でも落ちる。
	 *
	 *  正直な限定: これは**フィルタ判定ロジックの単体試験**であって、
	 *  ハードウェア配線の試験ではない。配線側は AC-G3（EOF が実際に届く）が見ている。
	 */
	rc = esp_intr_alloc_intrstatus(ETS_DMA_IN_CH0_SRC + 2, 0,	/* DMA_IN_CH2＝未使用 */
								   (uint32_t)(uintptr_t) GDMA_R(M2M_CH, OFF_IN_INT_RAW),
								   0x80000000U,			/* 決してセットされない */
								   m2m_never_isr, NULL, &h_nc);
	m5_log_now_u32("[GDMA] NC スロット確保 rc=", (unsigned int) rc);

	isr_before  = esp_shim_intr_n_isr[0];
	call_before = esp_shim_intr_n_call[0];

	/*  ---- 6. 転送開始（受信を先に張ってから送信を起こす）---- */
	m2m_chain_n      = 0U;			/* AC-G6：順序記録をここから採る */
	m2m_ccount_start = read_ccount();	/* AC-G8：起動時刻 */
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_LINK),
				((uint32_t)(uintptr_t)&m2m_rx_desc) & LINK_ADDR_MASK);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_LINK),
				(((uint32_t)(uintptr_t)&m2m_rx_desc) & LINK_ADDR_MASK) | BIT_INLINK_START);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_LINK),
				((uint32_t)(uintptr_t)&m2m_tx_desc) & LINK_ADDR_MASK);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_LINK),
				(((uint32_t)(uintptr_t)&m2m_tx_desc) & LINK_ADDR_MASK) | BIT_OUTLINK_START);

	/*  ---- 7. 完了待ち（無限ループにしない。上限を切る）---- */
	for (spin = 0U; spin < 2000000U; spin++) {
		if (m2m_eof_count != 0U) {
			break;
		}
	}
	m5_log_now_u32("[GDMA] EOF 割込み回数=", (unsigned int) m2m_eof_count);
	m5_log_now_u32("[GDMA] IN_INT_RAW=",
				   (unsigned int) sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_INT_RAW)));
	m5_log_now_u32("[GDMA] rx_desc.dw0（owner=bit31 が 0 なら DMA 完了）=",
				   (unsigned int) m2m_rx_desc.dw0);
	m5_log_now_u32("[GDMA] シム ISR 到達回数=",
				   (unsigned int)(esp_shim_intr_n_isr[0] - isr_before));
	m5_log_now_u32("[GDMA] シム handler 呼出し回数=",
				   (unsigned int)(esp_shim_intr_n_call[0] - call_before));

	/*  ---- 8. 判定 ---- */

	/*  AC-G1: 転送されたか（memcmp）。 */
	if (memcmp(m2m_src, m2m_dst, M2M_LEN) == 0) {
		m5_log_now("[GDMA] VERDICT xfer=PASS_MEMCMP_EQUAL");
	}
	else {
		m5_log_now("[GDMA] VERDICT xfer=FAIL_MEMCMP_DIFF");
		m5_log_now_u32("[GDMA]   dst[0]=", (unsigned int) m2m_dst[0]);
		m5_log_now_u32("[GDMA]   src[0]=", (unsigned int) m2m_src[0]);
	}

	/*  AC-G2 positive control: **比較器が差を検出できること**を実演する。
	 *  これが無いと AC-G1 の「一致」は、比較が壊れていても得られる。 */
	{
		uint8_t	save = m2m_dst[M2M_LEN - 1U];

		m2m_dst[M2M_LEN - 1U] = (uint8_t)(save ^ 0xFFU);
		m5_log_now((memcmp(m2m_src, m2m_dst, M2M_LEN) != 0)
				   ? "[GDMA] VERDICT cmp=PASS_DETECTS_DIFF (比較器は差を検出できる)"
				   : "[GDMA] VERDICT cmp=FAIL_ALWAYS_EQUAL (比較が壊れている)");
		m2m_dst[M2M_LEN - 1U] = save;
	}

	/*  AC-G3: EOF 割込みがちょうど 1 回。 */
	if (m2m_eof_count == 1U) {
		m5_log_now("[GDMA] VERDICT eof=PASS_EXACTLY_ONCE");
	}
	else if (m2m_eof_count == 0U) {
		m5_log_now("[GDMA] VERDICT eof=FAIL_NEVER_FIRED");
	}
	else {
		m5_log_now("[GDMA] VERDICT eof=FAIL_MULTIPLE");
	}

	/*
	 *  AC-G4: intrstatus フィルタの両方向試験（上記の設計変更どおり）。
	 *  ISR 入口をタスク文脈から直接呼ぶ。ハードウェア配線は触らない。
	 */
	if (h_nc != NULL) {
		uint32_t	isr0, call0, isr1, call1;
		/*
		 *  **自分のスロット番号を引く**（決め打ちをやめた・2026-07-26）。
		 *  `h_nc` は `ETS_DMA_IN_CH0_SRC + 2` で確保した。source で引けば
		 *  スロットがどこへ入っても正しく数えられる。
		 *  引けなかったら **INCONCLUSIVE**（0 番を叩いて「弾かれた」と読むと
		 *  **他人のスロットの静けさを自分の成功と誤読する**）。
		 */
		int	nc_slot = esp_shim_intr_slot_of_source(ETS_DMA_IN_CH0_SRC + 2);

		m5_log_now_u32("[GDMA] NC のスロット番号（決め打ちしない。-1=未割当）=",
					   (unsigned int) nc_slot);
		if (nc_slot < 0) {
			m5_log_now("[GDMA] VERDICT filter_rej=INCONCLUSIVE_NO_SLOT "
					   "(自分のスロットが引けない＝試験の不成立。実装の失敗ではない)");
			m5_log_now("[GDMA] VERDICT filter_pass=INCONCLUSIVE_NO_SLOT "
					   "(同上)");
			goto skip_filter;
		}

		/*  (a) 一致しないマスク（0x80000000）: 弾かれるはず  */
		isr0  = esp_shim_intr_n_isr[nc_slot];
		call0 = esp_shim_intr_n_call[nc_slot];
		esp_shim_intr_isr((intptr_t) nc_slot);
		isr1  = esp_shim_intr_n_isr[nc_slot];
		call1 = esp_shim_intr_n_call[nc_slot];
		m5_log_now_u32("[GDMA] NC(不一致) ISR 到達 増分（期待 1）=", (unsigned int)(isr1 - isr0));
		m5_log_now_u32("[GDMA] NC(不一致) handler 増分（期待 0）=", (unsigned int)(call1 - call0));
		m5_log_now_u32("[GDMA] NC handler 累計（期待 0）=", (unsigned int) m2m_nc_count);

		if (((isr1 - isr0) == 1U) && ((call1 - call0) == 0U)) {
			m5_log_now("[GDMA] VERDICT filter_rej=PASS_MASK_REJECTS");
		}
		else {
			m5_log_now("[GDMA] VERDICT filter_rej=FAIL_MASK_IGNORED (素通し)");
		}

		/*  (b) 一致するマスクに張り替えて、**通ることも**確かめる。
		 *  片方向だけだと「常に弾く」実装でも PASS してしまう。
		 *  IN_INT_RAW の SUC_EOF は転送済みなので 1 のはず。 */
		(void) esp_intr_free(h_nc);
		h_nc = NULL;
		rc = esp_intr_alloc_intrstatus(ETS_DMA_IN_CH0_SRC + 2, 0,
									   (uint32_t)(uintptr_t) GDMA_R(M2M_CH, OFF_IN_INT_RAW),
									   0xFFFFFFFFU,	/* 立っているビットのどれかに一致 */
									   m2m_never_isr, NULL, &h_nc);
		if (rc == 0) {
			uint32_t	nc_before = m2m_nc_count;
			uint32_t	raw = sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_INT_RAW));

			/*  張り替えでスロットが変わりうるので**引き直す**。 */
			nc_slot = esp_shim_intr_slot_of_source(ETS_DMA_IN_CH0_SRC + 2);
			m5_log_now_u32("[GDMA] NC のスロット番号（張替え後・引き直し）=",
						   (unsigned int) nc_slot);
			m5_log_now_u32("[GDMA] IN_INT_RAW（この値と一致させる）=", (unsigned int) raw);
			if (nc_slot < 0) {
				m5_log_now("[GDMA] VERDICT filter_pass=INCONCLUSIVE_NO_SLOT "
						   "(張替え後のスロットが引けない＝試験の不成立)");
			}
			else if (raw == 0U) {
				/*  前提が成り立たないときに FAIL と書かない。
				 *  「一致するはずのビットが立っていない」のは試験の不成立であって
				 *  実装の失敗ではない。 */
				m5_log_now("[GDMA] VERDICT filter_pass=INCONCLUSIVE_RAW_ZERO (立っているビットが無い)");
			}
			else {
				esp_shim_intr_isr((intptr_t) nc_slot);
				m5_log_now_u32("[GDMA] NC(一致) handler 増分（期待 1）=",
							   (unsigned int)(m2m_nc_count - nc_before));
				m5_log_now(((m2m_nc_count - nc_before) == 1U)
						   ? "[GDMA] VERDICT filter_pass=PASS_MASK_PASSES (両方向とも正しい)"
						   : "[GDMA] VERDICT filter_pass=FAIL_ALWAYS_REJECTS (常に弾いている)");
			}
		}
		else {
			/*
			 *  以前はここに何も無く、**判定が 1 つも出ないまま先へ進んでいた**
			 *  （2026-07-26 に気づいて足した）。「判定が無い」は
			 *  「走らなかった」と「走ったが黙った」を**区別できない**。
			 *  確保に失敗したのなら、そう言う。
			 */
			m5_log_now_u32("[GDMA] 張替えの esp_intr_alloc_intrstatus 戻り値=",
						   (unsigned int) rc);
			m5_log_now("[GDMA] VERDICT filter_pass=INCONCLUSIVE_REALLOC_FAILED "
					   "(一致マスクでの再確保に失敗＝試験の不成立。実装の失敗ではない)");
		}
	}
skip_filter:
	;

	/*  AC-G5: disable 中は呼ばれず、enable で戻ること。 */
	{
		uint32_t	before;

		(void) esp_intr_disable(h_eof);
		before = m2m_eof_count;
		m2m_rx_desc.dw0 = DESC_DW0(M2M_LEN, 0U, 0U, 1U);
		m2m_tx_desc.dw0 = DESC_DW0(M2M_LEN, M2M_LEN, 1U, 1U);
		sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_CLR), 0xFFFFFFFFU);
		sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_LINK),
					(((uint32_t)(uintptr_t)&m2m_rx_desc) & LINK_ADDR_MASK) | BIT_INLINK_START);
		sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_LINK),
					(((uint32_t)(uintptr_t)&m2m_tx_desc) & LINK_ADDR_MASK) | BIT_OUTLINK_START);
		for (spin = 0U; spin < 500000U; spin++) {
			if (sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_INT_RAW)) & BIT_IN_SUC_EOF) {
				break;
			}
		}
		m5_log_now_u32("[GDMA] disable 中の EOF handler 増分（期待 0）=",
					   (unsigned int)(m2m_eof_count - before));
		m5_log_now(((m2m_eof_count - before) == 0U)
				   ? "[GDMA] VERDICT dis=PASS_DISABLED_SILENT"
				   : "[GDMA] VERDICT dis=FAIL_FIRED_WHILE_DISABLED");
		/*  要因を自分でクリアしてから enable に戻す（レベル割込みなので
		 *  残したまま enable すると即座に入る）。 */
		sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_CLR), 0xFFFFFFFFU);
		(void) esp_intr_enable(h_eof);
	}

	/*
	 *  AC-G6：同一 intno への CRE_ISR 多重登録の実演。
	 *  一度は fmp3_core の生成器バグで実施できなかったが、上流を修正して再開した
	 *  （非公開作業記録/20260722-gdma-design/RESULT-G1-rest.md §1）。
	 *  線 4 に esp_shim_intr_isr(isrpri=1) と m5_chain_probe_isr(isrpri=2) が載る。
	 *  「両方呼ばれた」では順序が分からないので**並び**を見る。
	 */
	{
		uint32_t	n = m2m_chain_n;
		/*
		 *  **前提を測る**（2026-07-26）: この試験は cfg が **CPU 線 4** に
		 *  2 本の ISR を積んでいることに依存する。自分の割込みが線 4 に
		 *  載れなかったら、**多重登録の可否は問えない**。
		 *  案 A では SPI2 が線 4 を占有するので実際に載れない（p82/p83 実測）。
		 *  ⇒ そのときは `FAIL_ONLY_ONE` ではなく **INCONCLUSIVE** と言う。
		 *  これは FAIL を隠す読み替えではない——
		 *  「前提が無い」と「機能が壊れた」を**区別できるようにする**ためである。
		 *  前提が有るときは、判定は今までどおり厳しいままである。
		 */
		int	eof_slot = esp_shim_intr_slot_of_source(ETS_DMA_IN_CH0_SRC + M2M_CH);
		int	eof_line = (eof_slot >= 0) ? esp_shim_intr_cpu_line_of(eof_slot) : -1;

		m5_log_now_u32("[GDMA] chain: EOF のスロット番号=", (unsigned int) eof_slot);
		m5_log_now_u32("[GDMA] chain: EOF の CPU 線（cfg が 2 本積んだ線は 4）=",
					   (unsigned int) eof_line);
		m5_log_now_u32("[GDMA] chain: 記録件数（期待 2）=", (unsigned int) n);
		if (eof_line != 4) {
			m5_log_now("[GDMA] VERDICT chain=INCONCLUSIVE_NOT_ON_CHAINED_LINE "
					   "(自分の割込みが cfg で 2 本 ISR を積んだ線 4 に載っていない＝"
					   "**多重登録の可否は問えない**。案 A では SPI2 が線 4 を占有する。"
					   "機能の失敗ではなく試験の前提不成立である)");
		}
		else {
			/*
			 *  前提が有る場合だけ判定する。判定は**今までどおり厳しい**。
			 *  `chain` の判定は**この else の中だけ**で出す——
			 *  外に出すと INCONCLUSIVE と FAIL の**両方が出て同じキーが重複する**
			 *  （最初の書き方でこれを踏んだ。重複キーは集計を壊す）。
			 */
			if (n >= 2U) {
				m5_log_now_u32("[GDMA] chain: seq[0]（期待 1）=",
							   (unsigned int) m2m_chain_seq[0]);
				m5_log_now_u32("[GDMA] chain: seq[1]（期待 2）=",
							   (unsigned int) m2m_chain_seq[1]);
			}
			if ((n >= 2U) && (m2m_chain_seq[0] == 1U) && (m2m_chain_seq[1] == 2U)) {
				m5_log_now("[GDMA] VERDICT chain=PASS_BOTH_IN_ISRPRI_ORDER");
			}
			else if (n == 1U) {
				m5_log_now("[GDMA] VERDICT chain=FAIL_ONLY_ONE (多重登録が効いていない)");
			}
			else if ((n >= 2U) && (m2m_chain_seq[0] == 2U)) {
				m5_log_now("[GDMA] VERDICT chain=FAIL_WRONG_ORDER (isrpri 昇順でない)");
			}
			else {
				m5_log_now("[GDMA] VERDICT chain=FAIL_UNEXPECTED");
			}
		}
	}

	/*
	 *  AC-G8：レベル1 割込みのレイテンシ（転送起動 → EOF ISR 入口の CCOUNT 差）
	 *
	 *  **閾値を決め打ちしない。実測値を記録するだけ**にする。
	 *  ここで「◯µs 以下なら PASS」と書くと根拠のない基準が一人歩きする。
	 *  カメラの VSYNC が間に合うかは G-3 で実際の周期と突き合わせて判断する。
	 *  この値には **DMA の転送時間そのもの**が含まれる（純粋な割込み応答ではない）。
	 */
	{
		uint32_t	d = m2m_ccount_isr - m2m_ccount_start;	/* ラップしても差は正しい */

		m5_log_now_u32("[GDMA] レイテンシ CCOUNT 差=", (unsigned int) d);
		/*  CPU クロックは既定 160MHz（TOPPERS_S3_CPU_FREQ_MHZ）。
		 *  整数演算のみ。ns = d * 1000 / 160 だが桁溢れを避けて d*25/4。 */
		m5_log_now_u32("[GDMA] 同 ns 換算(160MHz前提)=", (unsigned int)((d * 25U) / 4U));
		m5_log_now("[GDMA] これは転送時間を含む観測値。閾値判定はしない（AC-G8）");
	}

	/*
	 *  AC-G7b：連鎖ディスクリプタ（カメラが使う形）
	 *
	 *  M2M をここまで 1 ディスクリプタでしか試していない。カメラは**連鎖**を使うので、
	 *  4 本（64B×4=256B）に分けて同じ結果になることを確かめる。
	 *  `suc_eof` は**最後の 1 本だけ**に立てる。各本で EOF が上がるなら、
	 *  カメラのフレーム境界検出が壊れる。
	 */
	{
		static struct m2m_desc	tx4[4] __attribute__((aligned(4)));
		static struct m2m_desc	rx4[4] __attribute__((aligned(4)));
		const uint32_t			seg = M2M_LEN / 4U;
		uint32_t				k;

		for (k = 0U; k < M2M_LEN; k++) {
			m2m_src[k] = (uint8_t)((k * 7U) ^ 0xA5U);	/* 前回と違う模様 */
			m2m_dst[k] = 0U;
		}
		for (k = 0U; k < 4U; k++) {
			const uint32_t	last = (k == 3U) ? 1U : 0U;

			tx4[k].dw0    = DESC_DW0(seg, seg, last, 1U);
			tx4[k].buffer = &m2m_src[k * seg];
			tx4[k].next   = (last != 0U) ? NULL : (void *)&tx4[k + 1U];
			rx4[k].dw0    = DESC_DW0(seg, 0U, last, 1U);
			rx4[k].buffer = &m2m_dst[k * seg];
			rx4[k].next   = (last != 0U) ? NULL : (void *)&rx4[k + 1U];
		}

		m2m_eof_count = 0U;
		sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_CLR), 0xFFFFFFFFU);
		sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_ENA), BIT_IN_SUC_EOF);
		sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_LINK),
					(((uint32_t)(uintptr_t)&rx4[0]) & LINK_ADDR_MASK) | BIT_INLINK_START);
		sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_LINK),
					(((uint32_t)(uintptr_t)&tx4[0]) & LINK_ADDR_MASK) | BIT_OUTLINK_START);
		for (spin = 0U; spin < 2000000U; spin++) {
			if (m2m_eof_count != 0U) {
				break;
			}
		}

		m5_log_now("[GDMA] ---- 連鎖ディスクリプタ（64B x 4）----");
		m5_log_now_u32("[GDMA] chain EOF 回数（期待 1）=", (unsigned int) m2m_eof_count);
		m5_log_now((memcmp(m2m_src, m2m_dst, M2M_LEN) == 0)
				   ? "[GDMA] VERDICT chain4=PASS_MEMCMP_EQUAL"
				   : "[GDMA] VERDICT chain4=FAIL_MEMCMP_DIFF");
		/*  suc_eof は最後だけ＝EOF もちょうど 1 回のはず。 */
		m5_log_now((m2m_eof_count == 1U)
				   ? "[GDMA] VERDICT chain4_eof=PASS_EXACTLY_ONCE"
				   : "[GDMA] VERDICT chain4_eof=FAIL_NOT_ONCE (フレーム境界が壊れる)");

		/*  positive control：2 本目の区画だけ汚して、**その位置に差が出る**こと。
		 *  「全部一致」が比較の壊れで得られていないことの実演。 */
		{
			const uint32_t	pos = seg + 3U;		/* 2 本目の中 */
			uint8_t			save = m2m_dst[pos];

			m2m_dst[pos] = (uint8_t)(save ^ 0xFFU);
			m5_log_now((memcmp(m2m_src, m2m_dst, M2M_LEN) != 0)
					   ? "[GDMA] VERDICT chain4_cmp=PASS_DETECTS_DIFF"
					   : "[GDMA] VERDICT chain4_cmp=FAIL_ALWAYS_EQUAL (比較が壊れている)");
			m2m_dst[pos] = save;
		}
	}

	/*
	 *  AC-G9（2026-07-24）：**free → 再 alloc の経路が実機で「配送」まで生きるか**
	 *
	 *  【なぜ要るか — 従来の AC が捕まえられていなかったもの】
	 *  レビュー Part C-1 の指摘: `esp_intr_free()` は `dis_int()` で CPU 割込み線を
	 *  止めるのに、`esp_intr_alloc_intrstatus()` は `ena_int()` を呼んでいなかった。
	 *  初回だけは cfg の `TA_ENAINT` で線が開いているので露出しない。
	 *  AC-G4(b) は free→再 alloc を通るが、**ISR 入口をタスク文脈から直接呼ぶ**ため
	 *  「線が閉じていて配送されない」という故障を**原理的に検出できない**。
	 *
	 *  【両方向で見る】
	 *   相 A（NC）: free した状態で本物の転送を起こす → ハンドラ増分は **0** のはず
	 *   相 B（PC）: 同じ source/handler で確保し直して転送を起こす → 増分 **ちょうど 1**
	 *  相 A が無いと「常に 1 になる」実装でも PASS する。
	 *  相 A を安全に実施できるのは `INTR_MAP_DISABLED` を線 0 から **6**
	 *    （`ETS_INVALID_INUM`＝内部型の線）へ変えたから。0 のままだと外したはずの
	 *    ソースが**線 0 へ配線**され、`CFG_INT(0)` が無い本構成では未処理割込みになる。
	 */
	{
		uint32_t	before_a, after_a, before_b, after_b;
		int			rc_b;

		/*  転送 1 回ぶんの共通手順（ディスクリプタを張り直して起こす）。 */
#define M2M_KICK_ONCE()													\
		do {															\
			m2m_rx_desc.dw0 = DESC_DW0(M2M_LEN, 0U, 1U, 1U);			\
			m2m_tx_desc.dw0 = DESC_DW0(M2M_LEN, M2M_LEN, 1U, 1U);		\
			sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_CLR), 0xFFFFFFFFU);	\
			sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_ENA), BIT_IN_SUC_EOF);\
			sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_LINK),					\
						(((uint32_t)(uintptr_t)&m2m_rx_desc)			\
						 & LINK_ADDR_MASK) | BIT_INLINK_START);			\
			sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_LINK),					\
						(((uint32_t)(uintptr_t)&m2m_tx_desc)			\
						 & LINK_ADDR_MASK) | BIT_OUTLINK_START);		\
			for (spin = 0U; spin < 2000000U; spin++) {					\
				if ((sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_INT_RAW))		\
					 & BIT_IN_SUC_EOF) != 0U) {							\
					break;												\
				}														\
			}															\
		} while (0)

		m5_log_now("[GDMA] ---- AC-G9 free→再 alloc で配送が生きるか ----");

		/*  相 A: free してから転送。**来てはいけない**。 */
		m5_log_now_u32("[GDMA] A: esp_intr_free(eof) rc=",
					   (unsigned int) esp_intr_free(h_eof));
		h_eof = NULL;
		before_a = m2m_eof_count;
		M2M_KICK_ONCE();
		after_a = m2m_eof_count;
		m5_log_now_u32("[GDMA] A: free 後の EOF handler 増分（期待 0）=",
					   (unsigned int)(after_a - before_a));

		/*  要因を自分でクリアしてから相 B へ（レベル割込みなので残すと即入る）。 */
		sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_CLR), 0xFFFFFFFFU);

		/*  相 B: 同じ source/handler で確保し直して転送。**ちょうど 1 回**来るはず。 */
		rc_b = esp_intr_alloc_intrstatus(ETS_DMA_IN_CH0_SRC + (int) M2M_CH, 0,
										 (uint32_t)(uintptr_t) GDMA_R(M2M_CH, OFF_IN_INT_ST),
										 BIT_IN_SUC_EOF,
										 m2m_eof_isr, NULL, &h_eof);
		m5_log_now_u32("[GDMA] B: 再 alloc rc=", (unsigned int) rc_b);
		before_b = m2m_eof_count;
		if (rc_b == 0) {
			M2M_KICK_ONCE();
		}
		after_b = m2m_eof_count;
		m5_log_now_u32("[GDMA] B: 再 alloc 後の EOF handler 増分（期待 1）=",
					   (unsigned int)(after_b - before_b));

		if (rc_b != 0) {
			m5_log_now("[GDMA] VERDICT reallocdel=FAIL_REALLOC_RC (確保そのものが失敗)");
		}
		else if ((after_a - before_a) != 0U) {
			m5_log_now("[GDMA] VERDICT reallocdel=FAIL_A_FIRED "
					   "(free 後にハンドラが呼ばれた)");
		}
		else if ((after_b - before_b) == 1U) {
			m5_log_now("[GDMA] VERDICT reallocdel=PASS_A0_B1 "
					   "(free 後 0 回・再 alloc 後ちょうど 1 回)");
		}
		else if ((after_b - before_b) == 0U) {
			m5_log_now("[GDMA] VERDICT reallocdel=FAIL_B_SILENT "
					   "(再 alloc しても配送されない)");
		}
		else {
			m5_log_now("[GDMA] VERDICT reallocdel=FAIL_B_MULTIPLE (2 回以上来た)");
		}
#undef M2M_KICK_ONCE
	}

	/*  ---- 9. 後始末（AC-G5: free は no-op にしない）---- */
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_ENA), 0U);
	m5_log_now_u32("[GDMA] esp_intr_free(eof) rc=", (unsigned int) esp_intr_free(h_eof));
	if (h_nc != NULL) {
		m5_log_now_u32("[GDMA] esp_intr_free(nc)  rc=", (unsigned int) esp_intr_free(h_nc));
	}

#if defined(M5_SDSPI)
	/*
	 *  §38: **借りた ch0 を返す**。ここを欠いたまま返していたのが microSD が
	 *  読めなかった真因の 1 つ（`IN_CONF0.MEM_TRANS_EN` が 1 のまま＝SPI2 の RX が
	 *  メモリ間転送になり MISO を取らない）。カメラ診断も同じ ch を汚すので、
	 *  カメラ段が終わった後に `m5_sensors.cpp` がもう 1 度これを呼ぶ。
	 */
	m5_gdma_ch0_restore();
#endif

	m5_log_now("==== [GDMA] M2M ブリングアップ END ====");
}
