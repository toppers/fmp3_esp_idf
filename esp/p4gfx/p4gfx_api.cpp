/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5: M5GFX への C の入口（実装・段T5）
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
 *  どのクラスで描くか（AC §2-3）
 *  ============================================================================
 *  `P4GFX_USE_M5GFX_CLASS` が定義されていれば `M5GFX` クラス
 *  （`M5GFX::init(lgfx::Panel_Device*)`＝autodetect を通らない公式の入口）、
 *  そうでなければ `lgfx::LGFX_Device` を使う。
 *
 *  **描画 API は同一である**——`M5GFX` は `lgfx::LGFX_Device` の派生であり、
 *  `fillScreen`/`fillRect`/`drawString` はいずれも `LovyanGFX`(LGFXBase) が
 *  持つ。違うのは autodetect・ボード判定・起動画像といった M5GFX 固有の
 *  付加部分だけである。
 *
 *  切替をビルド時にしてあるのは、**どちらが要るかを実測で決める**ため
 *  （M5GFX クラスは `M5GFX::init_impl` が vtable 経由で常に到達可能になり、
 *  そこから autodetect ＝ NVS・eFuse・I2C・LEDC・Bus_DSI・Panel_LT8912B が
 *  リンク閉包に入る。その大きさを数えてから決める）。
 */

#if defined(P4GFX_USE_M5GFX_CLASS)
#include "M5GFX.h"
#else
#include "lgfx/v1/LGFXBase.hpp"
#endif

#include "p4gfx_panel_tab5.hpp"
#include "p4gfx_api.h"

extern "C" {
#include "p4disp_tab5.h"
}

/*  ------------------------------------------------------------------ */
/*  実体                                                                */
/*  ------------------------------------------------------------------ */

/*
 *  **静的コンストラクタを避けるため**、実体は「置き場所（生バイト列）＋
 *  placement new」で作る。理由: 本 seam のリンカスクリプトには
 *  `.init_array`/`.ctors` の集約を足してあるが、**足したことと走ることは別**
 *  であり、走らせ忘れれば「構築されていないオブジェクトを触る」形になる。
 *  ここは初期化順序を自分で持つ（`p4gfx_init()` の中で構築する）。
 */
#if defined(P4GFX_USE_M5GFX_CLASS)
typedef M5GFX					p4gfx_device_t;
#else
typedef lgfx::v1::LGFX_Device	p4gfx_device_t;
#endif

alignas(8) static unsigned char	s_dev_store[sizeof(p4gfx_device_t)];
alignas(8) static unsigned char	s_panel_store[sizeof(p4gfx::Panel_Tab5FB)];

static p4gfx_device_t		*s_dev = nullptr;
static p4gfx::Panel_Tab5FB	*s_panel = nullptr;

volatile int	p4gfx_rc = -100;

/*
 *  negative control（AC H1-n）: FB が無い状態で初期化を撃つ構成。
 *  「黙って成功にしない」ことの実演にだけ使う（既定では建たない）。
 */
#if defined(P4GFX_NC_NOFB)
#define P4GFX_FB_PTR		(nullptr)
#define P4GFX_FB_BYTES		(0U)
#else
#define P4GFX_FB_PTR		(p4disp_fb)
#define P4GFX_FB_BYTES		(p4disp_fb_bytes)
#endif

/*  Tab5 のパネル（段 v-2 の DPI 設定と同じ。縦長である）  */
#define P4GFX_W				720U
#define P4GFX_H				1280U

extern "C" int
p4gfx_init(void)
{
	if (P4GFX_FB_PTR == nullptr || P4GFX_FB_BYTES == 0U) {
		p4gfx_rc = -1;
		return -1;
	}

	s_panel = new (s_panel_store) p4gfx::Panel_Tab5FB();
	if (!s_panel->attach(P4GFX_FB_PTR, P4GFX_FB_BYTES, P4GFX_W, P4GFX_H)) {
		p4gfx_rc = -2;
		return -2;
	}

	s_dev = new (s_dev_store) p4gfx_device_t();

#if defined(P4GFX_USE_M5GFX_CLASS)
	/*
	 *  `M5GFX::init(Panel_Device*)`（M5GFX.h:269-273）は
	 *  `LGFX_Device::init_impl` を**修飾呼び出し**するので、
	 *  `M5GFX::init_impl`（autodetect・NVS・eFuse）を通らない。
	 */
	if (!s_dev->init(s_panel)) {
		p4gfx_rc = -3;
		return -3;
	}
#else
	s_dev->setPanel(s_panel);
	if (!s_dev->init()) {
		p4gfx_rc = -3;
		return -3;
	}
#endif

	/*
	 *  読み返し。**「init が true を返した」だけでは信じない**——
	 *  寸法が期待どおりでなければ、行頭ポインタの張り方かパネル設定が
	 *  食い違っている（そのまま描くと端で他人のメモリを踏む）。
	 */
	if (s_dev->width() != (int32_t) P4GFX_W
			|| s_dev->height() != (int32_t) P4GFX_H
			|| s_panel->lineCount() != P4GFX_H) {
		p4gfx_rc = -4;
		return -4;
	}

	p4gfx_rc = 0;
	return 0;
}

extern "C" unsigned int
p4gfx_setinvert_calls(void)
{
	return p4gfx::n_setinvert_call;
}

extern "C" unsigned int
p4gfx_setsleep_calls(void)
{
	return p4gfx::n_setsleep_call;
}

extern "C" unsigned int
p4gfx_setpowersave_calls(void)
{
	return p4gfx::n_setpowersave_call;
}

extern "C" unsigned int
p4gfx_pinmode_calls(void)
{
	return p4gfx::n_pinmode_call;
}

extern "C" int
p4gfx_width(void)
{
	return (s_dev != nullptr) ? (int) s_dev->width() : -1;
}

extern "C" int
p4gfx_height(void)
{
	return (s_dev != nullptr) ? (int) s_dev->height() : -1;
}

extern "C" int
p4gfx_color_depth_raw(void)
{
	if (s_panel == nullptr) {
		return -1;
	}
	return (int) s_panel->getWriteDepth();
}

extern "C" unsigned int
p4gfx_line_count(void)
{
	return (s_panel != nullptr) ? s_panel->lineCount() : 0U;
}

extern "C" const void *
p4gfx_line_top(unsigned int y)
{
	return (s_panel != nullptr) ? s_panel->lineTop(y) : nullptr;
}

extern "C" int
p4gfx_uses_m5gfx_class(void)
{
#if defined(P4GFX_USE_M5GFX_CLASS)
	return 1;
#else
	return 0;
#endif
}

/*  ------------------------------------------------------------------ */
/*  描画（1 対 1 で通すだけ。判定はここに置かない）                     */
/*  ------------------------------------------------------------------ */

extern "C" void
p4gfx_fill_screen(uint16_t color)
{
	if (s_dev != nullptr) {
		s_dev->fillScreen(color);
	}
}

extern "C" void
p4gfx_fill_rect(int x, int y, int w, int h, uint16_t color)
{
	if (s_dev != nullptr) {
		s_dev->fillRect(x, y, w, h, color);
	}
}

extern "C" void
p4gfx_draw_fast_hline(int x, int y, int w, uint16_t color)
{
	if (s_dev != nullptr) {
		s_dev->drawFastHLine(x, y, w, color);
	}
}

extern "C" void
p4gfx_draw_fast_vline(int x, int y, int h, uint16_t color)
{
	if (s_dev != nullptr) {
		s_dev->drawFastVLine(x, y, h, color);
	}
}

extern "C" void
p4gfx_set_text_color(uint16_t fg, uint16_t bg)
{
	if (s_dev != nullptr) {
		s_dev->setTextColor(fg, bg);
	}
}

extern "C" void
p4gfx_set_text_size(int size)
{
	if (s_dev != nullptr) {
		s_dev->setTextSize((float) size);
	}
}

extern "C" void
p4gfx_draw_string(const char *s, int x, int y)
{
	if (s_dev != nullptr && s != nullptr) {
		s_dev->drawString(s, x, y);
	}
}

extern "C" uint16_t
p4gfx_read_pixel(int x, int y)
{
	if (s_dev == nullptr) {
		return 0U;
	}
	return (uint16_t) s_dev->readPixel(x, y);
}

/*  ------------------------------------------------------------------ */
/*  ユーザー目視用のテスト画面（AC §7）                                 */
/*  ------------------------------------------------------------------ */
/*
 *  画面は 720(横) x 1280(縦)。**縦長**である。
 *  「左上」は、板を USB-C ポートが下に来る向きで縦に持ったときの左上を指す
 *  ——という前提で描く。**その前提が合っているかどうかを見てもらう**のが
 *  この画面の目的である（本段は向きを確かめていない）。
 */
#define TC_BLACK	0x0000U
#define TC_RED		0xF800U
#define TC_GREEN	0x07E0U
#define TC_BLUE		0x001FU
#define TC_YELLOW	0xFFE0U
#define TC_WHITE	0xFFFFU

#define SQ			220		/* 四隅の正方形の一辺 */
#define MARGIN		20

extern "C" void
p4gfx_test_screen(void)
{
	if (s_dev == nullptr) {
		return;
	}

	s_dev->fillScreen(TC_BLACK);

	/*  ---- 四隅（色 ＋ 文字）---- */
	struct corner_t {
		int			x, y;
		uint16_t	col;
		const char *label;
	};
	static const corner_t	corners[4] = {
		{ MARGIN,					MARGIN,					TC_RED,		"TL" },
		{ 720 - MARGIN - SQ,		MARGIN,					TC_GREEN,	"TR" },
		{ MARGIN,					1280 - MARGIN - SQ,		TC_BLUE,	"BL" },
		{ 720 - MARGIN - SQ,		1280 - MARGIN - SQ,		TC_YELLOW,	"BR" },
	};

	for (int i = 0; i < 4; i++) {
		const corner_t	*c = &corners[i];

		s_dev->fillRect(c->x, c->y, SQ, SQ, c->col);
		/*  文字は黒。四隅の色の上に載せる（可読性を見てもらう）  */
		s_dev->setTextColor(TC_BLACK, c->col);
		s_dev->setTextSize(6.0f);
		s_dev->drawString(c->label, c->x + 30, c->y + 80);
	}

	/*
	 *  ---- 中央の RGB 帯（ラベルつき）----
	 *  ラベルの文字と帯の色が食い違っていれば **BGR** である。
	 */
	{
		static const uint16_t	band_col[3] = { TC_RED, TC_GREEN, TC_BLUE };
		static const char *const	band_lab[3] = { "R", "G", "B" };
		const int	band_h = 110;
		const int	band_y0 = 520;

		for (int i = 0; i < 3; i++) {
			int	y = band_y0 + i * band_h;

			s_dev->fillRect(60, y, 600, band_h - 10, band_col[i]);
			s_dev->setTextColor(TC_BLACK, band_col[i]);
			s_dev->setTextSize(6.0f);
			s_dev->drawString(band_lab[i], 90, y + 20);
		}
	}

	/*  ---- 説明（小さめ）---- */
	s_dev->setTextColor(TC_WHITE, TC_BLACK);
	s_dev->setTextSize(3.0f);
	s_dev->drawString("FMP3 + M5GFX on ESP32-P4 Tab5", 60, 420);
	s_dev->drawString("uptime (sec):", 60, 900);

	p4gfx_test_screen_secs(0U);
}

extern "C" void
p4gfx_test_screen_secs(unsigned int secs)
{
	char	buf[16];
	int		n = 0;
	unsigned int	v = secs;
	char	tmp[12];
	int		k = 0;

	if (s_dev == nullptr) {
		return;
	}

	/*  itoa（newlib の sprintf を実機の判定経路へ持ち込まない）  */
	if (v == 0U) {
		tmp[k++] = '0';
	}
	while (v != 0U && k < 11) {
		tmp[k++] = (char) ('0' + (v % 10U));
		v /= 10U;
	}
	while (k > 0 && n < 15) {
		buf[n++] = tmp[--k];
	}
	buf[n] = '\0';

	/*
	 *  数字の桁が減っても残骸が残らないよう、背景ごと塗り替える。
	 *  （`setTextColor(fg, bg)` は文字の背景しか塗らない）
	 */
	s_dev->fillRect(60, 950, 400, 70, TC_BLACK);
	s_dev->setTextColor(TC_WHITE, TC_BLACK);
	s_dev->setTextSize(7.0f);
	s_dev->drawString(buf, 60, 950);
}
