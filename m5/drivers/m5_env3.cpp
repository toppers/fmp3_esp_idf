/*
 *  TOPPERS/FMP3 ESP32-S3 移植 — M5Stack Unit ENV III（SHT30 温湿度）最小ドライバ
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
 *  設計メモ（2026-08-01）
 *  ============================================================================
 *
 *  【対象】M5Stack Unit ENV III = Sensirion **SHT30**（温湿度）＋
 *  Bosch(QMP6988相当) 気圧センサの2チップ構成。**本ドライバはSHT30のみ**を
 *  扱う（QMP6988はBMP280類似の多項式キャリブレーション補正が必要で複雑・
 *  実装ミスのリスクが高いため、AC-9判定（実測値の妥当性確認）にはSHT30の
 *  温湿度だけで十分と判断し、初期実装の範囲外とした——ユーザー判断
 *  2026-08-01）。
 *
 *  Grove HY2.0-4P で外部Port A（`M5.Ex_I2C`、CoreS3=I2C_NUM_0、Core Basic=
 *  GPIO21/22）に挿す。DLight（BH1750）と同じバスを共有する
 *  （`m5_dlight.cpp`と同じ設計方針・同じAPIスタイルを踏襲）。
 *
 *  【I2Cアドレス】0x44（ENV III既定。0x45はADDRピン別配線時）。
 *
 *  【コマンド】Clock stretching **disabled**・High repeatability = {0x24,0x00}
 *  を使う（{0x2C,0x06}のclock stretching enabled版もあるが、本ポートの
 *  `M5.Ex_I2C`（m5gfxのレジスタ直叩き実装）がクロックストレッチに対応して
 *  いる保証が無いため、BH1750ドライバと同じ「測定開始→ソフトウェア側で
 *  待つ→別トランザクションで読む」の3段階パターンに合わせられる
 *  disabled版を採用）。
 *
 *  【待ち時間】データシート上 High repeatability の測定時間は max 15ms。
 *  安全側に余裕を見て20msとする（BH1750ドライバの「typではなくmaxを使う」
 *  方針を踏襲）。
 *
 *  【読み取り】6バイト固定（温度MSB, 温度LSB, 温度CRC, 湿度MSB, 湿度LSB,
 *  湿度CRC）。CRCチェックは行わない（BH1750ドライバと同じ簡易方針。
 *  CRC不一致を検出したい場合は将来追加すること）。
 *
 *  【変換式（整数演算・10倍固定小数点で返す）】
 *    温度[℃]×10 = -450 + 1750 * raw_temp / 65535
 *    湿度[%]×10  =        1000 * raw_hum  / 65535
 *  浮動小数を使わないのは BH1750 ドライバと同じ理由（呼出し側に不要な
 *  TA_FPU を要求しないため）。オーバーフロー確認: raw は最大 65535（16bit）
 *  なので 1750*65535 ≒ 1.15e8、int(32bit)の範囲に収まる。
 *  温度は負になり得るため、計算全体を符号付き int で行う。
 */

#include <M5Unified.h>

#include <stdint.h>
#include <string.h>

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);

/*  ENV III(SHT30) の I2C アドレス（既定。0x45版はADDRピン別配線）。 */
#define ENV3_ADDR			0x44U

/*  外部バスの I2C クロック。DLight(BH1750) と同じ 100kHz にそろえる。 */
#define ENV3_I2C_FREQ		100000U

/*  測定コマンド（Clock stretching disabled, High repeatability）。 */
#define ENV3_CMD_MEAS_HI_MSB	0x24U
#define ENV3_CMD_MEAS_HI_LSB	0x00U

/*  測定完了待ち（typ ではなく max。データシート上 High repeatability は
 *  max 15ms。余裕を見て 20ms とする）。 */
#define ENV3_WAIT_MS			20U

/*  バス初期化済みフラグ。m5_dlight.cpp と同じ理由で自前に持つ
 *  （`beginTransaction` が initialized を検査しないため、呼び忘れが
 *  「0」に化けないようにする）。 */
static bool		s_env3_bus_ready = false;

extern "C" {

/*
 *  外部 I2C バス（Port A）を初期化する。DLight と同じバスなので、
 *  `m5_dlight_begin()` が既に呼ばれていても再度呼んで問題ない
 *  （`M5.Ex_I2C.begin()` はべき等——複数ユニットが同じ物理バスを
 *  共有する前提の設計）。
 */
bool
m5_env3_begin(void)
{
	bool	rc;

	rc = M5.Ex_I2C.begin();
	s_env3_bus_ready = rc;
	return(rc);
}

bool
m5_env3_bus_ready(void)
{
	return(s_env3_bus_ready);
}

/*  存在確認。アドレスフェーズのみ（データ書込み無し）＝read-only。 */
bool
m5_env3_probe(void)
{
	if (!s_env3_bus_ready) {
		return(false);
	}
	return(M5.Ex_I2C.scanID((uint8_t) ENV3_ADDR, ENV3_I2C_FREQ));
}

/*
 *  測定開始（2バイトコマンド書込み）。成功したら *wait_ms に
 *  最低待ち時間を返す。呼出し側はこれだけ待ってから m5_env3_read_raw を
 *  呼ぶこと（待たずに読むと未定義）。
 */
bool
m5_env3_measure(unsigned int *wait_ms)
{
	uint8_t	cmd[2];
	bool	ok;

	if (!s_env3_bus_ready) {
		return(false);
	}
	cmd[0] = ENV3_CMD_MEAS_HI_MSB;
	cmd[1] = ENV3_CMD_MEAS_HI_LSB;
	ok = M5.Ex_I2C.start((uint8_t) ENV3_ADDR, false, ENV3_I2C_FREQ);
	if (ok) {
		ok = M5.Ex_I2C.write(cmd, 2U);
	}
	/*  start が成功していたら stop は必ず打つ（バスを掴んだままにしない）。 */
	if (!M5.Ex_I2C.stop()) {
		ok = false;
	}
	if (ok && (wait_ms != NULL)) {
		*wait_ms = ENV3_WAIT_MS;
	}
	return(ok);
}

/*
 *  測定値を6バイト読む（温度MSB/LSB/CRC、湿度MSB/LSB/CRC）。
 *  CRCチェックは行わない。失敗時は raw_temp・raw_hum を触らない。
 */
bool
m5_env3_read_raw(unsigned int *raw_temp, unsigned int *raw_hum)
{
	uint8_t		buf[6];
	bool		ok;

	if (!s_env3_bus_ready) {
		return(false);
	}
	memset(buf, 0, sizeof(buf));
	ok = M5.Ex_I2C.start((uint8_t) ENV3_ADDR, true, ENV3_I2C_FREQ);
	if (ok) {
		ok = M5.Ex_I2C.read(buf, 6U, true);
	}
	if (!M5.Ex_I2C.stop()) {
		ok = false;
	}
	if (ok) {
		if (raw_temp != NULL) {
			*raw_temp = ((unsigned int) buf[0] << 8) | (unsigned int) buf[1];
		}
		if (raw_hum != NULL) {
			*raw_hum = ((unsigned int) buf[3] << 8) | (unsigned int) buf[4];
		}
	}
	return(ok);
}

/*
 *  raw → 温度[℃]×10（整数演算・符号あり）。
 *    T[℃]×10 = -450 + 1750 * raw / 65535
 */
int
m5_env3_raw_to_temp_x10(unsigned int raw)
{
	return((int) (-450 + ((1750 * (long) raw) / 65535L)));
}

/*
 *  raw → 湿度[%]×10（整数演算）。
 *    RH[%]×10 = 1000 * raw / 65535
 */
unsigned int
m5_env3_raw_to_hum_x10(unsigned int raw)
{
	return((unsigned int) ((1000L * (long) raw) / 65535L));
}

}	/* extern "C" */
