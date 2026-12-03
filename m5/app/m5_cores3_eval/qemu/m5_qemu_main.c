/*
 *  M5 表示スモーク QEMU ハーネス（C 側ドライバ）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  実機不要（QEMU esp32s3, SRAM plain ELF）で以下を実行検証する：
 *    (1) C++ グローバルコンストラクタが esp_run_init_array() 経由で走ること
 *        （呼出し前 probe=0 → 後 0xC0DECAFE を1実行で観測＝fail-closed）
 *    (2) M5 表示シーケンス（DisplayModel）が operator new/delete＋仮想関数を
 *        使って走り、クラッシュしないこと（実 M5GFX 初期化シーケンスの形をなぞる）
 *
 *  リンクする C++ 実体（m5_display_smoke_app.cpp・cxx_runtime.cpp）と
 *    ヒープ（m5_heap.c（旧 m5_display_smoke_heap.c））は seam XIP と同一。相違は本ドライバ
 *    （test_svc 版コンソール）と SRAM リンカのみ。
 */

#include <kernel.h>
#include <stdio.h>		/* S0: printf 配線の positive control */
#include <t_syslog.h>
#include "syssvc/test_svc.h"
#include "kernel_cfg.h"
#include "test_common.h"

/*  cxx_runtime.cpp（m5/compat）が提供。 */
extern void esp_run_init_array(void);

/*  m5_display_smoke_app.cpp（C++ 側）が提供する C リンケージ API。 */
extern unsigned int	m5_cxx_ctor_probe(void);
extern void			m5_display_smoke_run(void);
extern void			m5_gfx_run(void);	/* 実 M5GFX 経路（m5_cores3_eval_gfx.cpp） */

/*  m5_diag_core.c（1-17。2026-08-01に旧m5_diag.cから分離）が提供。
 *  m5_cores3_eval.h は MAIN_PRIORITY 等が本ハーネスの cfg と重複するので
 *  include せず、宣言だけを置く。 */
extern void			m5_surv_boot_report(void);

/*  B-3（m5/compat/test/crit_nest_test.c）：クリティカルセクションの
 *  ネスト検証。0=全合格、非0=失敗ビットマスク。 */
extern unsigned int	m5_crit_nest_test(void);
/*  A-1（m5/compat/test/crit_nest_test.c）：コア0単一文脈規約
 *  違反検出器の positive control（PRC2 から1回違反させ検出を実測）。
 *  BL-H-4（2026-08-08）：TNUM_PRCID>=2 限定（crit_nest_test.c 側の
 *  同名ガード参照）。本ハーネスは既定 TNUM_PRCID=1 になったため通常は
 *  この宣言・呼び出しごと消える。 */
#if TNUM_PRCID >= 2
extern unsigned int	m5_crit_core_viol_test(void);
#endif /* TNUM_PRCID >= 2 */

/*  S2（m5/shim/m5_stub_trace.c）：スタブ踏破記録の一括ダンプと種類数。 */
extern void			m5_stub_trace_dump(const char *tag);
extern unsigned int	m5_stub_trace_nsites(void);

#ifdef TOPPERS_M5_UNIFIED
/*  S3：M5Unified 経路（m5/app/m5_cores3_eval/m5_unified_smoke.cpp）。 */
extern void			m5_unified_run(void);
/*  S3：begin() 段階トレース（m5/shim/m5_begin_trace.c）。 */
extern unsigned int	m5_begin_trace_nenters(void);
extern unsigned int	m5_begin_trace_nleaves(void);
#endif

/*  m5_diag_core.c（即時ログ経路・target_fput_log 直）。 */
extern void	m5_log_now(const char *msg);
extern void	m5_log_now_u32(const char *msg, unsigned int v);

/*  C++ 側（m5_display_smoke_app.cpp）が呼ぶログ橋（seam 版と同一シグネチャ）。
 *  S6（2026-07-21）観測系修復 #2/#3/#6：seam 版（m5_cores3_eval.c）と**同一の
 *    意味**に揃える。理由と実測根拠は seam 版の同関数のコメントを参照。
 *      - syslog（logtask 経由）を使わず m5_log_now（target_fput_log 直）へ委譲
 *      - `M5_DIAG_STAGE1` 未定義なら何も出さない（段階1 診断は既定 OFF）
 *    2 つの実装が食い違うと「QEMU で確かめた」が実機で成り立たなくなるので、
 *    片方だけ直さないこと。 */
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

#if defined(M5_QEMU_NC) && (M5_QEMU_NC == 2)
/*  NC=2 用：決して 1 にならないが、コンパイラにはそれが証明できない番兵。 */
static volatile int	nc2_never_set;
#endif

void
main_task(EXINF exinf)
{
	unsigned int	before;
	unsigned int	after;

	(void) exinf;
	test_start(__FILE__);

	/*
	 *  S0 positive control：printf がコンソールへ届くか。
	 *  M5Unified の Log_Class は vsnprintf → ::printf で出力する
	 *  （M5Unified/src/utility/Log_Class.cpp:84,88）ので、この経路が死んでいると
	 *  M5_LOGI/M5_LOGD が一行も出ない。この1行が出ること自体が配線の実演であり、
	 *  **配線検証としての実効性はそのまま**。
	 *
	 *  A-5 是正（2026-07-21 ブランチレビュー）：以前ここには「NC＝_write を黙殺へ
	 *    戻すと消える」と書いてあったが、**現在は成立しない**。printf は newlib
	 *    stdio を経由せず自前実装（m5/shim/m5_libcxx_glue.c の printf。
	 *    vsnprintf で整形し m5_putc_now_ext へ直接出す）に置換済みで、_write を
	 *    通らないからである（S0-(3)：本構成の ::printf は _impure_ptr 未初期化で
	 *    LoadProhibited クラッシュした）。seam 側（m5_cores3_eval.c）の同じ
	 *    コメントも同時に是正した。2 つの実装の意味を食い違わせないこと。
	 */
	printf("[STDIO-PC] printf -> console wiring OK (fd=%d, %s)\n", 1, "vsnprintf path");

	/* ---- 1-17：生存記録（.diag_noinit）の起動時読み出し＋自己検証 ----
	 *  QEMU（SRAM plain ELF）では `.diag_noinit` 出力セクションが無いので
	 *  記録域は通常 .bss へフォールバックする＝cross-reset 永続性は無い。
	 *  それでも「無効判定→初期化」経路と「書いた直後に読み戻す／壊すと落ちる」
	 *  経路（[SURV-PC] の PC1/NC1/NC2）は seam 実機ビルドと**同一コード**で
	 *  走るので、ここが新機能の positive / negative control になる。 */
	m5_surv_boot_report();

	/* ---- (1) positive control：グローバル ctor 実行 ---- */
	before = m5_cxx_ctor_probe();
	syslog(LOG_NOTICE, "[PC] ctor probe before init_array: 0x%08x (expect 0)", before);
	check_assert(before == 0U);

	esp_run_init_array();		/* .init_array（前方）＋ .ctors（GCC 逆順）走査 */

	after = m5_cxx_ctor_probe();
	syslog(LOG_NOTICE, "[PC] ctor probe after  init_array: 0x%08x (expect 0xC0DECAFE)",
		   after);
	check_assert(after == 0xC0DECAFEU);

	/* ---- B-3：クリティカルセクションのネスト検証（段階2 M5Unified の前提） ----
	 *  (A) 本番マクロ経路が正しくネストすること＝positive control
	 *  (B) 修正前の欠陥実装の複製が実際に壊れて観測されること＝negative control
	 *      （観測系が骨抜きなら (B) が落ちる＝常時 PASS テスト化の検出）  */
	check_assert(m5_crit_nest_test() == 0U);

#if TNUM_PRCID >= 2
	/* ---- A-1：コア0単一文脈規約 違反検出器の positive control ----
	 *  crit_nest_test() は PRC1 のみで完結するため viol_core==0 の確認しか
	 *  できない。ここで PRC2 タスクから1回だけ規約違反を起こし，検出器が
	 *  実際に発火すること（＋修正前ロジックの複製は発火しないこと）を
	 *  QEMU SMP で実測する。 */
	check_assert(m5_crit_core_viol_test() == 0U);
#endif /* TNUM_PRCID >= 2 */

	/* ---- (2) 表示シーケンス（operator new/delete + 仮想関数・スタンドイン）---- */
	m5_display_smoke_run();

	/* ---- (3) 実 M5GFX 経路（1-5）：SPI positive control ＋ CoreS3 autodetect/begin() ----
	 *  実 M5GFX（M5GFX.cpp＋lgfx 一式）を §4/§6 スタブでリンクして QEMU で走らせる。
	 *  QEMU に CoreS3 HW（AXP2101/AW9523B）は無いため I2C はタイムアウトし，autodetect は
	 *  非検出に落ちる。合格基準＝クラッシュせず begin() に到達し復帰すること。 */
	m5_gfx_run();

	/* ---- S2：スタブ踏破トレースの positive / negative control ----
	 *  段階2 のスタブは全て「呼ばれたら初回に 1 行出す」形にした
	 *  （m5/shim/m5_stub_trace.h）。その機構が**本当に動くこと**を
	 *  QEMU で実演する。
	 *    PC: rtc_clk_cpu_freq_get_config は M5GFX が SPI 分周計算で必ず呼ぶ
	 *        → `[STUB] first call: rtc_clk_cpu_freq_get_config` が出るはず。
	 *        nsites >= 1 を check_assert する（0 なら機構が死んでいる）。
	 *    NC: ledc_* は CoreS3 のバックライトが AW9523B(I2C) 経由のため呼ばれない
	 *        → `[STUB] first call: ledc_timer_config` は**出ないはず**。
	 *        「全部出る」実装だったらこの行が出てしまい、識別力が無いと分かる。
	 *        （run.sh 側では ELF に文字列が在ることを別途確かめる＝
	 *          「最適化で消えたから出ないだけ」を排除する。）  */
	m5_stub_trace_dump("[STUB-PC] QEMU run で実際に踏まれたスタブ");
	check_assert(m5_stub_trace_nsites() > 0U);

#ifdef TOPPERS_M5_UNIFIED
	/* ---- S3：M5Unified 経路（M5.begin() を QEMU で実際に走らせる）----
	 *  合格基準は「ボードが検出されること」ではない（QEMU に CoreS3 の
	 *  実 HW＝AXP2101/AW9523B/BMI270/PCF8563/FT6336 は無い）。
	 *  成果物は PASS/FAIL ではなく **到達点の地図**である。
	 *  begin() 内部の各段階は m5/shim/m5_begin_trace.c の --wrap ラッパが
	 *  `[BEGIN] -> ...` / `[BEGIN] <- ...` を即時出力する（logtask 非経由）。
	 *  沈黙対策：begin() の途中でハングすると下の終端マーカへ到達しない
	 *    ＝run.sh が FAIL にする（沈黙は PASS にならない）。 */
	m5_unified_run();

	syslog(LOG_NOTICE, "[BEGIN-PC] trace enters=%d leaves=%d",
		   (int) m5_begin_trace_nenters(), (int) m5_begin_trace_nleaves());
	/*  トレース機構が生きていることの assert（NC=4 でここが落ちる）。 */
	check_assert(m5_begin_trace_nenters() > 0U);
	/*  入口を踏んだのに出口が 1 つも無い＝どこかで戻ってきていない。 */
	check_assert(m5_begin_trace_nleaves() > 0U);
#endif /* TOPPERS_M5_UNIFIED */

	syslog(LOG_NOTICE, "M5 display smoke (QEMU): all checks passed");

	/*  ---- negative control 注入点（M5_QEMU_NC、既定 0＝無効）----
	 *  「このハーネスは常に PASS するのではない」ことを実演するための、
	 *  ビルド時にだけ有効化できる意図的な破壊。run.sh の NC モードが
	 *  -DM5_QEMU_NC=<n> を渡して別ビルドディレクトリで走らせる。
	 *    1 = 終端マーカを出さずに正常終了（沈黙 → FAIL になるべき）
	 *    2 = マーカ直前で無限ループ（ハング → 採取タイムアウト → FAIL になるべき）
	 *    3 = 偽の check_assert 失敗（TTSP_RESULT: FAIL → FAIL になるべき） */
#if defined(M5_QEMU_NC) && (M5_QEMU_NC == 1)
	syslog(LOG_NOTICE, "[NC1] 終端マーカを意図的に省略する");
	check_finish(0);
	return;
#elif defined(M5_QEMU_NC) && (M5_QEMU_NC == 2)
	syslog(LOG_NOTICE, "[NC2] 意図的に無限ループへ入る");
	/*  volatile 経由の条件にする。`for (;;)` だと後続コードが到達不能と
	 *  判定されて終端マーカの文字列ごと最適化で消え、ELF リンク検査の方で
	 *  落ちてしまう（＝ハング検出の実演にならない）。実測で踏んだ。 */
	while (nc2_never_set == 0) {
		(void) dly_tsk(1000000U);
	}
#elif defined(M5_QEMU_NC) && (M5_QEMU_NC == 3)
	syslog(LOG_NOTICE, "[NC3] 意図的に check_assert を失敗させる");
	check_assert(0 != 0);
#endif

	/*  ---- 明示的な終端マーカ（run.sh の唯一の合格条件）----
	 *  沈黙（ハング／採取タイムアウト／リンク不全）を PASS と誤判定しないため、
	 *  「main_task が最後まで到達した」ことだけを意味する一義的な行を出す。
	 *  失敗側は check_assert/check_ercd が `TTSP_RESULT: FAIL` を出して
	 *  ここへ到達しない（＝マーカ欠落）ので、run.sh は
	 *    PASS  = M5_QEMU_RESULT: PASS あり
	 *    FAIL  = TTSP_RESULT: FAIL あり、またはマーカ欠落（沈黙＝FAIL）
	 *  で判定できる。
	 *  注意：直後の check_finish(0) が出すのは `TTSP_RESULT: DONE` であって
	 *    PASS ではない（fmp3_core/syssvc/test_svc.c:192、count==0 の枝）。
	 *    以前ここのコメントは「PASS を出力」と誤記していた。 */
	syslog(LOG_NOTICE, "M5_QEMU_RESULT: PASS");
	check_finish(0);			/* TTSP_RESULT: DONE を出力し終了（count==0 のため） */
}
