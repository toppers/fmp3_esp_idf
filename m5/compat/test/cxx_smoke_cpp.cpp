/*
 *  C++ ランタイム smoke テスト（C++側：.init_array 正制御 + アトミック参照カウント）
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
 *  検証対象（m5/compat/1-3）：
 *    (g) positive control：グローバル C++ オブジェクト g_probe のコンストラクタが
 *        .init_array 経由で実行されること。esp_run_init_array() 呼出し「前」は
 *        値が ABSENT（0），「後」は PRESENT（0xC0DECAFE）になることを1回の実行で
 *        両状態観測する（fail-closed）。
 *    (c) アトミック参照カウント：std::shared_ptr（_Lock_policy=_S_atomic）と
 *        std::atomic<uint32_t> を 2 コア（S3 SMP）から同時に触り，
 *        参照カウント／加算が壊れないこと。
 */

#include <atomic>
#include <memory>
#include <cstdint>

/*  ------------------------------------------------------------------
 *  (g) positive control：グローバルオブジェクトのコンストラクタ
 *  ------------------------------------------------------------------ */
namespace {

volatile std::uint32_t	g_ctor_ran = 0U;	/* .init_array 実行前は 0 のまま */

struct Probe {
	Probe() { g_ctor_ran = 0xC0DECAFEU; }	/* .init_array から呼ばれて初めて書く */
};

/*  名前空間スコープのグローバル＝非自明コンストラクタなので .init_array に
 *  エントリが生成される（-fno-threadsafe-statics の影響を受けない）。 */
Probe	g_probe;

/*  ------------------------------------------------------------------
 *  (c) アトミック参照カウント：共有オブジェクト
 *  ------------------------------------------------------------------ */
struct Counter {
	std::uint32_t	magic;
	Counter() : magic(0xA5A5A5A5U) {}
};

std::shared_ptr<Counter>	g_shared;		/* 2コアが同時に copy/destroy する */
std::atomic<std::uint32_t>	g_atomic{0U};	/* 2コアが同時に fetch_add する */

} /* anonymous namespace */

extern "C" {

/*  positive control の観測値を C 側へ返す。 */
std::uint32_t cxx_pc_probe_value(void)
{
	return g_ctor_ran;
}

/*  アトミックテストの初期化（main タスクがワーカ起動前に1回呼ぶ）。 */
void cxx_atomic_setup(void)
{
	/*  make_shared は libstdc++.a の _Sp_make_shared_tag::_S_eq（さらに EH
	 *  globals/pthread）を引き込むため避け，shared_ptr(new T) を使う。
	 *  参照カウントのアトミック性（_Lock_policy=_S_atomic）は同一で，本テストの
	 *  検証対象は変わらない。確保は operator new（cxx_runtime.cpp）経由。 */
	g_shared = std::shared_ptr<Counter>(new Counter());	/* use_count()==1 */
	g_atomic.store(0U, std::memory_order_relaxed);
}

/*
 *  ワーカ本体（各コアで走る）：
 *    - g_shared を n 回 copy/破棄 → 制御ブロックの参照カウントを inc/dec
 *      （2コア同時なら同一アトミックカウンタへの競合更新になる）
 *    - g_atomic を n 回 fetch_add → 決定的な総和チェック用（最終 2*n を期待）
 */
void cxx_atomic_hammer(std::uint32_t n)
{
	for (std::uint32_t i = 0U; i < n; ++i) {
		std::shared_ptr<Counter> local = g_shared;	/* refcount++ (atomic) */
		/*  制御ブロックが生きていることを軽く確認（最適化で消さないため volatile 読み） */
		volatile std::uint32_t m = local->magic;
		(void) m;
		g_atomic.fetch_add(1U, std::memory_order_relaxed);
	}													/* local 破棄で refcount-- */
}

std::uint32_t cxx_atomic_value(void)
{
	return g_atomic.load(std::memory_order_relaxed);
}

long cxx_shared_use_count(void)
{
	return (long) g_shared.use_count();
}

std::uint32_t cxx_shared_magic(void)
{
	return g_shared ? g_shared->magic : 0U;
}

} /* extern "C" */
