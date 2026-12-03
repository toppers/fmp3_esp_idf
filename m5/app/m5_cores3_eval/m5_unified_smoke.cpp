/*
 *  M5 表示スモーク（ESP32-S3 CoreS3 / FMP3）— 段階2（S2）M5Unified 経路
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ビルド：-fno-exceptions -fno-rtti -fno-threadsafe-statics -std=gnu++17
 *          ＋ -include m5/idf_compat/m5_idf_prelude.h ＋ -include esp_system.h
 *
 *  このファイルの唯一の存在理由（S1 の実測を受けて）:
 *    S1 は「M5Unified の .o をリンク対象に足しても `--gc-sections` が全部捨てるので
 *    リンクは通ってしまい、未定義シンボルは 1 本も出ない」ことを実証した
 *    （非公開作業記録/20260721-m5-stage2/S1-link-boundary.md §0-2, §2.1）。
 *    したがって **`M5.begin()` を実際に呼ぶ到達可能な参照が無ければ境界は測れない**。
 *    本 TU がその「アンカー」である。ここから到達できるコードだけが最終 ELF に残り、
 *    そこで初めて実在化した未定義シンボルが S2 のスタブ実装対象になる。
 *
 *  段階1（1-4/1-5）の AC 経路は壊さない：本 TU は
 *    m5_display_smoke_run()（DisplayModel）と m5_gfx_run()（実 M5GFX 直叩き）の
 *    **後ろに**足されるだけで、それらを置き換えない。ビルドスイッチ
 *    （CMake option M5U_BEGIN、既定 ON）で丸ごと外せる＝段階1 の構成へ戻せる。
 */

#include <cstdint>
#include <cstddef>

#include "M5Unified.hpp"

#if defined(M5U_S6A_DRAW) || defined(M5U_S6B_TOUCH)
/*  S6-a／S6-b：DMA 封鎖に必要（段階1 と同じ理由。下の m5_unified_draw_s6a 参照）。 */
#include "lgfx/v1/platforms/esp32/Bus_SPI.hpp"
#include <esp_rom_sys.h>			/* esp_rom_delay_us */
#endif

#ifdef M5U_S6B_TOUCH
/*  S6-b：lgfx::gpio_in（タッチ INT 線 GPIO21 の直読み）。Touch_FT5x06.cpp と
 *  同じ include 経路を使う。**M5GFX submodule は無改変**（公開 inline を呼ぶだけ）。 */
#include "lgfx/v1/platforms/common.hpp"
#endif

/*  C 側（m5_cores3_eval.c / m5_diag.c）のログ橋。kernel.h を C++ へ持ち込まない。 */
extern "C" void m5_log_now(const char *msg);
extern "C" void m5_log_now_u32(const char *msg, unsigned int v);

/*  スタブ踏破記録の一括ダンプ（m5/shim/m5_stub_trace.c）。 */
extern "C" void m5_stub_trace_dump(const char *tag);
extern "C" unsigned int m5_stub_trace_nsites(void);
extern "C" unsigned int m5_uart_stall_count(void);

/*  begin() 段階トレースの入口/出口カウンタ（m5/shim/m5_begin_trace.c）。 */
extern "C" unsigned int m5_begin_trace_nenters(void);
extern "C" unsigned int m5_begin_trace_nleaves(void);
/*  S6-a：トレース出力の抑止（計数は継続）。理由は m5_begin_trace.c を参照。 */
extern "C" void m5_begin_trace_quiet(void);
extern "C" void m5_begin_trace_loud(void);

/*  S5：ヒープ high-water。**2 つは別アリーナ**（混同禁止）。
 *    m5_heap_report  = esp_shim_malloc / operator new の写像先（m5_heap.c（旧 m5_display_smoke_heap.c）, 32KB）
 *    m5_sbrk_report  = newlib malloc 用 _sbrk アリーナ（m5/shim/m5_libcxx_glue.c, 32KB） */
extern "C" void m5_heap_report(const char *tag);
extern "C" void m5_sbrk_report(const char *tag);

/*  LTR-553ALS 最小ドライバ（m5/shim/m5_ltr553.cpp）。 */
/*  2026-07-22 分離: センサ読み出しは m5_sensors.cpp へ移した。 */
extern "C" void m5_unified_read_sensors(void);

extern "C" {

/*
 *  ==================================================================
 *  S5（2026-07-21）：実機 run #1 の一括採取ブロック
 *  ==================================================================
 *  【設計上の絶対条件】実機 run は AXP2101 の再初期化を伴うため原則 2 回しか
 *    打てない。段階1 は「小出しに焼いて 1 項目ずつ見る」（dribble）をやって
 *    実機サイクルを仮説の墓場に費やした。**取りたいものは全部この 1 関数に
 *    載せ、1 回の起動で全部吐かせる。**
 *
 *  【沈黙を作らない】各項目は「値そのもの」を必ず 1 行出す。判定（何が良くて
 *    何が異常か）も**同じ行の直後に文字列で出す**ので、ログを後から解釈する
 *    必要が無い。最後に終端マーカを出し、「出なかった＝到達しなかった」と
 *    「出なかった＝出力が落ちた」を区別できるようにする。
 *
 *  【安全性】ここで行う HW アクセスは **read-only のみ**：
 *    - `scanID(addr)` は I2C のアドレスフェーズだけ（データ書込み無し）
 *    - `readRegister8()` はレジスタ読み出し
 *    - `getType()/isEnabled()/getSDA()` 等はメモリ上の状態を返すだけ
 *    AXP2101 への独自レジスタ書込みは一切していない（禁止事項）。
 */

/*  I2C プローブ対象（CoreS3 内蔵。CONTINUATION.md §4）。
 *  文字列は意図的に短くしてある：QEMU ハーネスの DRAM 余裕が 3KB 級しか無く
 *    （m5_qemu_sram.ld 冒頭）、説明文を .rodata へ置くとリンクが落ちる。
 *    **値の解釈（何が PASS で何が検出破綻か）は firmware ではなく
 *    非公開作業記録/20260721-m5-stage2/S5-realhw-plan.md の AC 表に書いてある。**
 *    firmware は「値」と「短い verdict トークン」だけを出す。 */
struct m5_i2c_probe_t {
	unsigned char	addr;
	const char	   *name;
};
/*
 *  S6-c #1（2026-07-21）：BMI270 の 0x69 と BMM150 の代替アドレスを追加。
 *
 *  【0x69 を足す理由（S5 の宙吊りを閉じる）】S5 実測は `0x68 BMI270 ack=0` だったが、
 *  これは矛盾ではなく**走査表の設計漏れ**だった。実ソースで確認した根拠：
 *    - BMI270_Class.hpp:80  DEFAULT_ADDRESS = 0x69   既定は 0x69（0x68 ではない）
 *    - IMU_Class.cpp:78     begin() 失敗時に 0x68 ⇄ 0x69 を入れ替えて再試行
 *    - IMU_Class.cpp:96     CoreS3/StackChan は `getAddress() == 0x69` を前提に
 *                           地磁気の軸反転を適用する＝CoreS3 では 0x69 が本命
 *  ⇒ AC: **0x68 / 0x69 のどちらかが ack=1** なら BMI270 の居場所が確定する。
 *     両方 0 なら初めて「IMU がバス上に居ない」と言える（S5 では言えなかった）。
 *
 *  【BMM150 の 0x11-0x13 を足す理由と、その限界（過大解釈しないこと）】
 *  BMM150 は CSB/SDO ピンで 0x10-0x13 のいずれかを取る。M5Unified 側は
 *  `new BMM150_Class()`（IMU_Class.cpp:123）＝**既定 0x10 でしか探さない**
 *  （BMM150 にはアドレス入替えの再試行が無い。BMI270 と違う点）。
 *  したがって 0x11-0x13 で ack=1 だった場合、それは
 *  「チップは在るが M5Unified からは永久に見つからない」という**潜在バグ**の証拠に
 *  なる（現行バグではない：地磁気が無くても他は動く）。診断目的の probe である。
 *  BMM150 は BMI270 の aux 経由ではなくメイン I2C バス上に居る
 *    （BMM150_Class.cpp:17-30 が _i2c で直接 writeRegister8/WhoAmI する）ので、
 *    このバスを走査する意味がある——これも実ソースで確認した。
 */
static const m5_i2c_probe_t m5_i2c_probes[] = {
	{ 0x34, "[AC-I2C] 0x34 AXP2101 ack=" },
	{ 0x38, "[AC-I2C] 0x38 FT6336  ack=" },
	{ 0x51, "[AC-I2C] 0x51 PCF8563 ack=" },
	{ 0x58, "[AC-I2C] 0x58 AW9523  ack=" },
	{ 0x68, "[AC-I2C] 0x68 BMI270a ack=" },
	{ 0x69, "[AC-I2C] 0x69 BMI270b ack=" },	/* S6-c: 既定側 */
	{ 0x10, "[AC-I2C] 0x10 BMM150a ack=" },
	{ 0x11, "[AC-I2C] 0x11 BMM150b ack=" },	/* S6-c: 診断のみ */
	{ 0x12, "[AC-I2C] 0x12 BMM150c ack=" },
	{ 0x13, "[AC-I2C] 0x13 BMM150d ack=" },
	/*  2026-07-22 追加：カメラ GC0308。アドレス 0x21 は**実ソースで確認済み**
	 *  （M5GFX.cpp:415 `gc0308_i2c_addr = 0x21`）。
	 *  M5GFX は autodetect で 0x21 のレジスタ 0x00 を読み、値 0x9b なら CoreS3、
	 *  そうでなければ CoreS3SE と判定する（M5GFX.cpp:1494-1509）。
	 *  S6-c 実機は getBoard()=10(CoreS3) だったので **0x9b が返った＝カメラは実在する**
	 *  と間接的に分かっていたが、それは分岐の結果からの推論であって直接の ack ではない。
	 *  ここに置くことで**直接の実測**になる。 */
	{ 0x21, "[AC-I2C] 0x21 GC0308  ack=" },
};
#define M5_I2C_NPROBE	((int)(sizeof(m5_i2c_probes) / sizeof(m5_i2c_probes[0])))

static void
m5_scan_bus(const char *tag, m5::I2C_Class &bus)
{
	m5_log_now(tag);
	m5_log_now_u32("[AC-I2C] port=", (unsigned int) bus.getPort());
	m5_log_now_u32("[AC-I2C] sda=",  (unsigned int) bus.getSDA());
	m5_log_now_u32("[AC-I2C] scl=",  (unsigned int) bus.getSCL());
	if (!bus.isEnabled()) {
		m5_log_now("[AC-I2C] VERDICT=BUS_DISABLED (走査せず)");
		return;
	}
	for (int i = 0; i < M5_I2C_NPROBE; ++i) {
		/*  scanID はアドレスフェーズのみ＝read-only。1=ACK あり。 */
		m5_log_now_u32(m5_i2c_probes[i].name,
					   bus.scanID(m5_i2c_probes[i].addr) ? 1U : 0U);
	}

	/*
	 *  2026-07-22 追加：バス全域の掃引（0x08-0x77＝I2C の有効 7bit アドレス範囲。
	 *  0x00-0x07 と 0x78-0x7F は予約なので叩かない）。
	 *
	 *  【なぜ表だけでは足りないか】上の表は「探すべきアドレスを知っている」ことが
	 *  前提である。実際 S5 は BMI270 の 0x69 を表に持っておらず「0x68 ack=0」を
	 *  宙吊りにした（S6-c で解消）。同じ失敗を繰り返さないため、
	 *  **知らないデバイスも見つかる形**にする。
	 *  特に次の 2 つは、表に足そうにも足せなかった：
	 *    - LTR-553A（環境光/近接）: そもそも CoreS3 に載っているのかも、
	 *      アドレスが 0x23 なのかも、**リポジトリ内で裏が取れない**
	 *      （M5Unified/M5GFX に LTR の実装は 1 行も無い）。推測アドレスを表に
	 *      書くと「ack=0」が「居ない」なのか「アドレスが違う」なのか区別できない。
	 *    - BMM150: 0x10-0x13 が全て ack=0 で、メインバスに居ないことは分かったが
	 *      **どこに居るのかは未確定**（BMI270 の aux 配下という仮説は未検証）。
	 *  掃引なら「バス上に在るものの全集合」が出るので、この 2 つの問いに
	 *  **推測を挟まずに**答えられる。
	 *
	 *  【出力量】ACK したアドレスだけを 1 行出す（120 行出さない）。
	 *  最後に総数を出すので「0 件」と「掃引そのものが走らなかった」を区別できる。
	 *  read-only である点は表と同じ（scanID はアドレスフェーズのみ）。
	 */
	{
		unsigned int	nfound = 0U;

		m5_log_now("[AC-I2C] ---- 全域掃引 0x08-0x77（ACK したものだけ列挙）----");
		for (int a = 0x08; a <= 0x77; ++a) {
			if (bus.scanID((uint8_t) a)) {
				m5_log_now_u32("[AC-I2C] sweep ACK addr=", (unsigned int) a);
				nfound++;
			}
		}
		m5_log_now_u32("[AC-I2C] sweep 合計 ACK 数=", nfound);
	}
}

/*
 *  2026-08-01（LX6+M5+wifi合成構成・実機ハング根治）：以下（202行目相当〜
 *  m5_ex_i2c_begin_ac定義まで）はS3固有ペリフェラルの絶対アドレス直読み
 *  （DR_REG_SYSTEM_BASE=0x600C0000等、S3のsoc/reg_base.h/system_reg.hの値を
 *  直書き）。classic ESP32(LX6)ではこのアドレス空間に何もマップされて
 *  おらず、実機でバスがストールして完全にハングした（実測：UART出力が
 *  `[AC-EX] VERDICT in_route=FAIL_M`の途中で完全停止。design.md §10.7）。
 *  LX6では丸ごとスキップする（呼び出し側258行目付近の#ifndefも同様に
 *  条件追加済み）。
 */
#if !defined(M5_QEMU_HARNESS) && !defined(TOPPERS_LX6_PROCEED_TO_KERNEL)
/*
 *  Ex_I2C.begin() の実機確認（AC は 非公開作業記録/20260722-ex-i2c-begin/AC.md）
 *
 *  【何を決着させるのか】
 *  2026-07-22 の調査は「外部 I2C（Port A, port=0）の掃引 0 件は無情報だった」と
 *  主張した。根拠は `M5.Ex_I2C.begin()` が呼ばれていないこと（M5Unified.cpp:1687 は
 *  setPort のみ。begin は :2672 にあるが cfg.external_rtc/imu が既定 false で通らない）。
 *  しかしこの主張には未確認の前提が 1 つある：**I2C_EXT0 のクロックが
 *  ブートローダ既定で有効なら、begin なしでもバスは生きており主張の方が誤り**になる。
 *  ここはそれを反証可能な形で測る。
 *
 *  【なぜ SYSTEM レジスタを直読するのか】
 *  クロックが止まった I2C0 のレジスタを read/write back する方が直接的だが、
 *  **ゲート中の read はハングし得る**。SYSTEM ペリフェラルは常時クロック供給
 *  なので安全に読め、しかも得られる情報は同じである。
 *
 *  【番地とビットの根拠（推測しない）】
 *    esp-idf/components/soc/esp32s3/register/soc/system_reg.h
 *      :105  SYSTEM_PERIP_CLK_EN0_REG = DR_REG_SYSTEM_BASE + 0x18
 *      :367  SYSTEM_PERIP_RST_EN0_REG = DR_REG_SYSTEM_BASE + 0x20
 *      :252  SYSTEM_I2C_EXT0_CLK_EN = BIT(7)   / :514 SYSTEM_I2C_EXT0_RST = BIT(7)
 *      :186  SYSTEM_I2C_EXT1_CLK_EN = BIT(18)  / :448 SYSTEM_I2C_EXT1_RST = BIT(18)
 *    esp-idf/components/soc/esp32s3/register/soc/reg_base.h:59
 *      DR_REG_SYSTEM_BASE = 0x600C0000
 *  soc ヘッダを C++ から include すると M5Unified 側と衝突し得るので、
 *  **確定した番地を直に書き、根拠を上に残す**方針を採る。
 *
 *  read-only である（本関数は SYSTEM レジスタを 1 ビットも書かない）。
 *  クロックを変えるのは `Ex_I2C.begin()` → `m5gfx::i2c::init()` →
 *  シムの `i2c_new_master_bus`（m5/shim/m5_idf_stubs.c:70）という既存経路だけ。
 */
#define M5_SYS_CLK_EN0_REG	((volatile uint32_t *)(uintptr_t)0x600C0018U)
#define M5_SYS_RST_EN0_REG	((volatile uint32_t *)(uintptr_t)0x600C0020U)
#define M5_SYS_I2C_EXT0_BIT	(1U << 7)
#define M5_SYS_I2C_EXT1_BIT	(1U << 18)

static void
m5_ex_i2c_begin_ac(void)
{
	uint32_t	clk_before, rst_before, clk_after, rst_after;
	bool		rc;

	m5_log_now("[AC-EX] ---- Ex_I2C.begin() の前後を測る ----");

	/*  AC-E1/E2/E3：begin() を呼ぶ「前」の状態  */
	clk_before = *M5_SYS_CLK_EN0_REG;
	rst_before = *M5_SYS_RST_EN0_REG;
	m5_log_now_u32("[AC-EX] before CLK_EN0=", (unsigned int) clk_before);
	m5_log_now_u32("[AC-EX] before RST_EN0=", (unsigned int) rst_before);
	m5_log_now_u32("[AC-EX] before EXT0(port0/PortA) clk=",
				   (unsigned int) ((clk_before & M5_SYS_I2C_EXT0_BIT) != 0U));
	m5_log_now_u32("[AC-EX] before EXT0 rst=",
				   (unsigned int) ((rst_before & M5_SYS_I2C_EXT0_BIT) != 0U));
	/*  AC-E3：内蔵バス（EXT1）は実機で動いている＝既知。ここが 0 なら
	 *  測り方が壊れている（ビット位置か番地が違う）。判定を先に出す。  */
	m5_log_now_u32("[AC-EX] before EXT1(port1/内蔵) clk=",
				   (unsigned int) ((clk_before & M5_SYS_I2C_EXT1_BIT) != 0U));
	m5_log_now(((clk_before & M5_SYS_I2C_EXT1_BIT) != 0U)
			   ? "[AC-EX] VERDICT probe=PASS_EXT1_CLK_ON (測り方は妥当)"
			   : "[AC-EX] VERDICT probe=FAIL_EXT1_CLK_OFF (測り方が壊れている)");

	/*  AC-E1 の本判定。ここが SET なら「掃引は有効だった」＝訂正の方が誤り。 */
	m5_log_now(((clk_before & M5_SYS_I2C_EXT0_BIT) != 0U)
			   ? "[AC-EX] VERDICT before=EXT0_ALREADY_ON (訂正が誤り／掃引は有効だった)"
			   : "[AC-EX] VERDICT before=EXT0_OFF (掃引は無情報だった)");

	/*  Ex_I2C.begin()。返り値を捨てない（m5gfx::i2c::init の has_value）。 */
	rc = M5.Ex_I2C.begin();
	m5_log_now_u32("[AC-EX] Ex_I2C.begin() rc=", (unsigned int) (rc ? 1U : 0U));

	/*  AC-E4/E5：begin() を呼んだ「後」の状態  */
	clk_after = *M5_SYS_CLK_EN0_REG;
	rst_after = *M5_SYS_RST_EN0_REG;
	m5_log_now_u32("[AC-EX] after  CLK_EN0=", (unsigned int) clk_after);
	m5_log_now_u32("[AC-EX] after  RST_EN0=", (unsigned int) rst_after);
	m5_log_now_u32("[AC-EX] after  EXT0 clk=",
				   (unsigned int) ((clk_after & M5_SYS_I2C_EXT0_BIT) != 0U));
	m5_log_now_u32("[AC-EX] after  EXT0 rst=",
				   (unsigned int) ((rst_after & M5_SYS_I2C_EXT0_BIT) != 0U));

	/*  変化そのものを判定する（before/after の両方を見ないと
	 *  「元から ON だった」と「begin が効いた」が区別できない）。  */
	if (((clk_before & M5_SYS_I2C_EXT0_BIT) == 0U)
		&& ((clk_after & M5_SYS_I2C_EXT0_BIT) != 0U)) {
		m5_log_now("[AC-EX] VERDICT begin=PASS_CLK_TURNED_ON (0->1 を観測)");
	}
	else if (((clk_before & M5_SYS_I2C_EXT0_BIT) != 0U)
			 && ((clk_after & M5_SYS_I2C_EXT0_BIT) != 0U)) {
		m5_log_now("[AC-EX] VERDICT begin=NOCHANGE_ALREADY_ON");
	}
	else {
		m5_log_now("[AC-EX] VERDICT begin=FAIL_CLK_STILL_OFF");
	}

	/*  `isEnabled()` は何を見ているのか（I2C_Class.hpp:132 は
	 *  `_port_num >= 0` を返すだけ＝setPort されたかどうか）。
	 *  begin() 前でも true になるので、掃引のガードとして**機能していない**。
	 *  これを実機の値として残す（記録の裏取り）。  */
	m5_log_now_u32("[AC-EX] Ex_I2C.isEnabled()=",
				   (unsigned int) (M5.Ex_I2C.isEnabled() ? 1U : 0U));

	/*  このテストが証明しないこと（AC.md §3）を出力にも残す。
	 *  Port A に何も挿さっていないので、後続の掃引 0 件は
	 *  「バスが生きていて空」と「まだ死んでいる」の両方と整合する。  */
	m5_log_now("[AC-EX] 注意: Port A に装着が無い間は、後続の掃引 0 件は無情報");

	/*
	 *  切り分け計装（2026-07-22 追加）
	 *
	 *  【なぜ要るか】Unit DLight を Port A に装着しても外部掃引が 0 件だった
	 *  （AC-P1 不成立、build/portA/s6c-run1.log）。クロックは 0->1 になり、
	 *  begin() rc=1、AW9523 の BUS_OUT_EN/BOOST_EN も 1 で、コードを読む限り
	 *  port 0 と port 1 の経路に差が無い。**読むのをやめて測る。**
	 *
	 *  【設計】内蔵バス（port 1）は実機で動いている＝**参照系**である。
	 *  同じレジスタを port 0 と port 1 で並べて出し、**差が出た箇所**を見る。
	 *  片方だけ見ても「その値が正常か」を判断できない。
	 *
	 *  【番地の根拠（推測しない）】
	 *    reg_base.h:9   DR_REG_GPIO_BASE     = 0x60004000
	 *    reg_base.h:24  DR_REG_I2C_EXT_BASE  = 0x60013000（I2C0）／I2C1 = 0x60027000
	 *    gpio_reg.h:165 GPIO_IN_REG          = base + 0x3C
	 *    gpio_reg.h:109 GPIO_ENABLE_REG      = base + 0x20
	 *    gpio_reg.h:7789 GPIO_FUNC0_OUT_SEL_CFG_REG = base + 0x554（以降 +4/pin）
	 *    i2c_reg.h:151  I2C_SR_REG           = I2Cn base + 0x8
	 *  すべて **read-only**。1 ビットも書かない。
	 *
	 *  CoreS3 の配線: Port A = SCL:GPIO1 / SDA:GPIO2、内蔵 = SCL:GPIO11 / SDA:GPIO12
	 */
	{
		volatile uint32_t *const gpio_in  = (volatile uint32_t *)(uintptr_t)0x6000403CU;
		volatile uint32_t *const gpio_en  = (volatile uint32_t *)(uintptr_t)0x60004020U;
		volatile uint32_t *const func_sel = (volatile uint32_t *)(uintptr_t)0x60004554U;
		volatile uint32_t *const i2c0_sr  = (volatile uint32_t *)(uintptr_t)0x60013008U;
		volatile uint32_t *const i2c1_sr  = (volatile uint32_t *)(uintptr_t)0x60027008U;
		const uint32_t	in = *gpio_in;
		const uint32_t	en = *gpio_en;

		m5_log_now("[AC-EX] ---- 切り分け: port0(PortA) vs port1(内蔵) ----");

		/*  最重要：SDA/SCL の実レベル。装着＋給電＋プルアップが効いていれば
		 *  アイドル時は High。ここが Low なら通信以前の問題（電源・結線）。  */
		m5_log_now_u32("[AC-EX] LVL PortA  SCL(gpio1)=", (unsigned int)((in >> 1) & 1U));
		m5_log_now_u32("[AC-EX] LVL PortA  SDA(gpio2)=", (unsigned int)((in >> 2) & 1U));
		m5_log_now_u32("[AC-EX] LVL 内蔵   SCL(gpio11)=", (unsigned int)((in >> 11) & 1U));
		m5_log_now_u32("[AC-EX] LVL 内蔵   SDA(gpio12)=", (unsigned int)((in >> 12) & 1U));

		/*  出力ドライバの有効化ビット（bit0=SCL, bit1=SDA として詰める）。  */
		m5_log_now_u32("[AC-EX] EN  PortA  {SCL,SDA}=",
					   (unsigned int)(((en >> 1) & 1U) | (((en >> 2) & 1U) << 1)));
		m5_log_now_u32("[AC-EX] EN  内蔵   {SCL,SDA}=",
					   (unsigned int)(((en >> 11) & 1U) | (((en >> 12) & 1U) << 1)));

		/*  GPIO マトリクスの出力信号割付（set_pin が張ったか）。  */
		m5_log_now_u32("[AC-EX] FUNC_OUT gpio1 =", (unsigned int) func_sel[1]);
		m5_log_now_u32("[AC-EX] FUNC_OUT gpio2 =", (unsigned int) func_sel[2]);
		m5_log_now_u32("[AC-EX] FUNC_OUT gpio11=", (unsigned int) func_sel[11]);
		m5_log_now_u32("[AC-EX] FUNC_OUT gpio12=", (unsigned int) func_sel[12]);

		/*
		 *  入力側のルーティング（2026-07-22 追加。**ここが未測定だった**）
		 *
		 *  出力だけ見て「マトリクスは正常」と判断していたが、**入力が壊れていれば
		 *  SCL/SDA を出力できてもデバイスからの ACK を読み取れず、全アドレスが
		 *  NACK に見える**。観測（電気的に正常・設定同一・なのに 0 件）と整合する。
		 *
		 *  `set_pin` は `esp_rom_gpio_connect_in_signal(pin, …_in_sig, 0)` を呼ぶ
		 *  （common.cpp:1183,1184,1196,1197）。その結果は
		 *  **GPIO_FUNCn_IN_SEL_CFG_REG（n = 信号番号）**に入る。
		 *
		 *  番地【gpio_reg.h:2669】GPIO_FUNC0_IN_SEL_CFG_REG = 0x60004000 + 0x154
		 *  信号番号【gpio_sig_map.h:169-176】
		 *    I2CEXT0_SCL=89 / SDA=90（Port A）、I2CEXT1_SCL=91 / SDA=92（内蔵）
		 *  期待: 89→gpio1, 90→gpio2, 91→gpio11, 92→gpio12
		 *  （下位 6bit が GPIO 番号、bit7 = マトリクス経由フラグ）
		 */
		{
			volatile uint32_t *const in_sel =
				(volatile uint32_t *)(uintptr_t)0x60004154U;
			static const int	sig[4]  = { 89, 90, 91, 92 };
			static const int	want[4] = {  1,  2, 11, 12 };
			unsigned int		ok = 1U;
			int					i;

			m5_log_now("[AC-EX] ---- 入力側ルーティング（FUNC_IN_SEL）----");
			for (i = 0; i < 4; ++i) {
				const uint32_t	v = in_sel[sig[i]];

				m5_log_now_u32("[AC-EX] IN_SEL sig=", (unsigned int) sig[i]);
				m5_log_now_u32("[AC-EX]   val=", (unsigned int) v);
				m5_log_now_u32("[AC-EX]   gpio(下位6bit)=", (unsigned int)(v & 0x3FU));
				m5_log_now_u32("[AC-EX]   期待gpio=", (unsigned int) want[i]);
				if ((unsigned int)(v & 0x3FU) != (unsigned int) want[i]) {
					ok = 0U;
				}
			}
			m5_log_now((ok != 0U)
					   ? "[AC-EX] VERDICT in_route=PASS_ALL_CORRECT"
					   : "[AC-EX] VERDICT in_route=FAIL_MISROUTED (入力が繋がっていない)");
		}

		/*  I2C ペリフェラルの状態レジスタ（クロック供給済みなので安全に読める）。  */
		m5_log_now_u32("[AC-EX] I2C0 SR=", (unsigned int) *i2c0_sr);
		m5_log_now_u32("[AC-EX] I2C1 SR=", (unsigned int) *i2c1_sr);

		/*
		 *  プルダウン判別（AC は AC-portA.md 追補・採取前に確定済）
		 *
		 *  【なぜ要るか】上の `LVL …=1` は証拠として弱い。`set_pin`
		 *  （common.cpp:1181,1195）が **内部プルアップ**を有効にしているので、
		 *  ユニットが繋がっていなくても High になる。
		 *
		 *  【判別法】内部プルダウンへ切り替えて読む。
		 *    外部プルアップ有り（給電＋結線されている）
		 *      → 外部(10kΩ級)が内部プルダウン(45kΩ級)に勝って **High**
		 *    外部プルアップ無し（未給電／未結線）
		 *      → 内部プルダウンが勝って **Low**
		 *  フロートさせず**プルダウンで引く**のは、浮いた線の読みが不定に
		 *  なるのを避け、判定を決定的にするため。
		 *
		 *  【positive control】内蔵バス(GPIO11/12)は基板上のデバイスが確実に
		 *  給電されており外部プルアップがある。**ここが High のままでなければ
		 *  判別法自体が壊れている**（内部プルダウンが常に勝つ）＝Port A の
		 *  測定は無意味になる。だから内蔵も同じ手順で測る。
		 *
		 *  プル設定は一時変更し、直後にプルアップへ戻す。
		 */
		{
			static const int	pins[4] = { 1, 2, 11, 12 };
			unsigned int		lvl[4];
			int					i;

			for (i = 0; i < 4; ++i) {
				m5gfx::pinMode(pins[i], m5gfx::pin_mode_t::input_pulldown);
			}
			esp_rom_delay_us(2000);		/* 線が落ち着くのを待つ */
			for (i = 0; i < 4; ++i) {
				lvl[i] = m5gfx::gpio_in((int_fast8_t) pins[i]) ? 1U : 0U;
			}

			/*
			 *  negative control（これが無いと本判別は always-pass になり得る）
			 *
			 *  「全部 High」は 2 通りに読める:
			 *    (a) プルダウンが効いたが外部プルアップに負けた ＝ 求めている結論
			 *    (b) プルダウンの書込みがそもそも効いていない ＝ 判定は無意味
			 *  レベルを見るだけでは (a) と (b) を区別できない。
			 *  **IO_MUX を読み返して、FUN_PU=0 かつ FUN_PD=1 になっていること**を
			 *  示せば (b) を潰せる。
			 *
			 *  番地【io_mux_reg.h:204,208,250,257／reg_base.h:18】:
			 *    DR_REG_IO_MUX_BASE=0x60009000、GPIO n → base + (n+1)*4
			 *    FUN_PD=BIT(7)（:42） FUN_PU=BIT(8)（:47）
			 */
			{
				volatile uint32_t *const iomux =
					(volatile uint32_t *)(uintptr_t)0x60009000U;
				unsigned int	ok = 1U;

				for (i = 0; i < 4; ++i) {
					const uint32_t	v = iomux[pins[i] + 1];

					m5_log_now_u32("[AC-EX] PD IOMUX(pin)=", (unsigned int) pins[i]);
					m5_log_now_u32("[AC-EX]    val=", (unsigned int) v);
					m5_log_now_u32("[AC-EX]    FUN_PU(期待0)=",
								   (unsigned int) ((v >> 8) & 1U));
					m5_log_now_u32("[AC-EX]    FUN_PD(期待1)=",
								   (unsigned int) ((v >> 7) & 1U));
					if ((((v >> 8) & 1U) != 0U) || (((v >> 7) & 1U) == 0U)) {
						ok = 0U;
					}
				}
				m5_log_now((ok != 0U)
						   ? "[AC-EX] VERDICT pd_applied=PASS_PULLDOWN_REALLY_SET"
						   : "[AC-EX] VERDICT pd_applied=FAIL_WRITE_HAD_NO_EFFECT (判定は無意味)");
			}
			/*  後始末：必ずプルアップへ戻す（戻さないと後続の掃引が壊れる）。 */
			for (i = 0; i < 4; ++i) {
				m5gfx::pinMode(pins[i], m5gfx::pin_mode_t::input_pullup);
			}
			esp_rom_delay_us(2000);

			m5_log_now("[AC-EX] ---- プルダウン判別（外部プルアップの有無）----");
			m5_log_now_u32("[AC-EX] PD PortA SCL(g1)=",  lvl[0]);
			m5_log_now_u32("[AC-EX] PD PortA SDA(g2)=",  lvl[1]);
			m5_log_now_u32("[AC-EX] PD 内蔵  SCL(g11)=", lvl[2]);
			m5_log_now_u32("[AC-EX] PD 内蔵  SDA(g12)=", lvl[3]);

			/*  AC-Q1：判別法そのものの妥当性を先に判定する。 */
			m5_log_now(((lvl[2] != 0U) && (lvl[3] != 0U))
					   ? "[AC-EX] VERDICT pd_probe=PASS_INTERNAL_STAYS_HIGH (判別法は妥当)"
					   : "[AC-EX] VERDICT pd_probe=FAIL_INTERNAL_WENT_LOW (判別法が壊れている)");

			/*  AC-Q2：Port A の外部プルアップの有無。 */
			if ((lvl[0] != 0U) && (lvl[1] != 0U)) {
				m5_log_now("[AC-EX] VERDICT portA=EXT_PULLUP_PRESENT (給電＋結線あり／原因は通信側)");
			}
			else if ((lvl[0] == 0U) && (lvl[1] == 0U)) {
				m5_log_now("[AC-EX] VERDICT portA=NO_EXT_PULLUP (未給電か未結線)");
			}
			else {
				m5_log_now("[AC-EX] VERDICT portA=ASYMMETRIC (片側のみ／要調査)");
			}

			/*  AC-Q3：後始末が効いていること。 */
			m5_log_now_u32("[AC-EX] 復帰後 PortA SCL/SDA=",
						   (unsigned int)((m5gfx::gpio_in(1) ? 1U : 0U)
										  | ((m5gfx::gpio_in(2) ? 1U : 0U) << 1)));
		}

		/*
		 *  I2C0 と I2C1 のレジスタ全比較（2026-07-22）
		 *
		 *  【ここまでで分かったこと】Port A は電気的に正常（外部プルアップ実在＝
		 *  給電＋結線あり。negative control 付きで確認）。ピン・マトリクス・
		 *  クロックゲートも port1 と同一。それでも ACK が 1 件も無い。
		 *  ⇒ 残るのは **I2C ペリフェラルの設定そのもの**。
		 *
		 *  【設計】I2C1（内蔵）は実機で動いている＝**参照系**。
		 *  同じオフセットを I2C0 と突き合わせ、**差のあるレジスタだけ**を出す。
		 *  片方だけ眺めても「その値が正しいか」は判断できない。
		 *  差が 0 件なら、原因はペリフェラル設定ではない（別の所を探す）。
		 *
		 *  read-only。1 ビットも書かない。
		 *  番地【reg_base.h:24】I2C0=0x60013000 ／ I2C1=0x60027000
		 */
		{
			volatile uint32_t *const b0 = (volatile uint32_t *)(uintptr_t)0x60013000U;
			volatile uint32_t *const b1 = (volatile uint32_t *)(uintptr_t)0x60027000U;
			unsigned int	ndiff = 0U;
			int				k;

			m5_log_now("[AC-EX] ---- I2C0 vs I2C1 レジスタ比較（差のみ列挙）----");
			for (k = 0; k < 32; ++k) {
				const uint32_t	v0 = b0[k];
				const uint32_t	v1 = b1[k];

				if (v0 != v1) {
					m5_log_now_u32("[AC-EX] DIFF off=", (unsigned int)(k * 4));
					m5_log_now_u32("[AC-EX]   I2C0=", (unsigned int) v0);
					m5_log_now_u32("[AC-EX]   I2C1=", (unsigned int) v1);
					ndiff++;
				}
			}
			m5_log_now_u32("[AC-EX] レジスタ差分件数=", ndiff);
			m5_log_now((ndiff != 0U)
					   ? "[AC-EX] VERDICT regcmp=DIFF_FOUND (設定差が原因の候補)"
					   : "[AC-EX] VERDICT regcmp=IDENTICAL (設定は同一／原因は別)");
		}
	}
}
#endif /* !M5_QEMU_HARNESS && !TOPPERS_LX6_PROCEED_TO_KERNEL */

void
m5_unified_collect_ac(void)
{
	m5_log_now("==== [AC] S5 collect BEGIN ====");

	/* ---- (1) getBoard() — S5 の第一 AC ------------------------------
	 *  `getBoard() != 0` は検出成功の証拠に**ならない**（fallback が必ず非 0 を
	 *  入れるため。S3-qemu-reachability.md §4-2）。値そのもので判定する。
	 *  10=CoreS3 / 17=CoreS3SE / 137=AtomS3Lite(=S3 既定の fallback_board)。 */
	{
		const unsigned int b = (unsigned int) M5.getBoard();

		m5_log_now_u32("[AC] getBoard=", b);
		m5_log_now(((b == 10U) || (b == 17U))
				   ? "[AC] VERDICT board=PASS_CORES3"
				   : ((b == 137U) ? "[AC] VERDICT board=FALLBACK_ATOMS3LITE"
								  : ((b == 0U) ? "[AC] VERDICT board=ZERO_BEGIN_NOT_RUN"
											   : "[AC] VERDICT board=UNEXPECTED")));
	}

	/* ---- (2) I2C バスの実 configuration ＋ アドレス走査（read-only）----
	 *  CoreS3 の内部 I2C 実配線は SCL=G11/SDA=G12。fallback(137) が発火すると
	 *  G39/G38 になる（S3 §4-2）ので、pin 値そのものが fallback の独立な裏付け。 */
	m5_scan_bus("[AC] --- In_I2C ---", M5.In_I2C);
#if !defined(M5_QEMU_HARNESS) && !defined(TOPPERS_LX6_PROCEED_TO_KERNEL)
	m5_ex_i2c_begin_ac();		/*  Ex_I2C.begin() の前後を測る（下記）  */
#endif
	m5_scan_bus("[AC] --- Ex_I2C ---", M5.Ex_I2C);

	/* ---- (3) PMIC / RTC / IMU / Touch の型判定結果 --------------------
	 *  pmic_t: 0=unknown 4=axp2101。imu_t: 0=none 6=bmi270（各 hpp の列挙順）。 */
	{
		const unsigned int pt = (unsigned int) M5.Power.getType();

		m5_log_now_u32("[AC] Power.getType=", pt);
		m5_log_now((pt == 4U) ? "[AC] VERDICT pmic=PASS_AXP2101"
							  : "[AC] VERDICT pmic=NOT_AXP2101");
	}
	m5_log_now_u32("[AC] Rtc.isEnabled=", M5.Rtc.isEnabled() ? 1U : 0U);
	{
		const unsigned int it = (unsigned int) M5.Imu.getType();

		m5_log_now_u32("[AC] Imu.getType=", it);
		m5_log_now((it == 6U) ? "[AC] VERDICT imu=PASS_BMI270"
							  : "[AC] VERDICT imu=NOT_BMI270");
	}
	m5_log_now_u32("[AC] Touch.isEnabled=", M5.Touch.isEnabled() ? 1U : 0U);

	/* ---- (4) タッチ FT6336 の ID レジスタ直読み（read-only）-----------
	 *  CONTINUATION.md §5-1(a)。`Touch_FT5x06::_check_init()` は失敗しても黙るので、
	 *  `PT ... = 1` が出たかどうかとは**独立に**素の I2C で ID を読む。
	 *  期待: 0xA8(VENDID)=0x11(FocalTech)。全部 0x00/0xFF なら 0x38 無応答。 */
	if (M5.In_I2C.isEnabled()) {
		m5_log_now_u32("[AC-FT] 0xA3 CHIPID=",
					   (unsigned int) M5.In_I2C.readRegister8(0x38, 0xA3, 100000));
		m5_log_now_u32("[AC-FT] 0xA8 VENDID=",
					   (unsigned int) M5.In_I2C.readRegister8(0x38, 0xA8, 100000));
		m5_log_now_u32("[AC-FT] 0xA6 FIRMID=",
					   (unsigned int) M5.In_I2C.readRegister8(0x38, 0xA6, 100000));
	}
	else {
		m5_log_now("[AC-FT] SKIPPED (In_I2C disabled)");
	}

	/* ---- (5) ディスプレイ実測値（描画そのものは S6）。期待 320x240 ----- */
	m5_log_now_u32("[AC] Display.width=",  (unsigned int) M5.Display.width());
	m5_log_now_u32("[AC] Display.height=", (unsigned int) M5.Display.height());

	/* ---- (6) ヒープ high-water（2 つは別アリーナ・混同禁止）--------- */
	m5_heap_report("[AC] --- heap: esp_shim_malloc arena ---");
	m5_sbrk_report("[AC] --- heap: _sbrk arena (別物) ---");

	/* ---- (7) 計装そのものの健全性（沈黙の一義化）---------------------
	 *  入口>出口 なら「戻ってこなかった段階がある」＝直前の [BEGIN] -> が停止段階。
	 *  uart_stall != 0 ならログに文字欠落がある（＝欠落を黙って起こさない）。 */
	m5_log_now_u32("[AC] trace enters=", m5_begin_trace_nenters());
	m5_log_now_u32("[AC] trace leaves=", m5_begin_trace_nleaves());
	m5_log_now_u32("[AC] stub nsites=",  m5_stub_trace_nsites());
	m5_log_now_u32("[AC] uart stall=",   m5_uart_stall_count());

	/*  終端マーカ。この行が無ければ「上のどこかで止まった」と読んでよい。 */
	m5_log_now("==== [AC] S5 collect END (all items captured) ====");
}

#ifdef M5U_S6A_DRAW
/*
 *  ==================================================================
 *  S6-a（2026-07-21）：描画の非退行（段階2 唯一の end-to-end positive control）
 *  ==================================================================
 *  【何を確かめるのか】段階1 で実機達成した LCD 描画が、**M5Unified を導入し
 *    M5.begin() を通した後でも壊れていない**こと。ログでは原理的に判らない
 *    （S5-analysis §8-8：「描画完了」はコードが通ったことしか言わない）ので、
 *    **人が画面を見て Yes/No を答える**のが唯一の判定手段である。
 *    AC の本文は 非公開作業記録/20260721-m5-stage2/S6a-plan.md §1。
 *
 *  【なぜ M5.Display で描くのか】段階1 の描画は `m5_gfx_run()` 内の**別インスタンス**
 *    （`display`）で、**M5.begin() より前**に行われる。M5.begin() は P1
 *    `M5GFX::init_impl` をもう一度走らせてパネルを初期化し直す（S5 実機で実測：
 *    L3388 の P1、返り値 1）ので、段階1 の描画内容は**その時点で消える**。
 *    したがって「run の最後に画面に何が残っているか」を見る S6-a は、
 *    **M5.begin() の後に M5.Display で描く**のでなければ意味を成さない。
 *
 *  【DMA 封鎖が必須（安全上の要点）】本ポートは GDMA を実装していないため、
 *    段階1 は `m5_gfx_run()` で `Bus_SPI` の `dma_channel` を 0 に落として
 *    CPU FIFO 経路へ寄せている（m5_cores3_eval_gfx.cpp の [DIAG-DMA] ブロック）。
 *    **M5.Display は別インスタンスなのでその封鎖が効いていない。**
 *    S5 の run では M5.Display で 1 ドットも描かなかったので露見しなかった。
 *    S6-a は描くので、**描く前に同じ封鎖を M5.Display に対しても行う**。
 *    M5GFX/M5Unified submodule は無改変（公開 API の config()/getPanel() のみ）。
 *
 *  【安全境界】描画（SPI）と M5.update()（I2C ポーリング）のみ。
 *    AXP2101 への独自レジスタ書込みは**一切しない**。
 */
void
m5_unified_draw_s6a(void)
{
	auto &lcd = M5.Display;

	m5_log_now("==== [S6A] 描画の非退行チェック開始（M5.begin() の後・M5.Display）====");
	m5_log_now_u32("[S6A] Display.width=",  (unsigned int) lcd.width());
	m5_log_now_u32("[S6A] Display.height=", (unsigned int) lcd.height());

	/* ---- (0) DMA 封鎖（上の理由。描く前に必ず）---------------------- */
	{
		lgfx::v1::Panel_Device *panel = lcd.getPanel();
		lgfx::v1::IBus		   *bus   = (panel != nullptr) ? panel->getBus() : nullptr;

		if ((bus != nullptr) && (bus->busType() == lgfx::v1::bus_type_t::bus_spi)) {
			auto *sbus = static_cast<lgfx::v1::Bus_SPI *>(bus);
			auto  bcfg = sbus->config();		/* 値コピー（getter は const&） */

			m5_log_now_u32("[S6A] 封鎖前 dma_channel(3=AUTO)=",
						   (unsigned int) bcfg.dma_channel);
			bcfg.dma_channel = 0;
			sbus->config(bcfg);
			m5_log_now_u32("[S6A] 封鎖後 dma_channel(期待0)=",
						   (unsigned int) sbus->config().dma_channel);
		}
		else {
			/*  沈黙を作らない：封鎖できなかったことを必ず 1 行申告する。
			 *  この行が出た run で描画がハングしたら、原因は DMA 経路である。 */
			m5_log_now("[S6A] NOTE: SPI バスを取得できず DMA を封鎖できなかった"
					   "（描画が DMA 経路に入る恐れ）");
		}
	}

	/*  パネル未検出時は描かない（QEMU には CoreS3 の HW が無く、M5.begin() は
	 *  fallback_board へ落ちる＝パネルは初期化されていない。未初期化のパネルへ
	 *  転送すると SPI 完了待ちで固まり得るので、**沈黙ではなく 1 行申告して抜ける**）。
	 *  実機ではここへ入らないこと自体が異常＝AC の切り分け材料になる。 */
	if ((lcd.width() <= 0) || (lcd.height() <= 0)) {
		m5_log_now("[S6A] SKIPPED: パネル未検出（width/height=0）＝実機なら異常");
		m5_log_now("==== [S6A] 描画の非退行チェック完了（SKIPPED）====");
		return;
	}

	/* ---- (1) 静止画（段階1 と同一の構図）------------------------------
	 *  段階1（m5_cores3_eval_gfx.cpp の描画ブロック）と**同じ色・同じ配置**に
	 *    してある。「段階1 と同じ絵が出るか」が AC なので、意図的に揃えている。
	 *  1 箇所だけ段階1 と違えてある：2 行目を "S6a: M5Unified" にした。
	 *    これが無いと、**段階1 のビルドが焼かれたままでも同じ絵が出てしまい、
	 *    「新しいビルドが走った」ことを目視で区別できない**（＝AC が識別力を失う）。 */
	lcd.startWrite();
	lcd.fillScreen(0x0000);										/* 黒でクリア     */
	lcd.fillRect(8, 8, lcd.width() - 16, 40, 0x001F);			/* 青の帯         */
	lcd.drawRect(4, 4, lcd.width() - 8, lcd.height() - 8, 0xFFFF);	/* 白枠       */
	lcd.setTextColor(0xFFFF);
	lcd.setTextSize(2);
	lcd.setCursor(18, 20);
	lcd.print("FMP3 on CoreS3");
	lcd.setTextSize(1);
	lcd.setCursor(18, 60);
	lcd.print("S6a: M5Unified M5.begin() OK");
	lcd.fillCircle(60,  lcd.height() - 60, 28, 0xF800);			/* 赤             */
	lcd.fillCircle(140, lcd.height() - 60, 28, 0x07E0);			/* 緑             */
	lcd.fillCircle(220, lcd.height() - 60, 28, 0xFFE0);			/* 黄             */
	lcd.drawCircle(140, lcd.height() - 60, 40, 0xFFFF);			/* 白い輪         */
	lcd.endWrite();
	m5_log_now("[S6A] 静止画の描画完了（endWrite まで到達）");

	/*  以降 M5.update() を 600 回呼ぶ（P8 は --wrap 対象）。出力だけ止める。
	 *  カウンタは数え続けるので「enters == leaves」の健全性判定は生きている。
	 *  抑止したことを申告するので沈黙は両義にならない（理由は m5_begin_trace.c）。 */
	m5_begin_trace_quiet();
	m5_log_now("[S6A] 以降 [BEGIN] の**出力のみ**抑止（M5.update()×600 のため。計数は継続）");

	/* ---- (2) 60 秒生存＋画面カウンタ -----------------------------------
	 *  「ハング/例外が無い」を**出力の不在**で示すのは positive control に
	 *    ならない（段階1 で確立した規律）。画面のカウンタが 10→60 まで進むことで
	 *    **能動的に**生存を実演する。ユーザーは最後に 60 が出ていることを見ればよい。
	 *  M5.update() を毎 100ms 呼ぶ（Button/Touch/IMU のポーリング経路を回す）。 */
	{
#ifdef M5_QEMU_HARNESS
		/*  QEMU ハーネス短縮（段階1 の liveness と同じ理由）。esp_rom_delay_us は
		 *  CCOUNT ビジーウェイトで QEMU は実時間の ~4-5 倍を食うため、60 秒版は
		 *  採取窓に収まらない。**実機（seam ビルド）は M5_QEMU_HARNESS 未定義＝
		 *  60 秒のまま**。ここを短縮しても検証の骨格（描画→更新→終端マーカ）は保たれる。 */
		const int	beats  = 2;
		const int	subdiv = 5;
#else
		const int	beats  = 6;			/* 10s × 6 = 60s */
		const int	subdiv = 100;		/* 100ms × 100 = 10s */
#endif

		m5_log_now("[S6A] 60 秒生存ループ開始（画面カウンタ 10s 刻み）");
		for (int b = 1; b <= beats; ++b) {
			for (int i = 0; i < subdiv; ++i) {
				M5.update();
				esp_rom_delay_us(100000U);
			}
			lcd.startWrite();
			lcd.fillRect(8, lcd.height() - 24, 140, 16, 0x0000);
			lcd.setTextColor(0xFFFF);
			lcd.setTextSize(1);
			lcd.setCursor(10, lcd.height() - 22);
			lcd.print("S6a alive ");
			lcd.print(b * 10);
			lcd.print("s");
			lcd.endWrite();
			m5_log_now_u32("[S6A] beat=", (unsigned int) b);
		}
	}

	/*  抑止していた区間の健全性を、抑止解除の前に数値で出す。
	 *  enters != leaves なら「戻ってこなかった update がある」。
	 *  期待値: どちらも 18 + 600×2 = 1218（0x4c2）。ただし**絶対数を AC に
	 *  書かない**（S5 は enters=16 と書いて実測 18 だった。S5-analysis §1-A）。
	 *  判定は「enters == leaves」で書く。 */
	m5_begin_trace_loud();
	m5_log_now_u32("[S6A] trace enters(最終)=", m5_begin_trace_nenters());
	m5_log_now_u32("[S6A] trace leaves(最終)=", m5_begin_trace_nleaves());
	m5_log_now_u32("[S6A] uart stall(最終)=",   m5_uart_stall_count());

	/*  終端マーカ。この行が無ければ 60 秒ループの途中で止まった。 */
	m5_log_now("==== [S6A] 描画の非退行チェック完了（60s 完走・例外なし）====");
}
#endif /* M5U_S6A_DRAW */

#ifdef M5U_S6B_TOUCH
/*
 *  ==================================================================
 *  S6-b（2026-07-21）：静電タッチ（FT6336）が**実際に座標を返すか**
 *  ==================================================================
 *  【何を確かめるのか】S5/S6-a で揃った
 *      PT Touch_FT5x06::init = 1 ／ [AC-FT] VENDID=0x11 ／ Touch.isEnabled=1
 *    は **3 つとも「動作の証拠にならない」**（S3-qemu-reachability §9-2、
 *    S5-analysis §5-2-3：「タッチが実際に座標を返すかは情報ゼロ」）。
 *    本関数は**人が画面に触ったときに座標が返ること**を実演する。
 *
 *  【negative control を run の中に組み込む — 本設計の要】
 *    「触ったのに出ない」と「触っていないのに出る」は、**片方の窓だけでは
 *    原理的に区別できない**。したがって run を 5 つの窓に割り、
 *    **触らない窓（NC）と触る窓（PC）を同じコード・同じカウンタで交互に**回す:
 *
 *      win0  DO NOT TOUCH   20s  ← NC（前置）。押下が出たら誤検出＝ノイズ
 *      win1  TOUCH 1/3      25s  ← PC（左上のターゲット）
 *      win2  TOUCH 2/3      25s  ← PC（中央）
 *      win3  TOUCH 3/3      25s  ← PC（右下）
 *      win4  DO NOT TOUCH   15s  ← NC（後置）。触った後にラッチしていないか
 *
 *    **NC が空振りしていない根拠は run 自身の中にある**：NC の押下カウンタと
 *      PC の押下カウンタは**同一の変数・同一の増加経路**である。PC 側が非 0 に
 *      なることが、「このカウンタは 0 に固定されていない」ことの positive control
 *      になる（＝「NC が構造的に発火し得ない」型の無効 NC ではない）。
 *
 *  【窓の切替えは画面に出す】ユーザーに時計を見せない。画面の大文字バナーと
 *    残り秒カウントダウンが「今どの窓か」を示す。S6-a で描画が実機で動くことは
 *    実証済み（非公開作業記録/20260721-m5-stage2/S6a-plan.md §1-1、実機 PASS）。
 *
 *  【QEMU にタッチパネルは無い】QEMU では押下ゼロが**正常**である。
 *    したがって QEMU ハーネスの合否は「押下が出たか」では**判定しない**
 *    （run.sh の判定は従来どおり M5_QEMU_RESULT: PASS の有無）。
 *    QEMU では [S6B] NODRAW: が出て**描画だけ**を飛ばし、
 *    ポーリングループ本体は**実際に走る**（＝到達可能性の実演になる）。
 *
 *  【安全境界】I2C は read-only ではない — FT6336 のレジスタ 0x00/0xA4 への
 *    書込みは `Touch_FT5x06::_check_init()`（M5GFX submodule・無改変）が
 *    **既に S5/S6-a の run で実行している**ものであり、本 TU は追加の書込みを
 *    一切しない。AXP2101 への独自レジスタ書込みは無し（read-only すら無し）。
 */

/*  Touch_M5StackCoreS3::_cfg.pin_int（m5/M5GFX/src/M5GFX.cpp:461）。
 *  M5GFX の Touch_M5StackCoreS3::getTouchRaw は **gpio_in(21) が LOW のときしか**
 *    FT6336 を読まない（同 :474-477）。したがって「押下ゼロ」の切り分けには
 *    この線の状態が要る:
 *      int_low=0 なのに押下ゼロ → INT 線が一度も落ちていない（配線/pull/初期化側）
 *      int_low>0 なのに押下ゼロ → INT は落ちたが座標読みが失敗（I2C 側）
 *    この 2 つを分けられないと「タッチが取れない」で調査が止まる。 */
#define M5_S6B_INT_PIN		21

/*  ポーリング周期 50ms。S6-a で削ったログ量を無駄にしないため、
 *  **毎周期の出力はしない**（押下/離しの変化点のみ・かつ窓あたり 12 件で打切り）。 */
#define M5_S6B_POLL_US		50000U
#define M5_S6B_POLLS_PER_S	20
#define M5_S6B_LOG_MAX		12		/* 1 窓あたりの PRESS 出力上限 */

#define M5_S6B_NWIN			5

struct m5_s6b_win_t {
	const char	   *hdr;		/* 窓の開始マーカ（grep 用・窓番号を含む）      */
	const char	   *banner;		/* 画面の大文字（size 3・最大 12 文字）         */
	const char	   *sub;		/* 画面の小文字（size 1）                      */
	short			secs;		/* 窓の長さ[s]                                 */
	short			tx;			/* ターゲット中心 x（-1 = ターゲット無し）      */
	short			ty;			/* ターゲット中心 y                            */
	unsigned char	expect;		/* 0 = 触らない窓（NC） / 1 = 触る窓（PC）      */
};

/*  ターゲット座標は「絶対値の期待」ではない（S5 は enters=16 と書いて外した）。
 *  AC は **win1 と win3 の平均座標の大小関係**という関係式で書く（S6b-plan §1-2 T8）。
 *  ここの値は「人にどこを触ってもらうか」の指示であって合格条件ではない。 */
static const m5_s6b_win_t m5_s6b_wins[M5_S6B_NWIN] = {
	{ "==== [S6B] WINDOW 0 : DO NOT TOUCH (NC-pre) ====",
	  "DO NOT TOUCH", "win0 NC: keep hands OFF the screen", 20, -1,  -1, 0 },
	{ "==== [S6B] WINDOW 1 : TOUCH upper-left (PC) ====",
	  "TOUCH 1/3",    "win1 PC: touch the box (upper left)", 25,  48,  80, 1 },
	{ "==== [S6B] WINDOW 2 : TOUCH center (PC) ====",
	  "TOUCH 2/3",    "win2 PC: touch the box (center)",     25, 160, 130, 1 },
	{ "==== [S6B] WINDOW 3 : TOUCH lower-right (PC) ====",
	  "TOUCH 3/3",    "win3 PC: touch the box (lower right)",25, 272, 190, 1 },
	{ "==== [S6B] WINDOW 4 : DO NOT TOUCH (NC-post) ====",
	  "DO NOT TOUCH", "win4 NC: hands OFF again",            15, -1,  -1, 0 },
};

/*  窓ごとの集計（最後にまとめて判定する）。 */
struct m5_s6b_stat_t {
	unsigned int	polls;
	unsigned int	presses;
	unsigned int	releases;
	unsigned int	pressed_polls;
	unsigned int	int_low;		/* gpio_in(21)==0 だった poll 数 */
	unsigned int	oob;			/* 画面外座標を観測した poll 数  */
	unsigned int	nsamp;
	int				xmin, xmax, ymin, ymax;
	int				xavg, yavg;		/* nsamp==0 のときは -1 */
};
static m5_s6b_stat_t	m5_s6b_stat[M5_S6B_NWIN];

static void
m5_s6b_draw_window(m5gfx::M5GFX &lcd, const m5_s6b_win_t *w)
{
	lcd.startWrite();
	lcd.fillScreen(0x0000);
	lcd.setTextColor((w->expect != 0U) ? 0x07E0 : 0xF800);	/* 触る=緑 / 触らない=赤 */
	lcd.setTextSize(3);
	lcd.setCursor(6, 6);
	lcd.print(w->banner);
	lcd.setTextColor(0xFFFF);
	lcd.setTextSize(1);
	lcd.setCursor(6, 36);
	lcd.print(w->sub);
	if (w->tx >= 0) {
		lcd.fillRect(w->tx - 32, w->ty - 32, 64, 64, 0x4208);	/* 灰の的   */
		lcd.drawRect(w->tx - 32, w->ty - 32, 64, 64, 0xFFFF);	/* 白い枠   */
	}
	lcd.endWrite();
}

static void
m5_s6b_draw_countdown(m5gfx::M5GFX &lcd, int rest)
{
	const int	h = lcd.height();

	lcd.startWrite();
	lcd.fillRect(2, h - 22, 76, 20, 0x0000);
	lcd.setTextColor(0xFFE0);
	lcd.setTextSize(2);
	lcd.setCursor(4, h - 20);
	lcd.print(rest);
	lcd.print("s");
	lcd.endWrite();
}

static void
m5_s6b_run_window(m5gfx::M5GFX &lcd, int wi, bool draw_ok)
{
	const m5_s6b_win_t *w = &m5_s6b_wins[wi];
	m5_s6b_stat_t	   *st = &m5_s6b_stat[wi];
#ifdef M5_QEMU_HARNESS
	/*  QEMU 短縮（S6-a と同じ理由）。esp_rom_delay_us は CCOUNT ビジーウェイトで
	 *  QEMU は実時間の ~4-5 倍を食うため、110 秒版は採取窓に収まらない。
	 *  QEMU で確かめたいのは**経路が実際に走ること**だけである（押下は原理的に 0）。
	 *  実機（seam ビルド）は M5_QEMU_HARNESS 未定義＝ w->secs のまま。 */
	const int			total = 10;
#else
	const int			total = (int) w->secs * M5_S6B_POLLS_PER_S;
#endif
	long				xsum = 0, ysum = 0;
	unsigned int		logged = 0;
	bool				prev = false;
	int					i;

	st->polls = 0; st->presses = 0; st->releases = 0; st->pressed_polls = 0;
	st->int_low = 0; st->oob = 0; st->nsamp = 0;
	st->xmin = 0x7FFF; st->xmax = -1; st->ymin = 0x7FFF; st->ymax = -1;
	st->xavg = -1; st->yavg = -1;

	m5_log_now(w->hdr);
	if (draw_ok) {
		m5_s6b_draw_window(lcd, w);
	}

	for (i = 0; i < total; ++i) {
		bool	pressed = false;
		int		x = 0, y = 0, rx = 0, ry = 0;

		M5.update();
		st->polls++;

		/*  INT 線の直読み（read-only）。押下ゼロの切り分けに使う。 */
		if (!lgfx::gpio_in(M5_S6B_INT_PIN)) {
			st->int_low++;
		}

		if (M5.Touch.getCount() > 0U) {
			const auto &d = M5.Touch.getDetail(0);
			const auto &r = M5.Touch.getTouchPointRaw(0);

			pressed = d.isPressed();
			x = d.x;  y = d.y;			/* convertRawXY 適用後（M5Unified が使う値）*/
			rx = r.x; ry = r.y;			/* FT6336 生値（変換前）                   */
		}

#ifdef M5U_S6B_NC_FAKE
		/*  negative control（**実機に焼いてはならない**）:
		 *  合成タッチを注入して「押下カウンタ・verdict 判定・座標順序判定・
		 *  画面外判定が本当に動くか」を **HW 無しで**実演する。
		 *  これが無いと、QEMU では押下が原理的に 0 なので
		 *  「presses が 0 に固定されていても同じ見え方をする」＝
		 *  NC が識別力を持たない（無効 NC 型 (b) の変種）。
		 *  採取スクリプトは下のマーカ文字列を ELF に見つけたら**書込みを中止**する。 */
		if ((i >= 3) && (i <= 7)) {
			pressed = true;
			x  = (w->tx >= 0) ? (int) w->tx : 100;
			y  = (w->ty >= 0) ? (int) w->ty : 100;
			rx = x; ry = y;
		}
#endif

		if (pressed) {
			st->pressed_polls++;
			st->nsamp++;
			xsum += x; ysum += y;
			if (x < st->xmin) { st->xmin = x; }
			if (x > st->xmax) { st->xmax = x; }
			if (y < st->ymin) { st->ymin = y; }
			if (y > st->ymax) { st->ymax = y; }
			if ((x < 0) || (x >= lcd.width()) || (y < 0) || (y >= lcd.height())) {
				st->oob++;
			}
			else if (draw_ok) {
				/*  触れた位置に点を描く＝目視の end-to-end 対応確認。 */
				lcd.fillCircle(x, y, 3, 0x07E0);
			}
		}

		if (pressed && !prev) {
			st->presses++;
			if (logged < (unsigned int) M5_S6B_LOG_MAX) {
				logged++;
				/*  1 行 2 値（x を上位 16bit・y を下位 16bit へ詰める）。
				 *  m5_log_now_u32 は 1 行 1 値なので、行数を半分にするための措置。 */
				m5_log_now_u32("[S6B]   PRESS xy(x<<16|y)=",
							   (((unsigned int) x & 0xFFFFU) << 16)
							   | ((unsigned int) y & 0xFFFFU));
				m5_log_now_u32("[S6B]   PRESS raw       =",
							   (((unsigned int) rx & 0xFFFFU) << 16)
							   | ((unsigned int) ry & 0xFFFFU));
			}
		}
		else if (!pressed && prev) {
			st->releases++;
		}
		prev = pressed;

		if (draw_ok && ((i % M5_S6B_POLLS_PER_S) == (M5_S6B_POLLS_PER_S - 1))) {
			m5_s6b_draw_countdown(lcd, (int) w->secs - ((i + 1) / M5_S6B_POLLS_PER_S));
		}
		esp_rom_delay_us(M5_S6B_POLL_US);
	}

	if (st->nsamp > 0U) {
		st->xavg = (int) (xsum / (long) st->nsamp);
		st->yavg = (int) (ysum / (long) st->nsamp);
	}

	/*  沈黙を作らない：窓ごとに必ず全項目を出す（押下ゼロでも出す）。 */
	m5_log_now_u32("[S6B]   win index      =", (unsigned int) wi);
	m5_log_now_u32("[S6B]   expect_touch   =", (unsigned int) w->expect);
	m5_log_now_u32("[S6B]   polls          =", st->polls);
	m5_log_now_u32("[S6B]   presses        =", st->presses);
	m5_log_now_u32("[S6B]   releases       =", st->releases);
	m5_log_now_u32("[S6B]   pressed_polls  =", st->pressed_polls);
	m5_log_now_u32("[S6B]   int_low(GPIO21)=", st->int_low);
	m5_log_now_u32("[S6B]   oob(画面外)    =", st->oob);
	if (st->nsamp > 0U) {
		m5_log_now_u32("[S6B]   x min/max      =",
					   (((unsigned int) st->xmin & 0xFFFFU) << 16)
					   | ((unsigned int) st->xmax & 0xFFFFU));
		m5_log_now_u32("[S6B]   y min/max      =",
					   (((unsigned int) st->ymin & 0xFFFFU) << 16)
					   | ((unsigned int) st->ymax & 0xFFFFU));
		m5_log_now_u32("[S6B]   avg (x<<16|y)  =",
					   (((unsigned int) st->xavg & 0xFFFFU) << 16)
					   | ((unsigned int) st->yavg & 0xFFFFU));
	}
	else {
		m5_log_now("[S6B]   （押下ゼロにつき座標統計なし）");
	}
}

void
m5_unified_touch_s6b(void)
{
	auto   &lcd = M5.Display;
	bool	draw_ok;
	int		wi;
	unsigned int	nc_presses = 0;		/* 触らない窓の押下合計（期待 0）      */
	unsigned int	pc_wins_ok = 0;		/* 触る窓のうち押下>0 の窓数（期待 3） */
	unsigned int	pc_wins    = 0;
	unsigned int	oob_total  = 0;

	m5_log_now("==== [S6B] タッチ実操作チェック開始（NC 窓と PC 窓を run 内に併置）====");
#ifdef M5U_S6B_NC_FAKE
	m5_log_now("[S6B] NC-FAKE-BUILD: 合成タッチを注入中。実機の判定に使ってはならない");
#endif
	m5_log_now_u32("[S6B] Display.width=",  (unsigned int) lcd.width());
	m5_log_now_u32("[S6B] Display.height=", (unsigned int) lcd.height());
	m5_log_now_u32("[S6B] Touch.isEnabled=", M5.Touch.isEnabled() ? 1U : 0U);

	/*  パネル未検出（QEMU）でも**ポーリングループは走らせる**。
	 *  S6-a は描画が本体なので早期 return したが、S6-b の本体は I2C ポーリングで
	 *  あり SPI を触らない。走らせることで「到達不能で最適化により消えた」型の
	 *  無効 NC を QEMU 実行そのもので排除できる（S6b-plan §4-1 (b)）。 */
	draw_ok = ((lcd.width() > 0) && (lcd.height() > 0));
	if (!draw_ok) {
		m5_log_now("[S6B] NODRAW: パネル未検出（QEMU 等）＝描画は飛ばしポーリングのみ行う");
	}
	else {
		/*  ---- DMA 封鎖（S6-a と同じ理由。本ポートは GDMA 未実装）---------- */
		lgfx::v1::Panel_Device *panel = lcd.getPanel();
		lgfx::v1::IBus		   *bus   = (panel != nullptr) ? panel->getBus() : nullptr;

		if ((bus != nullptr) && (bus->busType() == lgfx::v1::bus_type_t::bus_spi)) {
			auto *sbus = static_cast<lgfx::v1::Bus_SPI *>(bus);
			auto  bcfg = sbus->config();

			m5_log_now_u32("[S6B] 封鎖前 dma_channel=", (unsigned int) bcfg.dma_channel);
			bcfg.dma_channel = 0;
			sbus->config(bcfg);
			m5_log_now_u32("[S6B] 封鎖後 dma_channel(期待0)=",
						   (unsigned int) sbus->config().dma_channel);
		}
		else {
			m5_log_now("[S6B] NOTE: SPI バスを取得できず DMA を封鎖できなかった");
		}
	}

	/*  M5.update() を 2,200 回呼ぶので [BEGIN] の**出力のみ**止める（計数は継続）。
	 *  S6-a と同じ措置。抑止したことを申告するので沈黙は両義にならない。 */
	m5_begin_trace_quiet();
	m5_log_now("[S6B] 以降 [BEGIN] の**出力のみ**抑止（M5.update() 多数のため。計数は継続）");

	for (wi = 0; wi < M5_S6B_NWIN; ++wi) {
		m5_s6b_run_window(lcd, wi, draw_ok);
	}

	/*  ---- 判定サマリ（短い verdict トークンだけを firmware が出す）------- */
	for (wi = 0; wi < M5_S6B_NWIN; ++wi) {
		oob_total += m5_s6b_stat[wi].oob;
		if (m5_s6b_wins[wi].expect == 0U) {
			nc_presses += m5_s6b_stat[wi].presses;
		}
		else {
			pc_wins++;
			if (m5_s6b_stat[wi].presses > 0U) {
				pc_wins_ok++;
			}
		}
	}

	m5_begin_trace_loud();
	m5_log_now("==== [S6B] 判定サマリ ====");
	m5_log_now_u32("[S6B] NC 窓の押下合計(期待 0)      =", nc_presses);
	m5_log_now_u32("[S6B] PC 窓のうち押下>0 の窓数     =", pc_wins_ok);
	m5_log_now_u32("[S6B] PC 窓の総数                  =", pc_wins);
	m5_log_now_u32("[S6B] 画面外座標の合計(期待 0)     =", oob_total);

	/*  (1) タッチ本体の判定 — NC と PC の**両方**が揃って初めて意味を持つ。 */
	if ((nc_presses == 0U) && (pc_wins_ok == pc_wins)) {
		m5_log_now("[S6B] VERDICT touch=PASS_NC_CLEAN_PC_GOT");
	}
	else if ((nc_presses != 0U) && (pc_wins_ok != pc_wins)) {
		m5_log_now("[S6B] VERDICT touch=FAIL_BOTH");
	}
	else if (nc_presses != 0U) {
		m5_log_now("[S6B] VERDICT touch=FAIL_NC_DIRTY");
	}
	else {
		m5_log_now("[S6B] VERDICT touch=FAIL_PC_NO_TOUCH");
	}

	/*  (2) 座標が画面内か。 */
	m5_log_now((oob_total == 0U) ? "[S6B] VERDICT range=PASS_IN_SCREEN"
								 : "[S6B] VERDICT range=FAIL_OUT_OF_RANGE");

	/*  (3) 位置対応 — 絶対値ではなく **win1(左上) と win3(右下) の大小関係**で見る。
	 *  どちらかが押下ゼロなら判定不能（NA）と明記する（沈黙にしない）。 */
	{
		const m5_s6b_stat_t *a = &m5_s6b_stat[1];
		const m5_s6b_stat_t *c = &m5_s6b_stat[3];

		if ((a->nsamp == 0U) || (c->nsamp == 0U)) {
			m5_log_now("[S6B] VERDICT xyorder=NA_NO_SAMPLES");
		}
		else if ((a->xavg < c->xavg) && (a->yavg < c->yavg)) {
			m5_log_now("[S6B] VERDICT xyorder=PASS_TOPLEFT_LT_BOTTOMRIGHT");
		}
		else {
			m5_log_now("[S6B] VERDICT xyorder=FAIL_ORDER_BROKEN");
		}
	}

	m5_log_now_u32("[S6B] trace enters(最終)=", m5_begin_trace_nenters());
	m5_log_now_u32("[S6B] trace leaves(最終)=", m5_begin_trace_nleaves());
	m5_log_now_u32("[S6B] uart stall(最終)=",   m5_uart_stall_count());

	if (draw_ok) {
		/*  最後の画面：run が終わったことを人に伝える（これが出ていれば完走）。 */
		lcd.startWrite();
		lcd.fillScreen(0x0000);
		lcd.setTextColor(0xFFFF);
		lcd.setTextSize(2);
		lcd.setCursor(10, 100);
		lcd.print("S6b DONE");
		lcd.endWrite();
	}

	/*  終端マーカ。この行が無ければどこかの窓で止まった。 */
	m5_log_now("==== [S6B] タッチ実操作チェック完了（全窓完走・例外なし）====");
}
#endif /* M5U_S6B_TOUCH */

/*
 *  M5Unified 初期化スモーク。
 *
 *  QEMU には CoreS3 の実 HW（AXP2101/AW9523B/BMI270/PCF8563）が無いので
 *    `_check_boardtype` は board_unknown(0) を返す。合格基準は「クラッシュせず
 *    begin() から戻ること」であって「ボードが検出されること」ではない。
 *
 *  S3（2026-07-21）の実測で判った重要な訂正 — **getBoard() は 0 にならない**。
 *    CONTINUATION.md §5-3 の「QEMU では getBoard()=0」は M5GFX の autodetect の
 *    話であって M5Unified には当てはまらない。`M5Unified::begin()` は
 *      M5Unified.hpp:361  if (board == board_unknown) { board = cfg.fallback_board; }
 *    で **cfg.fallback_board へ黙って差し替える**。ESP32-S3 ビルドでの既定は
 *      M5Unified.hpp:163-165  fallback_board = board_M5AtomS3Lite  (= 137 = 0x89)
 *    であり、QEMU 実測でも `getBoard()=0x89` だった。
 *    ⇒ **`getBoard() != 0` は「検出に成功した」ことの証拠にならない。**
 *      S5 の実機 run では必ず **値そのもの**を見て
 *      board_M5StackCoreS3(=10) / CoreS3SE(=17) か否かを判定すること。
 *      137 が出たら「AXP2101 が見えていない」＝段階1 の真因と同型の再発である。
 *    詳細と根拠は 非公開作業記録/20260721-m5-stage2/S3-qemu-reachability.md。
 */
void
m5_unified_run(void)
{
	m5_log_now("==== [M5U] M5Unified begin() smoke (stage 2 / S2) ====");

	/*  スタブ踏破記録を begin() の前後で比較できるよう、入口で 1 回ダンプする。 */
	m5_stub_trace_dump("[M5U] stub hits BEFORE M5.begin()");

	{
		auto cfg = M5.config();
		/*  S2 はリンク境界とスタブの検証が目的。実 HW 依存の重い初期化のうち
		 *    「無くても begin() が完走するか」を測りたいので既定値のまま使う。
		 *    （cfg.internal_imu=false 等にしても **リンク境界は変わらない**＝
		 *      S1 §3 の実測どおり実行時ガードでしかない。）  */
		M5.begin(cfg);
	}

	m5_log_now_u32("[M5U] M5.begin() returned, getBoard()=",
				   static_cast<unsigned int>(M5.getBoard()));

	/*  update() 経路（Button/Touch/IMU のポーリング）も到達可能集合へ入れる。 */
	for (int i = 0; i < 3; ++i) {
		M5.update();
	}
	m5_log_now("[M5U] M5.update() x3 ok");

	/*
	 *  Power の問い合わせ（read-only）。S5 の実機 run で AXP2101 の型判定と
	 *  （下の m5_unified_read_sensors() も参照）
	 *    バッテリ状態を採取するために要る、というのが第一の理由だが、
	 *    **リンク境界を測る上でも決定的**である（S2 実測）:
	 *      begin()+update() だけ  → 未定義 13 本
	 *      ＋ここの 3 行          → 未定義 18 本（ADC oneshot 5 本が実在化）
	 *    つまり「実在化する未定義シンボル集合はアプリが何を呼ぶかの関数」であり、
	 *    S1 の 36 本一覧は**上界**であって S2 の作業量ではない。
	 *  いずれも read-only（AXP2101 のレジスタ読みまたは ADC 読み）で、
	 *    PMIC の設定は変更しない＝実機で安全。
	 */
	m5_log_now_u32("[M5U] Power.getBatteryVoltage() mV=",
				   static_cast<unsigned int>(M5.Power.getBatteryVoltage()));
	m5_log_now_u32("[M5U] Power.getBatteryLevel()  %=",
				   static_cast<unsigned int>(M5.Power.getBatteryLevel()));
	m5_log_now_u32("[M5U] Power.isCharging()        =",
				   static_cast<unsigned int>(M5.Power.isCharging()));

	m5_stub_trace_dump("[M5U] stub hits AFTER M5.begin()+update()");

	m5_unified_read_sensors();

	m5_unified_collect_ac();

#ifdef M5U_S6A_DRAW
	m5_unified_draw_s6a();
#endif
#ifdef M5U_S6B_TOUCH
	m5_unified_touch_s6b();
#endif

	m5_log_now("==== [M5U] M5Unified smoke done ====");
}

}	/* extern "C" */
