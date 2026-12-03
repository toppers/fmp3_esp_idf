/*
 *  Arduino T4 probe — Wire/SPI の判定表を実機で機械可読に出す
 *
 *  正本: 非公開作業記録/20260813-arduino-t4/AC.md §3（S3・実装前に固定済み）。
 *        LX6 変種は 非公開作業記録/20260813-arduino-lx6/AC.md §1-3・§1-5〜§1-6・§3・§4。
 *  外部配線なし。チップで違うのは次の 3 点だけ（詳細は LX6 版 AC.md）:
 *
 *   (1) I2C の地図。
 *       S3 : 内蔵バスの既知 9 デバイス（非公開作業記録/20260722-m5-i2c-sweep/）から
 *            AW9523B(0x58, ID レジスタ 0x10 の期待値 0x23) と空き 0x2A。
 *            Port A(port0) は空バスなので W-4 は NACK を見る。
 *       LX6: **Core Basic は Port A と内蔵バスが同一ピン(21/22)** で、
 *            全域掃引の実測でデバイスは **0x75(IP5306) の 1 個だけ**
 *            （非公開作業記録/20260805-dcre-stage7-audio/logs/
 *              runL-lx6-m5-wifi-corebasic.log:435-471、同一個体）。
 *            IP5306 には ID レジスタが無いので W-2 は弱める（AC §4-(1)）。
 *            空バスが存在しないので W-4 は port1 の実在＋判別能力を見る。
 *   (2) SPI のピン。S3=G8(データ)/G9(SCLK)、LX6=G16(データ)/G13(SCLK)。
 *   (3) SPI のホスト。S3=SPI2(FSPI)、LX6=SPI3(VSPI)。これは SPI.cpp が持つ。
 *
 *  前提: 使うポートに何も挿さっていないこと（S 系・B 系が歪む）。
 */
#include "../core/Wire.h"
#include "../core/SPI.h"

#include <sdkconfig.h>			/* CONFIG_IDF_TARGET_* （チップ判別） */

#if defined(CONFIG_IDF_TARGET_ESP32)
/*  ---- LX6 / M5Stack Core Basic ----  */
#define T4_SPI_DATA		16		/* Grove Port C p1（MOSI と MISO を同時配線） */
#define T4_SPI_SCLK		13		/* Port E p2 */
#define T4_SPI_LBL		"G16ループバック(SCLK=G13)"
#define T4_I2C_SDA		21		/* 内蔵バス＝Port A（M5Unified.cpp:122） */
#define T4_I2C_SCL		22
#define T4_I2C_DEV		0x75U	/* IP5306（この個体で唯一 ACK するアドレス） */
#define T4_I2C_EMPTY	0x2AU	/* 掃引で ACK が無かったアドレス */
#else
/*  ---- S3 / CoreS3 ----  */
#define T4_SPI_DATA		8		/* Grove Port B */
#define T4_SPI_SCLK		9
#define T4_SPI_LBL		"G8ループバック"
#define T4_I2C_DEV		0x58U	/* AW9523B */
#define T4_I2C_EMPTY	0x2AU
#endif

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);
extern "C" int gpio_reset_pin(int gpio_num);

#if defined(M5_ARDUINO_T4_DIAG) && defined(CONFIG_IDF_TARGET_ESP32)
#error "M5_ARDUINO_T4_DIAG は S3 専用の切り分け計装（SPI_MS_DLEN_REG/SPI_UPDATE/FSPI* を直に使う）。LX6 で必要になったら LX6 版を別に書くこと。"
#endif

#ifdef M5_ARDUINO_T4_DIAG
/*
 *  S-2 FAIL（run1: 単発 transfer=0x00・buf4=echo）の切り分け計装。
 *  疑い2本:
 *   (a) lgfx readBytes の CMD=USR|UPDATE **同時書き**が S3 でレース
 *       （IDF の正規イディオムは UPDATE→完了待ち→USR の 2 段階。
 *       転送が始まらなければ W0 が無変化＝送信値がそのまま読み戻される
 *       ——buf4 の「echo」はループバック成功ではなくこの artifact の疑い）
 *   (b) G8 の FSPIQ 入力ルーティング不成立（サンプル値が常に 0）
 *  判別器: ポーリング回数（USR が立って落ちるまで）と CMD 読み返し。
 *   回数 0 ＝転送が始まっていない（a）。回数 >0 で結果 0 ＝入力が 0（b）。
 */
#include <soc/spi_reg.h>
#include <soc/gpio_reg.h>
#include <soc/gpio_sig_map.h>

#define T4D_PORT	2	/* SPI2: REG_SPI_BASE(2) */

static void
t4_diag_xfer(const char *tag, uint32_t w0, uint32_t nbits, bool two_stage)
{
	uint32_t	polls = 0U;
	uint32_t	cmd0;

	WRITE_PERI_REG(SPI_W0_REG(T4D_PORT), w0);
	WRITE_PERI_REG(SPI_MS_DLEN_REG(T4D_PORT), nbits - 1U);
	if (two_stage) {
		/*  IDF イディオム: UPDATE を先に打って完了を待ち、それから USR  */
		WRITE_PERI_REG(SPI_CMD_REG(T4D_PORT), SPI_UPDATE);
		while ((READ_PERI_REG(SPI_CMD_REG(T4D_PORT)) & SPI_UPDATE) != 0U) { }
		WRITE_PERI_REG(SPI_CMD_REG(T4D_PORT), SPI_USR);
	}
	else {
		/*  lgfx readBytes と同じ同時書き  */
		WRITE_PERI_REG(SPI_CMD_REG(T4D_PORT), SPI_USR | SPI_UPDATE);
	}
	cmd0 = READ_PERI_REG(SPI_CMD_REG(T4D_PORT));
	while ((READ_PERI_REG(SPI_CMD_REG(T4D_PORT)) & SPI_USR) != 0U) {
		polls++;
	}
	m5_log_now(tag);
	m5_log_now_u32("[ARD-D]   直後CMD(USR=bit24) =", cmd0);
	m5_log_now_u32("[ARD-D]   poll回数           =", polls);
	m5_log_now_u32("[ARD-D]   W0読み戻し         =", READ_PERI_REG(SPI_W0_REG(T4D_PORT)));
}

static void
t4_diag_spi(void)
{
	m5_log_now("==== [ARD-D] T4 SPI 切り分け（G8 ループバック配線で実施）====");
	(void) SPI.begin(9, 8, 8, -1);
	SPI.beginTransaction(SPISettings(1000000U, MSBFIRST, SPI_MODE0));

	/*  配線の実測値（マトリクスが本当に組まれているか）  */
	m5_log_now_u32("[ARD-D] GPIO_ENABLE bit8/9    =",
				   (READ_PERI_REG(GPIO_ENABLE_REG) >> 8) & 0x3U);
	m5_log_now_u32("[ARD-D] FUNC8_OUT_SEL(期待FSPID) =",
				   READ_PERI_REG(GPIO_FUNC8_OUT_SEL_CFG_REG) & 0x1FFU);
	m5_log_now_u32("[ARD-D] FSPIQ_IN_SEL(期待0x80|8) =",
				   READ_PERI_REG(GPIO_FUNC0_IN_SEL_CFG_REG + FSPIQ_IN_IDX * 4U));
	m5_log_now_u32("[ARD-D] FSPID_IN_SEL           =",
				   READ_PERI_REG(GPIO_FUNC0_IN_SEL_CFG_REG + FSPID_IN_IDX * 4U));
	m5_log_now_u32("[ARD-D] SPI_USER               =",
				   READ_PERI_REG(SPI_USER_REG(T4D_PORT)));

	/*  同時書き（lgfx と同型）を 4 連発——レースなら結果が揺れるはず  */
	t4_diag_xfer("[ARD-D] 同時書き #1 (0xA5,8bit)", 0xA5U, 8U, false);
	t4_diag_xfer("[ARD-D] 同時書き #2 (0xA5,8bit)", 0xA5U, 8U, false);
	t4_diag_xfer("[ARD-D] 同時書き #3 (0x5B,8bit)", 0x5BU, 8U, false);
	t4_diag_xfer("[ARD-D] 同時書き #4 (0xDEADBEEF,32bit)", 0xDEADBEEFU, 32U, false);

	/*  2 段階（IDF イディオム）を同数  */
	t4_diag_xfer("[ARD-D] 2段階   #1 (0xA5,8bit)", 0xA5U, 8U, true);
	t4_diag_xfer("[ARD-D] 2段階   #2 (0xA5,8bit)", 0xA5U, 8U, true);
	t4_diag_xfer("[ARD-D] 2段階   #3 (0x5B,8bit)", 0x5BU, 8U, true);
	t4_diag_xfer("[ARD-D] 2段階   #4 (0xDEADBEEF,32bit)", 0xDEADBEEFU, 32U, true);

	SPI.endTransaction();
	SPI.end();
	(void) gpio_reset_pin(8);
	(void) gpio_reset_pin(9);
	m5_log_now("==== [ARD-D] T4 SPI 切り分け 終了 ====");
}
#endif /* M5_ARDUINO_T4_DIAG */

#ifdef M5_ARDUINO_LX6_DIAG
/*
 *  ------------------------------------------------------------------
 *  run1 の T4 の 2 つの異常を切り分ける計装（LX6）
 *  ------------------------------------------------------------------
 *  run1（logs/lx6-probe-run1.txt）で観測されたのは:
 *    (1) `Wire.begin(21,22)` から `[MK] i2c_new_master_bus in` までに
 *        **約 60 秒**かかっている（HB は 10 秒毎＝#0x0a〜#0x46 が挟まる）
 *    (2) W-1（write の ACK）は PASS するのに、W-2（最初の**読み**）から
 *        先の出力が一切無い（HB は出続けているのでカーネルは生きている）
 *  どちらも「どの呼出しで時間を食っているか」が分かれば片が付く。
 *  ⇒ **各呼出しの前後で micros() を採り、経過を同期出力する**。
 *  出力が途切れた行が、そのまま止まっている呼出しである（T4/T5 の
 *  切り分けと同じ型。非公開作業記録/20260813-arduino-t4/AC.md §5）。
 *
 *  micros() は T1 ファサード（arduino/core/arduino_time.c）。この計装は
 *  T1 も併せて有効なビルドでのみ使う（CMake が FATAL で強制する）。
 */
#include "../core/Arduino.h"

static unsigned long	t4_t0;

static void
t4_step_begin(void)
{
	t4_t0 = micros();
}

static void
t4_step_end(const char *tag)
{
	m5_log_now_u32(tag, (unsigned int) (micros() - t4_t0));
}

#define T4_STEP(tag, expr)		do {	\
		t4_step_begin();				\
		expr;							\
		t4_step_end(tag);				\
	} while (0)

static void
t4_diag_i2c_lx6(void)
{
	bool		ok;
	uint8_t		e;
	uint8_t		n;
	int			v;

	m5_log_now("==== [ARD-D] I2C 段階トレース（各行の値は所要 us）開始 ====");
	T4_STEP("[ARD-D] Wire.begin(21,22) us =", ok = Wire.begin(21, 22));
	m5_log_now_u32("[ARD-D]   戻り値(期待1) =", (unsigned int) (ok ? 1 : 0));
	T4_STEP("[ARD-D] setClock(400k) us     =", Wire.setClock(400000U));

	/*  書き（W-1 相当）を段階に割る  */
	T4_STEP("[ARD-D] W1 beginTransmission us =", Wire.beginTransmission(0x75U));
	T4_STEP("[ARD-D] W1 endTransmission us   =", e = Wire.endTransmission());
	m5_log_now_u32("[ARD-D]   W1 戻り値(期待0) =", e);

	/*  読み（W-2 相当）を段階に割る——ここで止まるはず  */
	T4_STEP("[ARD-D] W2 beginTransmission us =", Wire.beginTransmission(0x75U));
	T4_STEP("[ARD-D] W2 write(0x78) us       =", (void) Wire.write(0x78U));
	T4_STEP("[ARD-D] W2 endTransmission(false) us =", e = Wire.endTransmission(false));
	m5_log_now_u32("[ARD-D]   W2 戻り値(期待0) =", e);
	T4_STEP("[ARD-D] W2 requestFrom us       =", n = Wire.requestFrom(0x75U, (uint8_t) 1U));
	m5_log_now_u32("[ARD-D]   W2 n(期待1) =", n);
	T4_STEP("[ARD-D] W2 read us              =", v = Wire.read());
	m5_log_now_u32("[ARD-D]   W2 値 =", (unsigned int) v);

	/*  stop つきの単純読み（repeated-start を使わない経路）も見る  */
	T4_STEP("[ARD-D] W2b requestFrom(stop) us =",
			n = Wire.requestFrom(0x75U, (uint8_t) 1U));
	m5_log_now_u32("[ARD-D]   W2b n =", n);
	m5_log_now("==== [ARD-D] I2C 段階トレース 終了 ====");
}
#endif /* M5_ARDUINO_LX6_DIAG */

static int t4_fails;

static void
t4_verdict(const char *name_pass, const char *name_fail, bool pass)
{
	if (pass) {
		m5_log_now(name_pass);
	}
	else {
		m5_log_now(name_fail);
		t4_fails++;
	}
}

extern "C" void
arduino_t4_probe(void)
{
	t4_fails = 0;
	m5_log_now("==== [ARD] Arduino T4 probe 開始（Wire=内蔵/PortA・SPI=" T4_SPI_LBL "）====");

#ifdef M5_ARDUINO_T4_DIAG
	t4_diag_spi();
#endif
#ifdef M5_ARDUINO_LX6_DIAG
	t4_diag_i2c_lx6();
#endif

#if defined(CONFIG_IDF_TARGET_ESP32)
	/*
	 *  ================= Wire（LX6 / Core Basic） =================
	 *  この板は I2C バスが 1 本しかなく（内蔵バス＝Port A＝G21/G22）、
	 *  port0 と port1 が**同じパッドを取り合う**。GPIO マトリクスの出力選択は
	 *  パッドごとに 1 つなので、後から begin() した側が出力を握る。
	 *  ⇒ **port0 を先に使い切ってから port1 へ移る**（混ぜない）。
	 *  W-1〜W-3 を port0 に置いたのは、M5Unified 自身がこの板で
	 *  in_port = ex_port = I2C_NUM_0 を使うから（M5Unified.cpp:1667-1671）
	 *  ——実績のある側で本体判定を撃ち、実績の無い port1 を W-4 で確かめる。
	 */
	if (!Wire.begin(T4_I2C_SDA, T4_I2C_SCL)) {
		m5_log_now("[ARD] W0 Wire.begin(port0) FAIL（以降の W-1..3 は無効）");
		t4_fails++;
	}
	Wire.setClock(400000U);		/* 既存ドライバと同じ 400kHz */

	/*  W-1: 実在アドレス（IP5306）の ACK  */
	{
		Wire.beginTransmission((uint8_t) T4_I2C_DEV);
		uint8_t e = Wire.endTransmission();

		m5_log_now_u32("[ARD] W1 endTransmission(0x75) (期待0) =", e);
		t4_verdict("[ARD] VERDICT w1_ack=PASS", "[ARD] VERDICT w1_ack=FAIL", e == 0U);
	}

	/*
	 *  W-2: repeated-start つきレジスタ読取。
	 *  IP5306 には ID レジスタが無い（M5Unified 自身も write の ACK でしか
	 *  検出していない）ので、S3 のような「固定バイトとの完全一致」は要求できない。
	 *  代わりに**書込み不要で読める 2 本**から、次の 3 つを要求する（AC §4-(1)）:
	 *    - v78 の上位ニブル ∈ {0x0,0x8,0xC,0xE}
	 *      （IP5306_Class::getBatteryLevel() の値域。0xF が入らないので
	 *        バス無応答の 0xFF を殺し、0x7 が入らないので
	 *        「書いたレジスタ番号を echo する」偽実装も殺す）
	 *    - v70 の bit3 = 1（isCharging() が見るビット。採取中は USB 給電＝VIN 有り。
	 *      これで「常に 0x00 を返す」偽実装を殺す——v78 だけでは殺せない）
	 *    - v78 を 2 回読んで一致（取りこぼし／ランダムを殺す）
	 *  **IP5306 への書込みは行わない**（0x00 は boost/charger 制御＝電源が落ち得る）。
	 */
	{
		uint8_t	e[3];
		uint8_t	n[3];
		int		v[3];
		static const uint8_t	regs[3] = { 0x78U, 0x70U, 0x78U };
		int		i;
		bool	ok = true;

		for (i = 0; i < 3; i++) {
			Wire.beginTransmission((uint8_t) T4_I2C_DEV);
			(void) Wire.write(regs[i]);
			e[i] = Wire.endTransmission(false);	/* stop せず repeated-start へ */
			n[i] = Wire.requestFrom((uint8_t) T4_I2C_DEV, (uint8_t) 1U);
			v[i] = Wire.read();
			if (e[i] != 0U || n[i] != 1U) {
				ok = false;
			}
		}
		m5_log_now_u32("[ARD] W2 reg0x78 1回目 n (期待1) =", n[0]);
		m5_log_now_u32("[ARD] W2 reg0x78 1回目 値        =", (unsigned int) v[0]);
		m5_log_now_u32("[ARD] W2 reg0x70 n (期待1)       =", n[1]);
		m5_log_now_u32("[ARD] W2 reg0x70 値              =", (unsigned int) v[1]);
		m5_log_now_u32("[ARD] W2 reg0x78 2回目 値        =", (unsigned int) v[2]);
		{
			unsigned int	nib = ((unsigned int) v[0]) & 0xF0U;
			bool	nib_ok = (nib == 0x00U || nib == 0x80U ||
							  nib == 0xC0U || nib == 0xE0U);
			bool	chg_ok = (((unsigned int) v[1]) & 0x08U) != 0U;
			bool	stable = (v[0] == v[2]);

			m5_log_now_u32("[ARD] W2 v78 上位ニブル妥当 (期待1) =",
						   (unsigned int) (nib_ok ? 1 : 0));
			m5_log_now_u32("[ARD] W2 v70 bit3=充電中 (期待1)    =",
						   (unsigned int) (chg_ok ? 1 : 0));
			m5_log_now_u32("[ARD] W2 v78 2回一致 (期待1)        =",
						   (unsigned int) (stable ? 1 : 0));
			t4_verdict("[ARD] VERDICT w2_readreg=PASS", "[ARD] VERDICT w2_readreg=FAIL",
					   ok && nib_ok && chg_ok && stable);
		}
	}

	/*  W-3: negative control（掃引で ACK が無かった空きアドレス・port0）  */
	{
		Wire.beginTransmission((uint8_t) T4_I2C_EMPTY);
		uint8_t e = Wire.endTransmission();
		uint8_t n = Wire.requestFrom((uint8_t) T4_I2C_EMPTY, (uint8_t) 1U);

		m5_log_now_u32("[ARD] W3 endTransmission(0x2A) (期待2) =", e);
		m5_log_now_u32("[ARD] W3 requestFrom n (期待0)        =", n);
		t4_verdict("[ARD] VERDICT w3_nack=PASS", "[ARD] VERDICT w3_nack=FAIL",
				   e == 2U && n == 0U);
	}

	/*
	 *  W-4（LX6 変種）: port1 経路の実在確認。
	 *  S3 の「Port A は空バスなので NACK」は Core Basic では原理的に成立しない
	 *  （Port A＝内蔵バス）。代わりに**同じパッドを port1 で叩き直して**
	 *  「実在アドレスで 0・空きアドレスで 2」の 2 点を要求する
	 *  ——両方 0 を返す偽実装も、両方 2 を返す偽実装も殺せる（AC §4-(2)）。
	 *  freq は既定 100kHz のまま（W-1〜W-3 の 400kHz と別経路を踏む）。
	 */
	{
		bool ok = Wire1.begin(T4_I2C_SDA, T4_I2C_SCL);

		Wire1.beginTransmission((uint8_t) T4_I2C_DEV);
		uint8_t e_dev = Wire1.endTransmission();

		Wire1.beginTransmission((uint8_t) T4_I2C_EMPTY);
		uint8_t e_empty = Wire1.endTransmission();

		m5_log_now_u32("[ARD] W4 Wire1.begin(port1) (期待1)     =", ok ? 1U : 0U);
		m5_log_now_u32("[ARD] W4 endTransmission(0x75) (期待0) =", e_dev);
		m5_log_now_u32("[ARD] W4 endTransmission(0x2A) (期待2) =", e_empty);
		t4_verdict("[ARD] VERDICT w4_port1=PASS",
				   "[ARD] VERDICT w4_port1=FAIL",
				   ok && e_dev == 0U && e_empty == 2U);
	}
#else	/* ---- S3 / CoreS3（2026-08-13 に実測 PASS_ALL。無改変） ---- */
	/*  ---- Wire（内蔵バス・既存ドライバと同じ 400kHz） ----  */
	if (!Wire1.begin()) {
		m5_log_now("[ARD] W0 Wire1.begin FAIL（以降の W-1..3 は無効）");
		t4_fails++;
	}
	Wire1.setClock(400000U);

	/*  W-1: 実在アドレスの ACK  */
	{
		Wire1.beginTransmission(0x58U);
		uint8_t e = Wire1.endTransmission();

		m5_log_now_u32("[ARD] W1 endTransmission(0x58) (期待0) =", e);
		t4_verdict("[ARD] VERDICT w1_ack=PASS", "[ARD] VERDICT w1_ack=FAIL", e == 0U);
	}

	/*  W-2: repeated-start つきレジスタ読取（既知の中身）  */
	{
		Wire1.beginTransmission(0x58U);
		(void) Wire1.write(0x10U);				/* AW9523 ID レジスタ */
		uint8_t e = Wire1.endTransmission(false);	/* stop せず repeated-start へ */
		uint8_t n = Wire1.requestFrom(0x58U, 1U);
		int v = Wire1.read();

		m5_log_now_u32("[ARD] W2 endTransmission(false) (期待0) =", e);
		m5_log_now_u32("[ARD] W2 requestFrom n (期待1)        =", n);
		m5_log_now_u32("[ARD] W2 ID レジスタ (期待0x23)       =", (unsigned int) v);
		t4_verdict("[ARD] VERDICT w2_readreg=PASS", "[ARD] VERDICT w2_readreg=FAIL",
				   e == 0U && n == 1U && v == 0x23);
	}

	/*  W-3: negative control（地図に無い空きアドレス）  */
	{
		Wire1.beginTransmission(0x2AU);
		uint8_t e = Wire1.endTransmission();
		uint8_t n = Wire1.requestFrom(0x2AU, 1U);

		m5_log_now_u32("[ARD] W3 endTransmission(0x2A) (期待2) =", e);
		m5_log_now_u32("[ARD] W3 requestFrom n (期待0)        =", n);
		t4_verdict("[ARD] VERDICT w3_nack=PASS", "[ARD] VERDICT w3_nack=FAIL",
				   e == 2U && n == 0U);
	}

	/*  W-4: Wire（port0・Port A・空バス・既定 100kHz）  */
	{
		bool ok = Wire.begin();

		Wire.beginTransmission(0x23U);
		uint8_t e = Wire.endTransmission();

		m5_log_now_u32("[ARD] W4 Wire.begin (期待1)            =", ok ? 1U : 0U);
		m5_log_now_u32("[ARD] W4 endTransmission(0x23) (期待2) =", e);
		t4_verdict("[ARD] VERDICT w4_porta=PASS",
				   "[ARD] VERDICT w4_porta=FAIL (Port A に何か挿さっている可能性も疑うこと)",
				   ok && e == 2U);
	}
#endif	/* CONFIG_IDF_TARGET_ESP32 */

	/*  ---- SPI（ピンだけチップで替える。判定は共通） ----  */
	/*  S-1: negative control **先行**——MISO 未配線で echo が成立しないこと。
	 *  （「transfer が引数をそのまま返す」偽実装なら、ここで 3 つとも一致して
	 *  FAIL になる。）  */
	{
		bool began = SPI.begin(T4_SPI_SCLK, -1, T4_SPI_DATA, -1);

		SPI.beginTransaction(SPISettings(1000000U, MSBFIRST, SPI_MODE0));
		uint8_t r1 = SPI.transfer(0xA5U);
		uint8_t r2 = SPI.transfer(0x5BU);
		uint8_t r3 = SPI.transfer(0xC3U);

		SPI.endTransaction();
		SPI.end();
		m5_log_now_u32("[ARD] S1 未配線 transfer(0xA5) =", r1);
		m5_log_now_u32("[ARD] S1 未配線 transfer(0x5B) =", r2);
		m5_log_now_u32("[ARD] S1 未配線 transfer(0xC3) =", r3);
		t4_verdict("[ARD] VERDICT s1_nc=PASS", "[ARD] VERDICT s1_nc=FAIL",
				   began && !(r1 == 0xA5U && r2 == 0x5BU && r3 == 0xC3U));
	}

	/*  S-2: ループバック（MOSI=MISO=データピン）で echo が成立すること  */
	{
		bool began = SPI.begin(T4_SPI_SCLK, T4_SPI_DATA, T4_SPI_DATA, -1);

		SPI.beginTransaction(SPISettings(1000000U, MSBFIRST, SPI_MODE0));
		uint8_t r1 = SPI.transfer(0xA5U);
		uint8_t r2 = SPI.transfer(0x5BU);
		uint8_t r3 = SPI.transfer(0xC3U);
		uint16_t r16 = SPI.transfer16(0xBEEFU);
		uint8_t buf[4] = { 0xDEU, 0xADU, 0xBEU, 0xEFU };

		SPI.transfer(buf, 4U);
		SPI.endTransaction();
		SPI.end();
		m5_log_now_u32("[ARD] S2 loopback transfer(0xA5) (期待0xA5) =", r1);
		m5_log_now_u32("[ARD] S2 loopback transfer(0x5B) (期待0x5B) =", r2);
		m5_log_now_u32("[ARD] S2 loopback transfer(0xC3) (期待0xC3) =", r3);
		m5_log_now_u32("[ARD] S2 loopback transfer16(0xBEEF)       =", r16);
		m5_log_now_u32("[ARD] S2 loopback buf[0..3] (期待DEADBEEF) =",
					   ((unsigned int) buf[0] << 24) | ((unsigned int) buf[1] << 16) |
					   ((unsigned int) buf[2] << 8) | buf[3]);
		t4_verdict("[ARD] VERDICT s2_loopback=PASS", "[ARD] VERDICT s2_loopback=FAIL",
				   began && r1 == 0xA5U && r2 == 0x5BU && r3 == 0xC3U &&
				   r16 == 0xBEEFU &&
				   buf[0] == 0xDEU && buf[1] == 0xADU && buf[2] == 0xBEU && buf[3] == 0xEFU);
	}

	/*  後始末（SPI.end() が reset 済みだが、明示的にもう一度）  */
	(void) gpio_reset_pin(T4_SPI_DATA);
	(void) gpio_reset_pin(T4_SPI_SCLK);

	if (t4_fails == 0) {
		m5_log_now("[ARD] VERDICT t4=PASS_ALL");
	}
	else {
		m5_log_now_u32("[ARD] VERDICT t4=FAIL n=", (unsigned int) t4_fails);
	}
	m5_log_now("==== [ARD] Arduino T4 probe 終了 ====");
}
