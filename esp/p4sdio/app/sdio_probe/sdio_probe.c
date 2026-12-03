/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — SDIO トランスポート（C6）の実機 probe（段 7a）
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
 *  何を測るか（判定基準は `非公開作業記録/20260816-p4-7a-sdio/AC.md` §4）
 *  ============================================================================
 *  T7a-1  C6 の電源投入（拡張器の前後全読み・書込み回数・**電源 off の対照**）
 *  T7a-2  SDIO 列挙（CMD5 の R4／RCA／**CIS の製造者 ID**／FN1 ready／
 *         存在しない機能への negative control）
 *  T7a-3  レジスタ級の read-write-readback（**2 つの異なる値**・元値へ復元・
 *         読み取り専用番地が動かないこと・**検査器が落ちることの実演**）
 *  T7a-4  60 秒安定
 *
 *  ============================================================================
 *  本 probe が**言わないこと**
 *  ============================================================================
 *  esp-hosted の**プロトコル層には入らない**（`sdio_drv.c` を 1 行もリンク
 *  しない）。ここで示すのは「SDIO デバイスとして列挙でき、共有レジスタが
 *  読み書きできる」までである。Wi-Fi は 7b/7c の後にしか言えない。
 *
 *  ============================================================================
 *  出力は同期（`target_fput_log()` 直呼び）
 *  ============================================================================
 *  `syslog()` は logtask 経由の非同期出力なので、停止の直前の行を取りこぼす。
 *  **実機診断では信用しない**（本プロジェクトの既知の教訓）。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>
#include <stdint.h>
#include <stdbool.h>

#include "p4sdio_host.h"
#include "p4sdio_board.h"
#include "p4sdio_pins.h"
#include "esp_shim_intr_clic.h"
#include "sdio_probe.h"

/*
 *  ----------------------------------------------------------------------------
 *  esp-hosted の共有レジスタ（**アドレスの出典**）
 *  ----------------------------------------------------------------------------
 *  出典: esp-hosted `host/drivers/transport/sdio/sdio_reg.h`
 *        （P4 repo 内の vendored 版 2.12.9 で確認。上流 2.12.12 でも同一）
 *    `ESP_SLAVE_SLCHOST_BASE = 0x3FF55000`
 *    `ESP_SLAVE_SCRATCH_REG_9 = base + 0xA0`
 *    `ESP_ADDRESS_MASK = 0x3FF`, `SDIO_REG(x) = (x) & ESP_ADDRESS_MASK`
 *    `SDIO_FUNC_1 = 1`
 *  ⇒ SDIO 側から見た番地は func1 の **0x0A0**。
 *
 *  なぜここが安全か（AC §4 T7a-3 に先に書いた根拠の要約）:
 *    - ホスト側 `sdio_drv.c` が使う scratch は `SCRATCH_REG_7`（= HOST_TO_SLAVE_INTR、
 *      base+0x8C）だけ。REG_8..15 は使っていない（実測 grep）。
 *    - スレーブ側（`esp-hosted-mcu/slave/`）にも `SCRATCH_REG_*` の参照は無い。
 *    - IDF の `sdio_slave_ll_host_get_w_reg()` はこれらを
 *      「shared general purpose register」と呼ぶ（pos 24-27 のみ除外）。
 *    それでも**元の値を保存して復元する**。
 */
#define HOSTED_SCRATCH9_ADDR	0x0A0U		/* func1 */
#define HOSTED_FUNC				1U

/*  読み取り専用の対照（CCCR/SDIO revision。func0 の 0x00）  */
#define CCCR_REV_ADDR			0x00U

/*  CIS タプル  */
#define CCCR_CIS_PTR			0x09U		/* func0 の 0x09..0x0B */
#define CISTPL_NULL				0x00U
#define CISTPL_MANFID			0x20U
#define CISTPL_END				0xFFU

/*  期待値（出典 `sdio_reg.h:90-92`）  */
#define ESP_VENDOR_ID			0x6666U
#define ESP_DEVICE_ID_1			0x2222U
#define ESP_DEVICE_ID_2			0x3333U

/*
 *  ----------------------------------------------------------------------------
 *  同期出力（1 行を不可分にする。logtask が行の途中へ割り込むのを防ぐ）
 *  ----------------------------------------------------------------------------
 */
extern void	target_fput_log(char c);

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

static void
px(uint32_t v)
{
	static const char	hex[] = "0123456789abcdef";
	int					i;

	target_fput_log('0');
	target_fput_log('x');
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

static void
pkv(const char *k, uint32_t v)
{
	ps(k);
	target_fput_log('=');
	pu(v);
	target_fput_log(' ');
}

static void
pkx(const char *k, uint32_t v)
{
	ps(k);
	target_fput_log('=');
	px(v);
	target_fput_log(' ');
}

/*
 *  ----------------------------------------------------------------------------
 *  判定
 *  ----------------------------------------------------------------------------
 *  `chk()` が**唯一の比較器**である。T7a-3e はこの同じ比較器をわざと外して
 *  「落ちること」を実演する（比較器が壊れていれば全部一致してしまう）。
 */
static int	n_pass;
static int	n_fail;

static bool
chk(uint32_t got, uint32_t want)
{
	return(got == want);
}

static void
verdict(const char *name, bool ok)
{
	pbeg();
	ps("SDIOPROBE ");
	ps(name);
	ps(ok ? " PASS" : " FAIL");
	pnl();
	if (ok) {
		n_pass++;
	}
	else {
		n_fail++;
	}
}

/*
 *  ----------------------------------------------------------------------------
 *  CIS の walk（CISTPL_MANFID を探す）
 *  ----------------------------------------------------------------------------
 *  読み取りだけ。見つからなければ false（**「見つからなかった」を
 *  「一致した」に読み替えない**）。
 */
static bool
cis_read_manfid(uint32_t *p_manf, uint32_t *p_card)
{
	uint32_t	cis = 0U;
	uint8_t		v;
	int			i;

	for (i = 0; i < 3; i++) {
		if (p4sdio_read_reg(0U, CCCR_CIS_PTR + (uint32_t) i, &v) != E_OK) {
			return(false);
		}
		cis |= ((uint32_t) v) << (8 * i);
	}
	pbeg();
	ps("SDIOPROBE cis ");
	pkx("ptr", cis);
	pnl();
	if (cis == 0U || cis > 0x1FFFFU) {
		return(false);
	}

	/*
	 *  **生バイトを出す**（2026-08-16 run1 の実測を受けて追加）。
	 *  run1 では MANFID の値が 1 バイトずれて見えた。walk の解釈を疑う前に
	 *  「実際に何が並んでいるか」を出す——読み方の当てずっぽうを繰り返さない。
	 *  観測を足しただけで、判定式（期待値）は変えていない。
	 *
	 *  【run2 で自分が踏んだ罠・記録】最初の実装は `pbeg()`（＝`loc_cpu()`）の
	 *  中で `p4sdio_read_reg()` を呼んでいた。`loc_mtx()` は CPU ロック中に
	 *  呼べない（E_CTX）ので **64 バイト全部が読み取り失敗**になり、
	 *  センチネル `0xEE` が 64 個並んだ。それらしい出力だったので
	 *  「読めていない」と読みかけたが、**壊れていたのは観測器の方**である
	 *  （同じ walk は成功していた＝矛盾が手掛かりになった）。
	 *  ⇒ **読むのはロックの外・印字だけロックの中**へ直した。
	 */
	{
		static uint8_t	raw[96];
		int				k;

		for (k = 0; k < 96; k++) {
			if (p4sdio_read_reg(0U, cis + (uint32_t) k, &raw[k]) != E_OK) {
				raw[k] = 0xEEU;			/* 読めなかった印（値 0xEE と紛れる点に注意）*/
			}
		}
		for (i = 0; i < 6; i++) {
			int		j;

			pbeg();
			ps("SDIOPROBE cisraw ");
			pkx("at", cis + (uint32_t)(i * 16));
			for (j = 0; j < 16; j++) {
				uint8_t	b = raw[i * 16 + j];

				target_fput_log("0123456789abcdef"[(b >> 4) & 0xFU]);
				target_fput_log("0123456789abcdef"[b & 0xFU]);
				target_fput_log(' ');
			}
			pnl();
		}
	}

	for (i = 0; i < 64; i++) {
		uint8_t	code, link;

		if (p4sdio_read_reg(0U, cis, &code) != E_OK) {
			return(false);
		}
		if (code == CISTPL_END) {
			return(false);
		}
		if (code == CISTPL_NULL) {
			cis += 1U;
			continue;
		}
		if (p4sdio_read_reg(0U, cis + 1U, &link) != E_OK) {
			return(false);
		}
		if (code == CISTPL_MANFID && link >= 4U) {
			uint8_t	b[4];
			int		j;

			for (j = 0; j < 4; j++) {
				if (p4sdio_read_reg(0U, cis + 2U + (uint32_t) j, &b[j]) != E_OK) {
					return(false);
				}
			}
			*p_manf = (uint32_t) b[0] | ((uint32_t) b[1] << 8);
			*p_card = (uint32_t) b[2] | ((uint32_t) b[3] << 8);
			return(true);
		}
		cis += 2U + (uint32_t) link;
		if (cis > 0x1FFFFU) {
			return(false);
		}
	}
	return(false);
}

/*
 *  ============================================================================
 *  probe 本体
 *  ============================================================================
 */
void
sdio_probe_task(EXINF exinf)
{
	ER			ercd;
	uint8_t		v, cccr_rev0, cccr_rev1, cccr_rev2;
	uint8_t		orig = 0U, rb1 = 0U, rb2 = 0U, rb3 = 0U;
	uint32_t	manf = 0U, card = 0U;
	bool		ok;
	int			i;

	(void) exinf;

	pbeg();
	ps("SDIOPROBE start (段7a: C6 SDIO トランスポート)");
	pnl();
	pbeg();
	ps("SDIOPROBE cfg ");
	pkv("slot", P4SDIO_SLOT);
	pkv("clk", P4SDIO_GPIO_CLK);
	pkv("cmd", P4SDIO_GPIO_CMD);
	pkv("d0", P4SDIO_GPIO_D0);
	pkv("d1", P4SDIO_GPIO_D1);
	pkv("d2", P4SDIO_GPIO_D2);
	pkv("d3", P4SDIO_GPIO_D3);
	pkv("rst", P4SDIO_SLAVE_RST_GPIO);
	pkv("khz", P4SDIO_FREQ_KHZ);
	pkv("pwr_kind", P4SDIO_PWR_KIND);
	pnl();

	/*
	 *  ------------------------------------------------------------------------
	 *  AC-S1: 「触ってはならないビット」ガードの positive control
	 *  ------------------------------------------------------------------------
	 *  **実機へ電源を入れるより先に**撃つ。ガードが働かない状態で先に進むと、
	 *  以後の書込みが板の電源を落とし得る。
	 */
#if P4SDIO_PWR_KIND == P4SDIO_PWR_EXPANDER
	verdict("AC-S1 guard_rejects_pwroff", p4sdio_board_guard_selftest());
#else
	pbeg();
	ps("SDIOPROBE AC-S1 SKIP（電源制御の無い構成）");
	pnl();
#endif

#if defined(SDIO_PROBE_PWRCYCLE)
	/*
	 *  ========================================================================
	 *  補足実験 PC-1..PC-3（**AC の事前登録項目ではない**。2026-08-16 追加）
	 *  ========================================================================
	 *  なぜ足したか: T7a-1b は「拡張器の bit0 が 1 である」ことしか言わない。
	 *  しかも実機では**焼いた直後に esptool が hard_reset をかけてアプリが 1 回
	 *  走ってしまう**ので、採取した回では bit0 が既に 1 で、**0→1 の遷移そのものを
	 *  見ていない**（`flash_and_capture_p4_usj.sh:162` の `--after hard_reset`）。
	 *  T7a-1d（別ビルドで給電せず列挙が落ちること）は取れているが、
	 *  「同じ 1 回の実行の中で off→列挙不能→on→列挙可能」を見せる方が強い。
	 *
	 *  **これは後付けの実験である**（事前に固定した判定ではない）。
	 *  そのぶん弱い証拠として扱い、AC の判定（T7a-1b/1c/1d）は書き換えない。
	 */
	{
		int		rc;

		p4sdio_board_report();
		rc = p4sdio_board_c6_power(false);		/* 電源 OFF */
		pbeg();
		ps("SDIOPROBE PC power_off ");
		pkv("rc", (uint32_t)(rc == 0 ? 0U : (uint32_t)(-rc)));
		pkx("out_reg", p4sdio_exp_after[2]);
		pnl();
		dly_tsk(300U * 1000U);

		ercd = p4sdio_host_init();
		verdict("PC-0 host_init", chk((uint32_t)(ercd == E_OK ? 1U : 0U), 1U));

		ercd = p4sdio_card_init((uint32_t) P4SDIO_FREQ_KHZ);
		pbeg();
		ps("SDIOPROBE PC-1 off ");
		pkv("card_init_er", (uint32_t)(-ercd));
		pnl();
		verdict("PC-1 enum_fails_while_power_off",
				chk((uint32_t)(ercd != E_OK ? 1U : 0U), 1U));

		rc = p4sdio_board_c6_power(true);		/* 電源 ON */
		pbeg();
		ps("SDIOPROBE PC-2 on ");
		pkv("rc", (uint32_t)(rc == 0 ? 0U : (uint32_t)(-rc)));
		pkx("out_before", p4sdio_exp_before[2]);
		pkx("out_after", p4sdio_exp_after[2]);
		pnl();
		verdict("PC-2 out_bit0_0_to_1",
				chk(p4sdio_exp_before[2] & (uint32_t) P4SDIO_PWR_BIT, 0U) &&
				chk(p4sdio_exp_after[2] & (uint32_t) P4SDIO_PWR_BIT,
					(uint32_t) P4SDIO_PWR_BIT));

		p4sdio_board_slave_reset();
		ercd = p4sdio_card_init((uint32_t) P4SDIO_FREQ_KHZ);
		pbeg();
		ps("SDIOPROBE PC-3 on ");
		pkv("card_init_er", (uint32_t)(-ercd));
		pkx("r4", p4sdio_r4());
		pkx("rca", (uint32_t) p4sdio_rca());
		pnl();
		verdict("PC-3 enum_succeeds_with_power",
				chk((uint32_t)(ercd == E_OK ? 1U : 0U), 1U));

		p4sdio_board_report();
		goto summary;
	}
#endif /* SDIO_PROBE_PWRCYCLE */

	/*
	 *  ------------------------------------------------------------------------
	 *  T7a-1: C6 の電源
	 *  ------------------------------------------------------------------------
	 */
#if defined(SDIO_PROBE_NO_POWER)
	pbeg();
	ps("SDIOPROBE T7a-1d negative-control: 電源を入れずに列挙する");
	pnl();
#else
	{
		int rc = p4sdio_board_c6_power(true);

		pbeg();
		ps("SDIOPROBE T7a-1 ");
		pkv("power_rc", (uint32_t)(rc == 0 ? 0 : (uint32_t)(-rc)));
		pnl();
		verdict("T7a-1 power_on_rc0", chk((uint32_t)(rc == 0 ? 1U : 0U), 1U));
	}
#endif
	p4sdio_board_report();

#if P4SDIO_PWR_KIND == P4SDIO_PWR_EXPANDER && !defined(SDIO_PROBE_NO_POWER)
	/*  T7a-1b: Output(0x05) の bit0 が 1 になっている（スナップショット index 2）  */
	verdict("T7a-1b wlan_pwr_en_readback",
			chk(p4sdio_exp_after[2] & (uint32_t) P4SDIO_PWR_BIT,
				(uint32_t) P4SDIO_PWR_BIT));
	/*  T7a-1c: 書いたのは宣言した 3 回だけ（ガード自己試験は書いていない）  */
	verdict("T7a-1c write_count_is_3", chk(p4sdio_board_n_write, 3U));
	/*  AC-S2: 0x43 へは 1 バイトも書いていない（他デバイスへの書込み 0）  */
	verdict("AC-S2 no_other_device", chk(p4sdio_board_n_other_dev, 0U));
#endif

	/*
	 *  ------------------------------------------------------------------------
	 *  スレーブのハードリセット（電源が入ってから）
	 *  ------------------------------------------------------------------------
	 */
	p4sdio_board_slave_reset();

	/*
	 *  ------------------------------------------------------------------------
	 *  ホストコントローラ
	 *  ------------------------------------------------------------------------
	 */
	ercd = p4sdio_host_init();
	pbeg();
	ps("SDIOPROBE host_init ");
	pkv("er", (uint32_t)(-ercd));
	pkv("clic_line", (uint32_t)(p4sdio_clic_line < 0 ? 999 : p4sdio_clic_line));
	pkx("map_readback", esp_shim_clic_intr_read_map(23));
	pnl();
	verdict("T7a-2h host_init", chk((uint32_t)(ercd == E_OK ? 1U : 0U), 1U));
	if (ercd != E_OK) {
		goto summary;
	}

	/*
	 *  ------------------------------------------------------------------------
	 *  T7a-2: 列挙
	 *  ------------------------------------------------------------------------
	 */
	ercd = p4sdio_card_init((uint32_t) P4SDIO_FREQ_KHZ);
	pbeg();
	ps("SDIOPROBE card_init ");
	pkv("er", (uint32_t)(-ercd));
	pkx("r4", p4sdio_r4());
	pkx("rca", (uint32_t) p4sdio_rca());
	pkx("last_err", p4sdio_last_err());
	pnl();

#if defined(SDIO_PROBE_NO_POWER)
	/*
	 *  negative control のときは「**失敗すること**」が合格である。
	 *  ここで成功したら、電源が別経路で入っている（＝電源の証拠にならない）。
	 */
	verdict("T7a-1d enum_fails_without_power",
			chk((uint32_t)(ercd != E_OK ? 1U : 0U), 1U));
	goto summary;
#else
	verdict("T7a-2ab card_init", chk((uint32_t)(ercd == E_OK ? 1U : 0U), 1U));
	if (ercd != E_OK) {
		goto summary;
	}

	/*  T7a-2a: R4 の C ビット（bit31）と IO 機能数（bits30:28）  */
	verdict("T7a-2a r4_ready_bit",
			chk((p4sdio_r4() >> 31) & 1U, 1U));
	ok = (((p4sdio_r4() >> 28) & 7U) >= 1U);
	pbeg();
	ps("SDIOPROBE T7a-2a ");
	pkv("num_io_func", (p4sdio_r4() >> 28) & 7U);
	pnl();
	verdict("T7a-2a num_io_func_ge1", ok);

	/*  T7a-2b: RCA が 0 でない  */
	verdict("T7a-2b rca_nonzero",
			chk((uint32_t)(p4sdio_rca() != 0U ? 1U : 0U), 1U));

	/*  T7a-2c: CIS の製造者 ID  */
	ok = cis_read_manfid(&manf, &card);
	pbeg();
	ps("SDIOPROBE T7a-2c ");
	pkv("found", (uint32_t)(ok ? 1U : 0U));
	pkx("manf", manf);
	pkx("card", card);
	pnl();
	verdict("T7a-2c cis_manf_is_espressif", ok && chk(manf, ESP_VENDOR_ID));
	verdict("T7a-2c cis_card_id_known",
			ok && (chk(card, ESP_DEVICE_ID_1) || chk(card, ESP_DEVICE_ID_2)));

	/*  T7a-2d: FN1 ready  */
	ercd = p4sdio_read_reg(0U, 0x03U, &v);		/* SD_IO_CCCR_FN_READY */
	pbeg();
	ps("SDIOPROBE T7a-2d ");
	pkv("er", (uint32_t)(-ercd));
	pkx("fn_ready", (uint32_t) v);
	pnl();
	verdict("T7a-2d fn1_ready",
			(ercd == E_OK) && chk((uint32_t) v & 0x02U, 0x02U));

	/*
	 *  T7a-2e: negative control — 存在しない機能（func 7）への読出し。
	 *  **黙って 0 を返して成功にしない**ことを確かめる。
	 */
	v = 0xA5U;
	ercd = p4sdio_read_reg(7U, 0x00U, &v);
	pbeg();
	ps("SDIOPROBE T7a-2e ");
	pkv("er", (uint32_t)(-ercd));
	pkx("val", (uint32_t) v);
	pnl();
	pbeg();
	ps("SDIOPROBE T7a-2e ");
	pkx("last_resp", p4sdio_last_resp());
	pkx("r5_flags", (p4sdio_last_resp() >> 8) & 0xFFU);
	pnl();
	verdict("T7a-2e absent_func_not_ok",
			chk((uint32_t)(ercd != E_OK ? 1U : 0U), 1U));

	/*
	 *  ------------------------------------------------------------------------
	 *  T7a-3: レジスタ級の read-write-readback
	 *  ------------------------------------------------------------------------
	 *  **T7a-3e（比較器が落ちることの実演）を先に撃つ。**
	 */
	{
		bool	pc_detected;

		if (p4sdio_read_reg(HOSTED_FUNC, HOSTED_SCRATCH9_ADDR, &orig) != E_OK) {
			verdict("T7a-3 read_orig", false);
			goto summary;
		}
		pbeg();
		ps("SDIOPROBE T7a-3 ");
		pkx("orig", (uint32_t) orig);
		pnl();

		/*  比較器へ**わざと外れた期待値**を渡す。落ちなければ比較器が壊れている。 */
		pc_detected = !chk((uint32_t) orig, (uint32_t)(orig ^ 0x01U));
		verdict("T7a-3e checker_detects_mismatch", pc_detected);
	}

	/*  読み取り専用対照の 1 回目  */
	(void) p4sdio_read_reg(0U, CCCR_REV_ADDR, &cccr_rev0);

	/*  T7a-3a: 0xA5  */
	ercd = p4sdio_write_reg(HOSTED_FUNC, HOSTED_SCRATCH9_ADDR, 0xA5U);
	if (ercd == E_OK) {
		ercd = p4sdio_read_reg(HOSTED_FUNC, HOSTED_SCRATCH9_ADDR, &rb1);
	}
	pbeg();
	ps("SDIOPROBE T7a-3a ");
	pkv("er", (uint32_t)(-ercd));
	pkx("readback", (uint32_t) rb1);
	pnl();
	verdict("T7a-3a rwr_a5", (ercd == E_OK) && chk((uint32_t) rb1, 0xA5U));

	/*  読み取り専用対照の 2 回目  */
	(void) p4sdio_read_reg(0U, CCCR_REV_ADDR, &cccr_rev1);

	/*  T7a-3b: 0x5A（**別の値**で確かめる＝定数を返しているだけ、を落とす）  */
	ercd = p4sdio_write_reg(HOSTED_FUNC, HOSTED_SCRATCH9_ADDR, 0x5AU);
	if (ercd == E_OK) {
		ercd = p4sdio_read_reg(HOSTED_FUNC, HOSTED_SCRATCH9_ADDR, &rb2);
	}
	pbeg();
	ps("SDIOPROBE T7a-3b ");
	pkv("er", (uint32_t)(-ercd));
	pkx("readback", (uint32_t) rb2);
	pnl();
	verdict("T7a-3b rwr_5a", (ercd == E_OK) && chk((uint32_t) rb2, 0x5AU));

	/*  T7a-3c: 元値へ復元  */
	ercd = p4sdio_write_reg(HOSTED_FUNC, HOSTED_SCRATCH9_ADDR, orig);
	if (ercd == E_OK) {
		ercd = p4sdio_read_reg(HOSTED_FUNC, HOSTED_SCRATCH9_ADDR, &rb3);
	}
	verdict("T7a-3c restore_orig", (ercd == E_OK) && chk((uint32_t) rb3, (uint32_t) orig));

	/*  読み取り専用対照の 3 回目  */
	(void) p4sdio_read_reg(0U, CCCR_REV_ADDR, &cccr_rev2);
	pbeg();
	ps("SDIOPROBE T7a-3d ");
	pkx("cccr0", (uint32_t) cccr_rev0);
	pkx("cccr1", (uint32_t) cccr_rev1);
	pkx("cccr2", (uint32_t) cccr_rev2);
	pnl();
	verdict("T7a-3d readonly_unchanged",
			chk((uint32_t) cccr_rev0, (uint32_t) cccr_rev1) &&
			chk((uint32_t) cccr_rev1, (uint32_t) cccr_rev2));

	/*
	 *  ------------------------------------------------------------------------
	 *  T7a-4: 60 秒安定（0.5 秒 x 128 = 64 秒）
	 *  ------------------------------------------------------------------------
	 */
	{
		uint32_t	loops = 0U, bad = 0U;
		uint32_t	isr0 = p4sdio_n_isr;

		for (i = 0; i < 128; i++) {
			uint8_t	a = 0U, b = 0U;

			if (p4sdio_write_reg(HOSTED_FUNC, HOSTED_SCRATCH9_ADDR, 0xA5U) != E_OK ||
				p4sdio_read_reg(HOSTED_FUNC, HOSTED_SCRATCH9_ADDR, &a) != E_OK ||
				!chk((uint32_t) a, 0xA5U)) {
				bad++;
			}
			if (p4sdio_write_reg(HOSTED_FUNC, HOSTED_SCRATCH9_ADDR, 0x5AU) != E_OK ||
				p4sdio_read_reg(HOSTED_FUNC, HOSTED_SCRATCH9_ADDR, &b) != E_OK ||
				!chk((uint32_t) b, 0x5AU)) {
				bad++;
			}
			loops++;
			if ((i % 16) == 0) {
				pbeg();
				ps("SDIOPROBE alive ");
				pkv("i", (uint32_t) i);
				pkv("bad", bad);
				pkv("n_isr", p4sdio_n_isr);
				pkv("n_cmd", p4sdio_n_cmd);
				pkv("n_cmd_err", p4sdio_n_cmd_err);
				pnl();
			}
			dly_tsk(500U * 1000U);		/* 0.5s（RELTIM はマイクロ秒） */
		}
		pbeg();
		ps("SDIOPROBE T7a-4 ");
		pkv("loops", loops);
		pkv("bad", bad);
		pkv("isr_delta", p4sdio_n_isr - isr0);
		pnl();
		verdict("T7a-4a stable_64s", chk(bad, 0U) && chk(loops, 128U));
		/*
		 *  T7a-4d: 割込み嵐の不在。1 コマンドあたり ISR は数回のはずなので、
		 *  「コマンド数 x 10」を上限にする（超えたら嵐）。
		 */
		verdict("T7a-4d no_isr_storm",
				(p4sdio_n_isr <= p4sdio_n_cmd * 10U + 1000U));
		(void) p4sdio_write_reg(HOSTED_FUNC, HOSTED_SCRATCH9_ADDR, orig);
	}
#endif /* defined(SDIO_PROBE_NO_POWER) */

  summary:
	pbeg();
	ps("SDIOPROBE SUMMARY ");
	pkv("pass", (uint32_t) n_pass);
	pkv("fail", (uint32_t) n_fail);
	pkv("n_isr", p4sdio_n_isr);
	pkv("n_isr_io", p4sdio_n_isr_io);
	pkv("n_cmd", p4sdio_n_cmd);
	pkv("n_cmd_err", p4sdio_n_cmd_err);
	pkv("board_n_write", p4sdio_board_n_write);
	pkv("board_n_guard_hit", p4sdio_board_n_guard_hit);
	pnl();

	/*  採取台本の MARKERS がこの行で採取を止めるので、**最後**に出す。  */
	pbeg();
	ps((n_fail == 0) ? "TTSP_RESULT: PASS" : "TTSP_RESULT: FAIL");
	pnl();

	while (true) {
		dly_tsk(1000000);
	}
}
