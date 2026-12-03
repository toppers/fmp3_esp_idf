/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — M5Stack Tab5: `M5.begin()` / `M5.Display` /
 *  `M5.Touch` の形（M5Unified の API 面）を Tab5 で成立させる facade（段T7）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  **なぜ上流 `m5::M5Unified` をそのまま使わないのか（推測ではなく実測）**
 *  ============================================================================
 *  判定基準 `非公開作業記録/20260818-tab5-t7-m5unified/AC.md` §1 に、着手前の
 *  調査で確定した事実として書いてある。要点は 2 つ:
 *
 *  (1) **上流の `M5Unified::begin()` は Tab5 で IO エキスパンダ 0x44 へ書く。**
 *      `m5/M5Unified/src/utility/Power_Class.cpp` の `Power_Class::begin()` が
 *      `board_M5Tab5` のとき `reg_array_0x44` の 5 レジスタを書き込む:
 *
 *          0x05 OUT_SET  = 0b10000001   bit7 CHG_EN / **bit0 WLAN_PWR_EN**
 *          0x03 IO_DIR   = 0b10110001   **bit4 PWROFF_PLUSE を出力に設定**
 *          0x07 OUT_H_IM = 0b00000110
 *          0x0D PULL_SEL = 0b00001000
 *          0x0B PULL_EN  = 0b00001000
 *
 *      `_begin()` は `Power.begin()` を**無条件に**呼ぶ（config で切れない）。
 *      続く `Power.setExtOutput()` も 0x44 を read-modify-write する。
 *      本プロジェクトは **0x44 の P4(PWROFF)/P0(WLAN_PWR_EN) に書かない**ことを
 *      絶対条件にしているので、**この経路はリンクしてはならない**。
 *      （同じ理由で `M5GFX` クラスの Tab5 autodetect も使わない——
 *        `m5/M5GFX/src/M5GFX.cpp` の `reg_data_io2` が同じ 0x44 へ書く。
 *        段T5 が `lgfx::LGFX_Device` を採った判断はこの観点からも正しかった。）
 *
 *  (2) **リンクの費用**（実測。基準線＝段T5 の `p4gfx_objs`。増分の未定義記号）:
 *
 *          m5/M5Unified/src/utility/Touch_Class.cpp   **+0 記号**（追加 -I 1 本）
 *          m5/M5GFX/src/M5GFX.cpp（M5GFX クラス）      +11 記号
 *          M5Unified 全 35 TU ＋ M5GFX.cpp             **+77 記号**
 *
 *      77 の内訳: i2s 11・rmt 11・`lgfx::v1::i2c` 12・nvs 6・esp_sleep 系 7・
 *      FreeRTOS 5・lgfx gpio 3・libstdc++ 4・その他 18。
 *
 *  ⇒ **本 facade は `M5.Touch` の実体（状態機械）に上流 `m5::Touch_Class` を
 *     無改変で使い、`begin()`/`update()`/`Display` だけを本 repo が持つ。**
 *     `Touch_Class` は「タップ／ホールド／フリック／ドラッグ／クリック数」を
 *     持つ本体であり、そこは 1 行も書き写していない。
 *
 *  ============================================================================
 *  静的コンストラクタを作らない（段T5 と同じ規律）
 *  ============================================================================
 *  `.init_array`/`.ctors` の集約はリンカ断片に足してあるが、**足したことと
 *  走ることは別**である（段T5 §10-13: 実測で両方とも空だった＝一度も
 *  走らせていない）。ここは初期化順序を自分で持つ——グローバルは
 *  「置き場所（生バイト列）＋ placement new」で作り、`m5()` の初回呼出しで
 *  構築する。
 */

#ifndef P4M5U_M5_HPP
#define P4M5U_M5_HPP

#include "lgfx/v1/LGFXBase.hpp"
#include "p4gfx_panel_tab5.hpp"
#include "p4m5u_touch_tab5.hpp"

/*  上流 M5Unified の `M5.Touch` の実体（**無改変**）  */
#include "utility/Touch_Class.hpp"

namespace p4m5u
{

/*
 *  `M5.begin()` の失敗理由。**「begin が false を返した」で終わらせない**
 *  ——どの段で落ちたかが分かるようにする。
 */
enum begin_rc_t {
	BEGIN_OK			= 0,
	BEGIN_NO_FB			= -1,	/* `p4disp_fb` が NULL（display_init 未実行） */
	BEGIN_PANEL_ATTACH	= -2,	/* FB が小さい・寸法が 0 */
	BEGIN_DISPLAY_INIT	= -3,	/* `LGFX_Device::init()` が false */
	BEGIN_GEOMETRY		= -4,	/* 初期化後の寸法読み返しが期待と違う */
	BEGIN_TOUCH_INIT	= -5,	/* ITouch::init() が false */
	BEGIN_TOUCH_BIND	= -6	/* `Touch_Class` に device が張れていない */
};

/*
 *  ============================================================================
 *  `M5.Power` の**読み取り専用の一部だけ**（段T8・2026-08-18）
 *  ============================================================================
 *  判定基準 `非公開作業記録/20260818-tab5-m5-consolidation/AC.md` W3。
 *
 *  上流 `m5::Power_Class` は**リンクしない**（`begin()` が 0x44 へ 5 レジスタ
 *  書くため。段T7 §1-1）。本クラスはその中から、
 *  **IO エキスパンダ 0x44 に一切触れずに提供できるものだけ**を切り出す。
 *
 *  切り出せる根拠（上流のコードがそう書いてある＝事実）:
 *    `m5/M5Unified/src/utility/Power_Class.cpp:1486-1487`（getBatteryVoltage）
 *    同 `:1560-1563`（getBatteryLevel）・同 `:1770-1771`（getBatteryCurrent）
 *    ——いずれも **`Ina226.*` しか呼ばない**。拡張器に触れない。
 *  Tab5 の INA226 は **0x41**（上流クラスの既定 0x40 ではない）。
 *  Manufacturer ID `0x5449` / Die ID `0x2260` で同定済み
 *  （`非公開作業記録/20260815-tab5-stageT12/README.md:213-214`・
 *    `fmp3/target/m5stamp_esp32p4_gcc/tab5_kit.h:111-118`）。
 *  U31(INA226) は内部 I2C へ**直結**（0R もレベル変換も無い。
 *  `非公開作業記録/20260818-tab5-t6-touch/README.md:341-352` の閉じた数え上げ）。
 *  0x44 の 8 ビットは全部が別用途で埋まっており、INA226 の電源を握るビットは
 *  **無い**（同 §6-1 と `Power_Class.cpp:83-98` のコメント図が一致）。
 *
 *  **較正レジスタ(0x05)を書かない。** 上流 `INA226_Class.cpp:40-50` の
 *  `getBusVoltage`/`getShuntVoltage` は reg 0x02/0x01 を読むだけで成立する
 *  （較正が要るのは `getShuntCurrent()` だけ）。⇒ **書込みは 0 バイト**。
 *
 *  ==========================================================================
 *  **名前を `getBatteryVoltage` にしない**（意図的）
 *  ==========================================================================
 *  段v-2 の実測（`非公開作業記録/20260816-tab5-display-v2/README.md:274-275`）では
 *  Bus 生値が 1006〜1509（= 1.26〜1.89 V）で、**2S Li-Po の電圧には見えない**。
 *  この個体は USB-C 給電・**電池なし**で測っており、R39 に電流がほとんど
 *  流れていない。⇒ 「これが電池電圧である」ことは**未確認**である。
 *  よって API は測ったものの名前（バス電圧・シャント電圧）で名乗る。
 *  電池を挿した対照実験ができるまで `getBatteryVoltage` とは名乗らない。
 *
 *  ==========================================================================
 *  シャントは**符号つき 16bit**（段v-2 の偽 PASS の再発防止）
 *  ==========================================================================
 *  段v-2 は同じ INA226 で `uint16_t` のまま比較して**偽 PASS を 1 回出した**
 *  （同 README `:259-279`）。ここでは必ず `int16_t` へ落としてから換算する。
 */
class Power_Tab5
{
public:
	/*
	 *  Bus 電圧。INA226 の LSB は **1.25 mV**（データシート）。
	 *  読めなければ false（値は触らない）。**0x44 には触れない。**
	 */
	bool	getBusMilliVolt(int32_t *mv) const;

	/*
	 *  Shunt 電圧（マイクロボルト・**符号つき**）。LSB は **2.5 uV**。
	 */
	bool	getShuntMicroVolt(int32_t *uv) const;

	/*
	 *  Shunt 電流（マイクロアンペア・符号つき）。
	 *  Tab5 のシャント抵抗 R39 = **5 mΩ**（回路図。段v-2 `README.md:268-269`）
	 *  ⇒ 1 LSB = 2.5uV / 5mΩ = **0.5 mA**。
	 *  **較正レジスタを書かずに**オームの法則で求める（上流の
	 *  `getShuntCurrent()` とは経路が違う。これは申告事項）。
	 */
	bool	getShuntMicroAmp(int32_t *ua) const;

	/*
	 *  同定の読み返し（**判別力の実演のための口**）。
	 *  Manufacturer ID(0xFE) と Die ID(0xFF)。
	 *  「読めた」が読み口の壊れでないことを、期待値との一致で示す。
	 */
	bool	readIds(uint16_t *manufacturer, uint16_t *die) const;

	/*
	 *  ------------------------------------------------------------------
	 *  換算は**純関数として分ける**（段T8・1 回目の実機 run の反省）
	 *  ------------------------------------------------------------------
	 *  最初の probe は「API の返り値」と「別に読んだ生値から計算した値」を
	 *  比べていた。シャントは ±1〜2 LSB で揺れるので、**2 回の読みが別の
	 *  標本になり**、判定は不合格になった——**実装ではなく判定器の欠陥**である
	 *  （同じ量を 2 回測って一致を要求していた）。
	 *
	 *  ⇒ 換算を I2C から切り離す。probe は
	 *    (a) 生値を **1 回だけ**読み、(b) 同じ生値を純関数へ通し、
	 *    (c) 自分の独立な式と突き合わせる。標本は 1 つなので races が無い。
	 *  さらに **合成した生値**（0x8000 / 0xFFFF 等）を通せるので、
	 *  実機では通らない**符号の枝も実演できる**。
	 */
	static int32_t	busMvFromRaw(uint16_t raw);
	static int32_t	shuntUvFromRaw(uint16_t raw);
	static int32_t	shuntUaFromRaw(uint16_t raw);

	/*  生値の読み（**1 回の I2C 読みで 1 標本**）  */
	bool	readBusRaw(uint16_t *raw) const;
	bool	readShuntRaw(uint16_t *raw) const;
};

class M5Tab5
{
public:
	/*  ---- M5Unified と同じ名前で見えるもの ---- */
	lgfx::v1::LGFX_Device	Display;
	m5::Touch_Class			Touch;
	/*
	 *  段T8: **読み取り専用の一部だけ**（上の `Power_Tab5` を参照）。
	 *  上流 `m5::Power_Class` ではない。`powerOff()` も `setBatteryCharge()` も
	 *  **持たない**——どちらも 0x44 への書きを要求するため（W3 の仕分け表）。
	 */
	Power_Tab5				Power;

	/*
	 *  `M5.begin()`。**電源層を持たない**（上記 (1)）。
	 *  戻り値は `begin_rc_t`（0 = 成功）。
	 */
	int		begin(void);

	/*  `M5.update()`。今は `Touch` だけを回す（ボタン・IMU は持たない）  */
	void	update(void);

	/*
	 *  `M5.getBoard()`。**GPIO を読んで判定しない**——上流の判定
	 *  （`M5Unified.cpp:1638-1646`「M5Tab5 は G32 が常に High」）は
	 *  `m5gfx::pinMode` を要求し、かつ本構成は Tab5 専用にビルドされる
	 *  （`A1_P4_BOARD=tab5`）。**ビルド時に決まっている値を返す**ことを
	 *  申告したうえで、上流の enum 値（`board_M5Tab5`）をそのまま使う。
	 */
	lgfx::board_t	getBoard(void) const;

	/*  診断: `begin()` がどこまで進んだか（0 = まだ呼ばれていない）  */
	int		beginStage(void) const { return _stage; }

private:
	p4gfx::Panel_Tab5FB	_panel;
	Touch_Tab5			_touch;
	int					_stage = 0;
};

/*
 *  グローバル。**静的コンストラクタを作らない**ため、初回呼出しで
 *  placement new する（`-fno-threadsafe-statics` なのでガード変数も出ない）。
 */
M5Tab5 &m5(void);

} /* namespace p4m5u */

/*
 *  アプリから `M5.begin()` / `M5.Display` / `M5.Touch` と書けるようにする。
 *  **上流 `m5::M5Unified M5;` と同じ綴りで使えるが、同じ型ではない**
 *  （上記 (1)(2) の理由）。この違いは
 *  `非公開作業記録/20260818-tab5-t7-m5unified/README.md` §5 で申告する。
 */
#define M5		(p4m5u::m5())

#endif /* P4M5U_M5_HPP */
