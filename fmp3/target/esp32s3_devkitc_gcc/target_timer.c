/*
 *  TOPPERS/FMP Kernel
 *      Toyohashi Open Platform for Embedded Real-Time Systems/
 *      Advanced Standard Profile Kernel
 *
 *  Copyright (C) 2016 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，以下の(1)〜(4)の条件を満たす場合に限り，本ソフトウェ
 *  ア（本ソフトウェアを改変したものを含む．以下同じ）を使用・複製・改
 *  変・再配布（以下，利用と呼ぶ）することを無償で許諾する．
 *  (1) 本ソフトウェアをソースコードの形で利用する場合には，上記の著作
 *      権表示，この利用条件および下記の無保証規定が，そのままの形でソー
 *      スコード中に含まれていること．
 *  (2) 本ソフトウェアを，ライブラリ形式など，他のソフトウェア開発に使
 *      用できる形で再配布する場合には，再配布に伴うドキュメント（利用
 *      者マニュアルなど）に，上記の著作権表示，この利用条件および下記
 *      の無保証規定を掲載すること．
 *  (3) 本ソフトウェアを，機器に組み込むなど，他のソフトウェア開発に使
 *      用できない形で再配布する場合には，次のいずれかの条件を満たすこ
 *      と．
 *    (a) 再配布に伴うドキュメント（利用者マニュアルなど）に，上記の著
 *        作権表示，この利用条件および下記の無保証規定を掲載すること．
 *    (b) 再配布の形態を，別に定める方法によって，TOPPERSプロジェクトに
 *        報告すること．
 *  (4) 本ソフトウェアの利用により直接的または間接的に生じるいかなる損
 *      害からも，上記著作権者およびTOPPERSプロジェクトを免責すること．
 *      また，本ソフトウェアのユーザまたはエンドユーザからのいかなる理
 *      由に基づく請求からも，上記著作権者およびTOPPERSプロジェクトを
 *      免責すること．
 *
 *  本ソフトウェアは，無保証で提供されているものである．上記著作権者お
 *  よびTOPPERSプロジェクトは，本ソフトウェアに関して，特定の使用目的
 *  に対する適合性も含めて，いかなる保証も行わない．また，本ソフトウェ
 *  アの利用により直接的または間接的に生じたいかなる損害に関しても，そ
 *  の責任を負わない．
 *
 */

/*
 * タイマドライバ（ESP32-S3用、Xtensaコア内蔵CCOUNT/CCOMPARE0）
 *
 * 本作業単位は単一コアのみを対象とする（SMP/cross-core interruptは
 * 別作業単位）。rp2350_pico2_gcc/target_timer.cのPRC1/PRC2分岐は削除。
 */

#include "kernel_impl.h"
#include "time_event.h"
#include "target_timer.h"
#include "chip_ipi.h"
#include "diag_recorder.h"
#include <sil.h>

/*
 * HRT値の一時的な凍結（宣言はtarget_timer.h参照）。既定は無効（false/0）。
 */
volatile bool_t   _kernel_hrt_frozen = false;
volatile HRTCNT   _kernel_hrt_frozen_val = 0U;

/*
 * [追加] 2026-07-07: TTSP3のgain_tick（凍結中に1 tick分だけ強制的に
 * tick割込みを発生させ、また凍結し直す機構）向けのワンショット完了通知
 * フラグ（宣言はtarget_timer.h参照）。
 *
 * 当初gain_tick側は「enable_intしてCCOMPARE0の値が変化するまでポーリング
 * し、変化を検知したらdisable_int」という設計だったが、QEMU上ではCCOUNTの
 * 進み方が命令数に対して線形でなく（TCGブロック境界等で数百サイクル単位の
 * 飛びが起こり得る、GDB実測でxtensa_set_ccompare0からenable_int完了までの
 * 数命令の間に239サイクルもの経過を確認）、「CCOMPARE0=実CCOUNT+1」という
 * タイトな設定・小さいマージンでは容易に取りこぼされ、逆にマージンを
 * 増やすと1回のgain_tick呼び出し中に2回目の一致が生じてしまい
 * _kernel_l1int_entryのネスト検出パニックを引き起こす、という板挟みになり
 * ポーリング方式では確実に「ちょうど1回だけ」発火させることができなかった。
 *
 * 対策：ポーリングでの間接検出をやめ、tick割込みハンドラ自身
 * （_kernel_l1int_dispatch）に「1回限りモード」の完了通知フックを持たせる。
 * gain_tickはenable_int前にこのフラグを立てておき、_kernel_l1int_dispatch
 * はsignal_time()呼び出し直後にこのフラグを見て、立っていれば即座に
 * disable_intしてフラグを下ろす。gain_tick側はこのフラグが下りるのを
 * 待つだけでよく、タスクコンテキストでのポーリングタイミングに依存せず
 * 「ハンドラ実行後、確実に1回でマスクされる」ことが保証される。
 */
volatile bool_t   _kernel_hrt_gain_tick_pending = false;

/*
 * [追加] 2026-07-09: target_hrt_get_current()のソフトウェア64bit拡張用
 * per-core状態（宣言・詳細コメントはtarget_timer.h参照。JTAG_DEBUG.md
 * 追記51/52）。
 *
 * 2026-07-17改訂（Bug A の修正＝F1）：
 *   旧コメントはここに「BSS上でゼロ初期化されるため，明示的な初期化コードは
 *   不要（…従来どおり『コアリセットからの経過』を表す値になる）」と書いて
 *   いたが、これは**設計上の欠陥**だった。「コアリセットからの経過」は
 *   **コアごとに時刻原点が違う**ことを意味する。ESP32-S3のCPU1はチップ
 *   リセットから大幅に遅れて（seam起動の実測で約150ms後）リセット解除
 *   されるため、CPU0とCPU1のCCOUNTには**定数オフセットΔ**が乗る。
 *
 *   一方FMP3カーネルは current_evttim / current_hrtcnt を**全プロセッサ
 *   共有のグローバルスカラ**として持ち（kernel/time_event.c）、
 *   update_current_evttim() が
 *       hrtcnt_advance = target_hrt_get_current() - current_hrtcnt
 *   というグローバル差分演算を行う。すなわち target_hrt_get_current() は
 *   「**どのコアで呼んでも同じ絶対時刻を返す単一の時刻源**」であることを
 *   要求する（他ポートはいずれもコア間共有のハードタイマを使う：
 *   arch/arm_gcc/common/mpcore_timer.h=MPCore Global Timer、
 *   arch/riscv_gcc/common/mtimer.h=mtime）。per-coreの原点はこの契約に
 *   違反しており、コア跨ぎのタイムイベント（msta_alm等）で
 *   current_evttim が ±Δ 逆行/早送りする。
 *
 *   実測（JTAG、seam実機 xx:xx:xx:xx:4a:58）：
 *       acc[0]=66,063,122 / acc[1]=54,036,376 → Δ=12,026,746 cycles
 *       = 150.33ms実時間。test_malarm1 の再アーム遅延 150/151/151ms と
 *       1ms未満で一致。
 *   詳細：非公開作業記録/20260717-malarm1-alarm-skew/evidence-01-mechanism-confirmed.txt
 *
 *   対策：起動時に一度だけCPU1の累積器をCPU0（PRC1）の時間軸へ同期する
 *   （target_hrt_sync_origin()。両コアは同一CPUクロックで駆動されΔは
 *   ドリフトしないため、一度きりの同期で恒久的に十分）。同期後は
 *   acc[]/last_ccount[] は従来どおり各コアが自分の要素のみを読み書きする
 *   （ラップ対策・排他制御の資産＝追記51/52 はそのまま活きる）。
 */
uint32_t _kernel_hrt_last_ccount[TNUM_PRCID];
uint64_t _kernel_hrt_acc_cycles[TNUM_PRCID];

#if TNUM_PRCID >= 2

/*
 * [追加] 2026-07-17: HRT時刻原点のコア間同期（F1、Bug A の真因修正）
 *
 * ■なぜ「起動時一度きり」で十分か
 *   ESP32-S3の両コアは同一のCPUクロック（同一PLL/XTAL由来）で駆動される。
 *   CCOUNTはそのクロックで1サイクル1カウント進むだけのカウンタなので、
 *   両コアのCCOUNTの差は**リセット解除時刻の差**そのもの＝**定数**であり、
 *   周波数差に由来するドリフトは原理的に生じない（別クロック源であれば
 *   周期再同期が要るが、そうではない）。よって一度合わせれば恒久的に一致
 *   し続ける。実際 §3-1 の実測でも acc[i]==last_ccount[i] が両コアで成立し、
 *   両者の差が一定であることが確認されている。
 *
 * ■実施箇所と起動順序の根拠（実物のブートパスを追って決定）
 *   (1) CPU1は software_init_hook()→target_mprc_initialize()（CPU0のみ、
 *       sta_ker前）で解放され、start.Sのスレーブ経路から sta_ker へ入る。
 *   (2) 両コアは sta_ker（fmp3_trunk/kernel/startup.c）で
 *         barrier_sync(1) → target_initialize → barrier_sync(2)
 *         → initialize_tmevt/initialize_object → barrier_sync(3)
 *         → [master] call_inirtn(global) → barrier_sync(4)
 *         → call_inirtn(自プロセッサのリスト) → barrier_sync(5)
 *         → [TMASTER] current_hrtcnt = target_hrt_get_current()  ←
 *         → barrier_sync(6) → set_hrt_event → start_dispatch
 *       と進む。
 *   (3) 本関数は target_hrt_initialize() から呼ばれる。target_hrt_initialize は
 *       target_timer.cfg の CLASS(CLS_PRC1)/CLASS(CLS_PRC2) 両方に ATT_INI
 *       されており、**両コアのプロセッサ別inirtnリストの先頭**に来る
 *       （生成物 kernel_cfg.c の _kernel_inirtnb_table_prc1[0] /
 *         _kernel_inirtnb_table_prc2[0] が _kernel_target_hrt_initialize で
 *         あることを実物で確認済み）。
 *       → 両コアは barrier_sync(4) を出た直後に、**間に何も挟まずに**
 *         本関数へ到達する。したがって
 *           ・両コアが確実に生きて到達する（＝ランデブが成立しデッドロック
 *             しない。先行する初期化ルーチンが無いので、片コアが別の
 *             待ちに捕まる経路が存在しない）
 *           ・到達時刻の差が最小（barrier_sync(4)の解放直後）
 *   (4) 順序上の必須要件：同期は「グローバル時刻がHRT値を最初に取り込む
 *       時点」＝(2)の印（barrier_sync(5)の直後、startup.c:216）より
 *       **前**でなければならない。本関数は barrier_sync(4)〜(5) の区間で
 *       走るため、この要件を満たす。それ以前に current_hrtcnt は0（BSS）で
 *       あり、ディスパッチもtick割込みも未開始のため、同期による累積器の
 *       書き換えがカーネルのグローバル時刻へ波及することはない。
 *   (5) 本関数は tick(INT6)のenable_intより前に呼ぶ（下の呼出し位置参照）。
 *       ハンドシェイク中にtickが割り込む余地を作らない。
 *
 * ■同期の方式（NTP流の往復中点補償）
 *   CPU1はCPU0のCCOUNTを直接読めないため、共有SRAM経由でランデブする。
 *   単純な「CPU0が公開→CPU1が読む」では公開から読取りまでの遅延が
 *   そのまま誤差になるので、CPU1側で往復時間を測り中点を採る：
 *       t1 = CPU1のCCOUNT（要求発行の直前）
 *       CPU0は要求を見て自分の累積器を最新化し acc[0] を公開して応答
 *       t2 = CPU1のCCOUNT（応答を観測した直後）
 *   CPU0の採取時刻はCPU1の時間軸で [t1, t2] の間にあり、中点 (t1+t2)/2 で
 *   近似できる。誤差は往復の非対称分のみで、上限は rtt/2。
 *
 *   同期の式：core i の get_current が返す値を
 *       HRT_i(t) = (acc[i] + (ccount_i(t) - last_ccount[i])) / TCYC_PER_HRT
 *   と書き、バイアス B_i = acc[i] - last_ccount[i] を定義すると
 *       HRT_i(t) = (B_i + ccount_i(t)) / TCYC_PER_HRT
 *   HRT_1 == HRT_0 の必要十分条件は B_1 = B_0 + (ccount_0 - ccount_1) = B_0 + Δ。
 *   CPU0は公開直前に自分の累積器を最新化するので last_ccount[0] == 採取した
 *   ccount_0 となり B_0 = acc0_pub - ccount_0_sample。CPU1が
 *       last_ccount[1] = t2
 *   と置けば
 *       acc[1] = B_1 + last_ccount[1] = B_0 + Δ + t2
 *              = (acc0_pub - ccount_0_sample) + (ccount_0_sample - (t1+t2)/2) + t2
 *              = acc0_pub + (t2 - t1)/2
 *   となる。すなわち **acc[1] = 公開されたacc[0] + rtt/2、last_ccount[1] = t2**。
 *   （B_0 を消去して acc0_pub だけで書けるのがこの式の要点。CPU0の累積器が
 *     ゼロ原点である等の前提を一切置かない。）
 *
 * ■メモリ順序
 *   CPU0: acc0 を書く → memw → ack=1 を書く
 *   CPU1: ack==1 を観測 → memw → acc0 を読む
 *   の release/acquire 対で64bit値のtearingを防ぐ（内蔵SRAMはコア間
 *   コヒーレント。非公開作業記録/20260706-arch-bringup/design.md §0）。
 */
static volatile uint32_t hrt_sync_req;    /* CPU1 → CPU0：採取要求 */
static volatile uint32_t hrt_sync_ack;    /* CPU0 → CPU1：採取完了 */
static volatile uint64_t hrt_sync_acc0;   /* CPU0 → CPU1：採取時点の acc[0] */

/*
 * 同期の実測値（診断・証跡採取用。JTAGのmdwやsyslogで読める）。
 *   _kernel_hrt_sync_rtt   : CPU1が測った往復サイクル数（同期誤差の上限は
 *                            この1/2）
 *   _kernel_hrt_sync_delta : 適用したΔ = ccount_0 - ccount_1（サイクル）。
 *                            ＝CPU1のリセット解除がCPU0より何サイクル
 *                              遅かったか。
 *   _kernel_hrt_sync_done  : 同期完了フラグ
 */
uint32_t _kernel_hrt_sync_rtt;
uint32_t _kernel_hrt_sync_delta;
volatile bool_t _kernel_hrt_sync_done;

static void
target_hrt_sync_origin(void)
{
	SIL_PRE_LOC;

	if (xtensa_get_prcidx() == 0U) {
		/*
		 *  マスタ（PRC1/CPU0）側：CPU1の要求を待ち、自分の累積器を
		 *  最新化して acc[0] を公開する。
		 */
		while (hrt_sync_req == 0U) {
			/* CPU1が本関数へ到達するのを待つ（上記(3)によりランデブは保証） */
		}
		Asm("memw" ::: "memory");

		SIL_LOC_INT();
		{
			uint32_t raw0, delta0;

			/*
			 *  累積器の最新化（target_hrt_get_current()と同じRMW）。
			 *  同関数を呼ばずに書き下すのは、(a)凍結中
			 *  （_kernel_hrt_frozen）は固定値を返し累積器を更新しない
			 *  ため同期に使えない、(b)必要なのはus単位の戻り値ではなく
			 *  64bitのacc値そのもの、という2点による。
			 *  この最新化により last_ccount[0] == raw0 となり、上記の
			 *  導出における B_0 = acc0_pub - ccount_0_sample が成立する。
			 */
			raw0 = xtensa_get_ccount();
			delta0 = raw0 - _kernel_hrt_last_ccount[0];
			_kernel_hrt_last_ccount[0] = raw0;
			_kernel_hrt_acc_cycles[0] += (uint64_t) delta0;
			hrt_sync_acc0 = _kernel_hrt_acc_cycles[0];
		}
		SIL_UNL_INT();

		/* release：acc0 の書き込みを ack より先に可視化する */
		Asm("memw" ::: "memory");
		hrt_sync_ack = 1U;
		Asm("memw" ::: "memory");
	}
	else {
		/*
		 *  スレーブ（PRC2/CPU1）側：往復を測りつつCPU0の acc[0] を取得し、
		 *  自分の累積器をCPU0の時間軸へ載せ替える。
		 */
		uint32_t t1, t2, rtt;
		uint64_t acc0;

		SIL_LOC_INT();

		t1 = xtensa_get_ccount();
		Asm("memw" ::: "memory");
		hrt_sync_req = 1U;
		Asm("memw" ::: "memory");

		while (hrt_sync_ack == 0U) {
			/* CPU0の応答を待つ */
		}
		/* acquire：ack の観測後に acc0 を読む */
		Asm("memw" ::: "memory");
		t2 = xtensa_get_ccount();
		acc0 = hrt_sync_acc0;

		/*
		 *  rtt は32bit符号なし減算でラップ安全。rtt/2 がCPU0の採取時刻から
		 *  t2 までの経過サイクルの推定値。
		 */
		rtt = t2 - t1;

		_kernel_hrt_last_ccount[1] = t2;
		_kernel_hrt_acc_cycles[1] = acc0 + (uint64_t)(rtt / 2U);

		/* 診断用（適用したΔ＝CPU1解除の遅れ。32bit減算でラップ安全） */
		_kernel_hrt_sync_rtt = rtt;
		_kernel_hrt_sync_delta = (uint32_t)(acc0 + (uint64_t)(rtt / 2U)) - t2;
		_kernel_hrt_sync_done = true;

		SIL_UNL_INT();
	}
}

#endif /* TNUM_PRCID >= 2 */

/*
 * タイマの起動処理
 *
 * VECBASEを変更せず，ROM提供のXTOS APIでCCOMPARE0割込みのハンドラを
 * 登録し，有効化する。実際の初回イベント設定（CCOMPARE0への書き込み）
 * はカーネル本体（kernel/startup.c、sta_ker）がset_hrt_event経由で
 * 行うため，ここでは登録・有効化のみ行う（rp2350_pico2_gcc実装と
 * 同じ役割分担）。
 */
void target_hrt_initialize(intptr_t exinf)
{
    /*
     *  part5j（2026-07-28）— **invariant 検査**（part5f のパン屑 BC8 を置き換えた）
     *
     *  【残した理由】part5h/part5i で明文化された invariant:
     *      **`config_int` が INTENABLE へ INT6 を立ててから、この関数が Level-1 入口
     *        （`xtos_exc_handler_table[4]` ← `_kernel_l1int_entry`・下の :367 付近）を
     *        張るまでの全区間で、`PS.INTLEVEL` は 15 でなければならない。**
     *  この区間は「保留中の tick(INT6) があり／CCOMPARE0 未設定／Level-1 入口は
     *  ROM 既定」という状態で、INTLEVEL が落ちれば**受け手の居ない割込みが飛ぶ**。
     *  part5h の無音ハングはその実例である。invariant はこれまで**暗黙**だった。
     *  ⇒ **「直す」のではなく「破れたら叫ぶ」**（part5i §6-4）。本関数の入口は
     *  **危険な窓の出口**（この直後に入口を張るので窓が閉じる）＝計器を置く位置として
     *  意味論的に正しい。対になる入口側の計器は `config_int` の `m5_psram_intcheck()`。
     *
     *  **読むだけ・書かない・直さない。**
     *  ゲートは `M5_PSRAM`＝golden 6 構成ではプリプロセッサで消える
     *  （ゲートを広げなかった理由は `m5/shim/m5_psram.c` の part5j ブロック）。
     *  判定表は `非公開作業記録/20260727-fable-fixes-batch1/part5j-ac.md`。
     */
#if defined(M5_PSRAM)
    {
        extern void m5_psram_hrtcheck(void);

        m5_psram_hrtcheck();
    }
#endif /* defined(M5_PSRAM) */

#if TNUM_PRCID >= 2
    /*
     * [追加] 2026-07-17: HRT時刻原点のコア間同期（F1）。
     *
     * tick(INT6)のenable_int（本関数末尾）より前に行う：ハンドシェイク中に
     *   tick割込みが割り込む余地を作らないため。またハンドシェイクは両コアの
     *   ランデブ（＝相互待ち合わせ）なので、本関数の先頭で行うことで
     *   「barrier_sync(4)を出た直後・間に何も挟まない」という最小スキューの
     *   位置になる（詳細な根拠は target_hrt_sync_origin() のコメント）。
     */
    target_hrt_sync_origin();
#endif /* TNUM_PRCID >= 2 */

    /*
     * ROMの_UserExceptionVectorはEXCCAUSEでxtos_exc_handler_table
     * （実測0x3fcedf68）を引いて飛ぶ。Level1割込み（EXCCAUSE=4）の
     * スロットへ**自前の割込みエントリ_kernel_l1int_entry**を直接書き込む
     * （割込み復帰時プリエンプションのため。core_support.S、
     * 非公開作業記録/20260706-interrupt-preemption/design.md）。
     *
     * arch-bringup時はここへROMの_xtos_l1int_handlerを書いてtickを
     * 発火させていたが、ROMのディスパッチャは復帰が`rfe`に固定配線され
     * ており割込み復帰時のディスパッチを差し込めないため、エントリ自体を
     * 自前化する。_kernel_l1int_entryは中断コンテキストを退避し、
     * _kernel_l1int_dispatch（tick/IPIのdemux。signal_time経由でタイム
     * イベント処理）を割込みスタック上・非タスクコンテキストで実行し、
     * 復帰時にp_runtsk≠p_schedtskなら遅延ディスパッチする。
     * [追記56] 以前は本コメントがtarget_hrt_handler_prc1（実際には
     * 呼ばれないデッドコード）を指していたが誤りだったため訂正。
     *
     * INTENABLEでCCOMPARE0割込み(int6)を有効化する。int6は本プロジェクト
     * 唯一のLevel-1割込み源であり、_kernel_l1int_entryは
     * _kernel_l1int_dispatchを直接呼ぶため、_xtos_set_interrupt_handler
     * によるxtos_interrupt_table登録には依存しない（呼んでも無害）。
     */
    xtos_exc_handler_table[XT_EXCCAUSE_LEVEL1_INTERRUPT] = (_xtos_handler) _kernel_l1int_entry;

    /*
     * Level-3割込みのフック（BT-4調査、.claude/plans/sparkling-forging-taco.md）。
     * ROMの_Level3Vector(0x400001c0)は`xsr.excsave3 a2; jx a2`のみを行い
     * EXCSAVE3レジスタの内容へ間接ジャンプする（ROM ELF実測）。VECBASEを
     * 変更せず、EXCSAVE3へ_kernel_l3int_entry（core_support.S）のアドレスを
     * 書き込むだけでLevel-3割込みをフックできる。EXCSAVE3はコア毎の
     * レジスタのため、本関数はCLS_PRC1/CLS_PRC2の両方（target_timer.cfg）
     * から呼ばれる＝各コアで独立にこの初期化が行われる。
     */
    Asm("wsr.excsave3 %0" :: "a"(_kernel_l3int_entry) : "memory");

    /*
     * tick(INT6)の許可はenable_intで行う（自コアのソフトウェア許可マスク
     * _kernel_intenable_maskとハードのINTENABLEを対で更新する）。ROMの
     * _xtos_ints_onは内部の_xtos_enabledでINTENABLEを上書きし、enable_intや
     * CFG_INTで許可した割込み（例：INT7）のビットを消してしまうため使わない。
     */
    enable_int(XT_TIMER_INTNUM);
}

/*
 * タイマの停止処理
 */
void target_hrt_terminate(intptr_t exinf)
{
    /* CCOMPARE0を十分先の値にして実質的に停止する */
    target_hrt_clear_event(PRC1);
}

/*
 *  タイマ割込みハンドラ
 *
 *  CCOMPARE一致による割込みは，WSR.CCOMPARE0への書き込み（次回イベント
 *  設定）自体が割込み要因のクリアを兼ねる（NVICのような明示的な
 *  ペンディングビットクリアは不要）。次回のCCOMPARE0設定はsignal_time()
 *  経由でカーネルのtime_event処理がset_hrt_eventを呼ぶことで行われる。
 */
void target_hrt_handler_prc1(void)
{
    /*
     * 非タスクコンテキストの設定（i_begin_int/i_end_int＝割込みネスト
     * カウンタの増減）は、自前の割込みエントリ_kernel_l1int_entry
     * （core_support.S）が一元管理する（asmがintnestの唯一の管理者）。
     * ここでは呼ばない（二重カウント防止、design.md §7）。エントリが
     * intnestを+1した状態で呼ばれるため、signal_time()内の
     * assert(sense_context())は満たされる。CCOMPARE0の次回イベント設定・
     * 割込み要因クリアはsignal_time()→set_hrt_event()経由で行われる。
     */
    signal_time();

    /*
     * [追記56] 本関数は実際には呼ばれない（デッドコード）。
     * _kernel_l1int_entry（core_support.S）が擬似call4で呼ぶのは
     * _kernel_l1int_dispatch（下記）であり、tick(INT6)のsignal_time()呼出しは
     * そちらのif分岐内で行われる。本関数はarch-bringup初期の設計（VECBASE
     * 経由でtarget_hrt_handler_prc1を直接ディスパッチする案）の名残で、
     * Level-1割込みをtick/IPIでdemuxする現行方式（_kernel_l1int_dispatch）に
     * 移行した際に置き換え忘れたまま残っていた。診断ハートビート
     * （diag_heartbeat()）は_kernel_l1int_dispatch側のtick分岐へ移設済み。
     */
}

/*
 *  Level-1割込みの多重化（demux）
 *
 *  _kernel_l1int_entry（core_support.S）から擬似call4で呼ばれる。ESP32-S3の
 *  Level-1割込み源はEXCCAUSE=4で単一の入口に集約されるため、INTERRUPT
 *  レジスタのペンディングビットを見てtick(INT6)とIPI(INT13)を振り分ける。
 *  IPIを先に処理する（他コアからのディスパッチ要求を早く反映）。単一コア
 *  ではtickのみ。
 */
#ifdef TOPPERS_S3_BT_L3LAT_DIAG
/*
 *  BT-4診断計装（既定OFF）：Level-1割込みディスパッチの所要時間計測。
 *  _kernel_l1int_entry（core_support.S）はディスパッチ中INTENABLE=0で
 *  走るため、この区間はrsil>=3マスク窓と同様にBTのLevel-3割込みを
 *  ブロックする（tick/UART TX等のLevel-1処理が長いとBLE接続イベントの
 *  RX窓を外す）。カウンタ実体はesp/shim/esp_shim.c。
 */
extern volatile uint32_t l3ld_l1d_max;
extern volatile uint32_t l3ld_l1d_sum;
extern volatile uint32_t l3ld_l1d_cnt;
#endif /* TOPPERS_S3_BT_L3LAT_DIAG */

void
_kernel_l1int_dispatch(void)
{
    uint32_t pend, active;
    uint_t n;
#ifdef TOPPERS_S3_BT_L3LAT_DIAG
    uint32_t l3ld_t0;
    Asm("rsr.ccount %0" : "=a"(l3ld_t0));
#endif

    /*
     *  _kernel_l1int_entryはディスパッチ中INTENABLEを0にする（再入防止）ため、
     *  ここでハードのINTENABLEを読むと0になる。許可状態の判定には自コアの
     *  ソフトウェア許可マスク_kernel_intenable_maskを用いる（dis_int中の
     *  割込みのISRを呼ばないため。test_int1のdis_int→ras_int→ISR非発火）。
     */
    Asm("rsr.interrupt %0" : "=a"(pend));
    active = pend & _kernel_intenable_mask[get_my_prcidx()];
#if TNUM_PRCID >= 2
    if ((active & INT_IPI_MASK) != 0U) {
        _kernel_ipi_irq_handler();
    }
#endif /* TNUM_PRCID >= 2 */
    if ((active & (1U << XT_TIMER_INTNUM)) != 0U) {
#ifdef TOPPERS_M5_TICK_DIAG
        /*  M5 専用（golden 5 構成では未定義＝1 命令も増えない）。
         *  「tick 割込みが来ているのに周期ハンドラだけ動かない」のか
         *  「tick 自体が来ていない」のかを弁別するための唯一の直接証拠。 */
        _m5_tdiag[M5_TDIAG_TICK]++;
#endif /* TOPPERS_M5_TICK_DIAG */
        signal_time();

        /*
         * [追記56] 生存監視の軽量ハートビート（常設recorder基盤、
         * diag_recorder.h）。自コアの「最終生存tick」を診断領域へ1ストア
         * するだけ（printf/syslog/カーネルAPI非依存、IRAM/SRAM常駐）。
         * 本関数（_kernel_l1int_dispatch）は各コアが自コアのtick(INT6)で
         * 呼ぶため、PRC1/PRC2両方のハートビートがここで更新される
         * （旧target_hrt_handler_prc1は実際には呼ばれないデッドコードの
         * ため、そちらから移設した）。
         */
        diag_heartbeat();

        if (_kernel_hrt_gain_tick_pending) {
            /*
             *  TTSP3のgain_tick向けワンショット処理（詳細は
             *  _kernel_hrt_gain_tick_pending宣言部のコメント参照）。
             *  タスクコンテキストのポーリングに頼らず，ハンドラ自身が
             *  直ちにdisable_intすることで，次の一致が起きる前に確実に
             *  マスクする。
             */
            _kernel_hrt_gain_tick_pending = false;
            disable_int(XT_TIMER_INTNUM);
        }
    }
    /*
     *  CFG_INT/CRE_ISRで登録されたLevel-1割込みのディスパッチ。
     *  tick(INT6)/IPI(INT13)は上で個別処理済み（ハンドラ表には未登録）。
     *  割込みネストは_kernel_l1int_entry（asm）が管理済みで、ここは既に
     *  非タスクコンテキスト。各ISRは要因を自身でクリアする（clr_int等）。
     *
     *  XCHAL_INTLEVEL1_MASKでハードウェア的にレベル1の割込み番号だけに
     *  絞り込む（BT-4調査でLevel-3対応を追加したため、_kernel_inh_handler_tbl[]
     *  にはレベル3の割込み番号（23/27等）も登録されうる。rsr.interruptは
     *  レベルを問わず全pendingビットを返すため、絞り込み無しではLevel-1
     *  文脈からLevel-3ハンドラを誤って呼んでしまう。
     *  .claude/plans/sparkling-forging-taco.md参照）。
     */
    active &= XCHAL_INTLEVEL1_MASK;
    /*
     *  2026-07-17 test_mtrans2のIPI receive-livelock対策：
     *  「割込み番号0〜31の全ビット位置を無条件に走査」から「activeに
     *  セットされているビットだけを昇順に処理」へ変更した。呼ばれる
     *  ハンドラの集合・順序・回数は完全に同一で（下記の等価性1〜4）、
     *  変わるのは「空振りする反復を踏まない」ことだけである。
     *
     *  ■動機（実測。非公開作業記録/20260716-mtrans2/evidence-22）
     *  この32回固定の走査は、IPI受信経路の**tail**（＝FROM_CPUトリガを
     *  クリアしてからrfeで中断タスクへ戻るまでの区間）の中にあった。
     *  実機CCOUNT実測で
     *      tail = 573.7cyc、うち本ループ = 358.6cyc（**62.5%**）
     *  であり、tail の最大の構成要素だった。
     *
     *  前進の必要条件は tail < gap（gap＝送出側が次にトリガを立てるまでの
     *  沈黙時間。evidence-19 §3）。rfeの瞬間に次のIPIが既にペンディング
     *  していると、中断タスクは1命令もretireできずに再捕捉される
     *  （＝古典的なreceive livelock）。実測 gap は送出ループ693.4cyc、
     *  victimがRUNNABLEな窓（rsm_tsk〜次のsus_tsk）は約347cyc。
     *  律速は後者である：evidence-19が「tail(730)>gap(693)」と書いたのは
     *  見積り730cycがhead込みだったための誤りで、真のtail 573.7は693を
     *  下回る。それでも前進しなかった事実が、693ではなく347cyc側が
     *  予算であることを示す。
     *  本ループを削ると tail は **実測 239.8cyc**（同一計装での前後比較。
     *  削減 333.9cyc）となり347cycを下回る。実機 test_mtrans2 は
     *  恒久ライブロック（INCOMPLETE）から 0.301s で DONE へ変わった
     *  （evidence-23。同一コード配置での位相掃引12点でも変更前5/12→
     *  変更後10/12と厳密に優越し、sweep=0＝実構成で×→○）。
     *
     *  限界（将来の担当者へ）：本変更は tail を予算内に収める
     *  「余裕の改善」であって「前進保証」ではない。人工的な位相掃引では
     *  変更後も通らない点が残る（evidence-23 §4.3）。上記の 347cyc モデルも
     *  近似で、その残存点を説明しない。真の前進保証は evidence-17 案D
     *  （IPI処理後にINT13を一時的にINTENABLEから落とし、victimをN cycle
     *  走らせてから再許可＝割込み駆動→ポーリング切替）であり、別課題として
     *  残っている。tail をこれ以上縮めるなら、次に大きいのは F1→G の
     *  158.7cyc（asm exit＋窓正規化＋dispatcher_1を毎回1周）で、
     *  FreeRTOS/Zephyrはここに no-switch 高速路を持つ（が、FMP3では
     *  core_support.S:745-749 の窓二重化回避が障壁。分岐1本では済まない）。
     *
     *  なぜ「窓スピル削減」でも「受信側backoff」でもないのか：
     *  どちらも**クリアより手前（head）**にあり、tail に現れないため
     *  前進可否を1ミリも動かさない。実際、
     *   ・受信側escalating backoffは設計どおり割込みを5.7倍削減しても
     *     前進ゼロ（ON/OFFともN=5で0/5。evidence-19）
     *   ・core_support.S:691の毎回無条件の全窓スピルは実測**53.0cyc**で
     *     あり（流通していた「1,104cyc」は誤り＝約21倍の過大）、しかも
     *     head側なので削っても無効（evidence-22）
     *  tail を縮めることだけが効く。
     *
     *  ■等価性の根拠（この変更が「静かに壊れない」理由）
     *   1. ループ本体は (active & (1<<n)) != 0 のときしか実行されない。
     *      セットされていないビット位置の反復は元々**完全な空振り**で
     *      あり、踏まなくても副作用は無い。
     *   2. 最下位セットビットから消費するのでnは**昇順**＝元のforと同順
     *      （優先順位を持つ割込み源の処理順序を変えない）。
     *   3. activeはローカルのスナップショット。元のforも毎反復この同じ
     *      スナップショットを参照しており、ループ後にactiveを読む箇所は
     *      無いため、破壊的に消費してよい。
     *   4. activeはXCHAL_INTLEVEL1_MASK済みの32bit値。取り出すnは必ず
     *      0..31＝元の走査範囲 0..TMAX_INTNO(=31) と同一で、
     *      _kernel_inh_handler_tbl[]（要素数TMAX_INTNO+1）の範囲外を
     *      触ることはない。
     *
     *  ESP32-S3（Xtensa LX7）はNSAU命令を持つため__builtin_clzは1命令に
     *  展開される（ライブラリ呼出しにならないことを逆アセンブルで確認済み）。
     */
    while (active != 0U) {
        uint32_t    lsb = active & (~active + 1U);   /* 最下位のセットビット */

        n = 31U - (uint_t) __builtin_clz(lsb);       /* lsb!=0 なので未定義動作にならない */
        active &= ~lsb;
        if (_kernel_inh_handler_tbl[n] != NULL) {
            _kernel_inh_handler_tbl[n]();
        }
    }
#ifdef TOPPERS_S3_BT_L3LAT_DIAG
    if (get_my_prcidx() == 0U) {
        uint32_t l3ld_t1, l3ld_d;
        Asm("rsr.ccount %0" : "=a"(l3ld_t1));
        l3ld_d = l3ld_t1 - l3ld_t0;
        l3ld_l1d_sum += l3ld_d;
        l3ld_l1d_cnt++;
        if (l3ld_d > l3ld_l1d_max) {
            l3ld_l1d_max = l3ld_d;
        }
    }
#endif
}

/*
 *  Level-3割込みの多重化（demux）
 *
 *  _kernel_l3int_entry（core_support.S）から擬似call4で呼ばれる
 *  （INTLEVEL=3のまま。core_asm.inc PS_L3INT_PSEUDO_CALL4参照）。
 *  INTERRUPTレジスタのpendingビットをXCHAL_INTLEVEL3_MASKで絞り込み、
 *  _kernel_l1int_dispatchと共有の_kernel_inh_handler_tbl[]へ
 *  ディスパッチする。tick/IPIのような特別扱いは不要（Level-3専用
 *  ソースのみを扱うため）。
 */
#ifdef TOPPERS_BLH6_L3ENTRY
/*
 *  BL-H-6（2026-08-11・opt-in・既定 OFF・非 golden）:
 *  **L3 割込みの入口から出口まで**の所要を測る。
 *
 *  なぜ既存の計装では足りないか: `esp/shim/esp_shim.c` の
 *  `l3ld_isr_dur_*` は `shim_int_dispatch()` の**内側**で t0 を取るので、
 *  動的 ISR 化で増えるコスト（`call_isr` のジャイアントロック 2 往復と
 *  ISR キューの線形走査）は**計測窓の外**にある。実際、静的版と動的版で
 *  `i23 dmax` はほぼ同じ値になった（最頻値の差 33 cyc）——これは
 *  「コストが無い」のではなく「**その計器では見えない**」である。
 *
 *  ここは `_kernel_l3int_entry`（アセンブラ）から呼ばれる C の入口で、
 *  静的版なら `_kernel_inh_handler_tbl[n]()`、動的版なら
 *  `call_isr()` がこの内側で走る。⇒ **両方式の差がここに出る。**
 */
volatile uint32_t	blh6_l3e_max;		/* 入口->出口の最大（CCOUNT cyc） */
volatile uint32_t	blh6_l3e_sum;		/* 累計 */
volatile uint32_t	blh6_l3e_cnt;		/* 回数 */
#endif

void
_kernel_l3int_dispatch(void)
{
    uint32_t pend, active;
    uint_t n;
#ifdef TOPPERS_BLH6_L3ENTRY
    uint32_t blh6_t0, blh6_d;

    Asm("rsr.ccount %0" : "=a"(blh6_t0));
#endif

    Asm("rsr.interrupt %0" : "=a"(pend));
    active = pend & _kernel_intenable_mask[get_my_prcidx()] & XCHAL_INTLEVEL3_MASK;
    for (n = 0; n <= (uint_t) TMAX_INTNO; n++) {
        if ((active & (1U << n)) != 0U && _kernel_inh_handler_tbl[n] != NULL) {
            _kernel_inh_handler_tbl[n]();
        }
    }

#ifdef TOPPERS_BLH6_L3ENTRY
    {
        uint32_t blh6_t1;

        Asm("rsr.ccount %0" : "=a"(blh6_t1));
        blh6_d = blh6_t1 - blh6_t0;
        blh6_l3e_sum += blh6_d;
        blh6_l3e_cnt += 1U;
        if (blh6_d > blh6_l3e_max) {
            blh6_l3e_max = blh6_d;
        }
    }
#endif
}
