/*
 *  TOPPERS/FMP3 ESP32-S3/LX6 移植 — M5 クリティカルセクション ネスト検証
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  B-3（2026-07-21）の positive / negative control。
 *
 *  ■何を検証するか
 *    m5/compat/freertos/FreeRTOS.h の taskENTER/EXIT_CRITICAL が
 *    **ネストしても正しく割込みを復元する**こと。
 *    2026-07-27（レビュー m5-2）追加: 同ヘッダの
 *      `portENTER/EXIT_CRITICAL_SAFE` と `portENTER/EXIT_CRITICAL_ISR`
 *      についても同じことを検証する（項目 (m5-2/P)/(m5-2/N)）。この 4 本は
 *      taskENTER_CRITICAL 系とは**別の定義**で、B-3 修正後も
 *      `loc_cpu()`/`unl_cpu()` 直写像のまま残っていた＝(A)(C) が合格しても
 *      壊れたままでありえた。**マクロ名ごとに独立に検証する。**
 *
 *  ■なぜ「常に PASS するテスト」にならないか（最重要）
 *    本 TU は 2 つの実装を **同じ観測シーケンス**にかける：
 *      (A) 本番実装（taskENTER_CRITICAL マクロ経由＝製品が実際に通る経路）
 *      (B) 修正前の欠陥実装の複製（crit_legacy_enter/exit）
 *    合格条件は「(A) が全項目で正しい」**かつ**「(B) が実際に壊れて観測される」
 *    の両方である。よって
 *      - 本番実装を壊せば (A) が落ちる
 *      - 観測系（PS 読み出し）を骨抜きにして常に PASS させようとすれば
 *        (B) の「壊れているはず」が検出できなくなって落ちる
 *    ＝ negative control がテスト自身に恒久的に埋め込まれている。
 *
 *  ■観測点に関する決定的な注意（これを外すと必ず常時 PASS になる）
 *    fmp3/arch/xtensa_gcc/common/core_kernel_impl.h:284-302 の unlock_cpu() は
 *    `rsil %0, 0` で **PS.INTLEVEL を無条件に 0 へ落とす**。したがって
 *    「クリティカルセクションを抜けたあとにカーネルサービスコールを呼ぶ」
 *    タイプの生存確認（get_tim() が進むか，周期ハンドラが発火するか等）は，
 *    B-3 が直っていなくても **サービスコール自身が INTLEVEL を 0 に戻して
 *    しまうため必ず PASS する**。
 *    そこで本テストは，区間直後に **rsr.ps 1 命令だけ**（esp_shim_m5_read_ps）で
 *    PS を採取し，syslog を含む一切のサービスコールはその後に行う。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <stdint.h>

#include "FreeRTOS.h"		/* m5/compat/freertos */
#include "kernel_cfg.h"		/* M5_CRIT_VIOL_TASK / M5_CRIT_VIOL_DONE の ID（cfg 生成、A-1 PC） */

/*  ハーネス側（m5_qemu_main.c / m5_cores3_eval.c）が提供するログ橋。 */
extern void m5_log(const char *msg);
extern void m5_log_u32(const char *msg, unsigned int v);

#define PS_INTLEVEL(ps)		((unsigned int)((ps) & 0xFU))

/*  観測結果（区間中は一切ログを出さず，ここに溜めてから後で出す）。 */
struct crit_obs {
	uint32_t	before;		/* 区間に入る前 */
	uint32_t	in1;		/* 外側 enter 直後 */
	uint32_t	in2;		/* 内側 enter 直後 */
	uint32_t	mid;		/* 内側 exit 直後（まだ禁止のままであるべき） */
	uint32_t	after;		/* 外側 exit 直後（禁止が解除されているべき） */
};

/*
 *  (A) 本番実装：taskENTER_CRITICAL / taskEXIT_CRITICAL マクロ経由。
 *      マクロを経由することで「製品が実際に通る経路」を検証する
 *        （テスト専用の別コピーを検証してしまう事故を避ける）。
 */
static void
seq_production(struct crit_obs *o)
{
	portMUX_TYPE	mux = portMUX_INITIALIZER_UNLOCKED;

	o->before = esp_shim_m5_read_ps();
	taskENTER_CRITICAL(&mux);
	o->in1 = esp_shim_m5_read_ps();
	taskENTER_CRITICAL(&mux);		/* 同一 mux でネスト */
	o->in2 = esp_shim_m5_read_ps();
	taskEXIT_CRITICAL(&mux);
	o->mid = esp_shim_m5_read_ps();
	taskEXIT_CRITICAL(&mux);
	o->after = esp_shim_m5_read_ps();
}

/*
 *  (B) 修正前（B-3）の欠陥実装の複製。**退避状態を mux に置く**という
 *      当時のコードそのもの（FreeRTOS.h 87-104 行相当）。
 */
struct legacy_mux { uint32_t saved; };

static void
crit_legacy_enter(struct legacy_mux *mux)
{
	mux->saved = esp_shim_int_disable();
}
static void
crit_legacy_exit(struct legacy_mux *mux)
{
	esp_shim_int_restore(mux->saved);
}

static void
seq_legacy(struct crit_obs *o)
{
	struct legacy_mux	mux = { 0U };

	o->before = esp_shim_m5_read_ps();
	crit_legacy_enter(&mux);
	o->in1 = esp_shim_m5_read_ps();
	crit_legacy_enter(&mux);		/* 内側 enter が saved を禁止状態で上書き */
	o->in2 = esp_shim_m5_read_ps();
	crit_legacy_exit(&mux);
	o->mid = esp_shim_m5_read_ps();
	crit_legacy_exit(&mux);
	o->after = esp_shim_m5_read_ps();

	/*  後始末：欠陥実装は INTLEVEL=15 のまま抜けるので明示的に戻す
	 *    （ここで戻さないと以降のテストが割込み禁止下で走ってしまう）。 */
	esp_shim_int_restore(o->before);
}

/*
 *  異なる mux をまたぐネスト（M5Unified は複数の mux を持つ）。
 */
static void
seq_cross_mux(struct crit_obs *o)
{
	portMUX_TYPE	mux_a = portMUX_INITIALIZER_UNLOCKED;
	portMUX_TYPE	mux_b = portMUX_INITIALIZER_UNLOCKED;

	o->before = esp_shim_m5_read_ps();
	portENTER_CRITICAL(&mux_a);
	o->in1 = esp_shim_m5_read_ps();
	taskENTER_CRITICAL_ISR(&mux_b);		/* 別 mux・別名マクロでネスト */
	o->in2 = esp_shim_m5_read_ps();
	taskEXIT_CRITICAL_ISR(&mux_b);
	o->mid = esp_shim_m5_read_ps();
	portEXIT_CRITICAL(&mux_a);
	o->after = esp_shim_m5_read_ps();
}

/*
 *  m5-2（2026-07-27）：`portENTER/EXIT_CRITICAL_SAFE` と `..._ISR` の 4 マクロ。
 *
 *  これらは (A)/(C) が通す `taskENTER_CRITICAL` 系とは **別の定義**で、
 *  2026-07-27 まで `loc_cpu()`/`unl_cpu()` へ直写像されていた。上の (A)(C) が
 *  合格していても**この 4 本は壊れたまま**でありえた（実際そうだった）ので、
 *  独立の positive / negative control を置く。
 *  ESP-IDF 側の実呼び手: spi_bus_lock.c(acquire_core/acquire_end_core)、
 *    gdma.c(gdma_start/stop/append/reset)、spi_master.c(spi_post_sct_trans・ISR)。
 */
static void
seq_safe_isr(struct crit_obs *o)
{
	portMUX_TYPE	mux_a = portMUX_INITIALIZER_UNLOCKED;
	portMUX_TYPE	mux_b = portMUX_INITIALIZER_UNLOCKED;

	o->before = esp_shim_m5_read_ps();
	portENTER_CRITICAL_SAFE(&mux_a);
	o->in1 = esp_shim_m5_read_ps();
	portENTER_CRITICAL_ISR(&mux_b);		/* SAFE 区間の内側に ISR 版でネスト */
	o->in2 = esp_shim_m5_read_ps();
	portEXIT_CRITICAL_ISR(&mux_b);
	o->mid = esp_shim_m5_read_ps();
	portEXIT_CRITICAL_SAFE(&mux_a);
	o->after = esp_shim_m5_read_ps();
}

/*
 *  m5-2 の negative control：修正前（loc_cpu/unl_cpu 直写像）の複製。
 *
 *  `loc_cpu()`（fmp3_core/kernel/sys_manage.c:536-549）は「既にロック中なら
 *  何もしない」、`unl_cpu()`（同 :565-580）は「ロック中なら unlock_cpu()＝
 *  `rsil 0` で INTLEVEL を**無条件に 0**」。⇒ **内側 exit で外側ごと開く**。
 *  観測点 mid が 15 ではなく 0 になることでこれを実演する。
 *  （mid==15 が出たら「欠陥が再現しない」＝観測系が壊れているので FAIL にする。）
 */
static void
seq_legacy_loccpu(struct crit_obs *o)
{
	o->before = esp_shim_m5_read_ps();
	(void) loc_cpu();					/* 旧 portENTER_CRITICAL_SAFE 相当 */
	o->in1 = esp_shim_m5_read_ps();
	(void) loc_cpu();					/* 旧 portENTER_CRITICAL_ISR 相当（ネスト） */
	o->in2 = esp_shim_m5_read_ps();
	(void) unl_cpu();					/* 内側 exit。ここで外側ごと開いてしまう */
	o->mid = esp_shim_m5_read_ps();
	(void) unl_cpu();
	o->after = esp_shim_m5_read_ps();

	/*  後始末は不要（unl_cpu は INTLEVEL=0 で抜ける）が、念のため揃える。 */
	esp_shim_int_restore(o->before);
}

static void
dump_obs(const char *tag, const struct crit_obs *o)
{
	m5_log(tag);
	m5_log_u32("[CRIT]   INTLEVEL before=", PS_INTLEVEL(o->before));
	m5_log_u32("[CRIT]   INTLEVEL in1   =", PS_INTLEVEL(o->in1));
	m5_log_u32("[CRIT]   INTLEVEL in2   =", PS_INTLEVEL(o->in2));
	m5_log_u32("[CRIT]   INTLEVEL mid   =", PS_INTLEVEL(o->mid));
	m5_log_u32("[CRIT]   INTLEVEL after =", PS_INTLEVEL(o->after));
}

/*  正しいネスト意味論を満たすか（1=OK） */
static int
obs_is_correct(const struct crit_obs *o)
{
	return (PS_INTLEVEL(o->before) == 0U		/* 入る前は許可 */
			&& PS_INTLEVEL(o->in1) == 15U		/* 外側 enter で禁止 */
			&& PS_INTLEVEL(o->in2) == 15U		/* 内側 enter でも禁止 */
			&& PS_INTLEVEL(o->mid) == 15U		/* 内側 exit では開けない */
			&& PS_INTLEVEL(o->after) == 0U);	/* 外側 exit で開く */
}

/*
 *  返り値：0=全合格，非0=失敗ビットマスク。
 */
unsigned int
m5_crit_nest_test(void)
{
	struct crit_obs	prod;
	struct crit_obs	legacy;
	struct crit_obs	cross;
	struct crit_obs	safe_isr;		/* m5-2/P */
	struct crit_obs	legacy_lc;		/* m5-2/N */
	unsigned int	fail = 0U;
	uint32_t		nest_after;
	uint32_t		viol_core;
	uint32_t		viol_under;

	m5_log("[CRIT] ---- B-3 critical-section nesting test ----");

	/* ---- (A) positive control：本番実装（同一 mux ネスト） ---- */
	seq_production(&prod);
	nest_after = esp_shim_m5_crit_nest;
	dump_obs("[CRIT] (A) production, same mux, nested x2:", &prod);
	if (!obs_is_correct(&prod)) {
		m5_log("[CRIT] (A) FAIL: production nesting is broken");
		fail |= 0x01U;
	}
	if (nest_after != 0U) {
		m5_log_u32("[CRIT] (A) FAIL: nest counter not zero: ", nest_after);
		fail |= 0x02U;
	}

	/* ---- (B) negative control：欠陥実装が「実際に壊れて観測される」こと ----
	 *  ここが落ちるということは，観測系が壊れていて (A) の合格も信用できない
	 *  ということ（＝常時 PASS テスト化の検出）。 */
	seq_legacy(&legacy);
	dump_obs("[CRIT] (B) legacy(pre-fix) replica, same mux, nested x2:", &legacy);
	if (PS_INTLEVEL(legacy.after) != 15U) {
		m5_log("[CRIT] (B) FAIL: legacy defect NOT observed -- "
			   "the observation path is broken, (A) cannot be trusted");
		fail |= 0x04U;
	}
	else {
		m5_log("[CRIT] (B) OK: legacy defect reproduced "
			   "(INTLEVEL stuck at 15 after outer exit)");
	}

	/* ---- (C) 別 mux をまたぐネスト＋全別名マクロ ---- */
	seq_cross_mux(&cross);
	dump_obs("[CRIT] (C) production, cross mux, alias macros:", &cross);
	if (!obs_is_correct(&cross)) {
		m5_log("[CRIT] (C) FAIL: cross-mux nesting is broken");
		fail |= 0x08U;
	}

	/* ---- (m5-2/P) SAFE / ISR マクロのネスト（positive control）----
	 *  ラベルは (F)/(G) を使わない: m5_crit_core_viol_test() が (F) を使っており
	 *    ログ上で紛れるため（実測）。 */
	seq_safe_isr(&safe_isr);
	dump_obs("[CRIT] (m5-2/P) production, portENTER_CRITICAL_SAFE + _ISR nested:",
			 &safe_isr);
	if (!obs_is_correct(&safe_isr)) {
		m5_log("[CRIT] (m5-2/P) FAIL: SAFE/ISR macro nesting is broken");
		fail |= 0x80U;
	}
	if (esp_shim_m5_crit_nest != 0U) {
		m5_log_u32("[CRIT] (m5-2/P) FAIL: nest counter not zero: ",
				   esp_shim_m5_crit_nest);
		fail |= 0x100U;
	}

	/* ---- (m5-2/N) 修正前（loc_cpu/unl_cpu 直写像）が実際に壊れること ----
	 *  ここが落ちる＝欠陥が再現しない＝(m5-2/P) の合格も信用できない。 */
	seq_legacy_loccpu(&legacy_lc);
	dump_obs("[CRIT] (m5-2/N) legacy(pre-m5-2) loc_cpu/unl_cpu replica:", &legacy_lc);
	if (PS_INTLEVEL(legacy_lc.mid) != 0U) {
		m5_log("[CRIT] (m5-2/N) FAIL: pre-m5-2 defect NOT observed -- "
			   "the observation path is broken, (m5-2/P) cannot be trusted");
		fail |= 0x200U;
	}
	else {
		m5_log("[CRIT] (m5-2/N) OK: pre-m5-2 defect reproduced "
			   "(inner exit released the outer section: INTLEVEL 15 -> 0)");
	}

	/* ---- (D) コア0単一文脈規約の違反検出／ネスト下溢れ検出 ---- */
	viol_core  = esp_shim_m5_crit_viol_core;
	viol_under = esp_shim_m5_crit_viol_under;
	m5_log_u32("[CRIT] (D) viol_core (non-core0 entry) =", viol_core);
	m5_log_u32("[CRIT] (D) viol_under (exit underflow) =", viol_under);
	if (viol_core != 0U) {
		m5_log("[CRIT] (D) FAIL: critical section entered from a core other "
			   "than core0 -- the single-context regime is broken");
		fail |= 0x10U;
	}
	if (viol_under != 0U) {
		m5_log("[CRIT] (D) FAIL: exit underflow detected");
		fail |= 0x20U;
	}

	/* ---- (E) 下溢れ検出そのものの positive control ----
	 *  「検出器が本当に検出するか」を実演する（検出器の空振り防止）。 */
	esp_shim_m5_exit_critical();		/* enter していないのに exit */
	if (esp_shim_m5_crit_viol_under != viol_under + 1U) {
		m5_log("[CRIT] (E) FAIL: underflow detector did not fire");
		fail |= 0x40U;
	}
	else {
		m5_log("[CRIT] (E) OK: underflow detector fires on unbalanced exit");
	}
	esp_shim_m5_crit_viol_under = viol_under;	/* 意図的な発火を巻き戻す */

	if (fail == 0U) {
		m5_log("[CRIT] ALL PASS (nesting correct, defect reproducible, "
			   "detectors live)");
	}
	else {
		m5_log_u32("[CRIT] FAILED, mask=", fail);
	}
	return fail;
}

/*
 *  ------------------------------------------------------------------
 *  A-1（2026-07-21 ブランチレビュー是正）：コア0単一文脈規約 違反検出器の
 *  positive control。
 *
 *  ■なぜ crit_nest_test() 単体（PRC1 のみ）では検証できないか
 *    「コア0以外から呼ばれたら増える」検出器を検証するには，実際に
 *    コア0以外（PRC2）からクリティカルセクションへ進入する必要がある。
 *    QEMU SMP（TNUM_PRCID=2）で PRC2 タスクを1本使い，
 *    1回だけ規約違反を起こして検出器が実際に発火することを実測する。
 *
 *  ■「検出器が動く」だけでなく「A-1 の修正が必要だった」ことも示す
 *    （同じ型の指摘を自分の修正に適用する）
 *    esp_shim_m5_crit_viol_core が増えるのを見るだけでは，その増分が
 *    修正の効果なのか偶然なのか区別できない。そこで (B) と同じ要領で
 *    **修正前の検出ロジック（get_pid() 経由）をこの TU に複製**し，
 *    同じ違反発生に対して「新ロジックは検出する」かつ「旧ロジックの
 *    複製は検出できない（E_CTX で prcid が変わらない）」の両方を実測する。
 *    旧ロジックが複製のまま検出してしまったら，このテスト自体の識別力が
 *    無い（＝常時 PASS 化）ということなので FAIL にする。
 *
 *  ■BL-H-4（2026-08-08）：TNUM_PRCID>=2 限定にした
 *    esp_shim_m5_ext.c の BL-H-2（M5CRIT の2コア安全化）で，このブロックが
 *    参照する `esp_shim_m5_crit_viol_core` は**1コア専用分岐にのみ**存在する
 *    実体になった（2コア分岐は esp_shim_xcore_crit.h ベースの per-core 実装
 *    へ切り替わり，コア0単一文脈規約という検証対象自体を持たない）。よって
 *    以下は TNUM_PRCID>=2 の構成でのみ意味を持つ・コンパイルできる。
 *    本ハーネス（qemu/CMakeLists.txt）は既定 TNUM_PRCID=1 に変更したため，
 *    通常はこのブロックごと消える。将来 TNUM_PRCID=2 で再度使う場合は，
 *    「単一コア専用実装への意図的な2コアアクセスを検出できるか」という
 *    元の検証意図がBL-H-2で成立しなくなっている点に注意——
 *    復活させるなら検証内容そのものの見直しが要る（詳細
 *    `非公開作業記録/20260808-m5crit-lx6-xcore-safe/README.md` §3-2）。
 * ------------------------------------------------------------------
 */
#if TNUM_PRCID >= 2

/*  旧ロジック（A-1 修正前）の複製カウンタ。本番の
 *  esp_shim_m5_crit_viol_core とは別実体（比較用）。 */
static volatile uint32_t	m5_crit_viol_core_legacy;

/*
 *  A-1 修正前の検出ロジックそのままの複製：get_pid() はカーネル
 *  サービスコールであり，rsil 15 直後は CHECK_UNL() が sense_lock() 経由で
 *  E_CTX を返す（＝ prcid が書き換わらず初期値 1 のまま）。
 */
static void
crit_check_core_legacy(void)
{
	uint32_t	state;
	ID			prcid = 1;

	state = esp_shim_int_disable();	/*  rsil 15 相当（A-1 修正前と同じ順序） */
	(void) get_pid(&prcid);
	if (prcid != 1) {
		m5_crit_viol_core_legacy++;
	}
	esp_shim_int_restore(state);
}

/*
 *  PRC2 タスク（m5_qemu.cfg：CLS_PRC2, TA_NULL＝PRC1 から明示的に act_tsk）。
 *  TA_ACT にしない理由：crit_nest_test() の (D) は「viol_core==0」を
 *    PRC1 のみの実行を前提に検査する。自動起動だと PRC2 タスクとの実行
 *    順序が保証されず，(D) がまだ走っていないうちに違反が先に起きて
 *    誤って FAIL する競合が生じ得る。PRC1 側が (D) を確認し終えてから
 *    明示的に act_tsk() で起こす。
 */
void
m5_crit_viol_prc2_task(EXINF exinf)
{
	(void) exinf;

	crit_check_core_legacy();		/*  旧ロジック複製：この時点で non-core0 実行中 */
	esp_shim_m5_enter_critical();	/*  本番実装（A-1 修正後）：規約違反を1回起こす */
	esp_shim_m5_exit_critical();

	sig_sem(M5_CRIT_VIOL_DONE);
	ext_tsk();
}

/*
 *  PRC1 側から呼ぶ本体。0=PASS，非0=失敗ビットマスク。
 *  crit_nest_test() の直後（(D) の viol_core==0 確認の後）に呼ぶこと。
 */
unsigned int
m5_crit_core_viol_test(void)
{
	uint32_t	before;
	uint32_t	after;
	uint32_t	legacy;
	ER			ercd;

	before = esp_shim_m5_crit_viol_core;
	m5_log_u32("[CRIT] (F) PRC2 core-viol PC: baseline viol_core=", before);

	ercd = act_tsk(M5_CRIT_VIOL_TASK);
	if (ercd != E_OK) {
		m5_log_u32("[CRIT] (F) FAIL: act_tsk(M5_CRIT_VIOL_TASK) ercd=",
				   (unsigned int) (-ercd));
		return 0x80U;
	}

	/*  タイムアウト＝検出器そのものではなく PRC2 起動／同期基盤の疑い
	 *    （本ハーネスは従来 PRC1 専用で，PRC2 タスクはこの PC が最初）。
	 *    無限待ちにせず 3 秒で切る。 */
	ercd = twai_sem(M5_CRIT_VIOL_DONE, 3000000U);
	if (ercd != E_OK) {
		m5_log_u32("[CRIT] (F) FAIL: PRC2 sync timed out (core1 boot/sem infra?), ercd=",
				   (unsigned int) (-ercd));
		return 0x100U;
	}

	after  = esp_shim_m5_crit_viol_core;
	legacy = m5_crit_viol_core_legacy;
	m5_log_u32("[CRIT] (F) after PRC2 violation viol_core=", after);
	m5_log_u32("[CRIT] (F) legacy(get_pid-based) detector replica count=", legacy);

	if (after != before + 1U) {
		m5_log("[CRIT] (F) FAIL: A-1 fixed detector (rsr.prid) did not fire from PRC2");
		return 0x200U;
	}
	if (legacy != 0U) {
		m5_log("[CRIT] (F) FAIL: legacy replica unexpectedly fired -- "
			   "this PC no longer discriminates old vs new logic");
		return 0x400U;
	}
	m5_log("[CRIT] (F) OK: fixed detector (rsr.prid) fires from PRC2 while the "
		   "legacy (get_pid, E_CTX) replica silently misses it -- A-1 fix verified");
	return 0U;
}
#endif /* TNUM_PRCID >= 2 */
