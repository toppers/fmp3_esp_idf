/*
 *  ============================================================================
 *  microSD の第一歩 — **GPIO35 の二役を調停して、カードに CMD0 を打つ**
 *  ============================================================================
 *  2026-07-26。設計と根拠は `非公開作業記録/20260726-cores3-microsd/README.md`。
 *
 *  【崖の正体】CoreS3 は LCD と microSD が **SCLK(36)/MOSI(37)/MISO(35)** を共有し、
 *  さらに **LCD の D/C も GPIO35** である（M5GFX が自分でそう書いている:
 *  `bus_cfg.pin_dc = GPIO_NUM_35;// MISOとLCD D/CをGPIO35でシェアしている`）。
 *  ⇒ **同じ 1 本が、LCD へは出力(D/C)、SD へは入力(MISO)**。CS を分けるだけでは済まない。
 *
 *  【調停の最小形】LCD の転送が終わった時点で GPIO35 は **D/C 出力**のまま残っている。
 *  SD が MISO を駆動できるようにするには **GPIO35 の出力許可(OE)を落とす**だけでよい
 *  （入力側の結線 `FSPIQ_IN_IDX=102 ← GPIO35` は `spi::init(host,36,35,37,..)` の時点で
 *  既に張られている——これは**推測なので、実際に読んで記録する**）。
 *  ⇒ 手順: **OE を保存 → 落とす → SD と話す → 元に戻す**。
 *
 *  **やらないこと**: ファイルシステム・ブロック読み出し・カードの初期化完了。
 *  ここで確かめるのは **「カードが SPI モードで R1 を返すか」だけ**である。
 *  本セッションは「全 0 を成功と読む」罠を何度も踏んだので、
 *  判定は **0xFF（無応答）と 0x00 を明示的に不合格**にする。
 *
 *  既定 OFF（`A1_M5_SD_PROBE`）。表示を壊す可能性がある操作なので、
 *  **明示的に有効化しない限りビルドに入らない**。
 */
#if defined(M5_SD_PROBE)

#include <M5Unified.h>
#include <stdint.h>

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);
extern "C" void esp_rom_delay_us(uint32_t us);

namespace lgfx { inline namespace v1 { namespace spi {
	void	beginTransaction(int spi_host, uint32_t freq, int spi_mode);
	void	endTransaction(int spi_host);
	void	readBytes(int spi_host, uint8_t *data, size_t len);
	void	writeBytes(int spi_host, const uint8_t *data, size_t len);
}}}

#define SD_SPI_HOST		1			/* SPI2_HOST */
#define PIN_MISO_DC		35
#define PIN_SD_CS		4

/*  GPIO レジスタ（S3）。カメラ／音声の計装で使っている番地と同じ流儀。 */
static volatile uint32_t *const m5sd_en1   = (volatile uint32_t *)(uintptr_t)0x6000402CU;
static volatile uint32_t *const m5sd_out0_set  = (volatile uint32_t *)(uintptr_t)0x60004008U;
static volatile uint32_t *const m5sd_out0_clr  = (volatile uint32_t *)(uintptr_t)0x6000400CU;
static volatile uint32_t *const m5sd_en0   = (volatile uint32_t *)(uintptr_t)0x60004020U;
static volatile uint32_t *const m5sd_insel    = (volatile uint32_t *)(uintptr_t)0x60004154U;

static void
sd_cs(bool high)
{
	if (high) { *m5sd_out0_set = (1U << PIN_SD_CS); }
	else      { *m5sd_out0_clr = (1U << PIN_SD_CS); }
}

/*
 *  CMD0 を 1 回打つ。`arbitrate=true` なら **GPIO35 の OE を落としてから**打ち、
 *  終わったら必ず元へ戻す。`false` なら**何もせずそのまま**打つ。
 *  この 2 通りの差が、そのまま「調停が要るのか／効くのか」の答えになる。
 */
static void
sd_cmd0_once(bool arbitrate, unsigned int *oe_before, int *got, uint8_t *r1)
{
	uint32_t	save_en1;
	uint8_t		resp[8];
	int			i;
	static const uint8_t	dummy[16] = {
		0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,
		0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU };
	uint8_t		cmd0[6] = { 0x40U, 0x00U, 0x00U, 0x00U, 0x00U, 0x95U };

	save_en1 = *m5sd_en1;
	*oe_before = (unsigned int)((save_en1 >> (PIN_MISO_DC - 32)) & 1U);
	if (arbitrate) {
		*m5sd_en1 = save_en1 & ~(1U << (PIN_MISO_DC - 32));
	}
	*m5sd_en0 = *m5sd_en0 | (1U << PIN_SD_CS);

	lgfx::v1::spi::beginTransaction(SD_SPI_HOST, 400000U, 0);
	sd_cs(true);
	lgfx::v1::spi::writeBytes(SD_SPI_HOST, dummy, sizeof(dummy));
	lgfx::v1::spi::writeBytes(SD_SPI_HOST, dummy, sizeof(dummy));
	sd_cs(false);
	lgfx::v1::spi::writeBytes(SD_SPI_HOST, cmd0, sizeof(cmd0));
	for (i = 0; i < 8; i++) { resp[i] = 0xFFU; }
	lgfx::v1::spi::readBytes(SD_SPI_HOST, resp, sizeof(resp));
	sd_cs(true);
	lgfx::v1::spi::endTransaction(SD_SPI_HOST);

	*m5sd_en1 = save_en1;		/* 必ず戻す */

	*got = -1; *r1 = 0xFFU;
	for (i = 0; i < 8; i++) {
		m5_log_now_u32("[SD]     応答バイト=", (unsigned int) resp[i]);
		if ((*got < 0) && (resp[i] != 0xFFU)) { *got = i; *r1 = resp[i]; }
	}
}

/*
 *  段 SD-2（2026-07-26・**p54 で「調停の出番が無かった」と分かったので本番を作る**）:
 *  **LCD 描画の直後**——GPIO35 が D/C 出力として残っている状態——で
 *  「調停なし」と「調停あり」を**同じ run で**打ち比べる。
 *
 *  これは positive control である: 差が出れば調停が効いた証拠、
 *  差が出なければ **そもそも調停は要らなかった**（＝私の心配が空振りだった）。
 *  どちらでも良い。分かることが要る。
 */
extern "C" void m5_sd_probe_after_draw(void);
void
m5_sd_probe_after_draw(void)
{
	unsigned int	oe_noarb = 9U, oe_arb = 9U;
	int				got_noarb = -1, got_arb = -1;
	uint8_t			r1_noarb = 0xFFU, r1_arb = 0xFFU;

	m5_log_now("==== [SD] 段 SD-2: LCD 描画の直後に打つ（調停なし／あり）====");

	/*  ---- (1) LCD へ描いてから、調停**なし**で打つ ---- */
	M5.Display.fillRect(0, 0, 16, 16, 0xF800U);	/* D/C を実際に動かす */
	M5.Display.display();
	m5_log_now("[SD]   (1)調停なし");
	sd_cmd0_once(false, &oe_noarb, &got_noarb, &r1_noarb);
	m5_log_now_u32("[SD]   (1)描画直後の GPIO35 OE（1=出力＝D/C のまま）=", oe_noarb);
	m5_log_now_u32("[SD]   (1)R1（0xFF=無応答）=", (unsigned int) r1_noarb);

	/*  ---- (2) もう一度描いてから、調停**あり**で打つ ---- */
	M5.Display.fillRect(0, 0, 16, 16, 0x001FU);
	M5.Display.display();
	m5_log_now("[SD]   (2)調停あり");
	sd_cmd0_once(true, &oe_arb, &got_arb, &r1_arb);
	m5_log_now_u32("[SD]   (2)描画直後の GPIO35 OE=", oe_arb);
	m5_log_now_u32("[SD]   (2)R1=", (unsigned int) r1_arb);

	/*  ---- 判定 ---- */
	if ((oe_noarb == 0U) && (oe_arb == 0U)) {
		m5_log_now("[SD] VERDICT sdarb=INCONCLUSIVE_OE_ALREADY_LOW "
				   "(描画の直後でも GPIO35 の OE が 0 だった＝**D/C は出力として"
				   "残らない**。調停の出番が作れていない＝試験の不成立。"
				   "私の心配していた状態が、そもそも起きていない可能性がある)");
	}
	else if ((r1_noarb == 0x01U) && (r1_arb == 0x01U)) {
		m5_log_now("[SD] VERDICT sdarb=OBSERVED_NO_ARBITRATION_NEEDED "
				   "(調停なしでも R1=0x01 が返った＝**調停は要らなかった**。"
				   "私の心配は空振り。合否ではなく事実として記録する)");
	}
	else if ((r1_noarb != 0x01U) && (r1_arb == 0x01U)) {
		m5_log_now("[SD] VERDICT sdarb=PASS_ARBITRATION_REQUIRED_AND_WORKS "
				   "(調停なしでは応答せず、調停ありで R1=0x01＝**GPIO35 の二役は"
				   "実在し、OE を落とす調停が効く**。同一 run・同一カードで"
				   "違うのは調停の有無だけ)");
	}
	else {
		/*  ここは `r1_arb != 0x01` と同値である（上の 3 分岐で他は尽きている）。
		 *  初版は更に `else` を足していたが、**論理的に到達不能**だった——
		 *  ELF に文字列が現れないことで気づいた（コンパイラが消していた）。
		 *  本セッションで到達不能分岐を作るのは **4 度目**。分岐を足す前に
		 *  「残りは本当に空か」を数えること。 */
		m5_log_now("[SD] VERDICT sdarb=FAIL_ARBITRATION_INSUFFICIENT "
				   "(調停してもカードが応答しない＝**OE を落とすだけでは足りない**。"
				   "入力側の結線かクロックを疑うこと)");
	}
	m5_log_now("==== [SD] SD-2 END ====");
}

extern "C" void m5_sd_probe(void);
void
m5_sd_probe(void)
{
	uint32_t	save_en1, insel_fspiq;
	uint8_t		r1_cmd0 = 0xFFU, r1_first = 0xFFU;
	int			i, got = -1;
	static const uint8_t	dummy[16] = {
		0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,
		0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU };
	uint8_t		cmd0[6] = { 0x40U, 0x00U, 0x00U, 0x00U, 0x00U, 0x95U };
	uint8_t		resp[8];

	m5_log_now("==== [SD] 段 SD-1: GPIO35 を調停して CMD0 を打つ ====");

	/*  入力側の結線が本当に張られているかを**読んで**記録する（推測しない）。
	 *  `FSPIQ_IN_IDX = 102`（`soc/gpio_sig_map.h`）。下位 6 ビットが選ばれた GPIO 番号。 */
	insel_fspiq = m5sd_insel[102] & 0x3fU;
	m5_log_now_u32("[SD] FSPIQ(102) の入力元 GPIO（期待 35）=", (unsigned int) insel_fspiq);

	save_en1 = *m5sd_en1;
	m5_log_now_u32("[SD] GPIO35 の OE（調停前・1=出力）=",
				   (unsigned int)((save_en1 >> (PIN_MISO_DC - 32)) & 1U));

	/*  ---- 調停: GPIO35 の出力を止める（カードが MISO を駆動できるように） ---- */
	*m5sd_en1 = save_en1 & ~(1U << (PIN_MISO_DC - 32));
	/*  CS(GPIO4) は出力に（M5GFX が既に出力にしているはずだが、確実にする） */
	*m5sd_en0 = *m5sd_en0 | (1U << PIN_SD_CS);

	lgfx::v1::spi::beginTransaction(SD_SPI_HOST, 400000U, 0);
	/*  SD は CS=H のまま 74 クロック以上が要る（規格）。16 バイト×2 で 256 クロック。 */
	sd_cs(true);
	lgfx::v1::spi::writeBytes(SD_SPI_HOST, dummy, sizeof(dummy));
	lgfx::v1::spi::writeBytes(SD_SPI_HOST, dummy, sizeof(dummy));
	/*  ---- CMD0(GO_IDLE_STATE) ---- */
	sd_cs(false);
	lgfx::v1::spi::writeBytes(SD_SPI_HOST, cmd0, sizeof(cmd0));
	for (i = 0; i < 8; i++) { resp[i] = 0xFFU; }
	lgfx::v1::spi::readBytes(SD_SPI_HOST, resp, sizeof(resp));
	sd_cs(true);
	lgfx::v1::spi::endTransaction(SD_SPI_HOST);

	/*  ---- 調停の後始末: **必ず元に戻す**（戻さないと LCD の D/C が死ぬ） ---- */
	*m5sd_en1 = save_en1;
	m5_log_now_u32("[SD] GPIO35 の OE（復帰後・1=出力）=",
				   (unsigned int)((*m5sd_en1 >> (PIN_MISO_DC - 32)) & 1U));

	r1_first = resp[0];
	for (i = 0; i < 8; i++) {
		m5_log_now_u32("[SD]   CMD0 応答バイト=", (unsigned int) resp[i]);
		if ((got < 0) && (resp[i] != 0xFFU)) { got = i; r1_cmd0 = resp[i]; }
	}
	m5_log_now_u32("[SD] 最初の非 0xFF の位置（-1=無し）=", (unsigned int) got);
	m5_log_now_u32("[SD] その値（R1。期待 0x01=idle）=", (unsigned int) r1_cmd0);

	/*  ---- 判定 ----
	 *  0xFF ばかり＝**カードが何も返していない**（線が繋がっていないのと区別できない）。
	 *  0x00 ばかり＝**線が下に張り付いている**疑い。どちらも合格にしない。 */
	if (insel_fspiq != (unsigned int) PIN_MISO_DC) {
		m5_log_now("[SD] VERDICT sdcmd0=INCONCLUSIVE_MISO_NOT_ROUTED "
				   "(FSPIQ の入力元が GPIO35 でない＝そもそも MISO が繋がっていない。"
				   "試験の不成立。推測していた前提が外れたということ)");
	}
	else if (got < 0) {
		m5_log_now("[SD] VERDICT sdcmd0=FAIL_NO_RESPONSE "
				   "(8 バイトすべて 0xFF＝カードが何も返していない。"
				   "調停が効いていないか、カードが SPI モードに入っていない)");
	}
	else if (r1_cmd0 == 0x00U) {
		m5_log_now("[SD] VERDICT sdcmd0=FAIL_LINE_STUCK_LOW "
				   "(応答が 0x00＝線が下に張り付いている疑い。"
				   "R1 の bit7 は必ず 0 だが、0x00 は idle ではない)");
	}
	else if (r1_cmd0 == 0x01U) {
		m5_log_now("[SD] VERDICT sdcmd0=PASS_R1_IDLE "
				   "(CMD0 に R1=0x01(idle) が返った＝**カードが応答している**。"
				   "これはブロック読み出しではない——読めるとは主張しない)");
	}
	else {
		m5_log_now("[SD] VERDICT sdcmd0=OBSERVED_OTHER_R1 "
				   "(0xFF でも 0x00 でもない値が返った＝**何かが応答している**。"
				   "値は上のログ。合否は名乗らない)");
	}
	(void) r1_first;
	m5_log_now("==== [SD] END ====");
}


/*
 *  ============================================================================
 *  段 SD-3: **1 セクタ読む** — CMD8 → ACMD41 → CMD58 → CMD17
 *  ============================================================================
 *  2026-07-26。p54 で CMD0 に R1=0x01 が返り、p55 で **調停は要らない**と分かった
 *  （私の見立ては外れた）。⇒ 残るのは **SD プロトコルそのもの**だけである。
 *
 *  **判定は「読めた」ではない。**本セッションは「全 0 を成功と読む」罠を
 *  何度も踏んでいるので、合格条件を先に決めておく:
 *    **2 回読んで同一** かつ **全 0 でも全 0xFF でもない**こと。
 *  片方だけでは足りない——全 0 のバッファは「2 回読んで同一」を**必ず**満たす。
 */
#define SD_TRY_R1		16		/* R1 を待つ間に読み捨てる最大バイト数 */
/*
 *  読み出しの刻み（2026-07-26・p69 の切り分け用）。
 *  食い違いが**毎回 0x1c4(452)** から始まる。452 は刻み 16 のとき境界に当たる。
 *  ⇒ **刻みを変えて、食い違いの位置が動くかを見る**:
 *   ・動く（新しい刻みの境界へ）… **私の刻み方が原因**
 *   ・動かない（452 のまま）    … **刻みとは無関係**＝カード側かセクタ内の位置の問題
 *  これは「直す」ためではなく「**切り分ける**」ための変更である。
 */
#ifndef SD_CHUNK
/*  24 にした理由（p69 の反省）: **448 を割り切らない**こと。
 *  16 も 32 も 448 を割り切るので、食い違い位置 452 が「動かない」のは自明だった。
 *  24 なら境界は 4,28,52,… となり **452 は境界ではない**。
 *  ⇒ これで初めて「刻みが原因か」を**区別できる**。 */
#define SD_CHUNK		24
#endif

/*
 *  2026-07-26（p56 の失敗を受けて書き直し）:
 *  初版は「1 バイト writeBytes → 1 バイト readBytes」で交換したつもりだったが、
 *  **SPI は全二重**なので `writeBytes` の間に返ってくるバイトは**捨てられる**。
 *  結果 R1 を取り落とし、CMD0 が `0x00` に見えていた（実機 p56 で `FAIL_INIT`）。
 *  ⇒ **SD-1 で実際に成功した形**——`writeBytes(コマンド6バイト)` のあと
 *  **`readBytes(n)` でまとめて読み、最初の bit7=0 を R1 とする**——に揃える。
 *  「うまくいった形が既にあるのに、別の書き方を新しく作った」のが誤りだった。
 */
static void
sd_read_n(uint8_t *p, int n)
{
	int	i;

	for (i = 0; i < n; i++) { p[i] = 0xFFU; }
	lgfx::v1::spi::readBytes(SD_SPI_HOST, p, (size_t) n);
}

/*  コマンドを送って R1 を待つ。0xFF なら「返ってこなかった」。
 *  `extra` には R1 の**次**から nextra バイトを入れる（R3/R7 の 4 バイト用）。 */
static uint8_t
sd_cmd(uint8_t cmd, uint32_t arg, uint8_t crc, uint8_t *extra, int nextra)
{
	uint8_t	buf[6];
	uint8_t	rx[24];
	int		i, k = -1;

	buf[0] = (uint8_t)(0x40U | cmd);
	buf[1] = (uint8_t)(arg >> 24); buf[2] = (uint8_t)(arg >> 16);
	buf[3] = (uint8_t)(arg >> 8);  buf[4] = (uint8_t)(arg);
	buf[5] = crc;
	lgfx::v1::spi::writeBytes(SD_SPI_HOST, buf, sizeof(buf));

	/*
	 *  2026-07-26（p56→p58→p59 で三転した末の形）:
	 *  実測で分かった性質:
	 *   ・`readBytes(1)` を並べると **R1 が取れない**（p56・p59 とも CMD0 が 0x00 に見えた）
	 *   ・`readBytes(8)`（まとめ読み）は**取れる**（p54 の PASS_R1_IDLE がこの形）
	 *   ・ただし `readBytes(24)` は**読みすぎて CMD17 のデータトークンを食う**（p58）
	 *  ⇒ **まとめ読みにする。ただし 8 バイトまで。**
	 *  R3/R7 の 4 バイトは R1 の直後に続くので**同じ 8 バイトの中から取る**。
	 *  CMD17 のトークンは実測で 186 バイト目だったので、8 バイトなら食わない。
	 */
	sd_read_n(rx, 8);
	for (i = 0; i < 8; i++) {
		if ((rx[i] & 0x80U) == 0U) { k = i; break; }
	}
	if (k < 0) { return(0xFFU); }
	for (i = 0; i < nextra; i++) {
		int	j = k + 1 + i;
		extra[i] = (j < 8) ? rx[j] : 0xFFU;
	}
	return(rx[k]);
}

extern "C" void m5_sd_read_sector(void);
void
m5_sd_read_sector(void)
{
	static uint8_t	sec_a[512], sec_b[512];
	/*  2026-07-26（p63 の訂正を受けて）: **1 run の中で 5 回読む**。
	 *  n=1 の PASS で A へ上げて次の run で落ちた——実機 run を増やすより
	 *  **同一 run 内で繰り返すほうが標本が稼げる**。
	 *  食い違った**位置**も出す（同じ位置なら構造的・散らばるなら信号品質）。 */
	static int		nread_ok = 0, nread_same = 0, first_diff_off = -1;
	uint32_t		save_en1;
	uint8_t			r1, ocr[4], r7[4];
	int				i, n41 = 0, tok_a = -1, tok_b = -1;
	int				diff = 0, n00_a = 0, nff_a = 0;
	bool			init_ok = false, hc = false, v2 = false;

	m5_log_now("==== [SD] 段 SD-3: 1 セクタ読む ====");
	save_en1 = *m5sd_en1;
	*m5sd_en0 = *m5sd_en0 | (1U << PIN_SD_CS);
	lgfx::v1::spi::beginTransaction(SD_SPI_HOST, 400000U, 0);

	/*  ---- CMD0 ---- */
	sd_cs(true);
	for (i = 0; i < 2; i++) {
		static const uint8_t d16[16] = {
			0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,
			0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU };
		lgfx::v1::spi::writeBytes(SD_SPI_HOST, d16, sizeof(d16));
	}
	sd_cs(false);
	r1 = sd_cmd(0U, 0U, 0x95U, NULL, 0);
	m5_log_now_u32("[SD] SD-3 CMD0 R1（期待 0x01）=", (unsigned int) r1);

	if (r1 == 0x01U) {
		/*  ---- CMD8: 電圧確認（v2 かどうか） ---- */
		r1 = sd_cmd(8U, 0x000001AAU, 0x87U, r7, 4);
		m5_log_now_u32("[SD] SD-3 CMD8 R1=", (unsigned int) r1);
		m5_log_now_u32("[SD]   CMD8 エコー（期待 0xAA）=", (unsigned int) r7[3]);
		v2 = ((r1 & 0x04U) == 0U) && (r7[3] == 0xAAU);

		/*  ---- ACMD41: 初期化完了まで待つ ---- */
		for (n41 = 0; n41 < 400; n41++) {
			(void) sd_cmd(55U, 0U, 0x65U, NULL, 0);
			r1 = sd_cmd(41U, v2 ? 0x40000000U : 0U, 0x77U, NULL, 0);
			if (r1 == 0x00U) { break; }
			esp_rom_delay_us(2000U);
		}
		m5_log_now_u32("[SD] SD-3 ACMD41 の回数（400=打ち切り）=", (unsigned int) n41);
		m5_log_now_u32("[SD] SD-3 ACMD41 最後の R1（期待 0x00）=", (unsigned int) r1);

		if (r1 == 0x00U) {
			/*  ---- CMD58: OCR（容量種別） ---- */
			r1 = sd_cmd(58U, 0U, 0xFDU, ocr, 4);
			hc = ((ocr[0] & 0x40U) != 0U);
			m5_log_now_u32("[SD] SD-3 CMD58 R1=", (unsigned int) r1);
			m5_log_now_u32("[SD]   OCR[0]（bit6=CCS。1=SDHC/ブロック番地）=",
						   (unsigned int) ocr[0]);
			init_ok = (r1 == 0x00U);
		}
	}

	/*
	 *  2026-07-26（p66/p67 の解析）: 食い違いは**毎回 0x1c4(452) から**始まる。
	 *  `head=4` のとき 452 = 4 + 28×16 ＝ **ちょうど 16 バイト読みの境界**である。
	 *  ⇒ **特定のチャンク 1 つが化けている**＝乱数的な信号劣化ではなく、
	 *  **転送の途中に何かが割り込んでいる**筋が濃い（本コードは割込み許可のまま
	 *  タスク文脈で走っている）。
	 *  割込みを止めるのは駄目である——400kHz で 512 バイトは約 10ms かかり、
	 *  **tick を潰す**。⇒ **代わりに転送を速くして窓を縮める。**
	 *  SD は初期化後 25MHz まで許されるので、**4MHz** へ上げる（10 倍速＝窓は 1/10）。
	 *  これは仮説の検証である: 速くして頻度が下がるなら「割り込まれている」が裏づく。
	 */
	/*
	 *  実測で**否定された**（p68）: 4MHz へ上げたら `FAIL_NO_DATA_TOKEN` になり、
	 *  **データトークンすら来なくなった**（2 run とも）。
	 *  ⇒ 「転送を速くして割込みの窓を縮める」という仮説は**支持されなかった**。
	 *  むしろ**この SPI 経路は 4MHz に耐えない**。⇒ **400kHz のまま**にする。
	 *  仮説は外れたが、**外れたと分かったこと自体が成果**である
	 *  （次の人が同じ手を試さずに済む）。
	 */

	/*  ---- CMD17 ×2（同じセクタ 0 を 2 回） ---- */
	if (init_ok) {
		uint8_t	*bufs[2] = { sec_a, sec_b };
		int		*toks[2] = { &tok_a, &tok_b };
		int		k;

		for (k = 0; k < 2; k++) {
			int		w;

			for (i = 0; i < 512; i++) { bufs[k][i] = 0U; }
			/*
			 *  2 回目の CMD17 が -2（R1 が取れない）で落ちていた（p61）。
			 *  SD は**コマンドとコマンドの間に、CS を上げた状態で 8 クロック以上**
			 *  必要である（規格）。1 回目のデータ転送直後にそのまま次のコマンドを
			 *  打っていたので、カードがまだ前の転送の後始末をしていた。
			 *  ⇒ **CS を上げて 16 バイト空回しし、また下げる。**
			 *  これは「2 回読んで比べる」という**判定の要求**から必要になったもので、
			 *  1 回だけ読むなら気づかなかった。判定を厳しくした効果である。
			 */
			/*
			 *  2026-07-26（p64 の切り分け）: **(a) だけが仲間外れ**だった。
			 *  5 標本のうち (b) と追加 3 回は互いに揃い、**どれも (a) と
			 *  「ちょうど 3 バイト」違い、最初の食い違いは毎回 offset 0x1c4**——
			 *  **乱れではなく構造的**である。
			 *  違いは 1 つだけ: **(a) の前だけ CS 上げの空回しが無かった**
			 *  （`if (k > 0)` にしていた）。
			 *  ⇒ **最初の CMD17 の前にも入れる。** 特別扱いをやめる。
			 *  「1 回目だけ条件を変える」は、そのまま「1 回目だけ壊れる」になる。
			 */
			{
				uint8_t	idle[16];

				sd_cs(true);
				sd_read_n(idle, 16);
				sd_cs(false);
			}
			r1 = sd_cmd(17U, hc ? 0U : 0U, 0xFFU, NULL, 0);	/* セクタ 0 は両方式で 0 */
			if (r1 != 0x00U) { *toks[k] = -2; continue; }
			/*
			 *  データトークン 0xFE を待つ（p57 の欠陥を直した版）。
			 *
			 *  【p57 で何が起きたか】16 バイトずつ読んで 0xFE を探していたが、
			 *  **見つかったチャンクの「残り」＝データ本体の先頭を捨てていた**。
			 *  そのあと `readBytes(512)` を打つので **(16−q−1) バイトずれる**。
			 *  実機 p57: (a) はトークンを 186 バイト目で**見つけていた**のに
			 *  512 バイトすべて 0x00、(b) は `-3`（同期崩れ）。
			 *  ⇒ **1 バイトずつ読む。** 遅いが、ずれない。
			 *  速さより「ずれないこと」を取る——読み出しは**位置がすべて**である。
			 */
			/*
			 *  データトークン 0xFE を待つ（p57・p59 の教訓を両方入れた形）。
			 *  ・`readBytes(1)` は使えない（R1 が取れないのと同じ理由）⇒ **まとめ読み**
			 *  ・**見つかったチャンクの残りは、データ本体の先頭そのもの**である。
			 *    p57 はこれを**捨てて**いたので 512 バイトが丸ごとずれた。
			 *  ⇒ **残りをバッファへ写してから、足りない分だけ追加で読む。**
			 */
			{
				int	head = 0;

				for (w = 0; w < 80; w++) {
					uint8_t	t[16];
					int		q;

					sd_read_n(t, 16);
					for (q = 0; q < 16; q++) {
						if (t[q] == 0xFEU) {
							*toks[k] = w * 16 + q;
							head = 15 - q;			/* トークンの後ろに残っている分 */
							if (head > 0) {
								int	z;
								for (z = 0; z < head; z++) { bufs[k][z] = t[q + 1 + z]; }
							}
							break;
						}
						if (t[q] != 0xFFU) { *toks[k] = -3; break; }
					}
					if (*toks[k] != -1) { break; }
				}
				if (*toks[k] >= 0) {
					/*
					 *  2026-07-26（p60 の観測）: **大きい readBytes が 0 を返す**。
					 *  同じ run の中で、16 バイトの `sd_read_n` は
					 *  **実データ（0xFE や非 0xFF）を確かに捉えている**のに、
					 *  直後の `readBytes(512-head)` は **512 バイトすべて 0x00** だった。
					 *  ⇒ **小さい読み出しは効き、大きい読み出しは効かない。**
					 *  （FIFO 長／DMA 経路の差と思われるが、**断定しない**——
					 *   観測は「大きいと 0 になる」までである。）
					 *  ⇒ **動くと分かっているサイズ（16 バイト）で刻んで読む。**
					 */
					int	off = head;

					while (off < 512) {
						int	n = ((512 - off) < SD_CHUNK) ? (512 - off) : SD_CHUNK;

						sd_read_n(bufs[k] + off, n);
						off += n;
					}
					{ uint8_t crc2[2]; sd_read_n(crc2, 2); }
				}
			}
		}
	}
	/*  ---- 追加で 3 回読み、(a) と比べる（合計 5 標本） ---- */
	if (init_ok && (tok_a >= 0)) {
		int	rep;

		nread_ok = 1; nread_same = 1;
		for (rep = 0; rep < 3; rep++) {
			uint8_t	idle[16];
			int		w2 = -1, head2 = 0, off2, q2, z2, d2 = 0;

			for (i = 0; i < 512; i++) { sec_b[i] = 0U; }
			sd_cs(true); sd_read_n(idle, 16); sd_cs(false);
			r1 = sd_cmd(17U, 0U, 0xFFU, NULL, 0);
			if (r1 != 0x00U) { continue; }
			for (off2 = 0; off2 < 80; off2++) {
				uint8_t	t[16];

				sd_read_n(t, 16);
				for (q2 = 0; q2 < 16; q2++) {
					if (t[q2] == 0xFEU) {
						w2 = 1; head2 = 15 - q2;
						for (z2 = 0; z2 < head2; z2++) { sec_b[z2] = t[q2 + 1 + z2]; }
						break;
					}
					if (t[q2] != 0xFFU) { w2 = -3; break; }
				}
				if (w2 != -1) { break; }
			}
			if (w2 != 1) { continue; }
			{
				int	o = head2;

				while (o < 512) {
					int	n = ((512 - o) < SD_CHUNK) ? (512 - o) : SD_CHUNK;
					sd_read_n(sec_b + o, n);
					o += n;
				}
				{ uint8_t crc2[2]; sd_read_n(crc2, 2); }
			}
			nread_ok++;
			for (i = 0; i < 512; i++) {
				if (sec_a[i] != sec_b[i]) {
					d2++;
					if (first_diff_off < 0) { first_diff_off = i; }
				}
			}
			m5_log_now_u32("[SD]   追加読み: (a) と違うバイト数=", (unsigned int) d2);
			if (d2 == 0) { nread_same++; }
		}
		m5_log_now_u32("[SD] SD-3 読めた回数（5 中）=", (unsigned int) nread_ok);
		m5_log_now_u32("[SD] SD-3 (a) と完全一致した回数=", (unsigned int) nread_same);
		m5_log_now_u32("[SD] SD-3 最初に食い違った位置（-1=無し）=",
					   (unsigned int) first_diff_off);
	}

	sd_cs(true);
	lgfx::v1::spi::endTransaction(SD_SPI_HOST);
	*m5sd_en1 = save_en1;

	for (i = 0; i < 512; i++) {
		if (sec_a[i] != sec_b[i]) { diff++; }
		if (sec_a[i] == 0x00U) { n00_a++; }
		if (sec_a[i] == 0xFFU) { nff_a++; }
	}
	m5_log_now_u32("[SD] SD-3 (a)トークン待ち（-2=CMD17 失敗 -3=異常トークン）=",
				   (unsigned int) tok_a);
	m5_log_now_u32("[SD] SD-3 (b)トークン待ち=", (unsigned int) tok_b);
	m5_log_now_u32("[SD] SD-3 2 回で違うバイト数（0=同一）=", (unsigned int) diff);
	m5_log_now_u32("[SD] SD-3 (a) 0x00 のバイト数（512 中）=", (unsigned int) n00_a);
	m5_log_now_u32("[SD] SD-3 (a) 0xFF のバイト数（512 中）=", (unsigned int) nff_a);
	for (i = 0; i < 8; i++) {
		m5_log_now_u32("[SD]   先頭バイト=", (unsigned int) sec_a[i]);
	}
	m5_log_now_u32("[SD] SD-3 末尾 2 バイト（MBR なら 0x55,0xAA）[510]=",
				   (unsigned int) sec_a[510]);
	m5_log_now_u32("[SD]                                          [511]=",
				   (unsigned int) sec_a[511]);

	/*  ---- 判定 ----
	 *  「2 回同一」だけでは足りない——**全 0 は必ず同一になる**。
	 *  「全 0/全 FF でない」を **AND** で要求する。 */
	if (!init_ok) {
		m5_log_now("[SD] VERDICT sdinit=FAIL_INIT "
				   "(CMD0/CMD8/ACMD41/CMD58 のどこかで落ちた。どこかは上のログ)");
		m5_log_now("[SD] VERDICT sdread=INCONCLUSIVE_NO_INIT "
				   "(初期化が通っていないので読み出しは問えない。試験の不成立)");
	}
	else {
		m5_log_now(hc ? "[SD] VERDICT sdinit=PASS_INIT_SDHC "
						"(CMD58 の CCS=1＝ブロック番地方式。初期化が通った)"
					  : "[SD] VERDICT sdinit=PASS_INIT_SDSC "
						"(CCS=0＝バイト番地方式。初期化が通った)");
		if ((tok_a < 0) || (tok_b < 0)) {
			m5_log_now("[SD] VERDICT sdread=FAIL_NO_DATA_TOKEN "
					   "(データトークン 0xFE が来なかった＝セクタが届いていない)");
		}
		else if ((diff != 0) || (nread_same != nread_ok) || (nread_ok < 4)) {
			m5_log_now("[SD] VERDICT sdread=FAIL_READS_DIFFER "
					   "(同じセクタを繰り返し読んで内容が食い違う、または読めない回が"
					   "ある＝**転送が安定していない**。回数と食い違い位置は上のログ。"
					   "p63 で n=1 の PASS を A の根拠にして間違えたので、"
					   "**5 標本すべて一致**を要求している)");
		}
		else if ((n00_a == 512) || (nff_a == 512)) {
			m5_log_now("[SD] VERDICT sdread=FAIL_ALL_SAME_BYTE "
					   "(512 バイトすべて 0x00 か 0xFF＝**読めたとは言えない**。"
					   "2 回同一なのは当然——**全 0 は必ず同一になる**)");
		}
		else {
			m5_log_now("[SD] VERDICT sdread=PASS_SECTOR_STABLE_AND_VARIED "
					   "(セクタ 0 を 2 回読んで**完全一致**し、かつ**全 0/全 FF では"
					   "ない**＝**中身のあるデータが読めた**。さらに**追加 3 回も (a) と完全一致**"
					   "（計 5 標本）。末尾 0x55,0xAA なら MBR)");
		}
	}
	m5_log_now("==== [SD] SD-3 END ====");
}

#endif /* M5_SD_PROBE */
