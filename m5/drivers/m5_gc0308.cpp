/*
 *  TOPPERS/FMP3 ESP32-S3 移植 — GC0308（CoreS3 内蔵カメラ）SCCB アクセス層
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
 *  設計メモ（2026-07-22）— AC は 非公開作業記録/20260722-m5-camera-g2/AC.md
 *  ============================================================================
 *
 *  【これは「案B 完了」ではない。土台だけである】
 *  `非公開作業記録/20260722-m5-camera-survey/` の案B は
 *  「esp32-camera の `sensors/gc0308.c`(847 行) の SCCB 層を `m5::In_I2C` へ
 *  差し替えてリンクする（新規シンボル 0 本・実測）」だった。**それはやっていない。**
 *   1. **`esp32-camera` はこのリポジトリに無い。** 案B は新規 submodule または
 *      vendoring を意味し、「ESP-IDF only」の供給方針に触れる。
 *      **これは方針判断であって実装判断ではない**ので、勝手に決めない。
 *   2. **GC0308 のレジスタ意味論をデータシート無しに推測で書かない。**
 *      「名前から意味を推測せず確かめる」は本プロジェクトの原則である。
 *  ⇒ 本ファイルは **SCCB アクセス層＋同定＋読み出し**まで。
 *     `set_pixformat`/`set_framesize` 等は調達方法が決まってから。
 *
 *  【対象】M5Stack CoreS3 内蔵カメラ GC0308。**内蔵 I2C バス**（`M5.In_I2C`、
 *  I2C_NUM_1、SCL=GPIO11/SDA=GPIO12）の **7bit アドレス 0x21**。
 *  掃引で 0x21 の ACK を実測済み。
 *  カメラ電源は既に入っている（AXP2101 ALDO3 ＋ AW9523 P1_0。survey P-5）。
 *  XCLK は ESP32 が作っていない——専用 20MHz オシレータ X2 が CAM_MCLK を
 *    直接駆動する（survey P-4。回路図。`pin_xclk=-1`）。LEDC 生成は不要。
 *
 *  【`Camera.begin()` を呼んではならない】
 *  M5Unified の `Camera.begin()` は内部で **`M5.In_I2C.release()`** を呼ぶ
 *  （survey P-6）。内蔵 I2C は PMIC・タッチ・IMU・RTC・LTR が相乗りしているので、
 *  release されると**それら全部が巻き添え**になる。本ファイルは `In_I2C` を
 *  そのまま使い、`Camera` クラスには一切触れない。
 *
 *  【SCCB とは】I2C とほぼ同じだが ACK の扱いが緩い規格。GC0308 は
 *  「レジスタアドレス 1 バイト → データ 1 バイト」の**普通の形**なので、
 *  `M5.In_I2C.readRegister/writeRegister8` がそのまま使える
 *  （BH1750 のようなレジスタ無し流儀ではない）。⇒ **新規シンボル 0 本**。
 *
 *  【本版は read-only】
 *  レジスタへの書込みを一切しない。意味論を知らないまま書くと
 *  「動いた」も「壊れた」も解釈できない。書込み API は用意するが、
 *  **呼び出し側が明示的にレジスタ番号を指定する形**にして、
 *  「このドライバが勝手に設定を変える」ことが起きないようにする。
 */

#include <M5Unified.h>

#include <stdint.h>

/*
 *  GC0308 レジスタ表（vendored・無改変・Apache-2.0）。詳細は
 *  m5/shim/vendor/gc0308/README.md。settings.h が types.h/regs.h と
 *  書式別 dvp 8 本を include する。使うのは 320×240 RGB565 の 1 配列のみ
 *  （他 7 本の static const 配列は --gc-sections で最終 ELF から落ちる）。
 *  include パスは CMake が m5/shim/vendor/gc0308 を追加する。
 */
#include "gc0308_settings.h"

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);

/*  FMP3 の busy-wait 遅延（初期化列の疑似レジスタ 0xff 用）。sil.h を
 *  include すると M5Unified の C++ 世界と衝突しうるので前方宣言だけ使う。 */
extern "C" void sil_dly_nse(unsigned long dlytim);

/*  GC0308 の I2C 7bit アドレス（掃引で実測）。 */
#define GC0308_ADDR			0x21U

/*  内蔵バスの I2C クロック（既存の診断・ドライバと揃える）。 */
#define GC0308_I2C_FREQ		400000U

/*  チップ ID レジスタと期待値。
 *  0x9b は M5GFX の autodetect が実際に読んでいる値
 *  （`M5GFX.cpp` の CoreS3 判定。実機ログに 12 回記録あり）＝一次情報である。 */
#define GC0308_REG_CHIP_ID	0x00U
#define GC0308_CHIP_ID		0x9BU

extern "C" {

/*
 *  レジスタ 1 バイト読み出し。
 *  `readRegister8` ではなく **bool を返す `readRegister`** を使う。
 *  前者は失敗を伝える手段が無く、バス断が「0」として読めてしまう
 *  （LTR-553 で同じ理由により公式実装を却下した）。
 *  失敗時は *out を触らない。
 */
bool
m5_gc0308_read_reg(unsigned int addr, unsigned int reg, unsigned int *out)
{
	uint8_t	v = 0U;

	if (!M5.In_I2C.readRegister((uint8_t) addr, (uint8_t) reg, &v, 1U,
								GC0308_I2C_FREQ)) {
		return(false);
	}
	if (out != NULL) {
		*out = (unsigned int) v;
	}
	return(true);
}

/*
 *  レジスタ 1 バイト書込み。
 *  本版のどこからも呼ばない（read-only 方針）。呼び出し側が
 *  **レジスタ番号を明示**する形にしてあるので、意味を理解した者だけが使える。
 */
bool
m5_gc0308_write_reg(unsigned int addr, unsigned int reg, unsigned int val)
{
	return(M5.In_I2C.writeRegister8((uint8_t) addr, (uint8_t) reg,
									(uint8_t) val, GC0308_I2C_FREQ));
}

/*  アドレスフェーズのみの存在確認（read-only）。 */
bool
m5_gc0308_probe(unsigned int addr)
{
	return(M5.In_I2C.scanID((uint8_t) addr, GC0308_I2C_FREQ));
}

/*
 *  チップ ID を読んで GC0308 かを判定する。
 *  失敗時は *id を触らない。
 */
bool
m5_gc0308_read_id(unsigned int addr, unsigned int *id)
{
	return(m5_gc0308_read_reg(addr, GC0308_REG_CHIP_ID, id));
}

unsigned int
m5_gc0308_expected_id(void)
{
	return(GC0308_CHIP_ID);
}

unsigned int
m5_gc0308_default_addr(void)
{
	return(GC0308_ADDR);
}

/*
 *  320×240 RGB565 の初期化レジスタ列を SCCB で先頭から順に書く（G-3d）。
 *  配列は vendored 無改変（gc0308_dvp_8bit_20Minput_320x240_rgb565_be_20fps_subsample）。
 *  ファイル名の 20Minput が CoreS3 の専用 20MHz オシレータと一致する。
 *
 *  0xff(GC0308_REG_DELAY) はレジスタではなく**遅延**を表す疑似エントリ。
 *  val ミリ秒だけ待つ（この 320×240 表には現状 0xff は無く、保険）。
 *  1 つでも SCCB 書込みが失敗したら false を返す（fail-closed）。
 *  実際に書いたレジスタ数を *n_written、遅延回数を *n_delay に返す（NULL 可）。
 */
bool
m5_gc0308_apply_320x240_rgb565(unsigned int addr, unsigned int *n_written,
							   unsigned int *n_delay)
{
	const gc0308_reginfo_t	*t =
		gc0308_dvp_8bit_20Minput_320x240_rgb565_be_20fps_subsample;
	const unsigned int	n = (unsigned int)
		(sizeof(gc0308_dvp_8bit_20Minput_320x240_rgb565_be_20fps_subsample)
		 / sizeof(t[0]));
	unsigned int	i, nw = 0U, nd = 0U;

	for (i = 0U; i < n; i++) {
		if (t[i].reg == GC0308_REG_DELAY) {		/* 0xff = 遅延（疑似レジスタ） */
			sil_dly_nse((unsigned long) t[i].val * 1000000UL);	/* val ミリ秒 */
			nd++;
			continue;
		}
		if (!m5_gc0308_write_reg(addr, (unsigned int) t[i].reg,
								 (unsigned int) t[i].val)) {
			if (n_written != NULL) { *n_written = nw; }
			if (n_delay != NULL) { *n_delay = nd; }
			return(false);
		}
		nw++;
	}
	if (n_written != NULL) { *n_written = nw; }
	if (n_delay != NULL) { *n_delay = nd; }
	return(true);
}

}	/* extern "C" */
