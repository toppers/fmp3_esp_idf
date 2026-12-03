/*
 *  TOPPERS/FMP3 ESP32-S3 移植 — LTR-553ALS（環境光/近接センサ）最小ドライバ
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
 *  設計メモ（2026-07-22）
 *  ============================================================================
 *
 *  【対象】M5Stack CoreS3 内蔵の LTR-553ALS-WA。I2C 7bit アドレス **0x23 固定**。
 *  実機で ACK を返すことは実測済み（`非公開作業記録/20260722-m5-i2c-sweep/`）。
 *
 *  【なぜ自前で書くか — M5 公式実装を貼らない理由】
 *  M5Stack 自身が `m5stack/M5CoreS3` に `src/utility/LTR5XX.{h,cpp}`（MIT）を公開して
 *  おり、I2C 層は本ポートで動いている `M5.In_I2C.readRegister/writeRegister` の直呼び
 *  なので**そのまま載る**。しかし調査で**欠陥 7 件**が見つかっており、特に
 *    `getAlsValue()` は I2C 失敗を伝える手段が無く、`ltr5xx_read()` の戻り値を見ずに
 *    **未初期化のスタック配列を uint16_t として返す**
 *  ——本プロジェクトが最も厳しく禁じている型（「黙る no-op を作らない」「機能が
 *  無いものは失敗を返す」＝`S2-stubs.md`）そのものである。よって**貼り付けず**、
 *  データシート（LTR-553ALS-WA、41p）から必要最小限を自分で書く。
 *  調査と出典は `非公開作業記録/20260722-m5-ltr553-survey/README.md`。
 *
 *  【この版の範囲＝最小実装】
 *    - チップ ID の照合（positive control）
 *    - ALS を active にして CH0(可視)/CH1(赤外) の**生値**を読む
 *    - gain の設定と読み返し（AC の「値が変化すること」を人手なしで確かめるため）
 *  **近接(PS)・割込み・µT/lux 変換は入れない。**
 *    割込みは m5 構成に `esp_intr_*` が 0 本・`DEF_INH` が 0 個で、audio と同じ壁に
 *    当たる（調査 P-2）。しかも公式 pinmap に LTR の INT 割当が無く配線も不明。
 *
 *  【データシートの罠のうち本実装が踏むもの】
 *    (a) **ALS_PS_STATUS(0x8C) bit7 "Data Valid" は論理が反転**（0=有効/1=無効）
 *    (b) **CH1(赤外)が先**（0x88/0x89）、CH0(可視)が後（0x8A/0x8B）
 *    (c) **0x8B を読むとラッチが解放される**ので、CH1→CH0 の順に読み切ること
 *    (d) データシートは **burst read を規定していない**（auto-increment の記述が
 *        41p 中 0 件）。M5 公式・上流 Arduino は 4 バイト burst しているが、
 *        **この 2 つは独立な証言ではない**（前者は後者の I2C 層差し替え版）。
 *        ⇒ 本実装は**安全側に倒して 1 バイトずつ読む**。burst が使えるかは
 *          実機 AC-6 で別途決着させる（使えれば後で最適化すればよい）。
 *    (e) SW reset(0x80 bit1) は完了すると**自動で 0 に戻る**のでポーリングできる。
 *
 *  【安全性】本ドライバは LTR-553A のみを触る。**AXP2101 等の他デバイスには
 *  一切書き込まない**。
 */

#include <M5Unified.h>

#include <stdint.h>

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);

namespace {

constexpr uint8_t LTR_ADDR            = 0x23;

constexpr uint8_t REG_ALS_CONTR       = 0x80;
constexpr uint8_t REG_ALS_MEAS_RATE   = 0x85;
constexpr uint8_t REG_PART_ID         = 0x86;
constexpr uint8_t REG_MANUFAC_ID      = 0x87;
constexpr uint8_t REG_ALS_DATA_CH1_0  = 0x88;	/* CH1(赤外)が先 */
constexpr uint8_t REG_ALS_DATA_CH1_1  = 0x89;
constexpr uint8_t REG_ALS_DATA_CH0_0  = 0x8A;
constexpr uint8_t REG_ALS_DATA_CH0_1  = 0x8B;	/* ここを読むとラッチ解放 */
constexpr uint8_t REG_ALS_PS_STATUS   = 0x8C;
constexpr uint8_t REG_PS_CONTR        = 0x81;
constexpr uint8_t REG_PS_LED          = 0x82;
constexpr uint8_t REG_PS_N_PULSES     = 0x83;
constexpr uint8_t REG_PS_DATA_0       = 0x8D;
constexpr uint8_t REG_PS_DATA_1       = 0x8E;

constexpr uint8_t EXPECT_PART_ID      = 0x92;	/* LTR-559 も同値。55x までしか特定できない */
constexpr uint8_t EXPECT_MANUFAC_ID   = 0x05;

/*  I2C クロック。M5GFX/M5Unified が内蔵バスで使っている値に合わせる。 */
constexpr uint32_t LTR_I2C_FREQ       = 400000;

/*
 *  1 バイト読み。**失敗を必ず呼び出し元へ伝える**（値だけ返す API を作らない）。
 *  戻り値 true = 成功。false のとき *out は触らない。
 */
bool
ltr_read8(uint8_t reg, uint8_t *out)
{
	/*  `readRegister8()` は使わない：**uint8_t を直接返すので I2C 失敗を
	 *  報告する手段が無い**（M5 公式 LTR ドライバの欠陥と同根。読めなかったのか
	 *  本当に 0 だったのかを呼び出し元が区別できなくなる）。
	 *  bool を返す `readRegister(addr, reg, buf, len, freq)` を使う。 */
	return M5.In_I2C.readRegister(LTR_ADDR, reg, out, 1U, LTR_I2C_FREQ);
}

bool
ltr_write8(uint8_t reg, uint8_t val)
{
	return M5.In_I2C.writeRegister8(LTR_ADDR, reg, val, LTR_I2C_FREQ);
}

}	/* anonymous namespace */

/*
 *  ============================================================================
 *  公開 API（C リンケージ）
 *  ============================================================================
 */
extern "C" {

/*  チップ ID の照合。true = 期待値と一致。 */
bool
m5_ltr553_probe_id(unsigned int *part_id, unsigned int *manufac_id)
{
	uint8_t	pid = 0U, mid = 0U;

	if (!ltr_read8(REG_PART_ID, &pid)) {
		return false;
	}
	if (!ltr_read8(REG_MANUFAC_ID, &mid)) {
		return false;
	}
	if (part_id != nullptr) {
		*part_id = pid;
	}
	if (manufac_id != nullptr) {
		*manufac_id = mid;
	}
	return (pid == EXPECT_PART_ID) && (mid == EXPECT_MANUFAC_ID);
}

/*
 *  ALS を active にして gain を設定する。
 *  gain_code: 0=1X / 1=2X / 2=4X / 3=8X / 6=48X / 7=96X（4,5 は予約＝拒否する）
 */
bool
m5_ltr553_als_enable(unsigned int gain_code)
{
	if ((gain_code > 7U) || (gain_code == 4U) || (gain_code == 5U)) {
		return false;		/*  予約値は黙って通さない */
	}
	/*  bit[4:2]=gain, bit[0]=1(active)。SW reset(bit1) は立てない。 */
	return ltr_write8(REG_ALS_CONTR,
					  static_cast<uint8_t>((gain_code << 2) | 0x01U));
}

/*  ALS_CONTR の読み返し（設定が効いたことの確認用）。 */
bool
m5_ltr553_read_contr(unsigned int *contr)
{
	uint8_t	v = 0U;

	if (!ltr_read8(REG_ALS_CONTR, &v)) {
		return false;
	}
	if (contr != nullptr) {
		*contr = v;
	}
	return true;
}

/*
 *  ALS の生値を読む。
 *    ch0 = 可視光、ch1 = 赤外。**どちらも生 LSB**（lux 変換はしない）。
 *    status = ALS_PS_STATUS(0x8C) の生値。
 *  戻り値 false のとき出力は一切書かない（未初期化値を返さない）。
 */
bool
m5_ltr553_read_als(unsigned int *ch0, unsigned int *ch1, unsigned int *status)
{
	uint8_t	st = 0U;
	uint8_t	c1lo = 0U, c1hi = 0U, c0lo = 0U, c0hi = 0U;

	/*  先に status を読む（データレジスタを読むと data status がクリアされるため）。 */
	if (!ltr_read8(REG_ALS_PS_STATUS, &st)) {
		return false;
	}
	/*  (b)(c) CH1(赤外)から先に、最後に 0x8B を読んでラッチを解放する。
	 *  (d) burst read は使わない（データシートが規定していない）。 */
	if (!ltr_read8(REG_ALS_DATA_CH1_0, &c1lo)) { return false; }
	if (!ltr_read8(REG_ALS_DATA_CH1_1, &c1hi)) { return false; }
	if (!ltr_read8(REG_ALS_DATA_CH0_0, &c0lo)) { return false; }
	if (!ltr_read8(REG_ALS_DATA_CH0_1, &c0hi)) { return false; }

	if (ch1 != nullptr) {
		*ch1 = static_cast<unsigned int>(c1lo) | (static_cast<unsigned int>(c1hi) << 8);
	}
	if (ch0 != nullptr) {
		*ch0 = static_cast<unsigned int>(c0lo) | (static_cast<unsigned int>(c0hi) << 8);
	}
	if (status != nullptr) {
		*status = st;
	}
	return true;
}

/*  ALS_PS_STATUS の bit7（0=有効・1=無効の**反転論理**）を素直な bool にする。 */
bool
m5_ltr553_status_data_valid(unsigned int status)
{
	return (status & 0x80U) == 0U;		/*  反転している */
}

/*
 *  PS（近接）を有効化する。**PS は自前の IR LED を持つ能動センサ**なので、
 *  暗所でも・人が触らなくても値が変化する＝**完全に人手なしで「データ経路が
 *  本物か」を確かめられる**（調査 §5 の提案）。ALS だけでは暗所で 0 のままになり
 *  「暗いのか壊れているのか」を区別できなかった（実機 run 1 の INCONCLUSIVE_DARK）。
 *
 *  led_current_code: 0=5mA / 1=10 / 2=20 / 3=50 / 4-7=100mA
 *  n_pulses: 1〜15（0 は予約＝拒否する）
 */
bool
m5_ltr553_ps_enable(unsigned int led_current_code, unsigned int n_pulses)
{
	if (led_current_code > 7U) {
		return false;
	}
	if ((n_pulses == 0U) || (n_pulses > 15U)) {
		return false;		/*  0 は予約。黙って通さない */
	}
	/*  PS_LED: freq=000(30kHz) / duty=00(25%) / current=code */
	if (!ltr_write8(REG_PS_LED, static_cast<uint8_t>(led_current_code & 0x07U))) {
		return false;
	}
	/*  PS_N_PULSES: 上位ニブルは 0 を書くこと（データシート） */
	if (!ltr_write8(REG_PS_N_PULSES, static_cast<uint8_t>(n_pulses & 0x0FU))) {
		return false;
	}
	/*  PS_CONTR: bit5=飽和インジケータ有効, gain=00(X16), mode=11(active) */
	return ltr_write8(REG_PS_CONTR, static_cast<uint8_t>(0x20U | 0x03U));
}

/*
 *  PS の生値を読む。11bit（下位 8bit ＋ 上位 3bit）＋ 飽和フラグ。
 *  戻り値 false のとき出力は一切書かない。
 */
bool
m5_ltr553_read_ps(unsigned int *ps, unsigned int *saturated)
{
	uint8_t	lo = 0U, hi = 0U;

	if (!ltr_read8(REG_PS_DATA_0, &lo)) { return false; }
	if (!ltr_read8(REG_PS_DATA_1, &hi)) { return false; }

	if (ps != nullptr) {
		*ps = static_cast<unsigned int>(lo)
			| ((static_cast<unsigned int>(hi) & 0x07U) << 8);
	}
	if (saturated != nullptr) {
		*saturated = ((hi & 0x80U) != 0U) ? 1U : 0U;
	}
	return true;
}

/*  ALS_PS_STATUS の bit2（1=NEW data / 0=OLD）。 */
bool
m5_ltr553_status_data_new(unsigned int status)
{
	return (status & 0x04U) != 0U;
}

}	/* extern "C" */
