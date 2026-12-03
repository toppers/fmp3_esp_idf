/*
 *  TOPPERS/FMP3 ESP32-S3 移植 — M5Stack Unit DLight（BH1750FVI 照度センサ）最小ドライバ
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
 *  【対象】M5Stack Unit DLight = ROHM **BH1750FVI**。Grove HY2.0-4P で
 *  CoreS3 の **Port A**（SCL=GPIO1 / SDA=GPIO2、I2C_NUM_0）に挿す。
 *  I2C 7bit アドレスは **0x23**（ADDR ピン Low）。
 *  実機で 0x23 が ACK することは実測済み——掃引が 0x23 と 0x5C の**両方**を
 *  見たうえでの結果である（`非公開作業記録/20260722-ex-i2c-begin/RESULT-portA.md`）。
 *  データシートは ADDR をフロートさせるなと明記しており、どちらに固定されて
 *  いるかは回路図が入手できず未確認だったが、これで決着した。
 *
 *  【前提: 外部バスは begin() を呼ばないと死んでいる】
 *  `M5.Ex_I2C` は `M5.begin()` の中で **`setPort()` しか呼ばれない**
 *  （`M5Unified.cpp:1687`）。`begin()` は `:2672` にあるが
 *  `cfg.external_rtc || cfg.external_imu` の条件付きで、既定はどちらも false。
 *  ⇒ **I2C_EXT0 のペリフェラルクロックが有効化されない。**
 *  実測で `SYSTEM_I2C_EXT0_CLK_EN` が 0→1 になるのを確認済み。
 *
 *  さらに悪いことに `beginTransaction` は `initialized` を**検査しない**
 *  （`common.cpp:1667-1671`。ピンの検証のみ）。クロックが止まったバスへの
 *  書込みは**黙って無効化されるだけでエラーにならない**＝silent failure。
 *  よって本ドライバは `m5_dlight_begin()` でバス初期化を**明示的に行い**、
 *  以降の API は初期化済みかを**自分で検査**する。呼び忘れが 0 lux に化けない
 *  ようにするためである。
 *
 *  【なぜ M5 公式実装を貼らないか】
 *  `m5stack/M5-DLight`（公式、`.h` 51 行＋`.cpp` 71 行）が存在するが使えない:
 *    - `Arduino.h`/`Wire.h`/`pins_arduino.h` を include し、`TwoWire *_wire` を
 *      メンバに持ち `beginTransmission`/`requestFrom` を直接使う。本ポートに
 *      `Wire` は無い（LTR5XX が `M5.In_I2C` 直呼びで「そのまま載る」のとは違う）
 *    - `getLUX()` は `uint16_t` を返し**エラー経路が無い**。`readBytes` は
 *      `void` 返却で `requestFrom` の成否を無視し、`read()` の -1 を切り詰める。
 *      ⇒ **バス断が「0 lux」として読め、暗闇と区別できない。** これは本プロジェクト
 *      が最も厳しく禁じている型（「黙る no-op を作らない」）そのもの
 *    - `return lux / 1.2;` が `uint16_t` 関数の中で**浮動小数除算**をする
 *      ⇒ 呼出し側に不要な `TA_FPU` を要求する
 *    - `setMode()` 後に待たない ⇒ 直後の読出しは未定義
 *  よって貼り付けず、データシートから必要最小限を自分で書く。
 *  調査と出典は `非公開作業記録/20260722-m5-dlight-survey/README.md`。
 *
 *  【BH1750 は普通の I2C デバイスと流儀が違う】
 *  **レジスタアドレスを持たない。**
 *    書込み: ST | addr+W | opcode | SP        （1 バイトのオペコードのみ）
 *    読出し: ST | addr+R | High | Low(NAck) | SP （2 バイトのみ。MSB first）
 *  ⇒ `readRegister`/`writeRegister8` は**使えない**（必ずレジスタバイトを送る）。
 *  `M5.Ex_I2C.start/write/read/stop` の生 API を使う。これらは本ポートで
 *  既にリンク済みであり、**新規未定義シンボルは 0 本**（実測。調査 §1）。
 *
 *  【待ちは typ ではなく max】
 *  データシート電気的特性: tHR typ 120ms / **max 180ms**、tLR typ 16ms / **max 24ms**。
 *  作例自身が "max. 180ms" と書いている。**typ を使うのは潜在バグ。**
 *
 *  【数値の罠】
 *  オペコード `0x23`（ワンタイム L 分解能）は **I2C アドレス 0x23 と数値が衝突**する。
 *  動作上は無害だが、コードを読む人が取り違えるのでここに明記しておく。
 *
 *  【lux 変換】
 *  `lux = raw / 1.2`。1.2 は *Measurement Accuracy* の typ 値（範囲 0.96〜1.44）で
 *  あって厳密な定数ではない。**浮動小数を使わない**ため `raw * 10 / 12` で出す。
 *  厳密さより「FPU を呼び込まないこと」を優先する（上記の公式実装の欠陥を踏まない）。
 *
 *  【この版の範囲＝最小実装】
 *    - バス初期化（Ex_I2C）と初期化済み検査
 *    - Power On / Power Down / Reset
 *    - 連続 H 分解能・L 分解能の設定と raw 読出し
 *    - lux 換算（整数）
 *  MTreg（測定時間）調整・ワンタイムモード・割込みは入れない。
 */

#include <M5Unified.h>

#include <stdint.h>

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);

/*  Unit DLight の I2C アドレス（ADDR=Low。実機実測で確定）。
 *  ADDR=High なら 0x5C になる。掃引で 0x5C が出たらそちらを使うこと。 */
#define DLIGHT_ADDR			0x23U

/*  外部バスの I2C クロック。BH1750 は 400kHz まで可だが、Grove ケーブルの
 *  引き回しを考えて掃引と同じ 100kHz にそろえる。 */
#define DLIGHT_I2C_FREQ		100000U

/*  オペコード（データシート "Instruction Set Architecture"）。
 *  DLIGHT_OP_ONETIME_L(0x23) は I2C アドレス 0x23 と数値が同じ。別物である。 */
#define DLIGHT_OP_POWER_DOWN	0x00U
#define DLIGHT_OP_POWER_ON		0x01U
#define DLIGHT_OP_RESET			0x07U	/* Power Down 中は受け付けない */
#define DLIGHT_OP_CONT_H		0x10U	/* 連続 H 分解能   1   lx */
#define DLIGHT_OP_CONT_H2		0x11U	/* 連続 H 分解能2  0.5 lx */
#define DLIGHT_OP_CONT_L		0x13U	/* 連続 L 分解能   4   lx */

/*  測定完了待ち（typ ではなく max）。 */
#define DLIGHT_WAIT_H_MS		180U
#define DLIGHT_WAIT_L_MS		24U

/*  バス初期化済みフラグ。`beginTransaction` が initialized を見ないので
 *  自前で持つ。これが 0 のまま叩くと silent failure になる。 */
static bool		s_dlight_bus_ready = false;

/*
 *  オペコードを 1 バイト書く（レジスタアドレスは無い）。
 *  戻り値を捨てない。start/write/stop のいずれが落ちても false を返す。
 */
static bool
dlight_write_op(unsigned int addr, unsigned int op)
{
	bool	ok;

	if (!s_dlight_bus_ready) {
		return(false);			/* 初期化前は「成功」を返さない */
	}
	ok = M5.Ex_I2C.start((uint8_t) addr, false, DLIGHT_I2C_FREQ);
	if (ok) {
		ok = M5.Ex_I2C.write((uint8_t) op);
	}
	/*  start が成功していたら stop は必ず打つ（バスを掴んだままにしない）。
	 *  stop の失敗も結果に畳み込む。 */
	if (!M5.Ex_I2C.stop()) {
		ok = false;
	}
	return(ok);
}

/*
 *  測定値を 2 バイト読む（レジスタ指定は無い。MSB first）。
 *  失敗時は *out を触らない。
 */
static bool
dlight_read_raw(unsigned int addr, unsigned int *out)
{
	uint8_t		buf[2];
	bool		ok;

	if (!s_dlight_bus_ready) {
		return(false);
	}
	buf[0] = 0U;
	buf[1] = 0U;
	ok = M5.Ex_I2C.start((uint8_t) addr, true, DLIGHT_I2C_FREQ);
	if (ok) {
		/*  最終バイトは NAck（last_nack=true）。データシートの読出し手順どおり。 */
		ok = M5.Ex_I2C.read(buf, 2U, true);
	}
	if (!M5.Ex_I2C.stop()) {
		ok = false;
	}
	if (ok && (out != NULL)) {
		*out = ((unsigned int) buf[0] << 8) | (unsigned int) buf[1];
	}
	return(ok);
}

extern "C" {

/*
 *  外部 I2C バス（Port A）を初期化する。
 *  これを呼ばないと以降は全て false を返す（0 lux に化けない）。
 */
bool
m5_dlight_begin(void)
{
	bool	rc;

	rc = M5.Ex_I2C.begin();
	s_dlight_bus_ready = rc;
	return(rc);
}

/*  バスが初期化済みか（呼出し側が AC を書くために公開する）。 */
bool
m5_dlight_bus_ready(void)
{
	return(s_dlight_bus_ready);
}

/*
 *  存在確認。アドレスフェーズのみ（データ書込み無し）＝read-only。
 *  `scanID` は 0x23 と 0x5C を区別しないので、呼出し側が両方試すこと。
 */
bool
m5_dlight_probe(unsigned int addr)
{
	if (!s_dlight_bus_ready) {
		return(false);
	}
	return(M5.Ex_I2C.scanID((uint8_t) addr, DLIGHT_I2C_FREQ));
}

bool
m5_dlight_power_on(unsigned int addr)
{
	return(dlight_write_op(addr, DLIGHT_OP_POWER_ON));
}

bool
m5_dlight_power_down(unsigned int addr)
{
	return(dlight_write_op(addr, DLIGHT_OP_POWER_DOWN));
}

/*  Power Down 中は受け付けられない（データシート）。Power On の後に呼ぶこと。 */
bool
m5_dlight_reset(unsigned int addr)
{
	return(dlight_write_op(addr, DLIGHT_OP_RESET));
}

/*
 *  連続測定モードを設定する。
 *    mode 0 = H 分解能(1lx) / 1 = H 分解能2(0.5lx) / 2 = L 分解能(4lx)
 *  モード設定後の待ち時間（max）を *wait_ms に返す。呼出し側はこれだけ待つ。
 *  待たずに読むと未定義（M5 公式実装はここを待っていない）。
 */
bool
m5_dlight_set_mode(unsigned int addr, unsigned int mode, unsigned int *wait_ms)
{
	unsigned int	op;
	unsigned int	wait;

	switch (mode) {
	case 0U:	op = DLIGHT_OP_CONT_H;  wait = DLIGHT_WAIT_H_MS;	break;
	case 1U:	op = DLIGHT_OP_CONT_H2; wait = DLIGHT_WAIT_H_MS;	break;
	case 2U:	op = DLIGHT_OP_CONT_L;  wait = DLIGHT_WAIT_L_MS;	break;
	default:
		return(false);			/* 未知のモードは黙って通さない */
	}
	if (!dlight_write_op(addr, op)) {
		return(false);
	}
	if (wait_ms != NULL) {
		*wait_ms = wait;
	}
	return(true);
}

/*  生値（2 バイト）を読む。失敗時は *raw を触らない。 */
bool
m5_dlight_read_raw(unsigned int addr, unsigned int *raw)
{
	return(dlight_read_raw(addr, raw));
}

/*
 *  raw → lux（整数演算）。
 *  `lux = raw / 1.2` を **raw * 10 / 12** で計算する。浮動小数を使わないのは
 *  呼出し側に不要な `TA_FPU` を要求しないため（M5 公式実装の欠陥を踏まない）。
 *  1.2 は Measurement Accuracy の typ 値（範囲 0.96〜1.44）であって
 *  厳密な定数ではない。この関数の出力を精密値として扱わないこと。
 *
 *  2026-07-24 追記（レビュー Part E-2）: **本関数は mode を見ない。**
 *  BH1750 の換算は H 分解能(mode 0)・L 分解能(mode 2) が `lux = raw / 1.2` で
 *  共通だが、**H 分解能 Mode2(mode 1, 0.5 lx/LSB) だけは `lux = raw / 1.2 / 2`**
 *  である（同じ照度で raw が約 2 倍になる。本ファイル冒頭および
 *  `m5_sensors.cpp:615` の positive control が依拠している性質そのもの）。
 *  ⇒ **mode 1 の raw をこの関数に通すと lux が 2 倍に出る。**
 *
 *  【現用途で実害が無いことの根拠（推測ではなく呼出し側を確認した結果）】
 *  本関数の呼出しはリポジトリ全体で **1 箇所だけ**——`m5_sensors.cpp:592` で、
 *  そこへ渡す `raw_h` は直前の `m5_dlight_set_mode(addr, 0U, ...)`（mode 0）で
 *  取得した値である。mode 1 の読み値 `raw_h2`(`:632`) は **H との比**にしか
 *  使われず、本関数を通っていない（`:639`）。よって現状は誤らない。
 *
 *  【なぜ分岐を入れずに注記に留めたか】
 *  mode を引数に足すと API と唯一の呼出し側を変えることになる一方、
 *  mode 1 を lux へ換算する用途は現状 0 件である。存在しない用途のために
 *  シグネチャを変えるより、**通すと 2 倍になる**という事実をここに残す方が
 *  安全と判断した。mode 1 を lux で読む用途が出たら、そのときに
 *  `mode` 引数（または `_mode2` 版）を足し、ここの注記を消すこと。
 */
unsigned int
m5_dlight_raw_to_lux(unsigned int raw)
{
	return((raw * 10U) / 12U);
}

}	/* extern "C" */
