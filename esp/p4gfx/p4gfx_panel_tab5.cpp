/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5: Panel_FrameBufferBase の派生（段T5）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  設計の根拠は同名の .hpp 冒頭。
 */

#include "p4gfx_panel_tab5.hpp"
#include "lgfx/v1/platforms/common.hpp"	/* pin_mode_t（下の pinMode 定義に要る） */

#include <string.h>
#include <stdlib.h>

/*
 *  ============================================================================
 *  `lgfx::v1::pinMode` — 上流の platform 層から**唯一**足りなかった記号
 *  ============================================================================
 *  実測（2026-08-16・リンク時）: 本段の TU 集合（LGFXBase・LGFX_Sprite・
 *  misc・Panel_Device・Panel_FrameBufferBase ＋ フォント・utility）で
 *  外から埋める必要があったのは **この 1 個だけ**だった。
 *  `gpio_hi`/`delay`/`millis`/`heap_alloc` は `platforms/esp32/common.hpp` の
 *  static inline なのでヘッダだけで閉じる。
 *
 *  参照元は `Panel_Device::init_cs()` / `init_rst()` の 2 箇所で、どちらも
 *
 *      auto pin = _cfg.pin_cs;   if (pin < 0) return;   ... lgfx::pinMode(pin, ...)
 *
 *  という形である。本段の設定は `pin_cs = pin_rst = -1`（CS も RST も
 *  この層は持たない。LCD_RST は IO 拡張器 0x43 bit4 で `esp/p4disp` が叩く）
 *  なので、**実行時にはここへ来ない**。
 *
 *  ⇒ `platforms/esp32/common.cpp`（SPI/I2C/GPIO/Bus 一式・数百行）を
 *    この 1 記号のために引き込むのはやめ、ここで定義する。
 *    **黙る no-op にはしない**——来たら数えて実機で見えるようにする
 *    （来た時点で「pin 設定が想定と違う」という情報である）。
 */
namespace p4gfx { volatile unsigned int n_pinmode_call = 0U; }

namespace lgfx
{
 inline namespace v1
 {
	void
	pinMode(int_fast16_t pin, pin_mode_t mode)
	{
		(void) pin;
		(void) mode;
		p4gfx::n_pinmode_call++;
	}
 }
}

namespace p4gfx
{

volatile unsigned int	n_setinvert_call = 0U;
volatile unsigned int	n_setsleep_call = 0U;
volatile unsigned int	n_setpowersave_call = 0U;

using lgfx::v1::color_depth_t;

bool
Panel_Tab5FB::attach(void *fb, unsigned int fb_bytes,
					 unsigned int w, unsigned int h)
{
	if (fb == nullptr || w == 0U || h == 0U) {
		return false;
	}

	/*
	 *  **fail-closed**: 行ピッチは上流と同じ式で決める
	 *  （`Panel_DSI.cpp:147`）。RGB565 なので 16bit。
	 *  ここで必要量を数え、渡された FB がそれに満たなければ**張らない**。
	 *  「足りないまま張って端で他人のメモリを踏む」型を作らない。
	 */
	const unsigned int	line_length = ((w * 16U / 8U) + 3U) & ~3U;

	if (fb_bytes < line_length * h) {
		return false;
	}

	_fb = fb;
	_fb_bytes = fb_bytes;

	/*  色深度は上流 Panel_DSI と同じく nonswapped に固定（.hpp の 1.）  */
	_write_depth = color_depth_t::rgb565_nonswapped;
	_read_depth  = color_depth_t::rgb565_nonswapped;

	auto cfg = config();
	cfg.memory_width  = (uint16_t) w;
	cfg.memory_height = (uint16_t) h;
	cfg.panel_width   = (uint16_t) w;
	cfg.panel_height  = (uint16_t) h;
	cfg.offset_x = 0;
	cfg.offset_y = 0;
	cfg.offset_rotation = 0;
	/*  上流の Tab5 autodetect（M5GFX.cpp:2693-2700）と同じ値  */
	cfg.rgb_order  = true;
	cfg.readable   = true;
	cfg.invert     = false;
	cfg.bus_shared = false;
	cfg.pin_cs  = -1;
	cfg.pin_rst = -1;
	cfg.pin_busy = -1;
	config(cfg);

	/*
	 *  `Panel_Device::init()` は `_bus->init()` を**無条件に**呼ぶ
	 *  （Panel_Device.cpp）。nullptr のままだと落ちるので、
	 *  上流が用意している `Bus_NULL` を挿す（自作しない）。
	 */
	setBus(&_bus_null);

	return true;
}

bool
Panel_Tab5FB::init(bool use_reset)
{
	if (_fb == nullptr) {
		return false;			/* attach を先に呼んでいない */
	}
	if (_lines_buffer != nullptr) {
		return false;			/* 二度張りしない（上流 Panel_DSI.cpp:115 と同じ） */
	}

	if (!Panel_FrameBufferBase::init(use_reset)) {
		return false;
	}

	/*
	 *  ---- ここが本ファイルの本体（上流 Panel_DSI.cpp:135-153 と同じ形）----
	 */
	const unsigned int	height = _cfg.panel_height;
	const unsigned int	line_length = ((_cfg.panel_width * _write_bits / 8U) + 3U) & ~3U;

	uint8_t	  **lineArray = (uint8_t **) malloc(height * sizeof(void *));

	if (lineArray == nullptr) {
		return false;
	}
	memset(lineArray, 0, height * sizeof(void *));

	uint8_t	*p = (uint8_t *) _fb;

	for (unsigned int y = 0U; y < height; y++) {
		lineArray[y] = p;
		p += line_length;
	}
	_lines_buffer = lineArray;
	_line_count = height;

	return true;
}

color_depth_t
Panel_Tab5FB::setColorDepth(color_depth_t)
{
	/*  上流 Panel_DSI.cpp:106-111 と同一の振る舞い（引数は無視する）  */
	_write_depth = color_depth_t::rgb565_nonswapped;
	_read_depth  = color_depth_t::rgb565_nonswapped;
	return color_depth_t::rgb565_nonswapped;
}

void
Panel_Tab5FB::setInvert(bool invert)
{
	/*
	 *  DBI の口は `esp/p4disp` が持っており本層からは触らない。
	 *  **黙る no-op にはしない**——呼ばれた事実を数えて実機で見えるようにする。
	 */
	_invert = invert;
	n_setinvert_call++;
}

void
Panel_Tab5FB::setSleep(bool)
{
	n_setsleep_call++;
}

void
Panel_Tab5FB::setPowerSave(bool)
{
	n_setpowersave_call++;
}

const void *
Panel_Tab5FB::lineTop(unsigned int y) const
{
	if (_lines_buffer == nullptr || y >= _line_count) {
		return nullptr;
	}
	return _lines_buffer[y];
}

} /* namespace p4gfx */
