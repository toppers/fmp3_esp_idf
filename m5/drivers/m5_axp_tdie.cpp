/*
 *  AXP2101 die 温度ログ（read-only・OBSERVE専用）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  2026-08-01（Phase H M2C）：`m5/app/m5_cores3_eval/m5_sensors.cpp`から分離。
 *  唯一の呼び出し元は`m5/drivers/m5_cam_capture.c`（共有ドライバ層）だが、
 *  m5_sensors.cppは`A1_M5_APP=demo`のときソースリストから除外される
 *  （eval専用の診断TUのため）。そのためLX6/M5/demo構成でm5_cam_capture.cを
 *  リンクすると本関数が未定義になっていた（実機でLEDCバックライト修正の後に
 *  発見・修正。S3+demo+カメラONの組み合わせでも同じく壊れていたはずの
 *  潜在バグで、LX6固有ではない）。呼び出し元と同じ「常時共有ドライバ層」
 *  （m5/drivers/）へ移すことで、demo/eval/wifiいずれのA1_M5_APPでも
 *  無条件にリンクされるようにした。中身・ロジックは無改変（コピー移動のみ）。
 */
#include <M5Unified.h>
#include <stdint.h>

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);

#ifndef M5_QEMU_HARNESS
/*
 *  ============================================================================
 *  AXP2101 の die 温度を read-only で採る(2026-07-30 追加。OBSERVE のみ)
 *  ============================================================================
 *  なぜ要るか: 段Y の層(SAD が 0 か非 0 か)は**ブートごとに変わる**ことが分かっている
 *  (同一バイナリ・焼き直しなしの 9 run で正常 5 / 異常 4。
 *   非公開作業記録/20260730-stageY-wifi-runtime-ab/DESIGN.md §9-3)。
 *  既存ログの数値フィールドを全数掃いても、層を分けるものは**層の定義そのもの以外に無かった**
 *  (非公開作業記録/20260730-stageY-shape/RESULT.md §12)。
 *  ⇒ ログに**無い**条件を疑うしかない。最も安いのが**温度**である。
 *
 *  なぜ AXP2101 なのか: I2C で 1 レジスタ読むだけで済む。SoC 内蔵温度センサ(TSENS)は
 *  ペリフェラルの初期化が要る(未実装)。**まず安い方を撃つ。**
 *
 *  安全側の作法(ここを緩めない):
 *    - **AXP2101 への書込みは一切しない**(プロジェクト制約)。読み出しだけ。
 *    - ⇒ **TDIE の ADC が無効だったら、有効化せずに「無効だった」と出す。**
 *      (有効化はレジスタ書込みになるので**やらない**。)
 *    - 読めなかったら「読めなかった」と出す。**黙って 0 を出さない。**
 *
 *  出す値:
 *    ADCEN(0x30)  … ADC チャネル有効化レジスタの生値。**TDIE が有効かどうかの判断材料**
 *    TDIEraw      … 0x3C/0x3D の 16bit 生値(これが一次データ)
 *    TDIEx10      … M5Unified の式で °C を 10 倍した整数値
 *                   (AXP2101_Class.cpp:251 `22 + ((7274 - raw) / 20)` に対応。
 *                    式の出典は M5Unified であり、私が検証したものではない)
 *    VBATraw      … 0x34/0x35 の 16bit 生値(ADC 経路が生きているかの傍証)
 */
#define M5_AXP_ADDR			0x34U
#define M5_AXP_REG_ADCEN	0x30U
#define M5_AXP_REG_TDIE		0x3CU
#define M5_AXP_REG_VBAT		0x34U
#define M5_AXP_I2C_FREQ		400000U

static bool
m5_axp_rd(unsigned int reg, uint8_t *buf, unsigned int len)
{
	return(M5.In_I2C.readRegister((uint8_t) M5_AXP_ADDR, (uint8_t) reg,
								  buf, (size_t) len, M5_AXP_I2C_FREQ));
}

extern "C" void
m5_axp_tdie_log(const char *tag)
{
	uint8_t	adcen = 0U;
	uint8_t	t[2] = { 0U, 0U };
	uint8_t	v[2] = { 0U, 0U };

	m5_log_now(tag != NULL ? tag : "[AXPT] (tag なし)");
	if (!m5_axp_rd(M5_AXP_REG_ADCEN, &adcen, 1U)) {
		m5_log_now("[AXPT] ADCEN(0x30) が読めなかった(I2C 失敗)");
		return;
	}
	m5_log_now_u32("[AXPT] ADCEN(0x30) 生値=", (unsigned int) adcen);
	if (!m5_axp_rd(M5_AXP_REG_TDIE, t, 2U)) {
		m5_log_now("[AXPT] TDIE(0x3C) が読めなかった(I2C 失敗)");
		return;
	}
	{
		const unsigned int	raw = ((unsigned int) t[0] << 8) | (unsigned int) t[1];
		const int			x10 = 220 + (((int) 7274 - (int) raw) * 10) / 20;

		m5_log_now_u32("[AXPT] TDIE(0x3C,0x3D) 生値=", raw);
		/*  負にもなり得るので、符号を落とさないよう 2 行に分ける  */
		m5_log_now(x10 >= 0 ? "[AXPT] TDIE 温度x10 は正または 0"
							: "[AXPT] TDIE 温度x10 が負(式か ADC が異常)");
		m5_log_now_u32("[AXPT] TDIE 温度x10(絶対値)=",
					   (unsigned int)((x10 >= 0) ? x10 : -x10));
	}
	if (m5_axp_rd(M5_AXP_REG_VBAT, v, 2U)) {
		m5_log_now_u32("[AXPT] VBAT(0x34,0x35) 生値=",
					   ((unsigned int) v[0] << 8) | (unsigned int) v[1]);
	}
	else {
		m5_log_now("[AXPT] VBAT が読めなかった(I2C 失敗)");
	}
}
#endif /* !M5_QEMU_HARNESS */
