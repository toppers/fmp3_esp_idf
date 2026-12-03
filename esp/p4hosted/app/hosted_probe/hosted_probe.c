/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — esp-hosted vtable 経由の実機 probe（段 7b）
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
 *  何を測るか（判定基準は `非公開作業記録/20260816-p4-7b-hosted/AC.md` §4）
 *  ============================================================================
 *  H2  CMD53 の往復（バイトモード／ブロックモード・DMA・キャッシュ・
 *      64B 整列と 64 ブロック上限の fail-closed）
 *  H3  DAT1 スレーブ割込みが**実際に上がる**こと・取りこぼしが無いこと・
 *      タイムアウト変換が即時 return へ縮退しないこと
 *  H4  **制御メッセージの往復**（`ESP_OPEN_DATA_PATH` を書く → スレーブが
 *      `ESP_PRIV_EVENT_INIT` を返す → ヘッダと TLV を全数解く）
 *      ＝ 出荷ファームとのワイヤ形式互換の白黒
 *  H5  60 秒安定 ＋ 7a の判定の非退行
 *
 *  ============================================================================
 *  本 probe が**言わないこと**
 *  ============================================================================
 *  上流の `sdio_drv.c` / `transport_drv.c` は **1 行もリンクしていない**
 *  （AC §3-2 の scoping 決定）。ここで示すのは
 *  「**上流と同一のヘッダ定義**（レジスタ番地・構造体レイアウト・タグ値）で
 *  組んだホスト側手順が、出荷ファームの C6 に対して成立する」までであって、
 *  「上流ドライバが動く」ではない。Wi-Fi は 7c より後にしか言えない。
 *
 *  ============================================================================
 *  すべての SDIO アクセスは **vtable 経由**（`g_h.funcs->_h_sdio_*`）
 *  ============================================================================
 *  `p4sdio_*` を直接呼べば同じことはできるが、それでは
 *  「vtable の写像が正しい」ことの証拠にならない。本段の主題は写像なので、
 *  **写像を通す**。直接呼ぶのは 7a の非退行確認（H5-d）のときだけ。
 *
 *  出力は同期（`target_fput_log()` 直呼び）。`syslog()` は logtask 経由の
 *  非同期出力なので停止直前の行を取りこぼす——実機診断では信用しない。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "p4sdio_host.h"
#include "p4sdio_board.h"
#include "p4sdio_pins.h"
#include "p4hosted_osi.h"

/*  上流の契約（**無改変で取り込んだヘッダ**。番地も構造体もタグ値もここが正本） */
#include "esp_hosted_header.h"
#include "esp_hosted_interface.h"
#include "esp_hosted_transport.h"
#include "esp_hosted_transport_init.h"
#include "sdio_reg.h"

/*  vtable の契約（H1）。**この TU でも**コンパイルする——検査は多いほど良い
 *  （`p4hosted_osi.c` と 2 箇所で `_Static_assert` が効く）。 */
#include "generated/hosted_vtable_contract.h"

#if defined(P4SHIM_PSRAM)
/*  H2-c2（PSRAM 経路）専用。**この構成だけ** `esp/lib/libpsram.a` を引く
 *  ——AC-I5（`esp/lib/*.a` を 0 本に保つ）は 7b の本体構成の話であり、
 *  この変種は「キャッシュ経路を 2 通り撃つ」ためだけの側実験である。 */
#include "p4shim.h"
#endif

#include "hosted_probe.h"

/*
 *  ----------------------------------------------------------------------------
 *  同期出力（1 行を不可分にする。7a `sdio_probe.c` と同じ作法）
 *  ----------------------------------------------------------------------------
 *  【7a で踏んだ罠・繰り返さない】読み出しを `pbeg()`（＝`loc_cpu()`）の内側で
 *  やってはならない。`loc_mtx()` が `E_CTX` を返して**全部読めなくなり**、
 *  それらしいセンチネルが並ぶ。**読むのはロックの外・印字だけロックの中。**
 */
extern void	target_fput_log(char c);

static void pbeg(void) { (void) loc_cpu(); }
static void ps(const char *s) { while (*s != '\0') { target_fput_log(*s++); } }

static void
pu(uint32_t v)
{
	char	buf[12];
	int		i = 0;

	if (v == 0U) { target_fput_log('0'); return; }
	while ((v != 0U) && (i < 11)) { buf[i++] = (char)('0' + (v % 10U)); v /= 10U; }
	while (i > 0) { target_fput_log(buf[--i]); }
}

static void
px(uint32_t v)
{
	static const char	hex[] = "0123456789abcdef";
	int					i;

	target_fput_log('0'); target_fput_log('x');
	for (i = 28; i >= 0; i -= 4) { target_fput_log(hex[(v >> i) & 0xFU]); }
}

static void
pb(uint8_t b)
{
	static const char	hex[] = "0123456789abcdef";

	target_fput_log(hex[(b >> 4) & 0xFU]);
	target_fput_log(hex[b & 0xFU]);
}

static void pnl(void) { target_fput_log('\n'); (void) unl_cpu(); }
static void pkv(const char *k, uint32_t v) { ps(k); target_fput_log('='); pu(v); target_fput_log(' '); }
static void pkx(const char *k, uint32_t v) { ps(k); target_fput_log('='); px(v); target_fput_log(' '); }

/*
 *  ----------------------------------------------------------------------------
 *  判定（`chk()` が唯一の比較器。H2-0 が同じ比較器をわざと外して落ちることを実演）
 *  ----------------------------------------------------------------------------
 */
static int	n_pass;
static int	n_fail;

static bool chk(uint32_t got, uint32_t want) { return(got == want); }

static void
verdict(const char *name, bool ok)
{
	pbeg();
	ps("HPROBE ");
	ps(name);
	ps(ok ? " PASS" : " FAIL");
	pnl();
	if (ok) { n_pass++; } else { n_fail++; }
}

/*
 *  ----------------------------------------------------------------------------
 *  vtable 経由の薄いラッパ（**必ず `g_h.funcs` を通す**）
 *  ----------------------------------------------------------------------------
 */
static void	*g_ctx;

static int
v_rd_reg(uint32_t reg, uint8_t *p, uint16_t n)
{
	return(g_h.funcs->_h_sdio_read_reg(g_ctx, reg, p, n, true));
}

static int
v_wr_reg(uint32_t reg, uint8_t *p, uint16_t n)
{
	return(g_h.funcs->_h_sdio_write_reg(g_ctx, reg, p, n, true));
}

static int
v_rd_blk(uint32_t reg, uint8_t *p, uint16_t n)
{
	return(g_h.funcs->_h_sdio_read_block(g_ctx, reg, p, n, true));
}

static uint32_t
le32(const uint8_t *p)
{
	return((uint32_t) p[0] | ((uint32_t) p[1] << 8)
		   | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24));
}

/*
 *  ----------------------------------------------------------------------------
 *  H2 で使う書込み可能な窓
 *  ----------------------------------------------------------------------------
 *  `ESP_SLAVE_SCRATCH_REG_9..15`（base+0xA0..0xB8）＝ SDIO 側 func1 の
 *  **0x0A0..0x0BB（28 バイト連続）**。
 *
 *  なぜここが安全か（7a AC §4 T7a-3 に書いた根拠。本段でも同じ）:
 *    (a) 上流 `sdio_drv.c` が使う scratch は `SCRATCH_REG_7`(0x8C = HOST_TO_SLAVE_INTR)
 *        **だけ**（実測 grep）。REG_9 以降は使っていない。
 *    (b) esp-hosted の**スレーブ側**にも `SCRATCH_REG_*` の参照が無い。
 *    (c) IDF はこれらを「shared general purpose register」と呼ぶ。
 *  それでも**元の値を全部保存して復元する**。
 *
 *  【7a との射程の違い】7a は `SCRATCH_REG_7` を「esp-hosted が使う唯一の
 *  scratch なので触らない」として避けた。本段は**そこへ書くことがプロトコル
 *  そのもの**（H4 のトリガ）なので、意図して書く。番地は別（0x08C と 0x0A0）。
 */
#define HP_SCRATCH_BASE		SDIO_REG(ESP_SLAVE_SCRATCH_REG_9)	/* func1 0x0A0 */
#define HP_SCRATCH_LEN		28U

/*  読み取り専用の対照（CCCR/SDIO revision。func0 の 0x00）  */
#define HP_CCCR_REV			0x00U

/*  DMA バッファ（**64B 整列必須**——`p4sdio_read_blocks` は非整列を E_PAR で拒む） */
static uint8_t	hp_buf_a[2048] __attribute__((aligned(64)));
static uint8_t	hp_buf_b[512]  __attribute__((aligned(64)));
/*  わざと 64B 境界から外したビュー（バウンス経路とガードの確認用） */
#define HP_BUF_MISALIGNED	(&hp_buf_b[4])

/*
 *  ============================================================================
 *  H2: CMD53 の往復
 *  ============================================================================
 */
static uint8_t	hp_scratch_orig[HP_SCRATCH_LEN];

static bool
h2_pattern_roundtrip(uint8_t seed, uint16_t len, const char *tag)
{
	uint8_t		want[HP_SCRATCH_LEN];
	uint8_t		got[HP_SCRATCH_LEN];
	uint16_t	i;
	int			rw, rr;
	bool		ok;

	for (i = 0U; i < len; i++) {
		want[i] = (uint8_t)(seed + i);		/*  インクリメント列＝位置ずれも捕まえる  */
		got[i] = 0U;
	}
	rw = v_wr_reg(HP_SCRATCH_BASE, want, len);
	rr = v_rd_reg(HP_SCRATCH_BASE, got, len);

	ok = (rw == RET_OK) && (rr == RET_OK);
	for (i = 0U; i < len; i++) {
		if (!chk(got[i], want[i])) { ok = false; }
	}
	pbeg();
	ps("HPROBE H2 "); ps(tag); target_fput_log(' ');
	pkv("len", len); pkv("wr", (uint32_t)(rw == RET_OK ? 0U : 1U));
	pkv("rd", (uint32_t)(rr == RET_OK ? 0U : 1U));
	ps("first4=");
	for (i = 0U; (i < 4U) && (i < len); i++) { pb(got[i]); }
	pnl();
	return(ok);
}

/*
 *  H2-b: **独立のオラクルで確かめる読み**。
 *
 *  同じ読み取り専用メモリ（func0 の CIS 空間）を
 *    (1) CMD52 で 1 バイトずつ
 *    (2) CMD53（DMA・マルチバイト）でまとめて
 *  読み、**一致すること**を見る。片方が壊れていれば一致しない。
 *  「乱数と一致した」ではなく「**別経路の実測と一致した**」なので、
 *  期待値を自分で作っていない（当てずっぽうの期待値を置かない）。
 */
static bool
h2_cis_cross_check(uint8_t *dst, uint32_t n, const char *tag)
{
	static uint8_t	ref[256];
	uint32_t		cis = 0U;
	uint8_t			v;
	uint32_t		i;
	int				rc;
	bool			ok = true;

	if (n > sizeof(ref)) { n = sizeof(ref); }

	/*  CIS ポインタ（func0 0x09..0x0B）。読むのはロックの外。 */
	for (i = 0U; i < 3U; i++) {
		if (p4sdio_read_reg(0U, 0x09U + i, &v) != E_OK) { return(false); }
		cis |= ((uint32_t) v) << (8U * i);
	}
	if ((cis == 0U) || (cis > 0x1FFFFU)) { return(false); }

	/*  (1) CMD52 で 1 バイトずつ（オラクル）  */
	for (i = 0U; i < n; i++) {
		if (p4sdio_read_reg(0U, cis + i, &ref[i]) != E_OK) { return(false); }
	}
	/*  (2) CMD53 でまとめて（vtable 経由・DMA）。func0 なので p4sdio を直接使う
	 *      ——vtable の SDIO スロットは func1 固定（上流の契約）なので、
	 *      ここだけは写像を通せない。**通せないことを隠さない。** */
	memset(dst, 0xEE, n);
	rc = (int) p4sdio_read_bytes(0U, cis, dst, n, false);

	for (i = 0U; i < n; i++) {
		if (!chk(dst[i], ref[i])) { ok = false; }
	}
	pbeg();
	ps("HPROBE H2 "); ps(tag); target_fput_log(' ');
	pkx("cis", cis); pkv("n", n); pkv("rc", (uint32_t)(-rc));
	ps("cmd53="); for (i = 0U; i < 8U; i++) { pb(dst[i]); }
	ps(" cmd52="); for (i = 0U; i < 8U; i++) { pb(ref[i]); }
	pnl();
	return(ok && (rc == (int) E_OK));
}

/*
 *  ============================================================================
 *  H4: 制御メッセージの往復（プロトコル互換の白黒）
 *  ============================================================================
 *  手順の出典: 上流 `sdio_drv.c`（`sdio_read_task`）と
 *  P4 repo `docs/research/esp_hosted_init_event_recipe.md`。
 *  **番地・構造体・タグ値は上流ヘッダ（無改変で取り込んだもの）から取る。**
 */
#define HP_REG_BUF_LEN		(SDIO_REG(ESP_SLAVE_PACKET_LEN_REG) \
							 - SDIO_REG(ESP_SLAVE_INT_RAW_REG) + 4U)	/* = 20 */
#define HP_PKT_LEN_INDEX	(SDIO_REG(ESP_SLAVE_PACKET_LEN_REG) \
							 - SDIO_REG(ESP_SLAVE_INT_RAW_REG))			/* = 0x10 */

static uint32_t	hp_rx_byte_count;
static uint32_t	hp_n_pkt;
static uint32_t	hp_n_notify;		/* 割込み/先読みで「来た」と判断した回数 */
static uint32_t	hp_n_newpkt;		/* うち NEW_PACKET ビットが立っていた回数 */
static bool		hp_init_seen;
static uint32_t	hp_chip_id = 0xFFFFFFFFU;
static uint32_t	hp_caps = 0xFFFFFFFFU;
static uint32_t	hp_fw_ver;
static bool		hp_fw_ver_seen;
static uint32_t	hp_sdio_mode = 0xFFFFFFFFU;
static uint32_t	hp_n_unknown_tag;
static uint32_t	hp_h2d_sentinel_left = 0xFFFFFFFFU;	/* H2-d: DMA 後に残ったセンチネル数 */
static uint32_t	hp_h2d_total;

/*  スレーブへの割込み（＝ホスト→スレーブの唯一のトリガ経路） */
static int
hp_generate_slave_intr(uint8_t bitpos)
{
	uint8_t	mask = (uint8_t)(1U << bitpos);

	return(v_wr_reg(SDIO_REG(HOST_TO_SLAVE_INTR), &mask, 1U));
}

static uint32_t
hp_len_from_slave(uint32_t raw)
{
	uint32_t	len = raw & (uint32_t) ESP_SLAVE_LEN_MASK;

	if (len >= hp_rx_byte_count) {
		len = (len + (uint32_t) ESP_RX_BYTE_MAX - hp_rx_byte_count)
			  % (uint32_t) ESP_RX_BYTE_MAX;
	}
	else {
		len = ((uint32_t) ESP_RX_BYTE_MAX - hp_rx_byte_count) + len;
	}
	return(len);
}

/*  INIT event の TLV を全数解く。**過不足なく終わること**が判定である。 */
static bool
hp_parse_init_tlv(const uint8_t *pos, uint32_t left)
{
	while (left > 0U) {
		uint8_t		tag, tlen;

		if (left < 2U) {
			pbeg(); ps("HPROBE H4 tlv **truncated** "); pkv("left", left); pnl();
			return(false);
		}
		tag = pos[0];
		tlen = pos[1];
		if ((uint32_t) tlen + 2U > left) {
			pbeg(); ps("HPROBE H4 tlv **overrun** ");
			pkx("tag", tag); pkv("tlen", tlen); pkv("left", left); pnl();
			return(false);
		}
		pbeg();
		ps("HPROBE H4 tlv "); pkx("tag", tag); pkv("len", tlen); ps("val=");
		{
			uint8_t	k;
			for (k = 0U; k < tlen; k++) { pb(pos[2U + k]); }
		}
		pnl();

		switch (tag) {
		case ESP_PRIV_CAPABILITY:
			if (tlen >= 1U) { hp_caps = pos[2]; }
			break;
		case ESP_PRIV_FIRMWARE_CHIP_ID:
			if (tlen >= 1U) { hp_chip_id = pos[2]; }
			break;
		case ESP_PRIV_FIRMWARE_VERSION:
			if (tlen >= 4U) { hp_fw_ver = le32(&pos[2]); hp_fw_ver_seen = true; }
			break;
		case ESP_PRIV_TRANS_SDIO_MODE:
			if (tlen >= 1U) { hp_sdio_mode = pos[2]; }
			break;
		case ESP_PRIV_TEST_RAW_TP:
		case ESP_PRIV_RX_Q_SIZE:
		case ESP_PRIV_TX_Q_SIZE:
		case ESP_PRIV_CAP_EXT:
			break;
		default:
			/*  **知らないタグを黙って捨てない。** 1.4.x 系と 2.12.x 系で
			 *  タグ集合が違うなら、それが 7c の一次材料である。 */
			hp_n_unknown_tag++;
			break;
		}
		pos += (uint32_t) tlen + 2U;
		left -= (uint32_t) tlen + 2U;
	}
	return(true);
}

/*  1 パケット読んで解く。戻り値: true=読めた（中身の種別は問わない） */
static bool
hp_read_one_packet(uint32_t len)
{
	uint32_t					blk_len;
	struct esp_payload_header	hdr;
	uint32_t					off, plen;
	int							rc;
	uint32_t					i;

	/*  ブロック境界へ切上げる（上流 `H_SDIO_RX_BLOCK_ONLY_XFER` と同じ。
	 *  スレーブは 0 で埋めるので、余分は読み捨てて良い）。 */
	blk_len = ((len + (uint32_t) ESP_BLOCK_SIZE - 1U) / (uint32_t) ESP_BLOCK_SIZE)
			  * (uint32_t) ESP_BLOCK_SIZE;
	if (blk_len > sizeof(hp_buf_a)) {
		pbeg(); ps("HPROBE H4 pkt **too long** "); pkv("len", len); pnl();
		return(false);
	}

	/*
	 *  【H2-d: キャッシュ】受信バッファを **CPU で書いて dirty にしてから** DMA する。
	 *  ドライバが読み後の invalidate を怠っていれば、ここで書いたセンチネルが
	 *  そのまま「読めた」ことになる（＝古い値を新しいデータと取り違える）。
	 *  センチネルが残っていないことが、invalidate が効いていることの証拠になる。
	 *  **限界も書く**: これは「invalidate が効いている」ことしか言わない。
	 *  「同期を外すと壊れる」ことは別ビルドを建てないと言えない（AC H2-d の但し書き）。
	 */
	memset(hp_buf_a, 0x5C, blk_len);

	rc = v_rd_blk((uint32_t) ESP_SLAVE_CMD53_END_ADDR - len, hp_buf_a, (uint16_t) blk_len);
	if (rc != RET_OK) {
		pbeg(); ps("HPROBE H4 read_block **fail** "); pkv("rc", (uint32_t)(-rc)); pnl();
		return(false);
	}
	hp_rx_byte_count = (hp_rx_byte_count + len) % (uint32_t) ESP_RX_BYTE_MAX;
	hp_n_pkt++;

	memcpy(&hdr, hp_buf_a, sizeof(hdr));
	off = hdr.offset;
	plen = hdr.len;

	pbeg();
	ps("HPROBE H4 pkt ");
	pkv("n", hp_n_pkt); pkv("rdlen", len); pkv("blk", blk_len);
	pkv("if_type", hdr.if_type); pkv("if_num", hdr.if_num);
	pkv("hlen", plen); pkv("off", off);
	pkx("flags", hdr.flags); pkv("seq", hdr.seq_num);
	pkx("priv_type", hdr.reserved3);
	pnl();
	pbeg();
	ps("HPROBE H4 raw ");
	for (i = 0U; (i < 32U) && (i < blk_len); i++) { pb(hp_buf_a[i]); target_fput_log(' '); }
	pnl();

	/*  H2-d の判定材料: センチネルが残っていないこと（全部 0x5C なら DMA が
	 *  見えていない＝invalidate 漏れ or 転送していない）。
	 *  【限界を書く】これは「invalidate が効いている」ことしか言わない。
	 *  「同期を外すと壊れる」は別ビルドを建てないと言えない（AC H2-d の但し書き）。 */
	{
		uint32_t	n_sentinel = 0U;

		for (i = 0U; i < blk_len; i++) {
			if (hp_buf_a[i] == 0x5CU) { n_sentinel++; }
		}
		pbeg();
		ps("HPROBE H2-d cache "); pkv("sentinel_left", n_sentinel);
		pkv("of", blk_len); pnl();
		hp_h2d_sentinel_left = n_sentinel;
		hp_h2d_total = blk_len;
	}

	if (off != sizeof(struct esp_payload_header)) {
		pbeg(); ps("HPROBE H4 **offset が 12 でない** "); pkv("off", off); pnl();
		return(true);		/* 読めてはいる。整合しないことは呼出し側が判定する */
	}
	if ((uint32_t) off + plen > blk_len) {
		pbeg(); ps("HPROBE H4 **len がバッファを超える** "); pkv("hlen", plen); pnl();
		return(true);
	}

	if (hdr.if_type == (uint8_t) ESP_PRIV_IF) {
		const struct esp_priv_event	*ev =
			(const struct esp_priv_event *)(const void *)(hp_buf_a + off);

		pbeg();
		ps("HPROBE H4 priv "); pkx("event_type", ev->event_type);
		pkv("event_len", ev->event_len); pnl();
		if ((ev->event_type == (uint8_t) ESP_PRIV_EVENT_INIT)
			&& (((uint32_t) ev->event_len + 2U) <= plen)) {
			if (hp_parse_init_tlv(ev->event_data, ev->event_len)) {
				hp_init_seen = true;
			}
		}
	}
	return(true);
}

/*
 *  ============================================================================
 *  probe 本体
 *  ============================================================================
 */
void
hosted_probe_task(EXINF exinf)
{
	int			rc;
	ER			ercd;
	uint8_t		regbuf[HP_REG_BUF_LEN] __attribute__((aligned(64)));
	uint8_t		v, cccr0, cccr1;
	uint32_t	i;
	bool		ok;

	(void) exinf;

	pbeg();
	ps("HPROBE start (段7b: esp-hosted vtable の FMP3 写像)");
	pnl();
	pbeg();
	ps("HPROBE cfg ");
	pkv("nslot", HOSTED_VTABLE_NSLOT);
	pkv("khz", P4SDIO_FREQ_KHZ);
	pkv("slot", P4SDIO_SLOT);
	pkv("waitcap_ms", P4HOSTED_SDIO_WAIT_CAP_MS);
	pkv("reglen", HP_REG_BUF_LEN);
	pkx("scratch", HP_SCRATCH_BASE);
	pnl();

	/*
	 *  ------------------------------------------------------------------------
	 *  H2-0: **比較器の positive control**（最初に撃つ）
	 *  ------------------------------------------------------------------------
	 *  「全部一致」は比較器が壊れていても得られる。同じ `chk()` にわざと外れた
	 *  期待値を渡し、**FAIL が出ること**を先に見せる。
	 */
	verdict("H2-0 checker_detects_mismatch(**FAIL が出るのが正常**)", chk(0xA5U, 0x5AU));
	if (n_fail == 1) {
		/*  期待どおり落ちたので、カウンタを戻して以降の集計を汚さない。 */
		n_fail = 0;
		n_pass++;
		pbeg(); ps("HPROBE H2-0 期待どおり FAIL した（比較器は生きている）"); pnl();
	}
	else {
		pbeg(); ps("HPROBE H2-0 **比較器が壊れている**（外れた期待値で PASS した）"); pnl();
		n_fail++;
	}

	/*  AC-S1 の再演: 触ってはならないビットのガードが生きていること（7a の実装） */
#if P4SDIO_PWR_KIND == P4SDIO_PWR_EXPANDER
	verdict("AC-S1 guard_rejects_pwroff", p4sdio_board_guard_selftest());
#endif

	/*  C6 の電源（7a と同じ手順） */
	rc = p4sdio_board_c6_power(true);
	verdict("H5d-1 power_on_rc0", chk((uint32_t)(rc == 0 ? 1U : 0U), 1U));
#if P4SDIO_PWR_KIND == P4SDIO_PWR_EXPANDER
	verdict("AC-S2 no_other_device", chk(p4sdio_board_n_other_dev, 0U));
#endif
	p4sdio_board_slave_reset();

	/*
	 *  ------------------------------------------------------------------------
	 *  vtable 経由でバス初期化とカード初期化
	 *  ------------------------------------------------------------------------
	 *  ここが「写像が生きている」ことの最初の証拠になる。
	 */
	g_ctx = g_h.funcs->_h_bus_init();
	verdict("H1-r bus_init_via_vtable", g_ctx != NULL);
	if (g_ctx == NULL) { goto summary; }

	rc = g_h.funcs->_h_sdio_card_init(g_ctx, false);
	pbeg();
	ps("HPROBE card_init ");
	pkv("rc", (uint32_t)(-rc)); pkx("r4", p4sdio_r4());
	pkx("rca", (uint32_t) p4sdio_rca()); pkv("clic_line",
		(uint32_t)(p4sdio_clic_line < 0 ? 999 : p4sdio_clic_line));
	pnl();
	verdict("H5d-2 card_init_via_vtable", chk((uint32_t)(rc == RET_OK ? 1U : 0U), 1U));
	if (rc != RET_OK) { goto summary; }

	/*  7a 非退行: R4 の ready ビットと IO 機能数・RCA・FN1 ready  */
	verdict("H5d-3 r4_ready_bit", chk((p4sdio_r4() >> 31) & 1U, 1U));
	verdict("H5d-4 num_io_func", chk((p4sdio_r4() >> 28) & 7U, 2U));
	verdict("H5d-5 rca_nonzero", chk((uint32_t)(p4sdio_rca() != 0U ? 1U : 0U), 1U));
	ercd = p4sdio_read_reg(0U, SD_IO_CCCR_FN_READY, &v);
	verdict("H5d-6 fn1_ready",
			chk((uint32_t)((ercd == E_OK) && ((v & 0x02U) != 0U) ? 1U : 0U), 1U));

	/*
	 *  ------------------------------------------------------------------------
	 *  H2: CMD53 の往復
	 *  ------------------------------------------------------------------------
	 */
	/*  元値を全部保存（復元するため）  */
	ok = (v_rd_reg(HP_SCRATCH_BASE, hp_scratch_orig, HP_SCRATCH_LEN) == RET_OK);
	verdict("H2-s save_scratch_orig", ok);

	/*  読み取り専用の対照（前）  */
	(void) p4sdio_read_reg(0U, HP_CCCR_REV, &cccr0);

	/*  H2-a: バイトモード CMD53。**2 つの値 と 2 つの長さ**  */
	verdict("H2-a1 cmd53_byte_4B_pattern_A5", h2_pattern_roundtrip(0xA5U, 4U, "a1"));
	verdict("H2-a2 cmd53_byte_4B_pattern_5A", h2_pattern_roundtrip(0x5AU, 4U, "a2"));
	verdict("H2-a3 cmd53_byte_20B_pattern_A5", h2_pattern_roundtrip(0xA5U, 20U, "a3"));
	verdict("H2-a4 cmd53_byte_20B_pattern_5A", h2_pattern_roundtrip(0x5AU, 20U, "a4"));

	/*  H2-b: 独立オラクル（CMD52 の 1 バイト読み）との突合  */
	verdict("H2-b1 cmd53_vs_cmd52_aligned",
			h2_cis_cross_check(hp_buf_b, 256U, "b1"));
	/*  H2-c1: **非整列バッファ**（ドライバのバウンス経路を通る）  */
	verdict("H2-c1 cmd53_vs_cmd52_misaligned",
			h2_cis_cross_check(HP_BUF_MISALIGNED, 128U, "c1"));

#if defined(P4SHIM_PSRAM)
	/*
	 *  H2-c2: **PSRAM 上のバッファへ DMA する**（キャッシュ経路を 2 通り撃つ）。
	 *  表示段で `esp_cache_msync` の L2 欠落を踏んだ前例があるので、内部 SRAM
	 *  だけで済ませない。`p4sdio` の同期は CACHE レジスタ直叩きで
	 *  `sync_map = 0x30`（L1D ＋ L2）——それが PSRAM でも効くかを見る。
	 */
	{
		int		psrc = p4shim_psram_init();
		void	*pbuf = (psrc == 0) ? p4shim_psram_alloc(512U, 64U) : NULL;

		pbeg();
		ps("HPROBE H2-c2 psram "); pkv("init_rc", (uint32_t)(psrc == 0 ? 0U : (uint32_t)(-psrc)));
		pkx("buf", (uint32_t) pbuf); pkv("size_mb", p4shim_psram_size >> 20); pnl();
		if (pbuf != NULL) {
			verdict("H2-c2 cmd53_into_psram",
					h2_cis_cross_check((uint8_t *) pbuf, 256U, "c2"));
		}
		else {
			pbeg(); ps("HPROBE H2-c2 SKIP（PSRAM を確保できない）"); pnl();
		}
	}
#else
	pbeg();
	ps("HPROBE H2-c2 SKIP（この構成は PSRAM を立ち上げていない。別ビルドで撃つ）");
	pnl();
#endif

	/*  復元 → 読み返して確かめる  */
	{
		uint8_t	back[HP_SCRATCH_LEN];

		ok = (v_wr_reg(HP_SCRATCH_BASE, hp_scratch_orig, HP_SCRATCH_LEN) == RET_OK);
		ok = ok && (v_rd_reg(HP_SCRATCH_BASE, back, HP_SCRATCH_LEN) == RET_OK);
		for (i = 0U; i < HP_SCRATCH_LEN; i++) {
			if (!chk(back[i], hp_scratch_orig[i])) { ok = false; }
		}
		verdict("H2-r restore_scratch_orig", ok);
	}

	/*  読み取り専用の対照（後）＝書込みが隣へ漏れていない  */
	(void) p4sdio_read_reg(0U, HP_CCCR_REV, &cccr1);
	pbeg(); ps("HPROBE H2 ro-control "); pkx("cccr0", cccr0); pkx("cccr1", cccr1); pnl();
	verdict("H2-ro readonly_reg_unchanged", chk(cccr0, cccr1));

	/*
	 *  H2-e: **fail-closed の positive control**。
	 *  ブロックモードは 64B 整列必須・上限 64 ブロック。どちらも黙って壊れず
	 *  エラーで返ること。ここは vtable ではなく `p4sdio_*` を直接叩く
	 *  （vtable の `read_block` は size が uint16 なので 64 ブロック超を渡せない）。
	 */
	verdict("H2-e1 blocks_reject_misaligned",
			chk((uint32_t)(p4sdio_read_blocks(1U, HP_SCRATCH_BASE,
					HP_BUF_MISALIGNED, 1U, false) == E_PAR ? 1U : 0U), 1U));
	verdict("H2-e2 blocks_reject_over_limit",
			chk((uint32_t)(p4sdio_read_blocks(1U, HP_SCRATCH_BASE,
					hp_buf_a, 65U, false) == E_PAR ? 1U : 0U), 1U));
	verdict("H2-e3 blocks_reject_zero",
			chk((uint32_t)(p4sdio_read_blocks(1U, HP_SCRATCH_BASE,
					hp_buf_a, 0U, false) == E_PAR ? 1U : 0U), 1U));

	/*
	 *  ------------------------------------------------------------------------
	 *  H3-d: タイムアウト変換が即時 return へ縮退しないこと
	 *  ------------------------------------------------------------------------
	 *  代表値を撃って**実際にかかった時間**を測る。
	 *  「0xFFFFFFFF がほぼ 0 に化ける」型（BL-H-7）をここで落とす。
	 */
	{
		static const uint32_t	tv[] = { 0U, 1U, 100U, 0xFFFFFFFFU };
		uint32_t				k;

		for (k = 0U; k < 4U; k++) {
			SYSTIM	t0 = 0, t1 = 0;
			int		r;

			(void) get_tim(&t0);
			r = g_h.funcs->_h_sdio_wait_slave_intr(g_ctx, tv[k]);
			(void) get_tim(&t1);
			pbeg();
			ps("HPROBE H3-d ");
			pkx("ticks", tv[k]); pkv("elapsed_us", (uint32_t)(t1 - t0));
			pkv("rc", (uint32_t)(r == RET_OK ? 0U : 1U));
			pnl();
			if (tv[k] == 0xFFFFFFFFU) {
				/*  上限 100ms へ切られるので、**数十 ms 以上**かかるはず。
				 *  1ms 未満なら「待たずに返った」＝縮退している。 */
				verdict("H3-d forever_does_not_return_immediately",
						chk((uint32_t)(((uint32_t)(t1 - t0)) >= 1000U ? 1U : 0U), 1U));
			}
		}
	}

	/*
	 *  ------------------------------------------------------------------------
	 *  H4: 制御メッセージの往復（**本段の中心**）
	 *  ------------------------------------------------------------------------
	 */
	{
		uint32_t	tries;

		pbeg();
		ps("HPROBE H4 token_rdata_before=");
		{
			uint8_t	t4[4] = { 0, 0, 0, 0 };
			(void) v_rd_reg(SDIO_REG(ESP_SLAVE_TOKEN_RDATA), t4, 4U);
			px(le32(t4));
		}
		pnl();

#if defined(HPROBE_NO_TRIGGER)
		/*
		 *  H4-f（**negative control**・別ビルド）: トリガを書かない。
		 *  これで INIT event が来なければ、「勝手に来ていたのではない」＝
		 *  ホストの書込みが本当にトリガである、と言える。
		 */
		pbeg();
		ps("HPROBE H4-f negative-control: ESP_OPEN_DATA_PATH を**書かない**");
		pnl();
#else
		rc = hp_generate_slave_intr((uint8_t) ESP_OPEN_DATA_PATH);
		pbeg();
		ps("HPROBE H4 trigger ");
		pkx("reg", SDIO_REG(HOST_TO_SLAVE_INTR));
		pkx("bit", (uint32_t) ESP_OPEN_DATA_PATH);
		pkv("rc", (uint32_t)(rc == RET_OK ? 0U : 1U));
		pnl();
		verdict("H4-t trigger_write_ok", chk((uint32_t)(rc == RET_OK ? 1U : 0U), 1U));
#endif

		/*
		 *  出典の記録: INIT event の**直前に毎回** `if_type=3`(SERIAL) が 1 つ来る。
		 *  「最大 8 パケットまでループして拾うのが安全」とあるのでそうする。
		 */
		for (tries = 0U; (tries < 8U) && !hp_init_seen; tries++) {
			uint32_t	intr, lenraw, len;

			/*  **必ず待ちを通す**（H3: DAT1 の経路を実際に走らせる） */
			rc = g_h.funcs->_h_sdio_wait_slave_intr(g_ctx, 0xFFFFFFFFU);
			hp_n_notify++;
			if (rc != RET_OK) {
				pbeg(); ps("HPROBE H4 wait **fail** "); pkv("rc", (uint32_t)(-rc)); pnl();
				break;
			}

			if (v_rd_reg(SDIO_REG(ESP_SLAVE_INT_RAW_REG), regbuf,
						 (uint16_t) HP_REG_BUF_LEN) != RET_OK) {
				pbeg(); ps("HPROBE H4 read_regs **fail**"); pnl();
				break;
			}
			intr = le32(&regbuf[0]);
			lenraw = le32(&regbuf[HP_PKT_LEN_INDEX]);

			pbeg();
			ps("HPROBE H4 poll ");
			pkv("try", tries); pkx("int_raw", intr); pkx("len_raw", lenraw);
			pkv("isr_io", p4sdio_n_isr_io);
			pnl();

			/*  読んだ raw をそのまま書き戻してクリア（上流と同じ） */
			(void) v_wr_reg(SDIO_REG(ESP_SLAVE_INT_CLR_REG), (uint8_t *) &intr, 4U);

			if ((intr & (uint32_t) BIT(SDIO_INT_NEW_PACKET)) == 0U) {
				continue;			/* 新規パケットではない（スロットル等） */
			}
			hp_n_newpkt++;

			len = hp_len_from_slave(lenraw);
			if ((len == 0U) || (len > 4096U)) {
				pbeg(); ps("HPROBE H4 len **out of range** "); pkv("len", len); pnl();
				continue;
			}
			(void) hp_read_one_packet(len);
		}

		pbeg();
		ps("HPROBE H4 summary ");
		pkv("tries", tries); pkv("pkt", hp_n_pkt); pkv("newpkt", hp_n_newpkt);
		pkv("notify", hp_n_notify);
		pkv("init_seen", (uint32_t)(hp_init_seen ? 1U : 0U));
		pnl();
		pbeg();
		ps("HPROBE H4 slave ");
		pkx("chip_id", hp_chip_id); pkx("caps", hp_caps);
		pkv("fw_ver_seen", (uint32_t)(hp_fw_ver_seen ? 1U : 0U));
		pkx("fw_ver", hp_fw_ver);
		pkx("sdio_mode", hp_sdio_mode);
		pkv("unknown_tags", hp_n_unknown_tag);
		pnl();
		if (hp_fw_ver_seen) {
			pbeg();
			ps("HPROBE H4 slave_fw ");
			pkv("major", (hp_fw_ver >> 16) & 0xFFU);
			pkv("minor", (hp_fw_ver >> 8) & 0xFFU);
			pkv("patch", hp_fw_ver & 0xFFU);
			pnl();
		}

#if defined(HPROBE_NO_TRIGGER)
		verdict("H4-f no_init_event_without_trigger",
				chk((uint32_t)(hp_init_seen ? 1U : 0U), 0U));
#else
		verdict("H4-a new_packet_interrupt_raised",
				chk((uint32_t)(hp_n_newpkt > 0U ? 1U : 0U), 1U));
		verdict("H4-c init_event_received",
				chk((uint32_t)(hp_init_seen ? 1U : 0U), 1U));
		verdict("H4-d chip_id_is_c6", chk(hp_chip_id, 0x0DU));

		/*
		 *  H4-e: **往復であることの補強**。スレーブの TX バッファ数
		 *  （`ESP_SLAVE_TOKEN_RDATA`）は、データパスが開いて初めて非 0 になる。
		 *  トリガ前は 0 だったので、ここが非 0 なら
		 *  「ホストが書いた → スレーブが状態を変えた」＝往復である。
		 */
		{
			uint8_t		t4[4] = { 0, 0, 0, 0 };
			uint32_t	tok;

			(void) v_rd_reg(SDIO_REG(ESP_SLAVE_TOKEN_RDATA), t4, 4U);
			tok = le32(t4);
			pbeg(); ps("HPROBE H4 token_rdata_after="); px(tok); pnl();
			verdict("H4-e slave_tx_token_became_nonzero",
					chk((uint32_t)(tok != 0U ? 1U : 0U), 1U));
		}

		/*
		 *  H3-b: **取りこぼしが無い**こと。
		 *  受信し終えたあとにレジスタをもう一度読み、
		 *    (1) NEW_PACKET が立っていない
		 *    (2) 長さカウンタの差分が 0（未読のバイトが残っていない）
		 *  を確かめる。「通知は来たが処理し損ねた分」がここに現れる。
		 */
		{
			uint32_t	intr2, len2;

			if (v_rd_reg(SDIO_REG(ESP_SLAVE_INT_RAW_REG), regbuf,
						 (uint16_t) HP_REG_BUF_LEN) == RET_OK) {
				intr2 = le32(&regbuf[0]);
				len2 = hp_len_from_slave(le32(&regbuf[HP_PKT_LEN_INDEX]));
				pbeg();
				ps("HPROBE H3-b leftover ");
				pkx("int_raw", intr2); pkv("unread", len2); pnl();
				verdict("H3-b no_unread_bytes_left", chk(len2, 0U));
				verdict("H3-b newpacket_bit_cleared",
						chk(intr2 & (uint32_t) BIT(SDIO_INT_NEW_PACKET), 0U));
			}
		}

		/*  H2-d: DMA 後にセンチネルが「全部」残っていないこと（＝転送も
		 *  invalidate も効いている）。読んでいなければ 512/512 になる。 */
		if (hp_h2d_total > 0U) {
			verdict("H2-d cache_invalidate_effective",
					chk((uint32_t)(hp_h2d_sentinel_left < hp_h2d_total ? 1U : 0U), 1U));
		}
#endif
	}

	/*
	 *  ------------------------------------------------------------------------
	 *  H3: DAT1 スレーブ割込み
	 *  ------------------------------------------------------------------------
	 *  `p4sdio_n_isr_io` は **ISR に実際に入った回数**だけを数える
	 *  （先読み fast path で成立した分は含まれない）。
	 *  ⇒ これが 0 より大きければ「DAT1 が実際に上がった」と言える。
	 */
	pbeg();
	ps("HPROBE H3 ");
	pkv("n_isr", p4sdio_n_isr); pkv("n_isr_io", p4sdio_n_isr_io);
	pkv("wait_call", p4hosted_n_wait_call); pkv("wait_ok", p4hosted_n_wait_ok);
	pkv("wait_tmout", p4hosted_n_wait_tmout); pkv("wait_err", p4hosted_n_wait_err);
	pkv("wait_capped", p4hosted_n_wait_capped);
	pkv("event_unwired", p4hosted_n_event_post_unwired);
	pnl();
	verdict("H3-a dat1_interrupt_raised", chk((uint32_t)(p4sdio_n_isr_io > 0U ? 1U : 0U), 1U));
	verdict("H3-b no_wait_error", chk(p4hosted_n_wait_err, 0U));

	/*
	 *  ------------------------------------------------------------------------
	 *  H5: 60 秒安定（0.5 秒ごとに 128 周 = 64 秒。7a と同じ台）
	 *  ------------------------------------------------------------------------
	 */
	{
		uint32_t	bad = 0U;
		uint32_t	loops;

		for (loops = 0U; loops < 128U; loops++) {
			if (!h2_pattern_roundtrip((uint8_t)(0xA5U + loops), 4U, "loop")) { bad++; }
			if (!h2_pattern_roundtrip((uint8_t)(0x5AU + loops), 4U, "loop")) { bad++; }
			if ((loops % 16U) == 0U) {
				pbeg();
				ps("HPROBE alive ");
				pkv("i", loops); pkv("bad", bad);
				pkv("isr", p4sdio_n_isr); pkv("isr_io", p4sdio_n_isr_io);
				pkv("cmd", p4sdio_n_cmd); pkv("cmd_err", p4sdio_n_cmd_err);
				pnl();
			}
			(void) dly_tsk(500U * 1000U);
		}
		verdict("H5-a stable_64s", chk(bad, 0U));

		/*  復元（安定ループで scratch を書き換えたので戻す）  */
		(void) v_wr_reg(HP_SCRATCH_BASE, hp_scratch_orig, HP_SCRATCH_LEN);
	}

summary:
	pbeg();
	ps("HPROBE SUMMARY ");
	pkv("pass", (uint32_t) n_pass); pkv("fail", (uint32_t) n_fail);
	pkv("n_isr", p4sdio_n_isr); pkv("n_isr_io", p4sdio_n_isr_io);
	pkv("n_cmd", p4sdio_n_cmd); pkv("n_cmd_err", p4sdio_n_cmd_err);
	pnl();
	pbeg();
	ps("HPROBE DONE");
	pnl();

	for (;;) {
		(void) dly_tsk(5000U * 1000U);
		pbeg();
		ps("HPROBE idle ");
		pkv("isr", p4sdio_n_isr); pkv("isr_io", p4sdio_n_isr_io);
		pnl();
	}
}
