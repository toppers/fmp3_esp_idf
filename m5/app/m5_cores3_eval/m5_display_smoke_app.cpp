/*
 *  M5 評価アプリ（旧称：表示スモーク）（ESP32-S3 CoreS3 / FMP3）— 段階1（1-4）C++ 側
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ビルド：-fno-exceptions -fno-rtti -fno-threadsafe-statics -std=gnu++17
 *
 *  このファイルは kernel.h / compat-freertos を include しない。理由（1-4 実測）：
 *    それらは esp_shim.h→kernel.h→t_stddef.h を引き込み，t_stddef.h が
 *    `#define alignof(...)` / `#define offsetof(...)` を行うため，C++ の
 *    <type_traits>/<memory> 等（std::alignment_of 等）を汚染してコンパイルが壊れる。
 *    ログは C 側（m5_cores3_eval.c）の extern "C" コールバック経由で行う。
 *
 *  実 M5GFX を「使わない」ことの明記：実 M5GFX（M5GFX.cpp）は上記の理由に加え，
 *    ESP-IDF SPI(GDMA)/I2C ドライバサブシステム（design.md §4/§6）をリンクに要求する。
 *    これは 1-4 の範囲外（1-5/§4/§6 の shim 実装待ち）。ここでは M5GFX が踏む
 *    C++ 機能（グローバル ctor・operator new・仮想関数・生バッファ確保）だけを
 *    自己完結の DisplayModel で行使し，C++ ランタイムと .ctors 集約リンカを実証する。
 *    実 M5GFX の差込み口は m5_display_smoke_run() 内のコメントで示す。
 */

#include <cstdint>
#include <cstddef>
#include <new>

/*  C 側（m5_cores3_eval.c）のログ橋。kernel.h を C++ へ持ち込まないための extern。 */
extern "C" void m5_log(const char *msg);
extern "C" void m5_log_u32(const char *msg, unsigned int v);

/*
 *  ------------------------------------------------------------------
 *  positive control：グローバルオブジェクトのコンストラクタ
 *  ------------------------------------------------------------------
 *  名前空間スコープのグローバル＝非自明コンストラクタなので .ctors（本ツール
 *  チェーンは .init_array ではなく .ctors）へエントリが生成される。M5 用 XIP
 *  リンカ変種（esp32s3_xip_m5.ld）が .ctors を KEEP 集約していれば，
 *  esp_run_init_array() から呼ばれて g_ctor_ran が 0xC0DECAFE になる。
 *  デストラクタは持たない（__cxa_atexit/__dso_handle を要求しないため）。
 */
namespace {

volatile std::uint32_t	g_ctor_ran = 0U;

struct CtorProbe {
	CtorProbe() { g_ctor_ran = 0xC0DECAFEU; }
};

CtorProbe	g_probe;	/* .ctors 経由で 1 回だけ構築される */

/*
 *  ------------------------------------------------------------------
 *  DisplayModel：M5GFX が踏む C++ 機能を行使する自己完結スタンドイン
 *  ------------------------------------------------------------------
 *  実 M5GFX の LGFX_Device / Panel 階層は「仮想関数を持つクラスを new し，
 *  ラインバッファを生確保して描画する」。ここでも同じ形（仮想関数＋生 new[]）を
 *  なぞる。operator new/new[]/delete は cxx_runtime.cpp が esp_shim ヒープへ写す。
 *  STL コンテナ（std::vector 等）は -fno-exceptions 下で std::__throw_* を
 *  未定義参照として引き込む（libstdc++ 依存）ため使わない（1-4 判断）。
 */
class DisplayModel {
public:
	DisplayModel(int w, int h)
		: _w(w), _h(h), _line(nullptr)
	{
		/*  1 ラインぶんの RGB565 バッファを生確保（operator new[] 経由）。 */
		_line = new std::uint16_t[static_cast<std::size_t>(w)];
	}
	virtual ~DisplayModel()					/* 仮想デストラクタ（vtable 行使） */
	{
		delete[] _line;
	}
	virtual void fillScreen(std::uint16_t color)
	{
		for (int x = 0; x < _w; ++x) {
			_line[x] = color;
		}
		_checksum = static_cast<std::uint32_t>(color) * static_cast<std::uint32_t>(_w);
	}
	virtual void drawRect(int, int, int w, int h, std::uint16_t color)
	{
		_checksum += static_cast<std::uint32_t>(color)
				   * static_cast<std::uint32_t>(w + h);
	}
	virtual void drawCircle(int, int, int r, std::uint16_t color)
	{
		_checksum += static_cast<std::uint32_t>(color) * static_cast<std::uint32_t>(r);
	}
	virtual void print(const char *s)
	{
		for (const char *p = s; *p != '\0'; ++p) {
			_checksum += static_cast<std::uint8_t>(*p);
		}
	}
	std::uint32_t checksum() const { return _checksum; }
	int width()  const { return _w; }
	int height() const { return _h; }

private:
	int				_w;
	int				_h;
	std::uint16_t  *_line;
	std::uint32_t	_checksum = 0U;
};

}	/* anonymous namespace */

extern "C" {

/*  positive control の観測値を C 側へ返す。 */
unsigned int
m5_cxx_ctor_probe(void)
{
	return static_cast<unsigned int>(g_ctor_ran);
}

/*
 *  表示シーケンス（1-4 の AC：初期化→クリア→文字→矩形/円）。
 *  実 CoreS3 ではこの位置で:
 *      static M5GFX display;         // グローバル ctor（.ctors）
 *      display.begin();              // AXP2101/AW9523B I2C 初期化＋パネル reset
 *      display.fillScreen(TFT_BLACK);
 *      display.setCursor(...); display.print("FMP3 on CoreS3");
 *      display.drawRect(...); display.fillCircle(...);
 *    を呼ぶ。M5GFX のリンクには §4(SPI)/§6(I2C) shim が要る（1-5 で対応）。
 */
void
m5_display_smoke_run(void)
{
	m5_log("[M5] DisplayModel init (stand-in for M5GFX.begin; real AXP2101/AW9523B "
		   "I2C init needs §4/§6 shims — out of 1-4 scope)");

	/*  M5GFX 同様「仮想クラスを new し生バッファを確保」する経路を行使。 */
	DisplayModel *d = new DisplayModel(320, 240);	/* CoreS3 = 320x240 */
	if (d == nullptr) {
		m5_log("[M5] FATAL: operator new returned null");
		return;
	}
	m5_log_u32("[M5] new DisplayModel ok, width=", static_cast<unsigned int>(d->width()));

	d->fillScreen(0x0000);					/* 画面クリア（黒） */
	d->print("FMP3 on CoreS3");				/* 文字 */
	d->drawRect(10, 10, 100, 60, 0xF800);	/* 矩形（赤） */
	d->drawCircle(160, 120, 40, 0x07E0);	/* 円（緑） */

	m5_log_u32("[M5] draw sequence checksum=", static_cast<unsigned int>(d->checksum()));

	delete d;								/* operator delete → esp_shim_free */
	m5_log("[M5] DisplayModel destroyed (operator delete ok)");
}

}	/* extern "C" */
