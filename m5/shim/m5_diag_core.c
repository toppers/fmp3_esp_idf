/*
 *  M5 バリアント共通の観測基盤（旧 m5_display_smoke/m5_diag.c から2026-08-01に分離）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  shimのホットパス（malloc/free/yield/delay/sem/GPIO操作）から無条件に呼ばれる。
 *  呼ばれたのに痕跡を残さない no-op を作らないための恒久的な安全網であり、
 *  特定調査専用の計装ではない。
 *
 *  以下は旧 m5_diag.c の分離時（1-13）に書かれた経緯（そのまま残す）：
 *
 *  1-13：m5_display_smoke.c から診断計装だけを切り出した TU。
 *
 *  【なぜ切り出すか（実測した事実）】
 *    m5/shim の *.c と m5_heap.c（旧 m5_display_smoke_heap.c） は QEMU ハーネス
 *    （m5/app/m5_display_smoke/qemu/）でも**そのまま**コンパイルされる。
 *    ところが 1-11/1-12 で追加した診断関数（m5_log_now / m5_wdt_dump /
 *    m5_mark_u32 / m5_spin_probe_*）は m5_display_smoke.c にしか無く、
 *    そちらは QEMU ハーネスのソース列挙に**入っていない**。結果として
 *    QEMU ハーネスは 1-12 の時点で既に **undefined reference で
 *    リンクできなくなっていた**（本セッションで実測。m5_wdt_dump /
 *    m5_mark_u32 / m5_log_now / m5_spin_probe_arm 等が未定義）。
 *    ＝1-12 以降 QEMU による回帰検証が動いていなかった（現行バグ）。
 *
 *  【対処】診断計装を本 TU へ集約し、seam アプリ・QEMU ハーネスの双方が
 *    同じ実体をリンクする。これにより QEMU 上で
 *    「周期ハンドラが CCOUNT ビジーウェイト中のタスクを横取りして
 *      [HB] を出す」ことを**実機を使わずに実証**できる（positive control
 *      そのものの検証）。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>
#include <target_syssvc.h>			/* target_fput_log（低レベル即時出力） */
#include "m5_diag_core.h"

/*
 *  ==================================================================
 *  tick 診断カウンタの実体（宣言は m5_diag_core.h）
 *  ==================================================================
 *  カーネル／arch 側にはシンボル定義を持ち込まず、アプリ側 TU に置く。
 *  TOPPERS_M5_TICK_DIAG が未定義のビルド（＝golden 構成、および本マクロを
 *  与えない QEMU ハーネス）では配列自体が存在せず、[WT] は 0 を出す。
 */
#ifdef TOPPERS_M5_TICK_DIAG
volatile uint32_t	_m5_tdiag[M5_TDIAG_NUM];
#endif /* TOPPERS_M5_TICK_DIAG */

/*
 *  カーネルの割込み許可マスク（arch/xtensa_gcc/common/core_kernel_impl.{c,h}）。
 *  ハードの INTENABLE が失われたのか、ソフトマスク（_kernel_intenable_mask）が
 *  失われたのか、IPM の vpri マスク（_kernel_vpri_mask）が INT6 を落としたのかを
 *  区別するために直接読む（read-only）。kernel_impl.h を include すると
 *  アプリ TU がカーネル内部に依存するので、extern 宣言だけを置く。
 */
extern volatile uint32_t	_kernel_intenable_mask[];
extern volatile uint32_t	_kernel_vpri_mask[];

/*  m5_log / m5_log_u32（syslog 経由の遅延出力）は本 TU には置かない。
 *  QEMU ハーネス（m5_qemu_main.c）が自前の実体を持っており多重定義になるため、
 *  seam 版は m5_cores3_eval.c 側に残す。 */

/*
 *  ------------------------------------------------------------------
 *  即時出力ログ（m5_log_now / m5_log_now_u32）— 停止位置特定用
 *  ------------------------------------------------------------------
 *  【なぜ要るか（1-10 の構造的欠陥）】
 *    m5_log/m5_log_u32 は **かつて** FMP3 の syslog() ＝ logtask 経由の遅延出力だった
 *    （S6/2026-07-21 で m5_log_now への委譲＋既定 OFF に変更済み。理由は
 *      m5_cores3_eval.c の同関数のコメントと S5-analysis.md §7-2/§7-3）。
 *    その syslog 経路には次の構造的欠陥があった：
 *    main_task が固まると logtask へ回らず、それまでに積まれた分も含めて**以後の
 *    ログが全消失**する。実機ログが `[Autodetect]` で終わっていたのは「そこで
 *    止まった」からではなく、**それ以降のどこで止まっても同じ見え方になる**から
 *    であって、停止位置の情報を構造的に得られていなかった。
 *
 *  【方式】target_fput_log（arch/xtensa_gcc/esp32s3/chip_serial.c）を 1 文字ずつ
 *    直接叩く。これは syslog サービス自身が低レベル出力に使う関数で、
 *    A1_CONSOLE_USJ=ON の本構成では出力先が USB-Serial-JTAG になる（＝実機で
 *      実際に観測できる唯一の経路。生 UART0 直書きは USJ 構成では TX ピンへ出て
 *      ホストからは見えないので使ってはならない）。
 *    バッファも logtask も経由しないので、呼んだ時点で線に出る。
 *
 *  【書式は自前】FMP3 の syslog() は format と %s 引数を**ポインタのまま積んで
 *    logtask が後で整形**する（遅延整形）ため一時バッファが dangling する。
 *    また（訂正・1-16）「vsnprintf は本構成にリンクされていない」という当初の記述は
 *    **誤り**である。m5/compat/esp_shim_m5_ext.c が vsnprintf を使って段階1 から
 *    リンクできている（newlib から解決）。本 TU が手変換の 16 進を使うのは、
 *    vsnprintf が無いからではなく、FMP3 syslog の遅延整形（%s をポインタのまま積む）を
 *    避けて **即時・自己完結**にするためである。
 *    そのまま流し、数値は下で 16 進へ手変換する。追加スタックもほぼ使わない。
 */
/*
 *  ------------------------------------------------------------------
 *  1-15：**有界**な即時出力（m5_putc_now）— 計装自身がハングしないために
 *  ------------------------------------------------------------------
 *  【解く問題（現行バグ・計装側）】1-14 run M の実測で、
 *    タスク文脈の `[WT]` と**周期ハンドラ文脈の `[HB]` が同一時点で同時に**
 *    途絶し、以後 130 秒間まったく出力が無いことが分かった（HB は #10 で停止＝
 *    上限 M5_HB_MAX=40 には達していない）。**二つの独立した実行文脈が同時に
 *    沈黙する**のだから、共通項＝**出力経路そのもの**が第一容疑者である。
 *
 *  【なぜ止まり得るか（ソース根拠）】実機で使うのは A1_CONSOLE_USJ=OFF の
 *    `seam-s3-m5-uart` ビルドで、この構成の target_fput_log は
 *    fmp3/arch/xtensa_gcc/esp32s3/chip_serial.c:89-99 の esp32s3_uart0_putc、すなわち
 *      do { cnt = UART_STATUS_REG >> 16 & 0x3FF; } while (cnt >= 100);
 *    という**上限の無いスピン**である（USJ 経路は 5000 回上限で bounded だが、
 *    UART 経路にはそれが無い）。UART0 の TX が掃けなくなれば――クロックゲート、
 *    ペリフェラルリセット、SCLK 源の変更のいずれでも――タスクも周期ハンドラも
 *    ここで永久に止まり、観測は完全に消える。**1-14 の観測はまさにその形をしている。**
 *
 *  【対策】診断 TU の出力だけを**有界**にする。打ち切ったら m5_uart_stall を
 *    増やして先へ進む（文字は落ちるが、システムも観測も止まらない）。
 *    fmp3/ 側（chip_serial.c）には手を触れない：golden 構成をバイト単位で
 *      不変に保つため、修正は本アプリ TU の内部に閉じる。
 *    USJ 構成では target_fput_log が既に bounded なのでそのまま使う。
 */
volatile unsigned int	m5_uart_stall;		/* 出力打ち切り回数（sticky） */

/*  UART0 レジスタ（一次情報：esp-idf/components/soc/esp32s3/register/soc/
 *  reg_base.h:6 DR_REG_UART_BASE=0x60000000、uart_reg.h:672 UART_STATUS_REG(i)=+0x1c）。
 *  USJ 構成でも [CON] ダンプが読むので #ifdef の外に置く。 */
#define M5_UART0_FIFO_REG		0x60000000U
#define M5_UART0_STATUS_REG		0x6000001CU
#define M5_UART0_TXFIFO_CNT_S	16U
#define M5_UART0_TXFIFO_CNT_V	0x3FFU
#define M5_UART0_TXFIFO_MAX		100U

#ifdef TOPPERS_S3_CONSOLE_USJ

#define M5_PUTC(c)		target_fput_log(c)

#else /* !TOPPERS_S3_CONSOLE_USJ */

/*  115200bps で 1 文字 ≒ 87us。1 周 20 サイクル・160MHz とすると 700 周で足りる。
 *  200000 周（≒25ms）は十分な余裕であり、かつ「永久」ではない。 */
#define M5_UART0_SPIN_MAX		200000U

static void
m5_putc_now(char c)
{
	uint32_t		spin = 0U;
	uint32_t		cnt;

	do {
		cnt = (sil_rew_mem((const uint32_t *) M5_UART0_STATUS_REG)
			   >> M5_UART0_TXFIFO_CNT_S) & M5_UART0_TXFIFO_CNT_V;
		if (cnt < M5_UART0_TXFIFO_MAX) {
			/*  1-15 修正：**ワード(32bit)書込み**でなければならない。
			 *  当初 sil_wrb_mem（バイト書込み）にしていたため UART0 FIFO に
			 *  文字が入らず、即時ログ（[NOW]/[HB]/[WT]/[CON]/[MK]）が実機で
			 *  **全滅**した（1-15 run N：通常の syslog は出るのに即時経路だけ無音）。
			 *  ESP32-S3 のペリフェラルレジスタは 32bit アクセスが前提で、
			 *  実際に出力できている chip_serial.c:98 も sil_wrw_mem を使っている。 */
			sil_wrw_mem((uint32_t *) M5_UART0_FIFO_REG, (uint32_t) (uint8_t) c);
			return;
		}
		spin++;
	} while (spin < M5_UART0_SPIN_MAX);

	/*  掃けない＝UART0 が死んでいる。文字は捨てるが呼出し元は必ず戻す。 */
	m5_uart_stall++;
}

#define M5_PUTC(c)		m5_putc_now(c)

#endif /* TOPPERS_S3_CONSOLE_USJ */

/*
 *  S5（2026-07-21）：**有界**出力を shim（m5_stub_trace.c / m5_begin_trace.c）と
 *  共有するための公開ラッパ。宣言は m5/shim/m5_stub_trace.h（理由も同所）。
 *  USJ 構成では target_fput_log（5000 回で bounded）、UART 構成では上の
 *  m5_putc_now（200000 周で打ち切り）に委譲する。
 */
void
m5_putc_now_ext(char c)
{
#ifdef TOPPERS_S3_CONSOLE_USJ
	/*  USJ 経路の target_fput_log は自身が bounded（5000 回）で、かつ '\n' の前に
	 *  '\r' を付ける。意味を変えないためそのまま委譲する。 */
	target_fput_log(c);
#else
	/*  UART 経路は chip_serial.c の target_fput_log と**同じ意味**（CR 付与）を
	 *  保ったまま、スピンだけを有界にする。 */
	if (c == '\n') {
		m5_putc_now('\r');
	}
	m5_putc_now(c);
#endif
}

unsigned int
m5_uart_stall_count(void)
{
	return((unsigned int) m5_uart_stall);
}

static void
m5_puts_now(const char *s)
{
	while (*s != '\0') {
		M5_PUTC(*s++);
	}
}

/*
 *  段3-4e（2026-08-06）で実機観測した「両コアが同時期に m5_log_now 系を
 *  呼ぶと出力がバイト単位で混ざる」への対処。syslog()（fmp3_core/syssvc/
 *  syslog.c）は同じ問題を SIL_LOC_SPN()/SIL_UNL_SPN()（chip_sil.h、
 *  「syslog等の低レベルUART出力がコア間で混ざるのを防ぐ」ためのコア間
 *  排他）で既に防いでいるが、m5_log_now 系は syslog を経由しない
 *  「即時ログ経路・logtask 非経由」（本ファイル冒頭コメント）であるため
 *  この保護の外にいた。同じプリミティブを使い、行単位（メッセージ全体）で
 *  排他する——1 文字ごとではなく syslog.c と同じ粒度にすることで、
 *  文字内バイト破損だけでなく行の途中差し込みも防ぐ。
 *
 *  panic/ダンプ経路（fmp3/arch/xtensa_gcc/common/core_kernel_impl.c の
 *  例外ハンドラ）は本関数を経由せず target_fput_log を直接呼ぶ——
 *  「割込み禁止・最小処理・printf非依存」を保つためで、意図的に本ロックの
 *  外に置かれている。ここへロックを持ち込むと、他コアが本ロックを保持した
 *  まま停止した場合にパニックダンプ自体がハングし得る（最悪のタイミングで
 *  一番必要な出力を失う）。詳細と検討経緯は
 *  `非公開作業記録/20260806-phase3-4f-console-lock/RESULT.md`。
 *
 *  TNUM_PRCID<2 では SIL_LOC_SPN()/SIL_UNL_SPN() は SIL_LOC_INT()/
 *  SIL_UNL_INT()（自コア割込み禁止のみ）に縮退する（chip_sil.h）。
 *  1コアでも割込み文脈からの差し込みは防げるため、m5 golden 5構成の
 *  sha256 は本変更で動く（意図した変更。GATE は非m5構成の不変性で確認）。
 */

void
m5_log_now(const char *msg)
{
	SIL_PRE_LOC;

	SIL_LOC_SPN();
	m5_puts_now(msg);
	M5_PUTC('\r');
	M5_PUTC('\n');
	SIL_UNL_SPN();
}

void
m5_log_now_u32(const char *msg, unsigned int v)
{
	static const char	hexd[] = "0123456789abcdef";
	int					i;
	SIL_PRE_LOC;

	SIL_LOC_SPN();
	m5_puts_now(msg);
	M5_PUTC('0');
	M5_PUTC('x');
	for (i = 28; i >= 0; i -= 4) {
		M5_PUTC(hexd[(v >> i) & 0xFU]);
	}
	M5_PUTC('\r');
	M5_PUTC('\n');
	SIL_UNL_SPN();
}

volatile unsigned int	m5_ctr[M5_CTR_NUM];		/* シム呼出し回数（シムが++する） */

/*
 *  1-14：main_task スタックの高水位（実使用量）。cfg の STACK_SIZE は 8192 で、
 *  M5GFX は C++ の深い呼出しをする。オーバフローすれば隣接するカーネルデータ
 *  （タイムイベントヒープ等）を壊せるので tick 停止の候補でもある。
 *  m5_ps_snapshot（＝シムの全ホットパス）で SP の最小/最大を記録するだけ。
 *  注意：これはサンプル点での最小 SP であり、真の最深点ではない（サンプル点の
 *  間でさらに深く潜っている可能性は排除できない）。「8192 に対して余裕が
 *  どの程度あるか」の下限見積りとして読むこと。
 */
uint32_t	m5_sp_min = 0xFFFFFFFFU;
uint32_t	m5_sp_max;

/*
 *  ==================================================================
 *  1-14：タスク文脈からの差分ウォッチ（[WT]）
 *  ==================================================================
 *  【解く問題】1-13 で「[HB] が #7 で止まったのにタスクは動き続ける」＝
 *    **カーネル tick が途中で止まった**ことは確定したが、[HB] が出ない以上
 *    「止まった瞬間の状態」を周期ハンドラからは二度と観測できない。
 *    観測を**タスク文脈**へ移すしかない。
 *
 *  【何を測れば決着するか】tick が来なくなる機序は次の 2 系統しかない。
 *    (a) 割込みが届かない … ハード INTENABLE / _kernel_intenable_mask /
 *        _kernel_vpri_mask のいずれかから INT6(0x40) が落ちる、または
 *        PS.INTLEVEL が 0 に戻らない。
 *    (b) 割込み源が二度と鳴らない … CCOMPARE0 が「既に過ぎた値」に置かれる。
 *        Xtensa の CCOMPARE は**厳密一致**なので、過去に置いた瞬間、次の一致は
 *        CCOUNT が一周する 2^32 サイクル後（160MHz で 26.8 秒）になる。
 *        target_hrt_raise_event() は CCOUNT+1 を書くので**構造的に必ず取りこぼす**
 *        （rsr→wsr の間に既に数サイクル進んでいる）。
 *    → 本関数は (a) の 4 値と (b) の残りサイクル (int32)(CCOMPARE0-CCOUNT) を
 *      同時に採る。どちらが起きたかは 1 行見れば分かる。
 *
 *  【洪水対策】値が前回サンプルから変化したときだけ 1 行出す。tick カウンタも
 *    署名に入れてあるので、正常時は「tick が進むたび＝おおむね毎秒 1 行」に
 *    落ち着く（＝タスク文脈から見たハートビートにもなる）。加えて
 *    M5_WATCH_MAX 行のハード上限を置く。
 *
 *  【安全性】読むのは特殊レジスタと大域変数だけ。カーネルサービスコールを
 *    呼ばず、書込みもしない。出力は m5_log_now 系＝target_fput_log 直（bounded）。
 */
#define M5_WATCH_MAX		400U	/* [WT] 出力のハード上限 */

#ifdef M5_DIAG_VERBOSE
static volatile unsigned int	m5_watch_prints;
static unsigned int				m5_w_ie   = 0xFFFFFFFFU;	/* 初回は必ず不一致 */
static unsigned int				m5_w_lv   = 0xFFFFFFFFU;
static unsigned int				m5_w_soft = 0xFFFFFFFFU;
static unsigned int				m5_w_vpri = 0xFFFFFFFFU;
static unsigned int				m5_w_dead = 0xFFFFFFFFU;
static unsigned int				m5_w_tick = 0xFFFFFFFFU;
static unsigned int				m5_w_skip;					/* 前回出力以降の無変化回数 */
#endif /* M5_DIAG_VERBOSE */

/*  1 行に複数フィールドを詰める（m5_log_now_u32 は 1 行 1 値なので別実装）。
 *  S6：[WT] 専用なので M5_DIAG_VERBOSE と同じ寿命にする（未使用警告を出さない）。 */
#ifdef M5_DIAG_VERBOSE
static void
m5_put_hex(unsigned int v)
{
	static const char	hexd[] = "0123456789abcdef";
	int					i;

	M5_PUTC('0');
	M5_PUTC('x');
	for (i = 28; i >= 0; i -= 4) {
		M5_PUTC(hexd[(v >> i) & 0xFU]);
	}
}

static void
m5_put_field(const char *name, unsigned int v)
{
	m5_puts_now(name);
	m5_put_hex(v);
	M5_PUTC(' ');
}
#endif /* M5_DIAG_VERBOSE */

void
m5_watch_sample(void)
{
	uint32_t		sp   = m5_rd_sp();

	if (sp < m5_sp_min) { m5_sp_min = sp; }
	if (sp > m5_sp_max) { m5_sp_max = sp; }

#ifndef M5_DIAG_VERBOSE
	/*
	 *  S6（2026-07-21）観測系修復 #5 — [WT] は既定 OFF。
	 *  S5 実機ログ（231,968 B）の実測内訳で **[WT] だけで 394 行 / 103,122 B ＝ 44.5%**
	 *  を占め、[HB] と合わせて **79.8%（185KB）**だった（S5-analysis §9-1）。
	 *  さらに [WT] はシムのホットパス（malloc/yield/delay/semtake）から呼ばれるため
	 *  出力頻度が高く、**行内混線（§7-3）の主犯**でもある。
	 *  ソースは消さない：段階1 の tick 停止調査（1-14）へ戻るときは
	 *    -DM5_DIAG_VERBOSE 一つで完全に復活する。
	 *  sp high-water の記録（上の 2 行）は OFF でも続ける — [HB]/[AC] が使う。
	 */
	return;
#else
	{
	uint32_t		ps   = m5_rd_ps();
	uint32_t		ie   = m5_rd_intenable();
	uint32_t		cc   = m5_rd_ccount();
	uint32_t		cmp  = m5_rd_ccompare0();
	unsigned int	soft = (unsigned int) _kernel_intenable_mask[0];
	unsigned int	vpri = (unsigned int) _kernel_vpri_mask[0];
	unsigned int	tick = M5_TD(M5_TDIAG_TICK);
	int32_t			rem  = (int32_t)(cmp - cc);
	/*  dead=1 … CCOMPARE0 が既に過去＝次の一致は CCOUNT 一周後（26.8s@160MHz）。 */
	unsigned int	dead = (rem <= 0) ? 1U : 0U;

	/*  無変化でも M5_WATCH_FORCE 回に 1 度は必ず出す。
	 *  「変化時のみ出力」だけだと**沈黙が両義的**になる（＝状態が安定して
	 *  いるのか、シムが呼ばれなくなったのか、出力経路が死んだのかを区別
	 *  できない）。強制出力があれば、沈黙は「シムが呼ばれていない」のみを
	 *  意味する。1-13 で「[HB] が出ない」ことから複数の可能性を潰せなかった
	 *  のと同じ誤りを繰り返さないための positive control。 */
#define M5_WATCH_FORCE		2000U
	if (ie == m5_w_ie && (ps & 0xFU) == m5_w_lv && soft == m5_w_soft
			&& vpri == m5_w_vpri && dead == m5_w_dead && tick == m5_w_tick
			&& m5_w_skip < M5_WATCH_FORCE) {
		m5_w_skip++;
		return;
	}

	if (m5_watch_prints < M5_WATCH_MAX) {
		m5_watch_prints++;
		m5_puts_now("[WT] ");
		m5_put_field("ie=",   (unsigned int) ie);		/* ハード INTENABLE     */
		m5_put_field("sw=",   soft);					/* _kernel_intenable_mask */
		m5_put_field("vp=",   vpri);					/* _kernel_vpri_mask    */
		m5_put_field("psl=",  (unsigned int)(ps & 0xFU));
		m5_put_field("tk=",   tick);					/* tick 割込み回数      */
		m5_put_field("rem=",  (unsigned int) rem);		/* CCOMPARE0-CCOUNT     */
		m5_put_field("dead=", dead);
		m5_put_field("cc=",   (unsigned int) cc);
		m5_put_field("cmp=",  (unsigned int) cmp);
		m5_put_field("st=",   M5_TD(M5_TDIAG_SET));
		m5_put_field("sm=",   M5_TD(M5_TDIAG_SET_MISS));
		m5_put_field("rs=",   M5_TD(M5_TDIAG_RESCUE));
		m5_put_field("rz=",   M5_TD(M5_TDIAG_RAISE));
		m5_put_field("zm=",   M5_TD(M5_TDIAG_RAISE_MISS));
		m5_put_field("cl=",   M5_TD(M5_TDIAG_CLEAR));
		m5_put_field("hr=",   M5_TD(M5_TDIAG_LAST_HRT));
		m5_put_field("si=",   M5_TD(M5_TDIAG_LAST_SITE));
		m5_put_field("skip=", m5_w_skip);
		M5_PUTC('\r');
		M5_PUTC('\n');
	}
	m5_w_ie   = (unsigned int) ie;
	m5_w_lv   = (unsigned int)(ps & 0xFU);
	m5_w_soft = soft;
	m5_w_vpri = vpri;
	m5_w_dead = dead;
	m5_w_tick = tick;
	m5_w_skip = 0U;
	}
#endif /* M5_DIAG_VERBOSE */
}

/*  記録域の実体。型・マクロは m5_diag_core.h（読み出し・報告側の
 *  m5_diag_investigate.c と共有するため）。 */
m5_surv_t				m5_surv M5_SURV_ATTR;

/*  記録領域そのものとは独立に、必ず通常 .bss へ置く（起動毎に 0 で始まる）。
 *  m5_surv_boot_report() が前回値を読み出す**前**にホットパスが上書きするのを
 *  防ぐガード（diag_recorder.c の diag_ready と同じ役割）。 */
volatile bool_t			m5_surv_ready;

/*  ホットパス用（数命令）。 */
Inline void
m5_surv_task_alive(void)
{
	if (m5_surv_ready) {
		m5_surv.task_alive++;
		m5_surv.last_ccount = m5_rd_ccount();
	}
}

Inline void
m5_surv_ckpt(unsigned int id, unsigned int seq)
{
	if (m5_surv_ready) {
		m5_surv.ckpt_id  = id;
		m5_surv.ckpt_seq = seq;
		/*  GPIO スタブの ckpt id は 0x1000〜0x15FF で下位 8bit が pin
		 *  （m5/shim/m5_gpio_stub.c:92-97 の M5_CKPT_SETDIR..IOMUX）。 */
		if ((id & 0xF000U) == 0x1000U) {
			m5_surv.last_gpio = 0x100U | (id & 0xFFU);
		}
	}
}

volatile unsigned int	m5_ps_task;		/* 最後にタスク文脈で見た PS */
volatile unsigned int	m5_ie_task;		/* 同 INTENABLE */
volatile unsigned int	m5_ps_site;		/* その退避元 site（M5_PSSITE_*） */

/*
 *  シムがタスク文脈で呼ぶ：出力せず退避のみ（ホットパスでも安い）。
 *  1-14：ここが M5 シムの全ホットパス（malloc/free/yield/delay/sem/ckpt）の
 *  共通合流点なので、差分ウォッチもここへ相乗りさせる（差分時のみ出力）。
 *  1-17：生存カウンタ（タスク文脈）もここで進める。
 */
void
m5_ps_snapshot(unsigned int site)
{
	m5_surv_task_alive();
	m5_ps_task = (unsigned int) m5_rd_ps();
	m5_ie_task = (unsigned int) m5_rd_intenable();
	m5_ps_site = site;
	m5_watch_sample();
}

/*  到達点マーカ（m5_mark/m5_mark_u32 が更新。周期ハンドラが再出力する）。 */
volatile unsigned int	m5_ckpt_id;
volatile unsigned int	m5_ckpt_seq;

/*
 *  到達点マーカ（スタブの入口/出口ブラケット用・1 行）。
 *  即時出力なので begin() 内でスピンに入っても、そこまでの行は必ず線に出る。
 */
/*
 *  1-13：出力しない到達点マーカ（ホットパス用）。
 *  出力予算を使い切った後も「最後に通過した点」と「通過回数」だけは
 *  更新し続ける。周期ハンドラの `[HB] ckpt id<<16|seq` がこれを再出力するので、
 *  「id=0x50（sem_take 入口）のまま seq も止まっている＝twai_sem の中で
 *  永久ブロック」のような判定が、出力を溢れさせずに可能になる。
 */
void
m5_ckpt_set(unsigned int id)
{
	m5_ckpt_id = id;
	m5_ckpt_seq++;
	m5_surv_ckpt(id, m5_ckpt_seq);
	m5_ps_snapshot(M5_PSSITE_MARK);
}

/*
 *  1-15：**一切出力しない**到達点マーカ（真のホットパス用）。
 *  m5_ckpt_set は m5_ps_snapshot → m5_watch_sample を通り、条件次第で
 *  [WT] を 1 行出す。GPIO スタブ（lgfx の I2C ビットバングは
 *  delayMicroseconds(2) 刻みでここを叩く）から呼ぶとその出力が
 *  **バスのタイミングを壊し得る**＝診断が対象を変えてしまう。
 *  よって GPIO 経路からはこちらを使う（id/seq の更新のみ・数十サイクル）。
 */
void
m5_ckpt_set_quiet(unsigned int id)
{
	m5_ckpt_id = id;
	m5_ckpt_seq++;
	/*  1-17：ここは lgfx の I2C ビットバング（delayMicroseconds(2) 刻み）が
	 *  叩く真のホットパスだが、生存記録の更新は「ready 判定 1 回＋数ストア」で
	 *  出力を一切伴わないため、バスのタイミングを壊さない。 */
	m5_surv_ckpt(id, m5_ckpt_seq);
}

void
m5_mark(const char *tag, unsigned int id)
{
	m5_ckpt_id = id;
	m5_ckpt_seq++;
	m5_surv_ckpt(id, m5_ckpt_seq);
	m5_ps_snapshot(M5_PSSITE_MARK);
	m5_log_now(tag);
}

void
m5_mark_u32(const char *tag, unsigned int id, unsigned int v)
{
	m5_ckpt_id = id;
	m5_ckpt_seq++;
	m5_surv_ckpt(id, m5_ckpt_seq);
	m5_ps_snapshot(M5_PSSITE_MARK);
	m5_log_now_u32(tag, v);
}

/*
 *  ---- 1-12：U0TXD を Grove Port C（G17/G18）へ複製出力する ----
 *  （旧 m5_display_smoke.c から2026-08-01に移動。m5/shim/m5_gpio_stub.c と
 *  m5/shim/m5_psram.c からも呼ばれる。）
 *
 *  【なぜ必要か】CoreS3 は UART ブリッジを持たず USB-Serial-JTAG 1 ポートのみ。
 *  USJ はハング/リセットで USB ごと落ちるため観測が消え、1-10〜1-11 では採取量が
 *  0〜972B と非決定的にばらつき、停止位置の特定を著しく妨げた。外部 USB-UART を
 *  Grove Port C に接続して採取できるようにする（USB 列挙から独立＝リセットを跨いで
 *  連続採取できる）。
 *
 *  【方式】ブートローダは UART0 を実際に初期化している
 *  （seam_s3_lx7 bootloader の sdkconfig.h：CONFIG_ESP_CONSOLE_UART_DEFAULT=1 /
 *   UART_NUM=0 / BAUDRATE=115200、USJ は SECONDARY）。よって UART0 本体の設定は
 *  不要で、**同じ U0TXD 信号を GPIO マトリクスで追加のパッドへも出す**だけでよい。
 *  既定の G43 への出力はそのまま残る（奪わない）。
 *
 *  【ピン】CoreS3 の Grove Port C は G18=R / G17=T（M5Unified.cpp:137 の列順は
 *  classic M5Stack 行 {G16,G17}=Port C の RX,TX と同一）。アダプタ側の結線が
 *  R/T どちらに来ているか確定できないため、**両方に同じ U0TXD を出す**。
 *  GPIO マトリクスは 1 信号を複数パッドへ分配できるので競合しない。
 *
 *  レジスタ番地は ESP-IDF ヘッダの実値（括弧内は出典行）。
 */
#define M5_ROUTE_GPIO_BASE			0x60004000U						/* reg_base.h:9   DR_REG_GPIO_BASE   */
#define M5_ROUTE_GPIO_ENABLE_W1TS	(M5_ROUTE_GPIO_BASE + 0x24U)	/* gpio_reg.h:117                    */
#define M5_ROUTE_GPIO_FUNC_OUT_SEL(n)	(M5_ROUTE_GPIO_BASE + 0x554U + (uint32_t)(n) * 4U)	/* gpio_reg.h:7789       */
#define M5_ROUTE_IOMUX_BASE		0x60009000U						/* reg_base.h:18  DR_REG_IO_MUX_BASE */
#define M5_ROUTE_IOMUX_GPIO17		(M5_ROUTE_IOMUX_BASE + 0x48U)	/* io_mux_reg.h:288 (DAC_1_U)        */
#define M5_ROUTE_IOMUX_GPIO18		(M5_ROUTE_IOMUX_BASE + 0x4cU)	/* io_mux_reg.h:293 (DAC_2_U)        */
#define M5_ROUTE_PIN_FUNC_GPIO		1U								/* io_mux_reg.h:140                  */
#define M5_ROUTE_MCU_SEL_S			12U								/* io_mux_reg.h:65                   */
#define M5_ROUTE_U0TXD_OUT_IDX		12U								/* gpio_sig_map.h:31                 */

/*
 *  ---- LX6（無印ESP32・M5Stack Core Basic）では何もしない（2026-08-14）----
 *
 *  上の番地はすべて **ESP32-S3 のもの**である。`0x60004000`/`0x60009000` は
 *  無印 ESP32 でも GPIO/IO_MUX のペリフェラル別名（`0x3ff44000`/`0x3ff49000`）に
 *  当たるので**アクセス自体は通ってしまう**が、世代でオフセットが違うため
 *  次のようにずれる（一次情報は `esp-idf/components/soc/esp32/register/soc/`）:
 *
 *    GPIO_FUNC17/18_OUT_SEL  ->  **GPIO_FUNC26/27_OUT_SEL**
 *        （LX6 の GPIO_FUNC0_OUT_SEL_CFG_REG は base+0x530、S3 は base+0x554）
 *    IO_MUX +0x48 / +0x4c    ->  **GPIO4 / GPIO16 のパッド**
 *        （LX6 の GPIO17/18 のパッドは +0x50 / +0x70）
 *    GPIO_ENABLE_W1TS bit17/18 -> **同じ**（両世代で base+0x24）
 *
 *  ⇒ LX6 では「Port C への U0TXD 複製」は**成立していない**まま、
 *     無関係な G17/G18 を出力許可し（GPIO_OUT=0 なので LOW 駆動になる）、
 *     GPIO26/27 の out_sel と GPIO4/GPIO16 の IO_MUX を書き換えていた。
 *     2026-08-14 に実機で全項目を実測して確定（P1 で GPIO_ENABLE bit17/18=1、
 *     FUNC26/27_OUT_SEL=0x0c、IO_MUX GPIO16 の MCU_SEL=1）。
 *     詳細と before/after 対照: `非公開作業記録/20260814-m5route-lx6-fix/`。
 *
 *  **LX6 で「正しく複製する」実装にはしない**（同 AC §2）:
 *    - この機能の動機は「CoreS3 は USJ 1 ポートしか無く、ハング/リセットで
 *      USB ごと落ちて観測が消える」ことである（上のコメント参照）。LX6 は
 *      オンボード USB-UART で UART0 を直接採れるので**問題が存在しない**。
 *      実際、LX6 の実機採取はすべて本体 UART0 だけで完走している。
 *    - さらに **M5Stack Core Basic では G18 が LCD の SPI SCK** である。
 *      U0TXD を重ねたら表示が壊れる。⇒ 実装してはいけない。
 */
void
m5_route_u0txd_portc(void)
{
#ifdef TOPPERS_ESP32_LX6
	/*  LX6: 何もしない。G17/G18 を含め 1 つのレジスタにも触れない。  */
#else
	static const uint32_t	iomux[2] = { M5_ROUTE_IOMUX_GPIO17, M5_ROUTE_IOMUX_GPIO18 };
	static const uint32_t	pin[2]   = { 17U, 18U };
	uint_t					i;
	uint32_t				v;

	for (i = 0U; i < 2U; i++) {
		/*  IO_MUX：この pin を GPIO マトリクス駆動にする（MCU_SEL=PIN_FUNC_GPIO）。 */
		v = sil_rew_mem((const uint32_t *) iomux[i]);
		v &= ~(7U << M5_ROUTE_MCU_SEL_S);
		v |= (M5_ROUTE_PIN_FUNC_GPIO << M5_ROUTE_MCU_SEL_S);
		sil_wrw_mem((uint32_t *) iomux[i], v);
		/*  GPIO マトリクス：この pin が駆動する信号を U0TXD にする。 */
		sil_wrw_mem((uint32_t *) M5_ROUTE_GPIO_FUNC_OUT_SEL(pin[i]), M5_ROUTE_U0TXD_OUT_IDX);
		/*  出力イネーブル。 */
		sil_wrw_mem((uint32_t *) M5_ROUTE_GPIO_ENABLE_W1TS, 1U << pin[i]);
	}
#endif /* TOPPERS_ESP32_LX6 */
}
