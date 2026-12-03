/*
 *  Arduino T2 probe — GPIO の判定表を実機で機械可読に出す
 *
 *  正本: 非公開作業記録/20260813-arduino-t2/AC.md（S3・実装前に固定済み）。
 *        LX6 変種は 非公開作業記録/20260813-arduino-lx6/AC.md §1-3・§3。
 *  ピン:
 *    S3 (CoreS3)     : G8/G9（Grove Port B。未使用を grep 全数で確認済み）
 *    LX6 (Core Basic): G16（Grove Port C p1）/ G13（Port E p2）
 *  いずれも**何も挿さっていない前提**——挿さっていると B-3 が歪む。
 *  判定出力は m5_log_now（同期）。後始末に gpio_reset_pin。
 */
#include "../core/Arduino.h"

#include <sdkconfig.h>			/* CONFIG_IDF_TARGET_* （チップ判別） */

/*
 *  ピン選定（LX6）の根拠は LX6 版 AC.md §1-3。要点だけ:
 *    G8/G9 は LX6 では使えない（G8/G9 は内蔵フラッシュ SPI 領域）。
 *    G17/G18 は避ける——m5_route_u0txd_portc() が GPIO_ENABLE_W1TS の
 *    bit17/18 を立てて LOW 駆動にし、かつ m5_gpio_stub.c のコンソール
 *    ガードが 17/18 への破壊的操作を無条件に弾く。
 *    G12(MTDI 起動時電圧選択)・G34-39(入力専用・内部プル無し)・
 *    G2/G5(起動ストラップ) も避ける。
 */
#if defined(CONFIG_IDF_TARGET_ESP32)
#define T2_PIN_A	16		/* Grove Port C p1 */
#define T2_PIN_B	13		/* Port E p2 */
#define T2_LBL_A	"G16"
#define T2_LBL_B	"G13"
#define T2_LBL_HDR	"G16/G13・B3のみG5"
#else
#define T2_PIN_A	8		/* CoreS3 Grove Port B */
#define T2_PIN_B	9
#define T2_LBL_A	"G8"
#define T2_LBL_B	"G9"
#define T2_LBL_HDR	"G8/G9・Port B 開放前提"
#endif

/*
 *  B-3（プル判定）に使えるピンは B-1/B-2 と別に決める必要がある
 *  （2026-08-13・LX6 実測後の補正。正本 非公開作業記録/20260813-arduino-lx6/AC.md §7-1）。
 *
 *  B-1/B-2 は**ピンを駆動して**読み返すので、外部にプル抵抗が居ても通る。
 *  B-3 は**内部プルだけ**で電位が決まることを見るので、開放ピンでなければ
 *  観測できない。M5Stack Core Basic の候補 6 本を実機で掃引した結果
 *  （logs/lx6-diag-run2.txt。IO_MUX 読み戻しつき）:
 *
 *    ピン | PULLUP | PULLDOWN | 追従 | 備考
 *    -----+--------+----------+------+--------------------------------
 *    G2   |   0    |    0     |  no  | 外部が LOW に保持
 *    G5   |   1    |    0     | YES  | 開放（positive control）
 *    G13  |   0    |    0     |  no  | 外部が LOW に保持
 *    G16  |   1    |    1     |  no  | 外部が HIGH に保持
 *    G17  |   0    |    0     |  no  | コンソールガードが操作を弾く（既知）
 *    G26  |   1    |    1     |  no  | 外部が HIGH に保持
 *
 *  IO_MUX は 6 本すべてで期待どおり変化していた（PULLUP=…b00 で FUN_PU、
 *  PULLDOWN=…a80 で FUN_PD。G17 のみガードで不変）＝**ファサードとスタブは
 *  プルを正しく設定できている**。追従しないのは外部の保持による。
 *  ⇒ この板で B-3 を観測できるのは **G5 の 1 本だけ**。S3 は従来どおり 2 本。
 *  **これは判定の弱化である**（AC §7-1 に理由つきで記録した）。
 */
#if defined(CONFIG_IDF_TARGET_ESP32)
static const uint8_t	t2_pull_pins[] = { 5U };
#define T2_PULL_LBL		"G5 の1本のみ（他は外部保持。AC §7-1）"
#else
static const uint8_t	t2_pull_pins[] = { 8U, 9U };
#define T2_PULL_LBL		"G8/G9 の2本"
#endif

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);
extern "C" int gpio_reset_pin(int gpio_num);	/* 実体は m5_gpio_stub.c */

#ifdef M5_ARDUINO_LX6_DIAG
/*
 *  ------------------------------------------------------------------
 *  B-3 FAIL（run1: G16 が PULLUP/PULLDOWN とも 1、G13 がとも 0）の切り分け
 *  ------------------------------------------------------------------
 *  run1 の観測は「プル設定を変えても値が動かない」であって、原因は 2 つに割れる:
 *    (H1) ファサード/スタブがプルを**設定できていない**（レジスタが変わらない）
 *    (H2) レジスタは正しいが、**外部が強く保持している**（配線・実装部品）
 *  判別器: プル設定の**直後に IO_MUX レジスタを読み戻す**。
 *    FUN_PU/FUN_PD が期待どおり変化していれば H1 は消え、H2 が残る。
 *  あわせて複数ピンを掃くことで **positive control**（同じ手順で
 *  「ちゃんと追従するピン」が 1 本でもあるか）を取る——1 本も無ければ
 *  機構そのものが LX6 で壊れている（H1）と言える。
 *
 *  掃く対象は「本構成のどのコードからも参照されない・双方向・プル有り」の
 *  候補に限る。UART0(1/3)・フラッシュ(6-11)・I2C(21/22)・LCD(14/18/19/23/27/32/33)・
 *  SD(4)・スピーカ(25)・M5GO LED(15)・MTDI(12・起動時電圧選択) は触らない。
 *  G17 は m5_gpio_stub.c のコンソールガードが弾く**既知の negative control**
 *  として敢えて含める（弾かれることが見えるべき）。
 */
#include <soc/io_mux_reg.h>
#include <soc/gpio_reg.h>

struct t2_pin_desc {
	int				pin;
	uint32_t		iomux;
	const char		*name;
};

static const struct t2_pin_desc	t2_diag_pins[] = {
	{  2, PERIPHS_IO_MUX_GPIO2_U,  "[ARD-D] G2 " },
	{  5, PERIPHS_IO_MUX_GPIO5_U,  "[ARD-D] G5 " },
	{ 13, PERIPHS_IO_MUX_MTCK_U,   "[ARD-D] G13" },
	{ 16, PERIPHS_IO_MUX_GPIO16_U, "[ARD-D] G16" },
	{ 17, PERIPHS_IO_MUX_GPIO17_U, "[ARD-D] G17(ガード対象)" },
	{ 26, PERIPHS_IO_MUX_GPIO26_U, "[ARD-D] G26" },
};

extern "C" volatile unsigned int m5_gpio_console_guard;

static void
t2_diag_pull_sweep(void)
{
	unsigned int	i;

	m5_log_now("==== [ARD-D] プル掃引（IO_MUX 読み戻しつき）開始 ====");
	m5_log_now("[ARD-D] 読み方: iomux の bit8=FUN_PU / bit7=FUN_PD / bit9=FUN_IE");
	for (i = 0U; i < (sizeof(t2_diag_pins) / sizeof(t2_diag_pins[0])); i++) {
		const struct t2_pin_desc	*d = &t2_diag_pins[i];
		uint32_t	mux_up, mux_dn;
		int			lv_up, lv_dn;
		uint32_t	en;

		pinMode((uint8_t) d->pin, INPUT_PULLUP);
		delay(2);
		mux_up = *(volatile uint32_t *) d->iomux;
		lv_up = digitalRead((uint8_t) d->pin);

		pinMode((uint8_t) d->pin, INPUT_PULLDOWN);
		delay(2);
		mux_dn = *(volatile uint32_t *) d->iomux;
		lv_dn = digitalRead((uint8_t) d->pin);

		en = (*(volatile uint32_t *) GPIO_ENABLE_REG >> d->pin) & 1U;

		m5_log_now(d->name);
		m5_log_now_u32("[ARD-D]   PULLUP   iomux =", mux_up);
		m5_log_now_u32("[ARD-D]   PULLUP   level =", (unsigned int) lv_up);
		m5_log_now_u32("[ARD-D]   PULLDOWN iomux =", mux_dn);
		m5_log_now_u32("[ARD-D]   PULLDOWN level =", (unsigned int) lv_dn);
		m5_log_now_u32("[ARD-D]   GPIO_ENABLE bit=", en);
		m5_log_now_u32("[ARD-D]   追従したか(1=した)=",
					   (unsigned int) ((lv_up == 1 && lv_dn == 0) ? 1 : 0));
		(void) gpio_reset_pin(d->pin);
	}
	m5_log_now_u32("[ARD-D] コンソールガード発火回数（G17 の分）=",
				   m5_gpio_console_guard);
	m5_log_now("==== [ARD-D] プル掃引 終了 ====");
}
#endif /* M5_ARDUINO_LX6_DIAG */

static int t2_fails;

extern "C" void
arduino_t2_probe(void)
{
	t2_fails = 0;
	m5_log_now("==== [ARD] Arduino T2 probe 開始（" T2_LBL_HDR "）====");

#ifdef M5_ARDUINO_LX6_DIAG
	t2_diag_pull_sweep();
#endif

	/*  B-1: 読返し（OUTPUT は入力バッファも有効＝AC の意味論宣言）  */
	pinMode(T2_PIN_A, OUTPUT);
	digitalWrite(T2_PIN_A, HIGH);
	{
		int hi = digitalRead(T2_PIN_A);

		digitalWrite(T2_PIN_A, LOW);
		{
			int lo = digitalRead(T2_PIN_A);

			m5_log_now_u32("[ARD] B1 read-back HIGH=", (unsigned int) hi);
			m5_log_now_u32("[ARD] B1 read-back LOW =", (unsigned int) lo);
			if (hi == HIGH && lo == LOW) {
				m5_log_now("[ARD] VERDICT b1_readback=PASS");
			}
			else {
				m5_log_now("[ARD] VERDICT b1_readback=FAIL");
				t2_fails++;
			}
		}
	}

	/*  B-2: 交差（negative control——読みが定数・別名参照なら必ず落ちる）  */
	pinMode(T2_PIN_B, OUTPUT);
	digitalWrite(T2_PIN_A, HIGH);
	digitalWrite(T2_PIN_B, LOW);
	{
		int a1 = digitalRead(T2_PIN_A), b1 = digitalRead(T2_PIN_B);

		digitalWrite(T2_PIN_A, LOW);
		digitalWrite(T2_PIN_B, HIGH);
		{
			int a2 = digitalRead(T2_PIN_A), b2 = digitalRead(T2_PIN_B);

			m5_log_now_u32("[ARD] B2 phase1 (期待 1,0) " T2_LBL_A "=", (unsigned int) a1);
			m5_log_now_u32("[ARD] B2 phase1          " T2_LBL_B "=", (unsigned int) b1);
			m5_log_now_u32("[ARD] B2 phase2 (期待 0,1) " T2_LBL_A "=", (unsigned int) a2);
			m5_log_now_u32("[ARD] B2 phase2          " T2_LBL_B "=", (unsigned int) b2);
			if (a1 == HIGH && b1 == LOW && a2 == LOW && b2 == HIGH) {
				m5_log_now("[ARD] VERDICT b2_cross=PASS");
			}
			else {
				m5_log_now("[ARD] VERDICT b2_cross=FAIL");
				t2_fails++;
			}
		}
	}

	/*  B-3: プル（**開放ピンのみ**。対象の選定と根拠は上の表／AC §7-1）  */
	{
		unsigned int	i;
		int				ok = 1;

		m5_log_now("[ARD] B3 対象: " T2_PULL_LBL);
		for (i = 0U; i < (sizeof(t2_pull_pins) / sizeof(t2_pull_pins[0])); i++) {
			uint8_t	p = t2_pull_pins[i];
			int		pu, pd;

			pinMode(p, INPUT_PULLUP);
			delay(2);
			pu = digitalRead(p);
			pinMode(p, INPUT_PULLDOWN);
			delay(2);
			pd = digitalRead(p);
			m5_log_now_u32("[ARD] B3 pin                 =", (unsigned int) p);
			m5_log_now_u32("[ARD] B3   PULLUP   (期待 1) =", (unsigned int) pu);
			m5_log_now_u32("[ARD] B3   PULLDOWN (期待 0) =", (unsigned int) pd);
			if (!(pu == HIGH && pd == LOW)) {
				ok = 0;
			}
			(void) gpio_reset_pin((int) p);
		}
		if (ok != 0) {
			m5_log_now("[ARD] VERDICT b3_pull=PASS");
		}
		else {
			m5_log_now("[ARD] VERDICT b3_pull=FAIL (対象ピンに何か挿さっている可能性も疑うこと)");
			t2_fails++;
		}
	}

	/*  後始末（入力+プルアップの既定へ）  */
	(void) gpio_reset_pin(T2_PIN_A);
	(void) gpio_reset_pin(T2_PIN_B);

	if (t2_fails == 0) {
		m5_log_now("[ARD] VERDICT t2=PASS_ALL");
	}
	else {
		m5_log_now_u32("[ARD] VERDICT t2=FAIL n=", (unsigned int) t2_fails);
	}
	m5_log_now("==== [ARD] Arduino T2 probe 終了 ====");
}
