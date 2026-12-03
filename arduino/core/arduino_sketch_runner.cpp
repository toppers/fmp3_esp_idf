/*
 *  Arduino A-8 — スケッチランナー（setup() / loop() を直接置ける枠）
 *
 *  正本: 非公開作業記録/20260814-arduino-sketch-runner/AC.md（実装前に固定）。
 *
 *  Arduino 純正の `main.cpp` に相当する。利用者は 1 本の `.cpp` に
 *
 *      void setup(void) { ... }
 *      void loop(void)  { ... }
 *
 *  を書き、CMake へ `-DA1_ARDUINO_SKETCH=ON
 *  -DA1_ARDUINO_SKETCH_FILE=<絶対パス>` で渡す（既定は
 *  `arduino/sketch/sketch.cpp`）。
 *
 *  意味論（AC.md §1）:
 *    - `setup()` を 1 回、その後 `loop()` を**無限反復**する。
 *    - `arduino_sketch_main()` は**返らない**（Arduino 意味論。採取は窓で切れる）。
 *    - `loop()` の間にランナーは遅延を入れない（遅延はスケッチ側の責任）。
 *    - タスク文脈（MAIN_TASK）から呼ばれる。ファサード全 API の前提と同じ。
 *
 *  宣言は **C++ リンケージ**（`extern "C"` を付けない）。Arduino 純正の
 *  `main.cpp` が `void setup(void); void loop(void);` と C++ で宣言しており、
 *  スケッチ（`.cpp`）側の定義とはこちらでなければ名前が合わない。
 *
 *  反復番号の出力は**最初の 8 回と以後 100 回ごと**に間引く（AC.md §1）。
 *  遅延を持たない密なループでコンソールを溢れさせないため。判定に使う
 *  「反復 N>=3」は最初の 8 回で足りる。
 */
#include "Arduino.h"

extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);

/*  利用者が書く 2 つ（スケッチ TU 側で定義される）  */
void setup(void);
void loop(void);

extern "C" void
arduino_sketch_main(void)
{
	unsigned int	n = 0U;

	m5_log_now("==== [SKETCH] runner 開始（setup 1 回 -> loop 無限反復）====");
	m5_log_now("[SKETCH] setup 開始");
	setup();
	m5_log_now("[SKETCH] setup 完了");

	for (;;) {
		n++;
		if (n <= 8U || (n % 100U) == 0U) {
			m5_log_now_u32("[SKETCH] loop 反復 #", n);
		}
		loop();
	}
	/*  ここへは到達しない（Arduino 意味論。返らないことが仕様）  */
}
