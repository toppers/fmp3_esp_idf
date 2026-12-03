/*
 *  M5 ファクトリーデモ（TOPPERS/FMP3）— C 側
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  M5Stack公式 FactoryTest.ino（examples/Basics/FactoryTest）の移植。
 *  原文は一直線のシーケンス（起動ロゴ→塗りつぶし→描画ベンチマーク→
 *  ランダム三角形→IMU→Wi-Fiスキャン→SDテスト→ボタンエコー無限ループ）。
 *  段1（起動ロゴ・塗りつぶし・描画ベンチマーク・ボタンエコー）・段2（IMU）・
 *  段3（Wi-Fiスキャン）まで実装済み（SDは段4）。単一タスク構成で足りる
 *  （design.md §5.1。demoの2タスク構成と違い、タスク間でやり取りする
 *  計算処理が無い）。IMU確認・Wi-Fiスキャンの呼出し自体はC++側
 *  （m5_factory_demo_m5.cppのm5_factory_begin()）が行う——本ファイルの
 *  main_taskが直接呼ぶのはm5_factory_begin()/m5_factory_loop()のみ。
 */

#include <kernel.h>
#include <t_syslog.h>
#include "syssvc/serial.h"
#include "syssvc/syslog.h"
#include "kernel_cfg.h"
#include "m5_factory_demo.h"

/*  C++ 側（m5_factory_demo_m5.cpp）が提供する。 */
extern void	m5_factory_begin(void);
extern void	m5_factory_loop(void);

/*  cxx_runtime.cpp（m5/compat）が提供。C++ グローバルコンストラクタを走らせる。 */
extern void	esp_run_init_array(void);

#if defined(TOPPERS_LX6_PROCEED_TO_KERNEL) && !defined(M5_USE_ESP_SHIM)
/*  m5_rom_libc_esp32.c（Phase H M3C）。ROM newlibのsyscall_table_ptr初期化。
 *  M5.begin()等でROM malloc/free経由のnewlib呼出しが起きる前に要る
 *  （m5_cores3_demo.cと同じ理由・同じ場所）。
 *
 *  段3で追記: M5_USE_ESP_SHIM（合成構成）のときはこの関数自体が
 *  m5_rom_libc_esp32.c側の`#if defined(TOPPERS_LX6_PROCEED_TO_KERNEL) &&
 *  !defined(M5_USE_ESP_SHIM)`ガードでコンパイルされない（同ファイル冒頭
 *  コメント参照：esp/app/wifi_sta.c/wifi_scan_run.cが呼ぶ
 *  esp32_rom_libc_init()（esp/shim/wifi_stubs.c）が同じ役目を肩代わりする
 *  ため、両方リンクすると__getreentが多重定義になる）。ここで呼出しガードを
 *  合わせないと未定義シンボル参照でリンクエラーになる（実測）。
 *  m5_cores3_eval.c（既存のLX6+wifi合成構成が使うmain_task）も同じ理由で
 *  この関数を一切呼んでいない。 */
extern void	m5_rom_libc_esp32_init(void);
#endif

void
main_task(EXINF exinf)
{
	(void) exinf;

	syslog(LOG_NOTICE, "M5 Factory Demo (TOPPERS/FMP3)");

#ifdef M5_USE_ESP_SHIM
	/*
	 *  シムヒープを**ここで**初期化する（m5_cores3_eval.cと同じ理由）。
	 *  合成構成ではoperator new/malloc/heap_caps_*がすべてesp/shimの
	 *  heap_areaへ写る。その初期化はesp_shim_initialize()の中にしか
	 *  無く、それはwifi_scan_run()（esp/app/wifi_scan_run.c、
	 *  m5_factory_begin()内のwifi_scan_check()から呼ばれる。IMU確認等の
	 *  全AC完了後、m5_factory_begin()の末尾近くで実行される）でしか
	 *  走らない。⇒ m5_factory_begin()内でM5GFXがoperator newを呼ぶ前に
	 *  ヒープだけを前倒しする必要がある（esp_shim_initialize()全体を
	 *  前倒しにはしない——PSA Crypto初期化等を含み「Wi-Fiをm5より先に
	 *  動かさない」設計の前提を壊すため）。
	 *  esp_run_init_array()（C++グローバルコンストラクタ）より前に置くこと。
	 */
	{
		extern void	esp_shim_heap_init_once(void);
		esp_shim_heap_init_once();
	}
#endif /* M5_USE_ESP_SHIM */

	/*  C++ グローバルコンストラクタを走らせてから M5 を触る。 */
	esp_run_init_array();

#if defined(TOPPERS_LX6_PROCEED_TO_KERNEL) && !defined(M5_USE_ESP_SHIM)
	m5_rom_libc_esp32_init();
#endif

	m5_factory_begin();

	for (;;) {
		m5_factory_loop();
		dly_tsk(20000);		/* 20ms周期（FactoryTest.inoのloop()ポーリングに相当） */
	}
}
