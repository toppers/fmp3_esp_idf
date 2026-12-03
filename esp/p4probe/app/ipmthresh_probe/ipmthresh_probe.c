/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — CLIC 優先度マスク（IPM/threshold）の実機 probe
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
 *  何を測るか（判定基準は `非公開作業記録/20260815-p4-ipmmask-deep/AC.md` AC-2〜AC-5）
 *  ============================================================================
 *  M1  `CLIC_INT_CTRL[31:24]`（線の優先度バイト）の**書き戻し**
 *      … 下位 5 ビットがハードで 1 に強制される（WARL）かどうか
 *  M2  `CLIC_INT_THRESH[31:24]`（閾値バイト）の**書き戻し**
 *      … こちらは書いた値をそのまま保つのか（＝M1 と非対称なのか）
 *  M3  配送マトリクス（レベル L・閾値 T を直接与えて ISR の発火を数える）
 *      … `test_ipmmask` を経由しない**最小再現**。C1〜C9 の期待値は AC で固定済み
 *  M4  `chg_ipm()` が実際に閾値レジスタへ書く値
 *
 *  **なぜ試験を経由しないか**: `test_ipmmask` は check_point/check_assert で
 *  最初の食い違いで止まるので、「どの境界が、どちら向きに」外れているかが読めない。
 *  ここではマスクされた行もされなかった行も**全部**表にする。
 *
 *  出力は同期（`target_fput_log()` 直呼び）。`syslog()` は logtask 経由の非同期
 *  なので実機診断では信用しない（本プロジェクトの既知の教訓）。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>

#include <stdint.h>

#include "target_test.h"		/* INTNO1(=17), INTNO1_INTPRI, intno1_clear() */
#include "ipmthresh_probe.h"

/*
 *  ----------------------------------------------------------------------------
 *  同期出力（型は esp/shim/app/clicintr_probe/clicintr_probe.c と同じ）
 *  ----------------------------------------------------------------------------
 *  logtask(PRI=3) が本タスク(PRI=10) に割り込んで行が混ざるのを防ぐため、
 *  1 行の間だけ CPU ロックする。`target_fput_log()` はポーリング出力なので
 *  ロック中に呼んでよい。
 *
 *  **重要**: CPU ロックは mstatus.MIE のみを触る（core_kernel_impl.h:141-149）。
 *  閾値レジスタには一切触れないので、M1〜M4 の測定値を壊さない。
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

/*  8bit を 2 桁の 16 進で出す（閾値/CTL バイトは 16 進で読む方が誤らない）  */
static void
px2(uint32_t v)
{
	static const char	hex[] = "0123456789abcdef";

	ps("0x");
	target_fput_log(hex[(v >> 4) & 0xFU]);
	target_fput_log(hex[v & 0xFU]);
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
 *    CLIC_INT_CTRL(i) = 0x20801000 + 4*i   … [31:24]=CTL(優先度), bit0=IP, bit8=IE,
 *                                            bit16=SHV, bit17=TRIG(edge)
 *    CLIC_INT_THRESH  = 0x20800008         … [31:24]=閾値
 *  閾値の書込みは即時反映されないので read-back を挟む
 *  （idf_riscv_intr_impl.md:94。カーネル本体 clic_kernel_impl.h:68-69 と同じ作法）。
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

/*  CTL バイト（[31:24]）だけを差し替える（IE/TRIG は保つ）  */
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
thr_write(uint32_t b)
{
	sil_wrw_mem(CLIC_INT_THRESH, (b & 0xFFU) << CLIC_INT_THRESH_SHIFT);
	(void) sil_rew_mem(CLIC_INT_THRESH);		/* read-back（即時反映のため） */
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
 *  マスク窓の中で使う待ち。`dly_tsk()` は使えない（ディスパッチが挟まると
 *  閾値の設定期間が読めなくなる）ので、単純な空回りにする。
 *  配送されるなら ISR は即座に入る（CLIC は閾値を下回った瞬間に上げる）ので、
 *  数千サイクルあれば十分である。
 */
static void
spin(void)
{
	volatile uint32_t	i;

	for (i = 0; i < 20000U; i++) {
		/*  空  */
	}
}

/*
 *  ----------------------------------------------------------------------------
 *  ハンドラ
 *  ----------------------------------------------------------------------------
 *  エッジ線なので、要因（IP）をクリアしてから数える。
 *  `intno1_clear()` は target_test.h が提供する（test_ipmmask の isr_ipm と同じ）。
 */
static volatile uint32_t	isr_count = 0;

void
ipmthresh_isr(EXINF exinf)
{
	(void) exinf;
	intno1_clear();
	isr_count++;
}

/*
 *  ----------------------------------------------------------------------------
 *  M3 の 1 ケース
 *  ----------------------------------------------------------------------------
 *  手順（AC-4）:
 *    1. 線のレベルを L に設定（CTL バイト = L<<5。カーネルの clic_set_priority と
 *       同じ符号化）
 *    2. IP をクリアして発火数を 0 に戻す
 *    3. 閾値バイト T を書く
 *    4. IP を立てる（ras_int と同じ＝clic_raise_pending）
 *    5. 待つ → 発火数 c1・IP の残り ip1 を読む   … マスクできたか
 *    6. 閾値を 0（全通過）に戻す
 *    7. 待つ → 発火数 c2 を読む                  … 保留が解けて上がるか
 */
static void
run_case(const char *name, uint32_t lvl, uint32_t thr)
{
	uint32_t	rb_ctl, rb_thr, c1, ip1, c2, ip2;

	ctl_set_byte(lvl << 5);
	ip_clear();
	isr_count = 0;
	rb_ctl = ctl_get_byte();

	thr_write(thr);
	rb_thr = thr_read();

	ip_set();
	spin();
	c1 = isr_count;
	ip1 = ip_get();

	thr_write(0U);
	spin();
	c2 = isr_count;
	ip2 = ip_get();

	ip_clear();

	pbeg();
	ps("IPMTHR M3 "); ps(name);
	ps(" lvl="); pu(lvl);
	ps(" thr_w="); px2(thr);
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
ipmthresh_probe_task(EXINF exinf)
{
	uint32_t	i, w, rb;
	uint32_t	ctl_at_boot, thr_at_boot;
	ER			ercd;
	static const uint8_t	thr_vals[] = {
		0x00U, 0x01U, 0x1FU, 0x20U, 0x3FU, 0x40U, 0x5FU, 0xE0U, 0xFFU
	};

	(void) exinf;

	/*  logtask の banner 出力と混ざらないよう、少しだけ待つ  */
	(void) dly_tsk(200U);

	pbeg(); ps("IPMTHR BEGIN intno1="); pu(INTNO1); pnl();

	/*
	 *  M0: 起動直後（CFG_INT が設定した状態）の実値。
	 *      カーネルは INT_IPM(INTNO1_INTPRI) を CTL へ書いている。
	 */
	ctl_at_boot = ctl_get_byte();
	thr_at_boot = thr_read();
	pbeg();
	ps("IPMTHR M0 ctl_byte_at_boot="); px2(ctl_at_boot);
	ps(" thresh_byte_at_boot="); px2(thr_at_boot);
	ps(" full_ctl_reg=");
	pu(ctl_read());
	pnl();

	/*
	 *  M1: CTL バイトの書き戻し（AC-2）
	 */
	for (i = 0; i <= 7U; i++) {
		w = i << 5;
		ctl_set_byte(w);
		rb = ctl_get_byte();
		pbeg();
		ps("IPMTHR M1 ctl level="); pu(i);
		ps(" wrote="); px2(w);
		ps(" read="); px2(rb);
		ps(" low5_forced_to_1=");
		pu(((rb & 0x1FU) == 0x1FU) ? 1U : 0U);
		pnl();
	}
	ctl_set_byte(0x00U);
	pbeg(); ps("IPMTHR M1 ctl wrote=0x00 read="); px2(ctl_get_byte()); pnl();
	ctl_set_byte(0xFFU);
	pbeg(); ps("IPMTHR M1 ctl wrote=0xff read="); px2(ctl_get_byte()); pnl();

	/*
	 *  M2: 閾値バイトの書き戻し（AC-3）
	 */
	for (i = 0; i < (uint32_t)(sizeof(thr_vals) / sizeof(thr_vals[0])); i++) {
		w = (uint32_t) thr_vals[i];
		thr_write(w);
		rb = thr_read();
		pbeg();
		ps("IPMTHR M2 thresh wrote="); px2(w);
		ps(" read="); px2(rb);
		ps(" kept_as_written="); pu((rb == w) ? 1U : 0U);
		pnl();
	}
	thr_write(0U);

	/*
	 *  M4: chg_ipm() が実際に書く値（AC-5）
	 *      **先に測る**。M3 は線の状態を動かすので、素の経路はその前に見る。
	 */
	ercd = chg_ipm(-1);
	rb = thr_read();
	pbeg(); ps("IPMTHR M4 chg_ipm(-1) ercd="); pu((uint32_t) ercd);
	ps(" thresh_read="); px2(rb); pnl();
	ercd = chg_ipm(TIPM_ENAALL);
	rb = thr_read();
	pbeg(); ps("IPMTHR M4 chg_ipm(ENAALL) ercd="); pu((uint32_t) ercd);
	ps(" thresh_read="); px2(rb); pnl();

	/*
	 *  M3: 配送マトリクス（AC-4）。順序は AC の表どおり。
	 */
	run_case("C1", 1U, 0x00U);		/* positive control: 配送されるはず   */
	run_case("C2", 1U, 0x20U);		/* FMP3 符号化・境界 L=1              */
	run_case("C3", 1U, 0x3FU);		/* IDF 符号化・境界 L=1（修正案）     */
	run_case("C4", 1U, 0x40U);		/* negative control: マスクされるはず */
	run_case("C5", 2U, 0x20U);		/* 閾値が下                            */
	run_case("C6", 2U, 0x40U);		/* FMP3 符号化・境界 L=2              */
	run_case("C7", 2U, 0x5FU);		/* IDF 符号化・境界 L=2               */
	run_case("C8", 3U, 0x60U);		/* FMP3 符号化・境界 L=3              */
	run_case("C9", 3U, 0x7FU);		/* IDF 符号化・境界 L=3               */

	/*
	 *  後始末: 線を起動時の状態へ戻し、閾値を全通過にする。
	 */
	ctl_set_byte(ctl_at_boot);
	ip_clear();
	thr_write(0U);

	pbeg(); ps("IPMTHR END"); pnl();

	/*
	 *  採取台本が終端を検出できるよう、TTSP と同じ形の行を出す。
	 */
	pbeg(); ps("TTSP_RESULT: DONE"); pnl();

	for (;;) {
		(void) dly_tsk(1000U);
	}
}
