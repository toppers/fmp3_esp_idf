/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — M5Stack Tab5: M5GFX(LovyanGFX) の
 *  フレームバッファ描画層を、段 v-2 の DSI 実装の上へ載せる継ぎ目（段T5）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  なぜこの形なのか（判定基準 `非公開作業記録/20260816-tab5-t5-m5gfx/AC.md` §2-1）
 *  ============================================================================
 *  上流 M5GFX 0.2.25 は Tab5 を**完全に**サポートしている
 *  （`m5/M5GFX/src/lgfx/v1/platforms/esp32p4/`）。にもかかわらず本ファイルが
 *  在るのは、上流の `Panel_DSI` が **DSI の初期化まで自分で行う**からである。
 *  段 v-2（`esp/p4disp/`）が既に実機でその初期化を通しており（57fps）、
 *  同じ資源（LDO ch3・DSI バス・DPI パネル）を 2 系統から確保する形になる。
 *
 *  ところが上流の構造を読むと、**そこは分離できる**:
 *
 *    `Panel_DSI : public Panel_FrameBufferBase`   (Panel_DSI.hpp:39)
 *
 *  であり、`Panel_DSI::init()`（Panel_DSI.cpp:113-155）が
 *  `Panel_FrameBufferBase` に対してやっていることは**ただ 1 つ**——
 *
 *      _lines_buffer[y] = fb + y * line_length;
 *      line_length = ((panel_width * _write_bits >> 3) + 3) & ~3;
 *
 *  ——「esp_lcd から貰った FB の番地から、行頭ポインタの配列を張る」だけである。
 *  残り（`esp_lcd_new_panel_dpi` / パネル初期化列 / `esp_lcd_panel_init` /
 *  `esp_lcd_dpi_panel_get_frame_buffer`）は**段 v-2 が既に持っている**。
 *
 *  ⇒ **本ファイルは上流の層を捨てて自作するのではなく、上流が持っている
 *     継ぎ目（Panel_FrameBufferBase）をそのまま使う。**
 *     `Panel_DSI` の代わりに `Panel_Tab5FB` を置き、FB の出どころだけを
 *     `esp/p4disp` へ差し替える。行ピッチの式も色深度も上流に合わせる。
 *
 *  【上流に合わせなければならない点（外すと静かに壊れる）】
 *
 *   1. **色深度は `rgb565_nonswapped`**（`Panel_DSI.cpp:106-111` が同じ値を強制）。
 *      既定の `rgb565_2Byte` は SPI 向けの**バイト入れ替え**を伴うので、
 *      DPI が直接読む FB へは使えない。外すと色が化ける（赤が青くなる型）。
 *   2. **行ピッチは 4 バイト切り上げ**（上流の式そのまま）。720x16bit では
 *      1440 でちょうど割り切れるので今は差が出ないが、式は写しておく。
 *   3. **キャッシュ書き戻しは上流がやる**。`Panel_FrameBufferBase.cpp:24-52` が
 *      `esp_cache.h` を見つけると weak な `Cache_WriteBack_Addr()` を
 *      `esp_cache_msync(..., DIR_C2M|TYPE_DATA)` として定義し、
 *      `LGFX_USE_CACHE_WRITEBACK_ADDR` を立て、`init()` が `_auto_display=true`
 *      にして `display()` で変更範囲だけ書き戻す。
 *      ⇒ **本ファイルでは書き戻しを足さない**（二重に書き戻すことになる）。
 *      その代わり「その枝が実際に生きていること」を CMake で fail-closed に
 *      検査する（`cmake/a1_p4_gfx_cachewb_audit.sh`）。
 *      P4 の外部メモリは **L2** 担当であり、書き戻しが消えると PSRAM 上の FB が
 *      静かに壊れる（段 v-2 §3-3 で実際に踏んだ型）。
 *
 *  【本ファイルが上流と違う点（申告）】
 *
 *   - FB を自分で確保しない（`esp/p4disp` の `p4disp_fb` を受け取る）。
 *   - `Bus` を持たない（`lgfx::Bus_NULL` を挿す）。`Panel_Device::init()` が
 *     `_bus->init()` を無条件に呼ぶため、nullptr のままでは落ちる。
 *   - パネルへのコマンド送出（`setInvert`/`setSleep`/`setPowerSave`）は
 *     **何もしない**。DBI の口は `esp/p4disp` 側が持っており、本層は
 *     「フレームバッファへ描く」ことだけを引き受ける（黙って no-op にはせず、
 *     呼ばれたら数える。`p4gfx_n_nop_call`）。
 */

#ifndef P4GFX_PANEL_TAB5_HPP
#define P4GFX_PANEL_TAB5_HPP

#include "lgfx/v1/panel/Panel_FrameBufferBase.hpp"
#include "lgfx/v1/Bus.hpp"

namespace p4gfx
{

/*
 *  「パネルへコマンドを送る系」が呼ばれたら数える（黙る no-op を作らない）。
 *  **3 本に分けてある**——AC H1-h は「合計 0」を期待値にしていたが、実測は 2 で
 *  外れた（2026-08-16 run1）。合計だけでは「どれが」分からないので分けた。
 *  期待値は書き換えない（外れたものは外れたと記録する）。
 */
extern volatile unsigned int	n_setinvert_call;
extern volatile unsigned int	n_setsleep_call;
extern volatile unsigned int	n_setpowersave_call;
/*  `lgfx::v1::pinMode` が呼ばれた回数（0 が期待。.cpp 冒頭の長い注記を参照）  */
extern volatile unsigned int	n_pinmode_call;

class Panel_Tab5FB : public lgfx::v1::Panel_FrameBufferBase
{
public:
	/*
	 *  fb        … 段 v-2 が `esp_lcd_dpi_panel_get_frame_buffer` で得た番地
	 *  fb_bytes  … その大きさ（検査に使う。足りなければ init が false）
	 *  w, h      … パネルの画素数（Tab5 = 720 x 1280。**縦長**）
	 *
	 *  失敗は例外ではなく戻り値で返す（-fno-exceptions）。
	 */
	bool	attach(void *fb, unsigned int fb_bytes,
				   unsigned int w, unsigned int h);

	bool	init(bool use_reset) override;

	/*
	 *  上流 `Panel_DSI::setColorDepth`（Panel_DSI.cpp:106-111）と**同じ**。
	 *  引数は無視して `rgb565_nonswapped` を返す。
	 */
	lgfx::v1::color_depth_t	setColorDepth(lgfx::v1::color_depth_t depth) override;

	/*  DBI の口を持たないので、パネルへ問い合わせる系は no-op ＋ 計数  */
	void	setInvert(bool invert) override;
	void	setSleep(bool flg) override;
	void	setPowerSave(bool flg) override;

	/*  診断: 行頭ポインタの配列が張れているか（0 = 未初期化）  */
	unsigned int	lineCount(void) const { return _line_count; }
	const void	   *lineTop(unsigned int y) const;

private:
	lgfx::v1::Bus_NULL	_bus_null;
	void			   *_fb = nullptr;
	unsigned int		_fb_bytes = 0U;
	unsigned int		_line_count = 0U;
};

} /* namespace p4gfx */

#endif /* P4GFX_PANEL_TAB5_HPP */
