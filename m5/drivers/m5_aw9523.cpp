/*
 *  AW9523B（IO エキスパンダ・I2C 0x58）ドライバ
 *
 *  AC は `非公開作業記録/20260725-aw9523-driver/AC.md`。
 *  ピン対応表の実測は `非公開作業記録/20260722-m5-aw9523-state/README.md`（CFG ビットで方向を決着）。
 *
 *  【なぜドライバが要るか】このチップは CoreS3 の
 *  **音声 RST / SD カード検出 / 5V 昇圧 EN / OTG EN / 負荷スイッチ EN /
 *  カメラ RST / LCD RST / タッチ RST・INT** を握っている（回路図一次確認）。
 *  read-only ダンプのままでは音声も microSD も「使える」に上がらない。
 *
 *  【安全性が本題】このデバイスは**生きている系**を握っている。
 *  不用意に書くと表示・カメラ・タッチが死ぬ。だから
 *  **書き込みを許すピンを表で限定し、それ以外は拒否する**（fail-closed）。
 *  「できるから書く」ではなく「**依存が無いと確かめた 1 本だけ書く**」。
 */

#include <M5Unified.h>

extern "C" {
#include <stdint.h>
extern void m5_log_now(const char *s);
extern void m5_log_now_u32(const char *s, unsigned int v);
}

#define AW_ADDR		0x58U
#define AW_REG_IN0	0x00U		/* 入力 P0 */
#define AW_REG_OUT0	0x02U		/* 出力 P0（書き込み対象） */
#define AW_REG_CFG0	0x04U		/* 方向 P0（1=入力） */
#define AW_REG_ID	0x10U		/* 期待 0x23 */
#define AW_I2C_HZ	400000U

/*
 *  書き込みを許すピンの表（fail-closed）。
 *
 *  **ここに無いピンは書けない。** 表を広げるときは
 *  「そのピンに何が依存しているか」を回路図で確かめ、AC に書いてからにすること。
 *
 *  | 拒否するもの | 理由 |
 *  |---|---|
 *  | P0_0 タッチ RST / P1_0 カメラ RST / P1_1 LCD RST | M5GFX/M5Unified が所有。書くと表示・カメラ・タッチが死ぬ |
 *  | P0_1 Grove 5V / P1_7 5V 昇圧 | 外部ユニットの電源。本 AC では書かない |
 *  | P0_5 USB_OTG_EN | USJ コンソールと排他（S3 は OTG と JTAG が排他） |
 *  | P0_6 / P0_7 / P1_4..P1_6 | **用途不明**（出力だと実測で分かっているが接続先が不明） |
 *  | P0_3 / P0_4 / P1_2 / P1_3 | 入力ピン（実測の CFG ビットで確定） |
 */
static bool
aw_pin_writable(unsigned int port, unsigned int bit)
{
	/*  現状の許可は P0_2（AW88298 RST）1 本だけ。
	 *  音声は未実装＝**何も依存していない**ことを確かめてある。 */
	return((port == 0U) && (bit == 2U));
}

extern "C" bool
m5_aw9523_read_all(uint8_t r[6])
{
	return(M5.In_I2C.readRegister(AW_ADDR, AW_REG_IN0, r, 6U, AW_I2C_HZ));
}

/*  指定ピンの現在値（入力ピンなら IN、出力ピンなら OUT レジスタから）。 */
extern "C" int
m5_aw9523_get(unsigned int port, unsigned int bit)
{
	uint8_t	r[6];

	if ((port > 1U) || (bit > 7U) || !m5_aw9523_read_all(r)) {
		return(-1);
	}
	{
		const bool	is_in = (((r[4U + port] >> bit) & 1U) != 0U);	/* CFG: 1=入力 */
		const uint8_t	v = is_in ? r[0U + port] : r[2U + port];

		return((int)((v >> bit) & 1U));
	}
}

/*
 *  出力ピンへ書く（**read-modify-write**）。
 *  許可表に無いピンは**何もせず失敗を返す**（fail-closed）。
 *  戻り値: 1=書けた / 0=拒否または I/O 失敗。
 */
extern "C" int
m5_aw9523_set(unsigned int port, unsigned int bit, unsigned int val)
{
	uint8_t	r[6];
	uint8_t	out;

	if ((port > 1U) || (bit > 7U)) {
		return(0);
	}
	if (!aw_pin_writable(port, bit)) {
		m5_log_now("[AW9523] 書き込みを拒否した（許可表に無いピン）");
		m5_log_now_u32("[AW9523]   port=", port);
		m5_log_now_u32("[AW9523]   bit=", bit);
		return(0);
	}
	if (!m5_aw9523_read_all(r)) {
		return(0);
	}
	/*  他ビットを壊さない（negative control AC-W3 が検査する）  */
	out = r[2U + port];
	if (val != 0U) {
		out = (uint8_t)(out | (uint8_t)(1U << bit));
	}
	else {
		out = (uint8_t)(out & (uint8_t) ~(1U << bit));
	}
	return(M5.In_I2C.writeRegister8(AW_ADDR, (uint8_t)(AW_REG_OUT0 + port),
									out, AW_I2C_HZ) ? 1 : 0);
}

/*  AW88298（スピーカアンプ・I2C 0x36）が ACK するか。
 *  リセットが効いたことの**機能的な観測**に使う（AC-W2）。 */
static bool
aw88298_acks(void)
{
	uint8_t	dummy = 0U;

	/*  ID レジスタ（0x00）を 1 バイト読む。ACK が無ければ false。 */
	return(M5.In_I2C.readRegister(0x36U, 0x00U, &dummy, 1U, AW_I2C_HZ));
}

/*
 *  ============================================================
 *  ドライバの実機検査（AC-W1〜W4）
 *  ============================================================
 */
extern "C" void
m5_aw9523_driver_check(void)
{
	uint8_t	r0[6], r1[6];
	int		rb_lo, rb_hi;
	bool	ack_base, ack_rst, ack_back;

	m5_log_now("==== [AW9523] ドライバ検査（read-only ダンプ → 制御）====");
	m5_log_now("[AW9523] 書き込むのは P0_2（AW88298 RST）だけ。"
			   "LCD/カメラ/タッチの RST は許可表で拒否する");

	if (!m5_aw9523_read_all(r0)) {
		m5_log_now("[AW9523] VERDICT aw9523drv=FAIL_IO (I2C 読み出しに失敗)");
		m5_log_now("==== [AW9523] END ====");
		return;
	}
	m5_log_now_u32("[AW9523] 書込み前 OUT P0(0x02)=", r0[2]);
	m5_log_now_u32("[AW9523] 書込み前 OUT P1(0x03)=", r0[3]);

	/*  ---- AC-W4: 入力ピンの観測（合否は名乗らない）---- */
	m5_log_now_u32("[AW9523] IN P0_4 TF/SD 検出（0=挿入）=", (unsigned int)((r0[0] >> 4) & 1U));
	m5_log_now_u32("[AW9523] IN P0_3 ES7210 INT=", (unsigned int)((r0[0] >> 3) & 1U));
	m5_log_now_u32("[AW9523] IN P1_2 タッチ INT=", (unsigned int)((r0[1] >> 2) & 1U));
	m5_log_now_u32("[AW9523] IN P1_3 AW_INT=", (unsigned int)((r0[1] >> 3) & 1U));
	m5_log_now((((r0[0] >> 4) & 1U) == 0U)
			   ? "[AW9523] VERDICT aw9523in=OBSERVED_SD_PRESENT "
				 "(OBSERVE。P0_4=0＝挿入。カードが読めることは主張しない)"
			   : "[AW9523] VERDICT aw9523in=OBSERVED_SD_ABSENT "
				 "(OBSERVE。P0_4=1＝未挿入)");

	/*  ---- AC-W2 の baseline: リセット解除状態で AW88298 は ACK するか ---- */
	ack_base = aw88298_acks();
	m5_log_now_u32("[AW9523] AW88298(0x36) ACK（書込み前・1=ACK）=",
				   (unsigned int)(ack_base ? 1U : 0U));

	/*  ---- AC-W1: P0_2 を assert(0) → 読み返し ---- */
	if (m5_aw9523_set(0U, 2U, 0U) == 0) {
		m5_log_now("[AW9523] VERDICT aw9523drv=FAIL_IO (P0_2 への書込みが失敗)");
		m5_log_now("==== [AW9523] END ====");
		return;
	}
	rb_lo = m5_aw9523_get(0U, 2U);
	m5_log_now_u32("[AW9523] P0_2 に 0 を書いた後の読み返し=", (unsigned int) rb_lo);
	ack_rst = aw88298_acks();
	m5_log_now_u32("[AW9523] AW88298 ACK（RST assert 中・0 が期待）=",
				   (unsigned int)(ack_rst ? 1U : 0U));

	/*  ---- P0_2 を deassert(1) へ戻す（元の状態へ復帰させる）---- */
	(void) m5_aw9523_set(0U, 2U, 1U);
	rb_hi = m5_aw9523_get(0U, 2U);
	m5_log_now_u32("[AW9523] P0_2 に 1 を書いた後の読み返し=", (unsigned int) rb_hi);
	ack_back = aw88298_acks();
	m5_log_now_u32("[AW9523] AW88298 ACK（RST deassert 後・1 が期待）=",
				   (unsigned int)(ack_back ? 1U : 0U));

	if ((rb_lo == 0) && (rb_hi == 1)) {
		m5_log_now("[AW9523] VERDICT aw9523drv=PASS_WRITE_READBACK "
				   "(0/1 の両方が書けて読み返せた＝書き込み経路が生きている)");
	}
	else {
		m5_log_now("[AW9523] VERDICT aw9523drv=FAIL_READBACK "
				   "(書いた値が読み返せない。値は上のログ)");
	}

	/*  ---- AC-W2: 機能の positive control ---- */
	if (!ack_base) {
		m5_log_now("[AW9523] VERDICT aw9523pc=INCONCLUSIVE_NO_ACK_BASELINE "
				   "(最初から ACK しない＝試験の不成立。失敗ではない)");
	}
	else if (!ack_rst && ack_back) {
		m5_log_now("[AW9523] VERDICT aw9523pc=PASS_RESET_GATES_I2C "
				   "(RST assert で ACK が消え deassert で戻った＝"
				   "ピンが本当にデバイスへ届いている)");
	}
	else {
		m5_log_now("[AW9523] VERDICT aw9523pc=FAIL_NO_EFFECT "
				   "(assert しても ACK が消えない＝リセットが効いていない。"
				   "ピン割当か極性の誤りを疑う)");
	}

	/*  ---- AC-W3: negative control（触っていない隣ビットが動いていないか）---- */
	if (!m5_aw9523_read_all(r1)) {
		m5_log_now("[AW9523] VERDICT aw9523nc=FAIL_CLOBBERED (再読み出しに失敗)");
	}
	else {
		/*
		 *  2026-07-25 実機 p35 の指摘で **P0_0（タッチ RST）を検査対象に加えた**。
		 *  P0_0 は**書き込む当のレジスタ OUT P0(0x02) の中**にあり、しかも
		 *  3 本の RST のうち**最も危険な 1 本**である。
		 *  read-modify-write のバグは P0_1 でも露見するはずだが、
		 *  「壊してはいけないものを検査していない」状態は残すべきでない。
		 */
		const unsigned int	b0_0 = (unsigned int)((r0[2] >> 0) & 1U);
		const unsigned int	b0_1 = (unsigned int)((r1[2] >> 0) & 1U);
		const unsigned int	b1_0 = (unsigned int)((r0[2] >> 1) & 1U);
		const unsigned int	b1_1 = (unsigned int)((r1[2] >> 1) & 1U);
		const unsigned int	b5_0 = (unsigned int)((r0[2] >> 5) & 1U);
		const unsigned int	b5_1 = (unsigned int)((r1[2] >> 5) & 1U);

		m5_log_now_u32("[AW9523] NC P0_0 タッチRST 前=", b0_0);
		m5_log_now_u32("[AW9523] NC P0_0 タッチRST 後=", b0_1);
		m5_log_now_u32("[AW9523] NC P0_1 BUS_OUT_EN 前=", b1_0);
		m5_log_now_u32("[AW9523] NC P0_1 BUS_OUT_EN 後=", b1_1);
		m5_log_now_u32("[AW9523] NC P0_5 USB_OTG_EN 前=", b5_0);
		m5_log_now_u32("[AW9523] NC P0_5 USB_OTG_EN 後=", b5_1);
		/*  「カメラ RST / LCD RST を書いていない」ことを**実測で示す**。
		 *  許可表が `port==0` を要求するので構造的に書けないが、
		 *  示せるものを示さないでおく理由が無い（p35 の指摘）。 */
		m5_log_now_u32("[AW9523] 書込み後 OUT P1(0x03)（カメラ/LCD RST を含む）=",
					   (unsigned int) r1[3]);
		m5_log_now_u32("[AW9523] 同 書込み前=", (unsigned int) r0[3]);
		m5_log_now((r0[3] == r1[3])
				   ? "[AW9523] OUT P1 は書込み前後で不変（カメラ/LCD RST に触れていない）"
				   : "[AW9523] OUT P1 が変わった＝許可表が破れている");
		m5_log_now(((b0_0 == b0_1) && (b1_0 == b1_1) && (b5_0 == b5_1)
					&& (r0[3] == r1[3]))
				   ? "[AW9523] VERDICT aw9523nc=PASS_NEIGHBOUR_UNCHANGED "
					 "(触っていないビット（P0_0 タッチRST / P0_1 / P0_5）も "
					 "OUT P1（カメラ/LCD RST）も動いていない＝read-modify-write が正しい)"
				   : "[AW9523] VERDICT aw9523nc=FAIL_CLOBBERED "
					 "(隣のビットを壊した。値は上のログ)");
	}
	m5_log_now("==== [AW9523] END ====");
}
