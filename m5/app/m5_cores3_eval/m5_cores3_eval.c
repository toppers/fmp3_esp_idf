/*
 *  M5 評価アプリ（旧称：表示スモーク）（ESP32-S3 CoreS3 / FMP3）— 段階1（1-4）C 側エントリ
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  目的（1-4 = サンプルアプリ＋CMake結線）：
 *    C++ ランタイム最小セット（operator new/delete・.ctors 走査）と，M5 用 XIP
 *    リンカ変種（esp32s3_xip_m5.ld，.ctors 集約）が seam パイプラインを通って
 *    動くことを実機不要（QEMU）で実証する。
 *
 *  スコープの正直な明記（1-4 と 1-5/§4/§6 の境界）：
 *    本アプリは実 M5GFX を初期化「しない」。実 M5GFX（M5GFX.cpp）のリンクには
 *      (1) ESP-IDF SPI(GDMA)/I2C ドライバサブシステム（design.md §4 SPI バス確保
 *          スタブ・§6 i2c_master_shim）と，
 *      (2) FMP3 カーネル C ヘッダ（t_stddef.h の alignof/offsetof マクロ）が
 *          libstdc++ の <type_traits>/<memory> 等と共存できるようにするヘッダ
 *          整合対応（compat 再設計）
 *    が必要で，いずれも 1-4「CMake結線」の範囲外である（実測根拠は
 *    非公開作業記録/20260720-m5-core-cores3-libs/1-4-... 参照）。そのため本アプリは
 *    M5GFX の初期化「シーケンスの形」を C++ 側 DisplayModel（自己完結スタンドイン）で
 *    再現し，(a) グローバル ctor が .ctors 経由で走ること，(b) operator new が
 *    esp_shim ヒープへ写ること，(c) 仮想関数/描画呼出しが走ることを確認する。
 *    実 M5GFX が入る差込み口（m5_display_smoke_run 内）はコメントで明示する。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>
#include <target_syssvc.h>			/* target_fput_log（低レベル即時出力） */
#include <stdio.h>				/* S0: printf 配線の positive control 用 */
#if (TNUM_PRCID >= 2) || defined(M5_H6_NC)
/*  段14: `M5_H6_NC` の腕B（コア0 側の確保源）は **1 コアでも**使う
 *  （positive control を同じ判定器で撃つため）。段13 は 2 コア専用だった。 */
#include <stdlib.h>				/* 段13: コア1 タスクの malloc/free */
#include <string.h>				/* 段13/段14: memset */
#endif
#include "m5_cores3_eval.h"

/*
 *  S6：起動マーカの本数と間隔（観測系修復 #1 の緩和策。上の main_task 参照）。
 *  QEMU ハーネスでは m5_qemu_main.c が独自の main_task を持つので影響しない。
 *  実機の採取窓は 150s 級なので 3s の消費は許容範囲。
 */
#ifndef M5_BOOT_MARK_N
#define M5_BOOT_MARK_N		12U		/* 本数 */
#endif
#ifndef M5_BOOT_MARK_MS
#define M5_BOOT_MARK_MS		250U	/* 間隔[ms]（12 × 250ms = 3.0s） */
#endif

/*
 *  ==================================================================
 *  S6：ビルド構成を **ELF 自身に 1 本の文字列として刻む**（[CFG]）
 *  ==================================================================
 *  【なぜ要るか】「この ELF は診断 OFF でビルドされているか」を焼く前に
 *    検査したかったが、素朴に「[RECAP] 等の文字列が ELF に無いこと」を
 *    見る検査は**成立しない**。M5_DIAG_STAGE1 が止めるのは m5_log() の
 *    中身であって、呼出し側の文字列リテラルは .rodata に残るからである。
 *    2026-07-21 に実際にこの誤検査を書き、DRYRUN で誤検出して気付いた。
 *      （fail-closed 側に倒れたので実機は消費していない。）
 *  【対策】構成そのものを**一意な 1 リテラル**にして刻む。
 *    採取スクリプトはこの文字列を完全一致で照合すればよく、
 *    ログ側にも同じ行が出るので**採取ログだけを見て構成が判る**。
 */
#ifdef M5_DIAG_VERBOSE
#define M5_CFG_VERBOSE		"1"
#else
#define M5_CFG_VERBOSE		"0"
#endif
#ifdef M5_DIAG_STAGE1
#define M5_CFG_STAGE1		"1"
#else
#define M5_CFG_STAGE1		"0"
#endif
#define M5_CFG_LINE \
	"==== [CFG] M5_DIAG_VERBOSE=" M5_CFG_VERBOSE \
	" M5_DIAG_STAGE1=" M5_CFG_STAGE1 " ===="

/*  m5_route_u0txd_portc() は2026-08-01に m5/shim/m5_diag_core.c へ移動
 *  （shimのホットパスからも呼ばれる共有基盤のため。宣言は m5_diag_core.h）。 */

/*  cxx_runtime.cpp（m5/compat）が提供：.init_array + .ctors 走査。 */
extern void esp_run_init_array(void);

/*  m5_display_smoke_app.cpp（C++ 側）が提供する C リンケージ API。
 *  C++ 側は kernel.h/compat-freertos を include しない（t_stddef.h の alignof
 *    マクロが libstdc++ を汚染するため）。ログは下の m5_log() コールバック経由。 */
extern unsigned int	m5_cxx_ctor_probe(void);	/* グローバル ctor 実行フラグ */
extern void			m5_display_smoke_run(void);	/* 表示シーケンス（DisplayModel） */

/*  m5_cores3_eval_gfx.cpp（実 M5GFX 経路・1-5）が提供。
 *  SPI positive control ＋ 実 M5GFX autodetect/begin()。 */
extern void			m5_gfx_run(void);

/*  m5_unified_smoke.cpp（段階2・S2）が提供。M5Unified の M5.begin() を実際に呼ぶ。
 *  TOPPERS_M5_UNIFIED は CMake の m5 分岐（option M5U_BEGIN、既定 ON）が定義する。
 *    QEMU ハーネス（m5/app/m5_cores3_eval/qemu/CMakeLists.txt）では未定義＝
 *    段階1 の経路のみ走る。 */
#ifdef TOPPERS_M5_UNIFIED
extern void			m5_unified_run(void);
#endif

/*
 *  C++ 側からのログ出力コールバック（kernel.h を C++ に持ち込まないための橋）。
 *
 *  ==================================================================
 *  S6（2026-07-21）観測系修復 #2/#3/#6 — この 2 関数の意味を変えた
 *  ==================================================================
 *  【従来】syslog(LOG_NOTICE, ...) ＝ FMP3 の logtask 経由の**遅延**出力。
 *  【判った欠陥】S5 実機ログの解析（非公開作業記録/20260721-m5-stage2/S5-analysis.md）で
 *    次の 3 つが実測された。いずれも「観測系そのものの欠陥」である。
 *      (§7-2) `5 messages are lost.` — logtask のバッファ溢れで **5 メッセージが
 *             実際に失われた**。`[AC] uart stall=0` はこれを**検出しない**
 *             （別経路だから）。⇒「出ていない＝到達しなかった」と読めない区間が
 *             ログに実在した。
 *      (§7-3) 即時経路（m5_log_now）と syslog 経路（本関数）が同じ UART を排他
 *             制御なしに共有するため、**行の途中で他方が割り込み**、10 数箇所で
 *             ログ行が物理的に壊れた（不正 UTF-8 混入）。
 *      (§7-4) 同一内容が [NOW] と [LIVE] で 455 行離れて 2 回出て、時系列を誤読させた。
 *  【対策】
 *    1. **出力経路を 1 本化する**：syslog を使わず m5_log_now（target_fput_log 直・
 *       bounded）へ委譲する。⇒ (§7-2) の喪失経路と (§7-3) の混線が構造的に消える。
 *    2. **段階1 の診断は既定 OFF**：本関数の呼出し元は m5_cores3_eval_gfx.cpp の
 *       `[DIAG-*]` / `[RECAP]` / `[PC-*]` / `[LIVE]`（計 118 箇所）が大半で、
 *       いずれも**段階1 の結論済み調査**である（S5-analysis §9-1 の仕分け）。
 *       `M5_DIAG_STAGE1` が定義されたときだけ出す。**ソースは消さない**ので
 *       段階1 の未解決課題（0xffffff3f / AW9523 出力経路）へ戻るときは -D 一つでよい。
 *  判定に使う出力（[BEGIN]/[AC]/[AC-I2C]/[AC-FT]/[STUB]/[HEAP-*]/[NOW]）は
 *    もともと m5_log_now 直であり、本関数は一切通らない。
 */
void
m5_log(const char *msg)
{
#ifdef M5_DIAG_STAGE1
	m5_log_now(msg);
#else
	(void) msg;
#endif
}

void
m5_log_u32(const char *msg, unsigned int v)
{
#ifdef M5_DIAG_STAGE1
	m5_log_now_u32(msg, v);
#else
	(void) msg;
	(void) v;
#endif
}


#if defined(M5_LX6_U0TXD_DIAG) && defined(TOPPERS_ESP32_LX6)
/*
 *  ==================================================================
 *  LX6: U0TXD 複製（Port C）の誤爆を実測する計装（2026-08-14・opt-in・既定 OFF）
 *  ==================================================================
 *  正本 `非公開作業記録/20260814-m5route-lx6-fix/AC.md` §3。
 *  `m5_route_u0txd_portc()`（`m5/shim/m5_diag_core.c`）と
 *  `m5_console_repair()`（`m5_diag_investigate.c`、1 秒周期）は S3 のレジスタ
 *  番地をハードコードしており、LX6 では別のレジスタに当たる。**その「別の
 *  レジスタ」を LX6 の本当の番地で読み出す**のがこの計装である。
 *
 *  番地の一次情報（`esp-idf/components/soc/esp32/register/soc/`）:
 *    reg_base.h:16   DR_REG_GPIO_BASE            = 0x3ff44000
 *    reg_base.h:25   DR_REG_IO_MUX_BASE          = 0x3ff49000
 *    gpio_reg.h:74   GPIO_ENABLE_REG             = base+0x20
 *    gpio_reg.h:7065 GPIO_FUNC0_OUT_SEL_CFG_REG  = base+0x530（S3 は +0x554）
 *    io_mux_reg.h:138  PERIPHS_IO_MUX_GPIO4_U    = +0x48（S3 では GPIO17 の番地）
 *    io_mux_reg.h:239  PERIPHS_IO_MUX_GPIO16_U   = +0x4c（S3 では GPIO18 の番地）
 *    io_mux_reg.h:247  PERIPHS_IO_MUX_GPIO17_U   = +0x50
 *    io_mux_reg.h:255  PERIPHS_IO_MUX_GPIO18_U   = +0x70
 */
#define M5_LXD_GPIO_BASE	0x3FF44000U
#define M5_LXD_IOMUX_BASE	0x3FF49000U
#define M5_LXD_ENABLE		(M5_LXD_GPIO_BASE + 0x20U)
#define M5_LXD_OUTSEL(n)	(M5_LXD_GPIO_BASE + 0x530U + (uint32_t)(n) * 4U)

extern volatile unsigned int	m5_gpio_console_guard;

static void
m5_lx6_u0txd_diag(const char *where)
{
	m5_log_now(where);
	m5_log_now_u32("[LXD] GPIO_ENABLE(bit17/18 を見る)   =",
				   (unsigned int) sil_rew_mem((const uint32_t *) M5_LXD_ENABLE));
	m5_log_now_u32("[LXD] FUNC17_OUT_SEL(LX6 の本当の 17)=",
				   (unsigned int) sil_rew_mem((const uint32_t *) M5_LXD_OUTSEL(17)));
	m5_log_now_u32("[LXD] FUNC18_OUT_SEL(LX6 の本当の 18)=",
				   (unsigned int) sil_rew_mem((const uint32_t *) M5_LXD_OUTSEL(18)));
	m5_log_now_u32("[LXD] FUNC26_OUT_SEL(誤爆先・12=U0TXD)=",
				   (unsigned int) sil_rew_mem((const uint32_t *) M5_LXD_OUTSEL(26)));
	m5_log_now_u32("[LXD] FUNC27_OUT_SEL(誤爆先・12=U0TXD)=",
				   (unsigned int) sil_rew_mem((const uint32_t *) M5_LXD_OUTSEL(27)));
	m5_log_now_u32("[LXD] IOMUX GPIO16(誤爆先・MCU_SEL=b14:12)=",
				   (unsigned int) sil_rew_mem((const uint32_t *)(M5_LXD_IOMUX_BASE + 0x4CU)));
	m5_log_now_u32("[LXD] IOMUX GPIO4 (誤爆先・MCU_SEL=b14:12)=",
				   (unsigned int) sil_rew_mem((const uint32_t *)(M5_LXD_IOMUX_BASE + 0x48U)));
	m5_log_now_u32("[LXD] コンソールガード発火回数        =",
				   (unsigned int) m5_gpio_console_guard);
}
#endif /* M5_LX6_U0TXD_DIAG && TOPPERS_ESP32_LX6 */

/*
 *  メインタスク（PRC1）。
 */
void
main_task(EXINF exinf)
{
	unsigned int	probe_before;
	unsigned int	probe_after;

	(void) exinf;

	/*  1-12：外部 UART アダプタで採取できるようにする（USJ 依存からの脱却）。 */
	m5_route_u0txd_portc();

	/*  即時経路の positive control：この 1 行が出れば「即時ログ経路は生きている」。
	 *  以後この経路のログが途切れた位置が、そのまま停止位置である。 */
	m5_log_now("==== [NOW] main_task 開始（即時ログ経路・logtask 非経由）====");
	/*  2026-08-14: LX6 では複製していない（S3 の番地をハードコードした関数を
	 *  LX6 で走らせると別のレジスタに当たるため、LX6 では何もしないことにした。
	 *  `m5/shim/m5_diag_core.c` の `m5_route_u0txd_portc()` 直前のコメント参照）。
	 *  LX6 はオンボード USB-UART で UART0 を直接採れるので、複製は要らない。  */
#ifdef TOPPERS_ESP32_LX6
	m5_log_now("[UART] LX6 は本体 UART0 で採取する（Port C への複製はしない）");
#else
	m5_log_now("[UART] U0TXD を Grove Port C（G17=T / G18=R）へ複製出力中");
#endif
#if defined(M5_LX6_U0TXD_DIAG) && defined(TOPPERS_ESP32_LX6)
	m5_lx6_u0txd_diag("==== [LXD] P1: m5_route_u0txd_portc() 直後（表示 init 前）====");
#endif

#ifdef M5_USE_ESP_SHIM
	/*
	 *  シムヒープを**ここで**初期化する（2026-07-28・実機 run の欠陥修正）。
	 *
	 *  【なぜここか】合成構成では `operator new`/`malloc`/`heap_caps_*` がすべて
	 *  `esp/shim` の `heap_area` へ写る（設計 (H-β)）。ところがその初期化は
	 *  `esp_shim_initialize()` の中にしかなく、それは `wifi_sta_run()`＝
	 *  **この関数の末尾**でしか走らない。
	 *  ⇒ 実機で `m5_gfx_run()` → `M5GFX::autodetect()` → `operator new` が
	 *    NULL を掴み `abort()` した（JTAG で確定。`heap_top=0x0`）。
	 *
	 *  **`esp_shim_initialize()` 全体を前倒しにはしない。**
	 *    あれは `act_tsk(SHIM_TIMER_TSK)` と PSA Crypto 初期化も行うので、
	 *    **「Wi-Fi を m5 より先に動かさない」という設計の前提を壊す**。
	 *    必要なのはヒープだけなので、**ヒープだけを前倒しする**。
	 *
	 *  冪等なので、後で `esp_shim_initialize()` が走っても作り直されない
	 *    （作り直されると m5 の確保済みブロックが全部迷子になる）。
	 *  `esp_run_init_array()`（C++ グローバルコンストラクタ）より**前**に置くこと——
	 *    コンストラクタは確保しうる。
	 */
	{
		extern void	esp_shim_heap_init_once(void);

		extern uint32_t	esp_shim_heap_early_alloc_count(void);

		esp_shim_heap_init_once();
		m5_log_now("[SHIM-HEAP] シムヒープを初期化した（m5 が使う前に・冪等）");
		/*  明示初期化より前に確保が来ていないか。0 が期待値。
		 *  0 でなければ「我々より先に確保する経路が在る」＝順序設計の破れ。
		 *  自己回復しているので落ちはしないが、**落ちないことと正しいことは別**。 */
		m5_log_now_u32("[SHIM-HEAP] 明示初期化より前の確保回数(0 が期待値)=",
					   (unsigned int) esp_shim_heap_early_alloc_count());
	}
#endif /* M5_USE_ESP_SHIM */

#if (TNUM_PRCID >= 2) && defined(M5_XCP_PROBE)
	/*
	 *  段3-2b（opt-in・既定 OFF）。M5GFX/センサの長大な診断一式（数十秒〜
	 *  数百秒）に埋もれさせず、採取窓を短く保つため**最初期**に置く。
	 *  m5_xcore_crit_probe.c 参照。CORE1_XCP_TASK（PRC2）は起動直後から
	 *  xcp_ready_* を待っているので、順序はどちらが先でもよい。
	 */
	{
		extern void	m5_xcore_crit_probe_prc1(void);

		m5_xcore_crit_probe_prc1();
	}
#endif /* (TNUM_PRCID >= 2) && defined(M5_XCP_PROBE) */

#if (TNUM_PRCID >= 2) && defined(M5_DELTSK_PROBE)
	/*
	 *  BL-E-3（opt-in・既定 OFF）。M5_XCP_PROBE と同じ理由で最初期に置く
	 *  （wifi_sta_run() より前＝shim タスクプールがまだ空の状態から
	 *  始めたい。m5_tsk_reap_probe.c 参照）。
	 */
	{
		extern void	m5_tsk_reap_probe_run(void);

		m5_tsk_reap_probe_run();
	}
#endif /* (TNUM_PRCID >= 2) && defined(M5_DELTSK_PROBE) */

	/*
	 *  ==================================================================
	 *  S6（2026-07-21）観測系修復 #1 — 採取窓の頭切れに対する**緩和策**
	 *  ==================================================================
	 *  【実測された欠陥】S5 実機ログ（4,350 行）の **1 行目が `[HB] #0x00000001`** で、
	 *    その上に在るはずの上 2 行（`main_task 開始` / `[UART] …`）・`[STDIO-PC]` ・
	 *    `[WDT]` が**丸ごと無い**（S5-analysis §7-1・§1-D で実測）。
	 *  【原因（特定済み）】採取スクリプトが
	 *      esptool write_flash --after watchdog_reset  →  そのあとで serial を open
	 *    という順序だったため、**チップは既に走り出しているのにホスト側がまだ線を
	 *    見ていない**。UART はホストが open するまでバッファされないので、その間の
	 *    出力は物理的に失われる。根治は採取スクリプト側で行った（S6 版は
	 *    「書込みは --after no_reset → serial を open → それからリセット」の順）。
	 *  【本コードは緩和策（二重化）】根治が効かなかった場合でも頭切れを検出できる
	 *    ように、起動直後に**通番つきの起動マーカを繰返し**出す。
	 *    通番があるので「何本落ちたか」がログから判り、**沈黙が両義でなくなる**
	 *      （seq=0 から在れば無欠、seq=5 から在れば頭 5 本ぶんが落ちた）。
	 *    S5-analysis §1-D の教訓：切り分けの判別子は「完全成功した run でも
	 *      出ない行」であってはならない。この [BOOT] 行は**必ず**出る側にある。
	 */
	{
		uint_t	i;

		for (i = 0U; i < M5_BOOT_MARK_N; i++) {
			m5_log_now_u32("==== [BOOT] m5 app alive seq=", (unsigned int) i);
			(void) dly_tsk(M5_BOOT_MARK_MS * 1000U);
		}
	}

	/*  ビルド構成の自己申告（上の M5_CFG_LINE のコメント参照）。 */
	m5_log_now(M5_CFG_LINE);

	/*  1-17：**初期化より前に**前回起動の生存記録を読み出す（out-of-band 観測）。
	 *  ここ以降で m5_surv_* が新 epoch を開始するので、この位置でなければ
	 *  前回値は失われる。 */
	m5_surv_boot_report();

	m5_wdt_dump("[WDT] アプリ起動直後の read-back:");
	/*
	 *  S0 positive control：printf がコンソールへ出るか。
	 *  M5Unified の Log_Class は ::printf 経由で出す
	 *  （M5Unified/src/utility/Log_Class.cpp:84,88）ため、この1行が出ないと
	 *  M5 のログは実機で一行も見えない。**配線検証としての実効性はそのまま**。
	 *
	 *  A-5 是正（2026-07-21 ブランチレビュー）：以前ここには「negative control＝
	 *    _write を黙殺へ戻すと消える」と書いてあったが、**現在は成立しない**。
	 *    printf は newlib stdio を経由せず自前実装
	 *    （m5/shim/m5_libcxx_glue.c の printf。vsnprintf で整形し
	 *    m5_putc_now_ext へ直接出す。FILE 構造体も _write も通らない）に置換済みだからである
	 *    （S0-(3)：本構成で ::printf は _impure_ptr 未初期化により
	 *    LoadProhibited で落ちたため）。よって _write を黙殺に戻してもこの行は消えない。
	 *    現在の NC は「自前 printf の出力先（m5_putc_now_ext）を殺す」ことになる。
	 */
	printf("[STDIO-PC] printf -> console wiring OK (fd=%d, %s)\n", 1, "vsnprintf path");


	m5_log_now("==== M5 display smoke (stage 1 / 1-4) ====");

	/* ---- positive control：C++ グローバル ctor が .ctors 経由で走ること ----
	 *  esp_run_init_array() 呼出し「前」は 0（ABSENT），「後」は 0xC0DECAFE
	 *  （PRESENT）。M5 用 XIP リンカ変種が .ctors を集約していないと after も 0 の
	 *  まま＝fail-closed で顕在化する。 */
	/*  S6 観測系修復 #2：**判定に使う出力は syslog 経路に乗せない**。
	 *  ctor probe は「.ctors 集約が効いているか」の positive control であって
	 *  判定に使う。S5 で 5 メッセージを実際に落とした logtask 経路から外す。 */
	probe_before = m5_cxx_ctor_probe();
	m5_log_now_u32("[PC] ctor probe before init_array(expect 0)=", probe_before);

	esp_run_init_array();		/* .init_array（前方）＋ .ctors（GCC 逆順）走査 */

	probe_after = m5_cxx_ctor_probe();
	m5_log_now_u32("[PC] ctor probe after  init_array(expect 0xc0decafe)=", probe_after);
	if (probe_after != 0xC0DECAFEU) {
		m5_log_now("[PC] FAIL: グローバルコンストラクタが走っていない"
				   "（.ctors 未集約？ リンカ変種を確認せよ）");
	} else {
		m5_log_now("[PC] OK: グローバルコンストラクタが .ctors 経由で実行された");
	}

#ifdef M5_ARDUINO_T1_PROBE
	/*
	 *  Arduino T1 probe（2026-08-13・opt-in・既定 OFF）。
	 *  **ここ（init_array の後）でなければならない**——大域 Serial の vtable は
	 *  グローバルコンストラクタが設定する。上の ctor probe 検査が PASS した
	 *  直後は、その前提が成立していることが実測済みの地点である。
	 *  正本: 非公開作業記録/20260813-arduino-t1/AC.md。
	 */
	{
		extern void	arduino_t1_probe(void);

		arduino_t1_probe();
	}
#endif /* M5_ARDUINO_T1_PROBE */
#ifdef M5_ARDUINO_T15_PROBE
	/*
	 *  Arduino T1.5 probe（A-5・Serial RX。2026-08-14・opt-in・既定 OFF）。
	 *  T1 probe の直後＝Serial の顔が使える最初の地点。**ホストからの
	 *  データ注入が要る**（採取台本 flash_and_capture_m5_cores3_usj_rxinject.sh）。
	 *  正本: 非公開作業記録/20260814-arduino-t15-serial-rx/AC.md。
	 */
	{
		extern void	arduino_t15_probe(void);

		arduino_t15_probe();
	}
#endif /* M5_ARDUINO_T15_PROBE */
#ifdef M5_ARDUINO_T2_PROBE
	/*  Arduino T2 probe（GPIO）。T1 と同じ理由でここ（ctor 検査の後）。  */
	{
		extern void	arduino_t2_probe(void);

		arduino_t2_probe();
	}
#endif /* M5_ARDUINO_T2_PROBE */
#ifdef M5_ARDUINO_T3_PROBE
	/*  Arduino T3 probe（attachInterrupt）。同上の位置制約。  */
	{
		extern void	arduino_t3_probe(void);

		arduino_t3_probe();
	}
#endif /* M5_ARDUINO_T3_PROBE */
#ifdef M5_ARDUINO_T4_PROBE
	/*  Arduino T4 probe（Wire/SPI）。表示初期化より前に実行する制約
	 *  （SPI2 のピン配線を引き直すため。AC.md §1）。  */
	{
		extern void	arduino_t4_probe(void);

		arduino_t4_probe();
	}
#endif /* M5_ARDUINO_T4_PROBE */
#if defined(M5_ARDUINO_SKETCH) && !defined(M5_WITH_WIFI)
	/*
	 *  Arduino A-8 スケッチランナー（非 wifi 構成の呼出し位置）。
	 *  正本: 非公開作業記録/20260814-arduino-sketch-runner/AC.md §3。
	 *
	 *  **probe 群の直後・表示シーケンスの前**に置く。T1〜T4 はいずれもこの
	 *  地点で実機 PASS 済みで、「probe が通る条件」と「スケッチが動く条件」を
	 *  一致させておくと、動かないときの切り分けが probe に還元できる。
	 *  **返らない**（Arduino 意味論）ので、この構成では以降の表示スモークは
	 *  走らない——仕様であって欠陥ではない（スケッチがアプリになる）。
	 *  wifi 合成構成では位置が違う（下の M5_WITH_WIFI 節を参照）。
	 */
	{
		extern void	arduino_sketch_main(void);

		arduino_sketch_main();
	}
#endif /* M5_ARDUINO_SKETCH && !M5_WITH_WIFI */

#if defined(M5_SD_NOLCD)
	/* ---- NOLCD 変種（README §26・原因確定 probe）----
	 *  実 M5GFX/M5.begin を通す経路（m5_display_smoke_run / m5_gfx_run / m5_unified_run）は
	 *  **いずれも LCD パネルを init し GPIO35 を D/C として構成・駆動する**。§25 で stock
	 *  ESP-IDF は同一基板・同一カードで SD を読めた＝原因は我々のポート側で、第一容疑が
	 *  この LCD 共存。⇒ NOLCD では上記 3 経路を**丸ごと skip** し、M5GFX を一切呼ばずに
	 *  自前で SPI2 バスを張って SD だけ叩く（m5_sd_nolcd_run）。読めれば LCD 共存が原因と確定。 */
	{
		extern void m5_sd_nolcd_run(void);
		m5_sd_nolcd_run();
	}
#else
	/* ---- 表示シーケンス（DisplayModel スタンドイン）----
	 *  実 CoreS3 では M5GFX autodetect が AXP2101(0x34)/AW9523B(0x58) を I2C で
	 *  初期化してからパネルへ描く。QEMU には CoreS3 HW が無いため実 M5GFX は
	 *  リンクしない（境界＝§4/§6）。ここでは C++ ランタイムの健全性のみ確認する。 */
	m5_display_smoke_run();

	/* ---- 実 M5GFX 経路（1-5）：SPI positive control ＋ CoreS3 autodetect/begin() ----
	 *  実 M5GFX（M5GFX.cpp＋lgfx 一式）が design.md §4/§6 のミニスタブでリンクされ，
	 *  CoreS3 autodetect が走る。QEMU に CoreS3 HW は無いため I2C はタイムアウトし，
	 *  非検出に落ちる（クラッシュしないことが合格基準）。 */
	m5_gfx_run();

	/* ---- 段階2（S2）：M5Unified の M5.begin() 経路 ----
	 *  段階1 の経路（DisplayModel / 実 M5GFX 直叩き）を**置き換えずに後ろへ足す**。
	 *  これが到達可能参照となって初めて --gc-sections が M5Unified を残し、
	 *  リンク境界（＝実在化する未定義シンボル）が測れる（S1 §2.1 の実測より）。 */
#ifdef TOPPERS_M5_UNIFIED
	m5_unified_run();
#endif
#endif /* M5_SD_NOLCD */

	m5_log_now("==== M5 display smoke: done, idling ====");

#if defined(M5_LX6_U0TXD_DIAG) && defined(TOPPERS_ESP32_LX6)
	m5_lx6_u0txd_diag("==== [LXD] P2: 表示 init / M5.begin() 完了後 ====");
#endif

#ifdef M5_WITH_WIFI
	/*
	 *  段階1(a)（2026-07-28）: **m5 の AC を全部終えてから** Wi-Fi を起こす。
	 *
	 *  【なぜこの位置か・設計 §4-2】part1-8 の実測で
	 *  **優先度 5 の `ESP_TIMER_TSK` が Wi-Fi 接続中に 528 ms 連続で走れない**
	 *  ことが確定している（原因＝優先度 3 の blob タスクによる飢餓。H3 は棄却済み）。
	 *  `MAIN_TASK` は優先度 10 で**さらに下**なので、Wi-Fi と m5 の AC を
	 *  時間的に重ねると、カメラ捕捉（VSYNC 待ち＋GDMA の時間窓）が壊れうる。
	 *  ⇒ **優先度をいじらず、時間で分ける**。ここまでで m5 の判定は出し切っている。
	 *  逆に言うと、ここより前に Wi-Fi を動かしてはならない。
	 */
	{
		extern void	wifi_sta_run(EXINF exinf);

		m5_log_now("==== [W] m5 の判定はここまで。これから Wi-Fi を起こす ====");
#if defined(M5_ARDUINO_T5_PROBE) && defined(M5_ARDUINO_A4_ALT)
		/*
		 *  A-4 補足実験 R-1'（2026-08-14・opt-in・既定 OFF）。
		 *  Wi-Fi を起こすところから自分でやる（T5 probe / A-4 probe の
		 *  **代わりに**走る。3 つ走らせると esp_wifi_init が重複する）。
		 *  正本: 非公開作業記録/20260814-arduino-a4-reconnect/AC.md §7。
		 */
		{
			extern void	arduino_a4_alt_probe(void);

			arduino_a4_alt_probe();
		}
		m5_log_now("==== [W] arduino_a4_alt_probe から戻った ====");
#elif defined(M5_ARDUINO_T5_PROBE)
		/*
		 *  Arduino T5（BL-H-5 段5）: Wi-Fi の起こし方そのものを
		 *  ファサード経由で行うのが判定対象なので、wifi_sta_run() の
		 *  **代わりに** probe を呼ぶ（両方走らせると esp_wifi_init が
		 *  二重になる。非公開作業記録/20260813-arduino-t5/AC.md §3 補足）。
		 */
		{
			extern void	arduino_t5_probe(void);

			arduino_t5_probe();
		}
		m5_log_now("==== [W] arduino_t5_probe から戻った ====");
#ifdef M5_ARDUINO_A4_PROBE
		/*
		 *  A-4（2026-08-14・opt-in・既定 OFF）: 自動再接続ポリシーの判定。
		 *  **T5 probe の後**でなければならない——T5 が接続を確立した状態を
		 *  前提に、回線喪失（raw 切断）とユーザー切断を撃ち分ける。
		 *  正本: 非公開作業記録/20260814-arduino-a4-reconnect/AC.md。
		 */
		{
			extern void	arduino_a4_probe(void);

			arduino_a4_probe();
		}
		m5_log_now("==== [W] arduino_a4_probe から戻った ====");
#ifdef M5_ARDUINO_A4_CYCLES
		/*
		 *  BL-H-8（2026-08-14・opt-in・既定 OFF）: 再接続を**繰り返して**
		 *  資源が積み上がらないことを見る周回試験。判定表（AC.md §4）とは
		 *  別物で、R0〜R4 の期待値には一切触れない。
		 *  記録: 非公開作業記録/20260814-lx6-r2b-hang/
		 */
		{
			extern void	arduino_a4_cycle_probe(int n);

			arduino_a4_cycle_probe((int)(M5_ARDUINO_A4_CYCLES));
		}
		m5_log_now("==== [W] arduino_a4_cycle_probe から戻った ====");
#endif /* M5_ARDUINO_A4_CYCLES */
#endif /* M5_ARDUINO_A4_PROBE */
#elif defined(M5_ARDUINO_SKETCH)
		/*
		 *  Arduino A-8 スケッチランナー（wifi 合成構成の呼出し位置）。
		 *  正本: 非公開作業記録/20260814-arduino-sketch-runner/AC.md §3。
		 *  T5 と同じ理由で **wifi_sta_run() の代替**（Wi-Fi を起こすところから
		 *  スケッチの WiFi.begin() が行う。両方走らせると esp_wifi_init が
		 *  二重になる）。T5/A-4 の probe との同時 ON は CMake が FATAL で弾く
		 *  ——この #elif 連鎖で黙って片方が消えるのを防ぐため。
		 *  非 wifi 構成と違い、ここは**表示シーケンスが済んだ後**である。
		 */
		{
			extern void	arduino_sketch_main(void);

			arduino_sketch_main();
		}
#else
		wifi_sta_run((EXINF) 0);
		m5_log_now("==== [W] wifi_sta_run から戻った ====");
#endif

#if (TNUM_PRCID >= 2) && defined(M5_PRC2_WIFI_SCAN)
		/*
		 *  段3-4c（Q1(i-b) 本題）: `esp_wifi_init`/`_start`/`_connect` が
		 *  `wifi_sta_run()`（PRC1）で完了した**後**にだけ、PRC2 側の
		 *  タスクへ「触ってよい」と伝える。m5/app/m5_cores3_eval/
		 *  m5_prc2_wifi_scan.c 参照。
		 *
		 *  【なぜここか】esp_wifi_scan_start() 自体は「初期化済みなら
		 *  どのタスクから呼んでもよい」設計だが（esp_wifi.h の注記は
		 *  「接続試行中に呼ぶと ESP_ERR_WIFI_STATE を返す」であって
		 *  未定義動作ではない）、初期化そのものと重ねると
		 *  esp_wifi_init の二重初期化になり得る（段3-2b の advisor 助言で
		 *  避けたのと同じ理由）。⇒ 初期化が終わった後というタイミングを
		 *  PRC1 側が明示的に保証する。
		 */
		{
			extern volatile uint32_t	m5_prc2_wifi_ready;

			Asm("memw" ::: "memory");
			m5_prc2_wifi_ready = 1U;
		}
#endif /* (TNUM_PRCID >= 2) && defined(M5_PRC2_WIFI_SCAN) */

#ifdef M5_DELTSK_COUNT
		/*
		 *  BL-E-2（2026-08-14・opt-in・既定 OFF）: 「製品構成で `del_tsk` が
		 *  回る手段が無い」の実測。**ワークロードが終わってから**数える
		 *  （接続〜切断〜再接続／TCP まで済んだ状態の値が欲しい）。
		 *  positive control は報告の**後**に走らせる——先に走らせると
		 *  ワークロードの実測値に自己試験の 1 回が混ざる。
		 *  正本: `非公開作業記録/20260814-deltsk-measure/README.md`。
		 */
		{
			extern void	m5_deltsk_count_report(const char *tag);
			extern void	m5_deltsk_count_selftest(void);

			m5_deltsk_count_report("[DTC] tag=AFTER_WIFI_WORKLOAD");
			m5_deltsk_count_selftest();
			m5_deltsk_count_report("[DTC] tag=AFTER_POSITIVE_CONTROL");
		}
#endif /* M5_DELTSK_COUNT */

#ifdef ESP_SHIM_HEAP_STATS
		/*
		 *  段階1(a) の**主目的**: `heap_area` が実際に何バイト要るのかを測る。
		 *  記録（20260726-cores3-wireless-psram §8 限界 2）が「Wi-Fi が動く板が
		 *  要るので測れない」と書いた障害は、**この構成で消える**（CoreS3 が
		 *  Wi-Fi の動く板になる）。
		 *  `peak` が (size_t)-1 なら「一度も malloc されていない＝測れていない」で
		 *  あって「使っていない」ではない（esp_shim.c のコメント参照）。
		 *  ⇒ その場合は**そう分かる文言**を出す。0 と混同させない。
		 */
		{
			extern size_t	esp_shim_heap_total(void);
			extern size_t	esp_shim_heap_peak_used(void);
			size_t	total = esp_shim_heap_total();
			size_t	peak  = esp_shim_heap_peak_used();

			m5_log_now_u32("[SHIM-HEAP] 総量(バイト)=", (unsigned int) total);
			if (peak == (size_t) -1) {
				m5_log_now("[SHIM-HEAP] VERDICT shimheap=INCONCLUSIVE_NEVER_ALLOCATED "
						   "(一度も malloc されていない＝**測れていない**。"
						   "『使っていない』ではない——Wi-Fi が起動していない可能性を疑うこと)");
			}
			else {
				m5_log_now_u32("[SHIM-HEAP] ピーク使用(バイト)=", (unsigned int) peak);
				m5_log_now_u32("[SHIM-HEAP] 最小空き(バイト)=",
							   (unsigned int)(total - peak));
				m5_log_now("[SHIM-HEAP] VERDICT shimheap=PASS_MEASURED "
						   "(高水位が読めた。これが段階2(b) の DRAM 予算の根拠になる。"
						   "『足りた』かどうかは最小空きの大きさで判断すること——"
						   "0 でなければ良いのではなく、余裕の倍率を見る)");
			}
		}
#endif /* ESP_SHIM_HEAP_STATS */
	}
#endif /* M5_WITH_WIFI */

#ifdef M5_HEAP_DENSITY_PROBE
	/*
	 *  段14 判定 2: 競合密度。**初期化区間**（ここまで）と**定常区間**（この後の
	 *  idle ループ）で `m5_heap` の確保回数を分けて数える。
	 *  「M5GFX は描けば確保する」は**読んだだけの推測**だったので測る。
	 */
	{
		extern void		m5_heap_counts(unsigned int *nalloc, unsigned int *nfree);
		unsigned int	a0 = 0U, f0 = 0U, a1 = 0U, f1 = 0U;

		m5_heap_counts(&a0, &f0);
		m5_log_now_u32("[DENS] 初期化区間の確保回数(累計)= ", a0);
		m5_log_now_u32("[DENS] 初期化区間の解放回数(累計)= ", f0);

		/*  定常区間を 10 秒ぶん観測する（描画は既に終わり idle に入る区間）。 */
		(void) dly_tsk(10000000U);	/* 10s */
		m5_heap_counts(&a1, &f1);
		m5_log_now_u32("[DENS] 定常 10s の確保回数(増分)=  ", a1 - a0);
		m5_log_now_u32("[DENS] 定常 10s の解放回数(増分)=  ", f1 - f0);
		m5_log_now((a1 == a0)
			? "[DENS] VERDICT density=INIT_ONLY "
			  "(定常区間では 1 度も確保しない。腕 A〈M5GFX 由来の競合〉は"
			  "この構成では作れない＝AC 6 の S-2)"
			: "[DENS] VERDICT density=STEADY_ALLOCS (腕 A が作れる)");
	}
#endif /* M5_HEAP_DENSITY_PROBE */

#ifdef M5_H6_NC
	/*
	 *  段15（2026-08-05）: `h6_go` の前方宣言。
	 *  【なぜ要るか】実体は本 TU の後方（`core1_task` の直前）に在るので、
	 *  ここ（コア0 側・前方）から触ると **use-before-declaration でコンパイルできない**。
	 *  段14 は判定7（golden バイト不変）を回復するために文の順序を元へ戻しており、
	 *  その結果この参照が定義より前に来た。**段14 の GATE（golden・QEMU 61 件）は
	 *  NC 腕をビルドしないので、この破れを検出できなかった。**
	 *  ⇒ 宣言だけを足す（実体は動かさない＝golden への影響は構造的にゼロ。
	 *    そもそも `M5_H6_NC` ゲートの中なので既定ビルドには 1 バイトも届かない）。
	 */
	extern volatile uint_t	h6_go;
	/*
	 *  段14 腕 B: コア0 側の確保源。
	 *  これは **M5GFX 由来ではなく利用者コード由来**の競合である（AC 3-2）。
	 *    射程 (i)（利用者がコア1 で `new` を書く）では、コア0 側の利用者コードも
	 *    確保し得るので、腕 B も現実の競合ではある。**だが M5GFX との競合を
	 *    実演したとは書けない。**
	 */
	{
		extern void	*esp_shim_malloc(size_t size);
		extern void	 esp_shim_free(void *ptr);
		uint_t		r, i;
		uint32_t	lcg = 0x2468ACE0U;
		void		*q[4];
		size_t		qs[4];
		uint_t		c0_alloc = 0U, c0_corrupt = 0U, c0_null = 0U;

		m5_log_now("==== [H6-NC] コア0 も m5_heap を叩く（腕 B）====");
#if TNUM_PRCID >= 2
		/*  段14: ここでコア1 を解き放つ。**これより前に立てない**
		 *  ——立てるとコア1 が先行して走り切り、重ならない（最初の NC の失敗）。
		 *  1 コア（positive control）では相手が居ないので存在しない。 */
		h6_go = 1U;
#endif
		for (r = 0U; r < CORE1_ROUNDS; r++) {
			for (i = 0U; i < 4U; i++) {
				lcg = (lcg * 1103515245U) + 12345U;
				qs[i] = 32U + (size_t)((lcg >> 16) % 160U);
				q[i] = esp_shim_malloc(qs[i]);
				if (q[i] == NULL) {
					c0_null++;
				}
				else {
					c0_alloc++;
					(void) memset(q[i], 0xC0, qs[i]);	/* コア0 の印 */
				}
			}
			for (i = 0U; i < 4U; i++) {
				if (q[i] != NULL) {
					const uint8_t	*z = (const uint8_t *) q[i];
					size_t			k;

					for (k = 0U; k < qs[i]; k++) {
						if (z[k] != 0xC0U) {
							c0_corrupt++;
							break;
						}
					}
					esp_shim_free(q[i]);
				}
			}
		}
		m5_log_now_u32("[H6-NC] core0 alloc=  ", (unsigned int) c0_alloc);
		m5_log_now_u32("[H6-NC] core0 null=   ", (unsigned int) c0_null);
		m5_log_now_u32("[H6-NC] core0 corrupt=", (unsigned int) c0_corrupt);
	}
#endif /* M5_H6_NC */

	/*  常駐（seam アプリとして落ちずに回る）。 */
	for (;;) {
		(void) dly_tsk(1000000U);	/* 1s */
	}
}

#if TNUM_PRCID >= 2
/*
 *  ============================================================================
 *  段13（2026-08-05）: コア1 のアプリタスク（射程 (i) 共存）
 *  ============================================================================
 *  AC: 非公開作業記録/20260805-dcre-stage13-composite-smp/AC.md
 *
 *  役割は 3 つ:
 *   (1) **コア1 が実際に走っている直接証拠**を出す（`rsr.prid` の生値。
 *       「起動したはず」にしない＝判定 1）。
 *   (2) **共有資源を実際に触る**（newlib malloc/free）。触らなければ
 *       negative control が撃てない＝判定 4 が成立しない。
 *   (3) パターンを書いて読み返し、**壊れたら数える**（判定 3）。
 *
 *  触るのは newlib malloc/free **だけ**である。`new`/`esp_shim_malloc` は
 *    `m5/shim/m5_heap.c` が実体で、**コア間排他を一切持たない**（同ファイル
 *    冒頭が明記）。段13 では塞いでいないので、ここで使うと本タスクが
 *    **壊す側**になり、何を測っているのか分からなくなる。
 */

/*
 *  ==========================================================================
 *  段14（2026-08-05）: コア1 の触り先を `m5_heap`（H6）へ切り替える
 *  ==========================================================================
 *  AC: 非公開作業記録/20260805-dcre-stage14-m5heap-lock/AC.md
 *
 *  段13 は上の但し書きのとおり **newlib malloc/free だけ**を触っていた。
 *    ⇒ **H6（`m5_heap.c`）は 2 コアから一度も触られていない。**
 *    段13 の RESULT が H6 の NC を `NC_INCONCLUSIVE` と書いたのは
 *    「密度が足りなかった」のではなく **「そのヒープを触っていなかった」**である。
 *    この区別は重要なので、段13 の記述を否定せずここに書く。
 *
 *  `-DM5_H6_NC=1` で **`esp_shim_malloc`/`esp_shim_free`（＝`m5_heap`）**を叩く。
 *  既定（未定義）は段13 のまま newlib malloc/free ＝ **段13 の再現性を壊さない**。
 */
#ifndef CORE1_ROUNDS
#define CORE1_ROUNDS	2000U
#endif
#define CORE1_NBLK		6U
#define CORE1_MINSZ		24U
#define CORE1_MAXSZ		192U

#if defined(M5_H6_NC)
extern void	*esp_shim_malloc(size_t size);
extern void	 esp_shim_free(void *ptr);
#define CORE1_ALLOC(sz)		esp_shim_malloc(sz)
#define CORE1_FREE(p)		esp_shim_free(p)
#define CORE1_HEAPNAME		"m5_heap(H6)"
#else
#define CORE1_ALLOC(sz)		malloc(sz)
#define CORE1_FREE(p)		free(p)
#define CORE1_HEAPNAME		"newlib"
#endif

/*  段14: コア0↔コア1 のバリア（上の core1_task の説明を参照）。  */
#define H6_WAIT_MAX		3000U		/* 100ms × 3000 = 最大 300s で諦める */
volatile uint_t				h6_go;
static volatile uint_t		core1_gave_up;

extern void	m5_log_now(const char *msg);

static volatile uint32_t	core1_prid;
static volatile uint_t		core1_round;
static volatile uint_t		core1_alloc;
static volatile uint_t		core1_null;
static volatile uint_t		core1_corrupt;
static volatile uint_t		core1_done;

void
core1_task(EXINF exinf)
{
	uint_t		r, i;
	uint32_t	lcg = 0x13572468U;
	void		*p[CORE1_NBLK];
	size_t		sz[CORE1_NBLK];

	(void) exinf;

	/*  (1) 自分がどのコアで走っているかを**ハードから**読む  */
	Asm("rsr.prid %0" : "=a"(core1_prid));
	syslog_1(LOG_NOTICE, "SMP13 core1 start: prid=0x%08x", (int_t) core1_prid);
	/*  段14: **どのヒープを叩いているか**をログに刻む。これが無いと
	 *  「壊れなかった」ログを見ても何を試したのか後から分からない。
	 *  `syslog` の `%s` は本構成で出力されなかった（実測）ので直書き経路を使う。 */
	m5_log_now("SMP14 core1 heap=" CORE1_HEAPNAME);

#ifdef M5_H6_NC
	/*
	 *  ==================================================================
	 *  段14: コア0 と**時間的に重ねる**ためのバリア
	 *  ==================================================================
	 *  【なぜ要るか（実測に基づく設計変更）】最初の NC はこれが無く、
	 *    コア1 が 98 行目で 18,000 確保を終えた**後**に、コア0 が 1537 行目で
	 *    ようやく確保を始めていた（`logs/hw-nc-nobarrier.log`）。
	 *    ⇒ **重なりゼロ＝競合が起きようがない。** `corrupt=0` は
	 *      「壊れない」ではなく「**試していない**」だった。
	 *    段13 の `NC_INCONCLUSIVE` と同じ穴に、**設計を変えて入り直していた**。
	 *  【対処】コア0 が確保ループへ入る直前に `h6_go` を立て、コア1 はそれを待つ。
	 *    待ちは**有界**（`H6_WAIT_MAX` 回で諦めて先へ進み、諦めたことを記録する）。
	 *    無限待ちにすると「コア0 が来ない」ときに**無言でハング**して、
	 *    ハングなのか競合クラッシュなのか区別できなくなる。
	 */
	{
		uint_t	w;

		for (w = 0U; (h6_go == 0U) && (w < H6_WAIT_MAX); w++) {
			(void) dly_tsk(100000U);	/* 100ms */
		}
		if (h6_go == 0U) {
			core1_gave_up = 1U;
			m5_log_now("SMP14 core1: バリア待ちを諦めた"
					   "（コア0 が確保ループへ来なかった＝この run の NC は無効）");
		}
		else {
			m5_log_now("SMP14 core1: バリア通過（コア0 と同時に走る）");
		}
	}
#endif /* M5_H6_NC */

	for (r = 0U; r < CORE1_ROUNDS; r++) {
		for (i = 0U; i < CORE1_NBLK; i++) {
			lcg = (lcg * 1103515245U) + 12345U;
			sz[i] = CORE1_MINSZ
					+ (size_t)((lcg >> 16) % (CORE1_MAXSZ - CORE1_MINSZ));
			p[i] = CORE1_ALLOC(sz[i]);
			if (p[i] == NULL) {
				core1_null++;
			}
			else {
				core1_alloc++;
				/*  コア1 固有のパターンで埋める  */
				(void) memset(p[i], 0xC1, sz[i]);
			}
		}
		/*  書いた直後ではなく、全部確保してから読み返す（重なりを検出する）  */
		for (i = 0U; i < CORE1_NBLK; i++) {
			if (p[i] != NULL) {
				const uint8_t	*q = (const uint8_t *) p[i];
				size_t			k;

				for (k = 0U; k < sz[i]; k++) {
					if (q[k] != 0xC1U) {
						core1_corrupt++;
						break;
					}
				}
				CORE1_FREE(p[i]);
			}
		}
		core1_round = r + 1U;
		if (((r + 1U) % 500U) == 0U) {
			syslog_2(LOG_NOTICE, "SMP13 core1 hb round=%d alloc=%d",
					 (int_t)(r + 1U), (int_t) core1_alloc);
		}
	}

	core1_done = 1U;
	syslog_3(LOG_NOTICE, "SMP13 core1 done: alloc=%d null=%d corrupt=%d",
			 (int_t) core1_alloc, (int_t) core1_null, (int_t) core1_corrupt);
	syslog_2(LOG_NOTICE, "SMP13 CORE1_RESULT %s round=%d",
			 (core1_corrupt == 0U && core1_null == 0U) ? "PASS" : "FAIL",
			 (int_t) core1_round);

	(void) slp_tsk();
}
#endif /* TNUM_PRCID >= 2 */
