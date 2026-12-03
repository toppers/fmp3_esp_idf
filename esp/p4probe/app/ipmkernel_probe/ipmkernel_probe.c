/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — CLIC 欠陥 D1/D2/D3 の実機 probe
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
 *  何を測るか（判定基準は `非公開作業記録/20260816-p4-clic-fixes/AC.md` AC-2c/AC-4/AC-5）
 *  ============================================================================
 *  M5  **カーネル経路**での配送マトリクス（D1 の実証）
 *      … 閾値を `chg_ipm()` で与える（＝`INT_IPM` を通す）。線のレベルは生の CTL。
 *        既存の `ipmthresh_probe` の M3 は**閾値も生の数値で直接書く**ので、
 *        `INT_IPM` を直しても 1 行も変わらない（ハードの比較規則を測る表だから）。
 *        「境界が反転する」ことを見るには、閾値を**カーネルに書かせる**必要がある。
 *  M6  **周期ハンドラ（＝tick ハンドラ = mti = 内部線 7 の文脈）**での実測（D2）
 *      … その場の閾値バイトと mintstatus.mil を読み、さらに
 *        レベル 1 の外部線 INTNO1 を保留させて**横取りされるか**を数える。
 *  M7  CPU 例外ハンドラが受け取る割込み優先度マスク（D3）
 *      … `chg_ipm(-1)` の下で不正命令を踏み、T_EXCINF.intpri（＝exc_get_intpri の
 *        戻り値）を出す。外部表現なら -1 のはず。
 *
 *  出力は同期（`target_fput_log()` 直呼び）。`syslog()` は logtask 経由の非同期
 *  なので実機診断では信用しない（本プロジェクトの既知の教訓）。
 *  **割込み文脈では出力しない**——tick ハンドラの中でポーリング出力すると
 *  tick を落とす。M6 は値をグローバルへ置き、タスクへ戻ってから出す。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>

#include <stdint.h>

#include "target_test.h"		/* INTNO1(=17), INTNO1_INTPRI, intno1_clear(),
								   CPUEXC1_PRC1, RAISE_CPU_EXCEPTION,
								   PREPARE_RETURN_CPUEXC, T_EXCINF */
#include "ipmkernel_probe.h"
#include "kernel_cfg.h"			/* IPMK_CYC 等のオブジェクト ID（cfg 生成） */

/*
 *  ----------------------------------------------------------------------------
 *  同期出力（型は ipmthresh_probe.c と同じ）
 *  ----------------------------------------------------------------------------
 */
extern void target_fput_log(char c);

static void
pbeg(void)
{
	(void) loc_cpu();
}

static void
ps(const char *s)
{
	while (*s != '\0') {
		target_fput_log(*s++);
	}
}

static void
pu(uint32_t v)
{
	char	buf[12];
	int		i = 0;

	if (v == 0U) {
		target_fput_log('0');
		return;
	}
	while ((v != 0U) && (i < 11)) {
		buf[i++] = (char)('0' + (v % 10U));
		v /= 10U;
	}
	while (i > 0) {
		target_fput_log(buf[--i]);
	}
}

/*  符号つき 10 進（外部表現の割込み優先度はマイナスの値をとる）  */
static void
pi(int32_t v)
{
	if (v < 0) {
		target_fput_log('-');
		pu((uint32_t)(-v));
	}
	else {
		pu((uint32_t) v);
	}
}

static void
px2(uint32_t v)
{
	static const char	hex[] = "0123456789abcdef";

	ps("0x");
	target_fput_log(hex[(v >> 4) & 0xFU]);
	target_fput_log(hex[v & 0xFU]);
}

static void
px8(uint32_t v)
{
	static const char	hex[] = "0123456789abcdef";
	int					i;

	ps("0x");
	for (i = 28; i >= 0; i -= 4) {
		target_fput_log(hex[(v >> i) & 0xFU]);
	}
}

static void
pnl(void)
{
	target_fput_log('\n');
	(void) unl_cpu();
}

/*
 *  ----------------------------------------------------------------------------
 *  CLIC レジスタの直接操作（出典: fmp3/arch/riscv_gcc/esp32p4/esp32p4.h:90-107）
 *  ----------------------------------------------------------------------------
 */
static uint32_t
ctl_read(void)
{
	return(sil_rew_mem(CLIC_INT_CTRL(INTNO1)));
}

static void
ctl_write(uint32_t v)
{
	sil_swrw_mem(CLIC_INT_CTRL(INTNO1), v);
}

static void
ctl_set_byte(uint32_t b)
{
	uint32_t	v = ctl_read();

	v &= ~(0xFFUL << CLIC_INT_CTL_SHIFT);
	v |= (b & 0xFFU) << CLIC_INT_CTL_SHIFT;
	ctl_write(v);
}

static uint32_t
ctl_get_byte(void)
{
	return((ctl_read() >> CLIC_INT_CTL_SHIFT) & 0xFFU);
}

static uint32_t
thr_read(void)
{
	return((sil_rew_mem(CLIC_INT_THRESH) >> CLIC_INT_THRESH_SHIFT) & 0xFFU);
}

static void
ip_set(void)
{
	ctl_write(ctl_read() | CLIC_INT_IP_BIT);
}

static void
ip_clear(void)
{
	ctl_write(ctl_read() & ~CLIC_INT_IP_BIT);
}

static uint32_t
ip_get(void)
{
	return((ctl_read() & CLIC_INT_IP_BIT) != 0U ? 1U : 0U);
}

/*
 *  ESP32-P4 の `mintstatus`（**非標準の CSR 0x346**。spec は 0xFB1）．
 *  現在の in-service level `mil` は bits[31:24]．
 *  出典: fmp3/arch/riscv_gcc/esp32p4/idf_riscv_intr_impl.md:38
 *
 *  **読めない可能性を潰しておく**: 実装されていなければ不正命令例外になるので、
 *  タスク文脈で先に 1 回読み、DEF_EXC の発火数が増えないことを確かめてから
 *  割込み文脈で使う（M6-pre）。
 */
static uint32_t
mintstatus_read(void)
{
	uint32_t	v;

	Asm("csrr %0, 0x346" : "=r"(v));
	return(v);
}

/*  配送されるなら ISR は即座に入る。タスク文脈用（長め）  */
static void
spin_task(void)
{
	volatile uint32_t	i;

	for (i = 0; i < 20000U; i++) {
		/*  空  */
	}
}

/*
 *  割込み文脈（周期ハンドラ＝tick ハンドラの中）用の待ち。
 *  tick を落とさないよう短くする。360MHz で概ね数十マイクロ秒。
 */
static void
spin_isr(void)
{
	volatile uint32_t	i;

	for (i = 0; i < 3000U; i++) {
		/*  空  */
	}
}

/*
 *  ----------------------------------------------------------------------------
 *  ハンドラ
 *  ----------------------------------------------------------------------------
 */
static volatile uint32_t	isr_count = 0;

void
ipmk_isr(EXINF exinf)
{
	(void) exinf;
	intno1_clear();
	isr_count++;
}

/*  M7: CPU 例外（不正命令）。値を記録して、命令をスキップして戻る。  */
static volatile uint32_t	exc_count = 0;
static volatile int32_t		exc_intpri = 12345;

void
ipmk_exc(void *p_excinf)
{
	exc_count++;
	exc_intpri = ((T_EXCINF *) p_excinf)->intpri;	/* = exc_get_intpri() の中身 */
	PREPARE_RETURN_CPUEXC;
}

/*
 *  M6: 周期ハンドラ。**tick(mti) ハンドラの文脈で走る**
 *  （target_hrt_handler -> signal_time -> 時間イベントハンドラ）。
 *  1 回だけ測って自分を無効化する。
 */
static volatile uint32_t	m6_armed = 0;
static volatile uint32_t	m6_done  = 0;
static volatile uint32_t	m6_thr   = 0xFFFFU;
static volatile uint32_t	m6_mil   = 0xFFFFFFFFU;
static volatile uint32_t	m6_cnt_in = 0xFFFFU;
static volatile uint32_t	m6_ip_in  = 0xFFFFU;

void
ipmk_cyc(EXINF exinf)
{
	(void) exinf;

	if ((m6_armed == 0U) || (m6_done != 0U)) {
		return;
	}

	/*  (1) この文脈で実際に効いている閾値バイト（D2 の直接観測）  */
	m6_thr = thr_read();

	/*  (2) ハードの in-service level（これが保護しているのかの切り分け）  */
	m6_mil = (mintstatus_read() >> 24) & 0xFFU;

	/*  (3) レベル 1 の外部線を保留させて、横取りされるかを見る  */
	ip_clear();
	isr_count = 0;
	ip_set();
	spin_isr();
	m6_cnt_in = isr_count;
	m6_ip_in  = ip_get();

	m6_done = 1U;
}

/*
 *  ----------------------------------------------------------------------------
 *  M5 の 1 ケース（カーネル経路で閾値を与える）
 *  ----------------------------------------------------------------------------
 *  手順:
 *    1. 線のレベルを L に設定（CTL バイト = L<<5。ハードが下位 5 ビットを 1 にする）
 *    2. IP をクリアして発火数を 0 に戻す
 *    3. **chg_ipm(ipm) で閾値を与える**（＝INT_IPM を通す。ここが M3 との違い）
 *    4. IP を立てる
 *    5. 待つ → 発火数 c1・IP の残り ip1                 … マスクできたか
 *    6. chg_ipm(TIPM_ENAALL) で全解除
 *    7. 待つ → 発火数 c2                                 … 保留が解けて上がるか
 */
static void
run_kcase(const char *name, uint32_t lvl, PRI ipm)
{
	uint32_t	rb_ctl, rb_thr, c1, ip1, c2, ip2;
	ER			ercd;

	ctl_set_byte(lvl << 5);
	ip_clear();
	isr_count = 0;
	rb_ctl = ctl_get_byte();

	ercd = chg_ipm(ipm);
	rb_thr = thr_read();

	ip_set();
	spin_task();
	c1 = isr_count;
	ip1 = ip_get();

	(void) chg_ipm(TIPM_ENAALL);
	spin_task();
	c2 = isr_count;
	ip2 = ip_get();

	ip_clear();

	pbeg();
	ps("IPMK M5 "); ps(name);
	ps(" lvl="); pu(lvl);
	ps(" chg_ipm="); pi((int32_t) ipm);
	ps(" ercd="); pi((int32_t) ercd);
	ps(" thr_rb="); px2(rb_thr);
	ps(" ctl_rb="); px2(rb_ctl);
	ps(" masked_win:cnt="); pu(c1); ps(",ip="); pu(ip1);
	ps(" after_unmask:cnt="); pu(c2); ps(",ip="); pu(ip2);
	ps(" verdict=");
	if (c1 == 0U) {
		ps("MASKED");
	}
	else {
		ps("DELIVERED");
	}
	pnl();
}

/*
 *  ----------------------------------------------------------------------------
 *  probe 本体
 *  ----------------------------------------------------------------------------
 */
void
ipmk_probe_task(EXINF exinf)
{
	uint32_t	ctl_at_boot, c_pre, c_post, e0, e1, e2, ms;
	int32_t		ipm_masked, ipm_enaall;
	ER			ercd;

	(void) exinf;

	(void) dly_tsk(200U);

	ctl_at_boot = ctl_get_byte();
	pbeg();
	ps("IPMK BEGIN intno1="); pu(INTNO1);
	ps(" ctl_at_boot="); px2(ctl_at_boot);
	ps(" thr_at_boot="); px2(thr_read());
	pnl();

	/*
	 *  M5: カーネル経路の配送マトリクス（AC-2c）。期待値は AC で固定済み。
	 */
	run_kcase("K1", 1U, TIPM_ENAALL);	/* positive control: 全通過        */
	run_kcase("K2", 1U, -1);			/* 境界 L=1（D1 の的）             */
	run_kcase("K3", 1U, -2);			/* 閾値が上（元から正しい）        */
	run_kcase("K4", 2U, -2);			/* 境界 L=2                        */
	run_kcase("K5", 2U, -1);			/* 過剰マスクしないことの対照      */
	run_kcase("K6", 3U, -3);			/* 境界 L=3                        */
	run_kcase("K7", 3U, -1);			/* 同上                            */

	/*  線を起動時の状態へ戻す（以降の M6 は CFG_INT が設定した姿で測る）  */
	ctl_set_byte(ctl_at_boot);
	ip_clear();
	(void) chg_ipm(TIPM_ENAALL);

	/*
	 *  M6-pre: mintstatus(CSR 0x346) がタスク文脈で読めることを先に確かめる。
	 *  読めなければ不正命令例外になり、DEF_EXC の発火数 exc_count が増える。
	 */
	e0 = exc_count;
	ms = mintstatus_read();
	e1 = exc_count;
	pbeg();
	ps("IPMK M6-pre mintstatus="); px8(ms);
	ps(" mil="); pu((ms >> 24) & 0xFFU);
	ps(" exc_delta="); pu(e1 - e0);
	ps(" readable="); pu((e1 == e0) ? 1U : 0U);
	pnl();

	/*
	 *  M6-ctl: **positive control**。同じ「IP を立てて待つ」操作をタスク文脈
	 *  （IPM 全解除）で行い、カーネル経路が生きていることを示す。
	 *  これが 0 なら M6 の「上がらない」は何の証拠にもならない。
	 */
	ip_clear();
	isr_count = 0;
	ip_set();
	spin_task();
	c_pre = isr_count;
	ip_clear();
	pbeg();
	ps("IPMK M6-ctl task_ctx cnt="); pu(c_pre);
	ps(" (positive control: 1 なら経路は生きている)");
	pnl();

	/*
	 *  M6: 周期ハンドラ（tick ハンドラの文脈）で測る。
	 */
	isr_count = 0;
	m6_armed = 1U;
	ercd = sta_cyc(IPMK_CYC);
	while (m6_done == 0U) {
		(void) dly_tsk(10U);
	}
	(void) stp_cyc(IPMK_CYC);
	c_post = isr_count;			/* 戻ってきた後の発火数（保留が解けたか） */
	ip_clear();

	pbeg();
	ps("IPMK M6 sta_cyc_ercd="); pi((int32_t) ercd);
	ps(" thr_in_tick="); px2(m6_thr);
	ps(" mil_in_tick="); pu(m6_mil);
	ps(" cnt_in_tick="); pu(m6_cnt_in);
	ps(" ip_in_tick="); pu(m6_ip_in);
	ps(" cnt_after="); pu(c_post);
	ps(" verdict=");
	if (m6_cnt_in == 0U) {
		ps("NOT_PREEMPTED");
	}
	else {
		ps("PREEMPTED");
	}
	pnl();

	/*
	 *  M7: CPU 例外ハンドラが受け取る割込み優先度マスク（D3）。
	 */
	e1 = exc_count;
	ercd = chg_ipm(-1);
	RAISE_CPU_EXCEPTION;
	ipm_masked = exc_intpri;
	(void) chg_ipm(TIPM_ENAALL);
	e2 = exc_count;
	pbeg();
	ps("IPMK M7 chg_ipm(-1) ercd="); pi((int32_t) ercd);
	ps(" exc_delta="); pu(e2 - e1);
	ps(" exc_intpri="); pi(ipm_masked);
	ps(" expect=-1 verdict=");
	if (ipm_masked == -1) {
		ps("OK");
	}
	else {
		ps("WRONG");
	}
	pnl();

	/*  対照: IPM 全解除のときは D3 があっても正しい値（0）が返る  */
	e1 = exc_count;
	RAISE_CPU_EXCEPTION;
	ipm_enaall = exc_intpri;
	e2 = exc_count;
	pbeg();
	ps("IPMK M7-ctl ipm=ENAALL exc_delta="); pu(e2 - e1);
	ps(" exc_intpri="); pi(ipm_enaall);
	ps(" expect=0 verdict=");
	if (ipm_enaall == (int32_t) TIPM_ENAALL) {
		ps("OK");
	}
	else {
		ps("WRONG");
	}
	pnl();

	/*  後始末  */
	ctl_set_byte(ctl_at_boot);
	ip_clear();
	(void) chg_ipm(TIPM_ENAALL);

	pbeg(); ps("IPMK END"); pnl();
	pbeg(); ps("TTSP_RESULT: DONE"); pnl();

	for (;;) {
		(void) dly_tsk(1000U);
	}
}
