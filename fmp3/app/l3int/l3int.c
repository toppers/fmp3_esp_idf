/*
 *  Level-3割込み経路の検証テスト（BLE blobを一切リンクしない）
 *
 *  詳細な設計意図は l3int.h の説明を参照。
 *
 *  ■なぜこのテストが要るか
 *  BLE（Bluetooth）のcontroller blobはESP_INTR_FLAG_LEVEL3を要求し、
 *  Level-3割込みで動く。BLEの不具合を追うとき、blobという巨大な
 *  ブラックボックスとLevel-3経路の健全性が分離できない。本テストは
 *  blobを一切使わずにLevel-3経路だけを叩き、以下を実測で確定させる。
 *
 *  ■本テストが答える問い
 *   Q1: Level-3割込みは正しく発火し、ハンドラが呼ばれ、復帰できるか（P1）
 *   Q2: CPUロック（PS.INTLEVEL）はL3を抑止できるか（P2）
 *   Q3: L1ハンドラ実行中にL3を要求したら「ネストする」のか
 *       「後回しになる」のか（P3）
 *   Q4: L3-on-L1ネストを強制したら何が壊れるか（P4、-DL3INT_FORCE_NEST）
 *   Q5: L1(tick)はL3の配送を何サイクル遅らせるか（P5）
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>
#include "syssvc/test_svc.h"
#include "kernel_cfg.h"
#include "l3int.h"

/*
 *  割込みネストカウンタ（arch/xtensa_gcc/common/core_kernel_impl.c:64が実体）
 *
 *  _kernel_l1int_entry / _kernel_l3int_entry（core_support.S）が自コアの
 *  エントリで++、イグジットで--する。asmが唯一の管理者。
 *  観測値の意味：
 *      1 = 割込みハンドラが1段（タスクを中断して入った）
 *      2 = 割込みハンドラが2段＝ネストしている
 *  本テストのタスク・ISRはすべてCLASS(CLS_PRC1)＝prcid 1＝prcidx 0に固定
 *  されているため、添字は0で読む。
 */
extern volatile uint_t	_kernel_xtos_intnest[];

#define MY_PRCIDX	0

/*
 *  isr_l1の動作モード
 */
#define MODE_NONE		0U	/* 何もしない（フラグ更新のみ） */
#define MODE_RAISE_L3	1U	/* L1ハンドラ内からL3を要求する（契約遵守） */
#define MODE_FORCE_NEST	2U	/* L3-on-L1ネストを強制する（契約違反） */

static volatile uint32_t	g_mode = MODE_NONE;

/* --- L1側の観測値 --- */
static volatile uint32_t	g_l1_ran;			/* isr_l1の起動回数 */
static volatile uint32_t	g_l1_active;		/* isr_l1の実行中だけ1 */
static volatile uint32_t	g_l1_raise_ccount;	/* L1内でL3を要求した時刻 */
static volatile uint32_t	g_l1_l3ran_inside;	/* L1内で観測したg_l3_ran */
static volatile uint32_t	g_l1_errors;

/* --- L3ソフト割込み側の観測値 --- */
static volatile uint32_t	g_l3_ran;			/* isr_l3swの起動回数 */
static volatile uint32_t	g_l3_ccount;		/* isr_l3sw到達時刻 */
static volatile uint32_t	g_l3_l1active_seen;	/* L3から見たg_l1_active */
static volatile uint32_t	g_l3_nest_seen;		/* L3から見た割込みネスト段数 */
static volatile uint32_t	g_l3_errors;

/* --- L3タイマ（P5）側の観測値 --- */
static volatile uint32_t	g_tmr_target;		/* 直近でCCOMPARE1へ書いた値 */
static volatile uint32_t	g_tmr_cnt;			/* isr_l3tmrの起動回数 */
static volatile uint32_t	g_tmr_lat_max;		/* 配送遅延の最大値[cyc] */
static volatile uint32_t	g_tmr_lat_sum;		/* 配送遅延の合計[cyc]（平均用） */
static volatile uint32_t	g_tmr_nest_max;		/* L3タイマから見たネスト段数の最大 */
static volatile uint32_t	g_tmr_errors;

/* --- 周期ハンドラ（P7のL1負荷源）側の観測値 --- */
static volatile uint32_t	g_cyc_ran;
static volatile uint32_t	g_cyc_errors;
/*
 *  カーネル契約違反の直接証拠（§2.1）
 *   g_cyc_intenable_seen : 周期ハンドラ実行中のハードINTENABLE
 *   g_cyc_psintlevel_seen: 同じくPS.INTLEVEL（sense_lock()が見る値）
 *  周期ハンドラ／アラームハンドラは「CPUロック解除状態で呼ぶ」仕様だが、
 *  S3のunlock_cpu()はPS.INTLEVELしか戻さない。よって
 *      PS.INTLEVEL==0（＝sense_lock()はfalse＝ロック解除に見える）
 *      かつ INTENABLE==0（＝実際は全割込み源がハードで停止）
 *  という食い違いが観測されるはずである。
 */
static volatile uint32_t	g_cyc_intenable_seen;
static volatile uint32_t	g_cyc_psintlevel_seen;

/*
 *  L3タイマ計測フェーズの停止条件
 */
#define P5_TARGET_SAMPLES	4000U
#define P5_GUARD_ITERS		2000000U

/*
 *  L3タイマ計測フェーズに与えるL1負荷の種類
 *
 *  この3段階の比較が本テストの定量的な核心。L3の配送遅延が
 *  「L1負荷の有無・種類」でどう変わるかを同一の計測系で測る。
 */
#define LOAD_NONE	0U	/* L1負荷なし（L3経路そのものの素の遅延＝基準値） */
#define LOAD_L1SW	1U	/* 自前のL1 ISR（INT7、duration既知）を撒く */
#define LOAD_CYC	2U	/* 実カーネルのtick→signal_time→周期ハンドラ経路 */

/*
 *  CCOUNT（コアサイクルカウンタ）の読出し
 */
Inline uint32_t
read_ccount(void)
{
	uint32_t	cc;
	Asm("rsr.ccount %0" : "=a"(cc));
	return cc;
}

/*
 *  CCOMPARE1（Level-3タイマ）の設定。書込み自体がINT15の要求をクリアする
 *  （Xtensaのタイマ割込みはCCOUNT==CCOMPAREnで要求が立ち、CCOMPAREnの
 *   再書込みで落ちる。INTCLEARではクリアできない）。
 */
Inline void
write_ccompare1(uint32_t v)
{
	Asm("wsr.ccompare1 %0 ; rsync" :: "a"(v) : "memory");
}

/*
 *  深い呼び出しチェーン（winexc.cと同じ手法）。volatile引数で末尾呼び出し
 *  最適化・定数畳み込みを防ぐ。1+2+...+n を返す。加算のため各フレームが
 *  生存し物理レジスタウィンドウを消費する＝Window Overflow/Underflowを誘発する。
 */
static int
deep_sum(volatile int n)
{
	if (n <= 0) {
		return 0;
	}
	return n + deep_sum(n - 1);
}

/*
 *  ============================ ISR ============================
 */

/*
 *  Level-1ソフトウェア割込み（INT7）のISR。
 *
 *  経路：ras_int(7) → ROMの_UserExceptionVector → _kernel_l1int_entry
 *        → _kernel_l1int_dispatch → _kernel_inh_handler_tbl[7] → 本関数
 *
 *  この関数の実行中、_kernel_l1int_entry（core_support.S:672-674）が
 *    INTENABLE=0を書いているため、ハードウェア的に全割込み源が静音化されて
 *    いる。PS.INTLEVELは擬似call4で0に落ちている（＝sense_lock()はfalseを
 *    返す＝カーネル的には「CPUロック解除状態」に見える）が、INTENABLE=0の
 *    ためLevel-3を含むあらゆる割込みは配送されない。P3はこの事実を実測する。
 */
void
isr_l1(EXINF exinf)
{
	intno1_clear();				/* INT7要因クリア（INTCLEAR） */
	g_l1_active = 1;

	if (g_mode == MODE_RAISE_L3 || g_mode == MODE_FORCE_NEST) {
		volatile int	i;

		g_l1_raise_ccount = read_ccount();

		/*
		 *  L1ハンドラの内側からL3を要求する。ras_intはsense_lock()で
		 *  自前のロックを判断するだけでコンテキスト検査を持たないため
		 *  ISRからも呼べる（kernel/interrupt.c:293-311）。
		 */
		(void) ras_int(INTNO_L3SW);

#ifdef L3INT_FORCE_NEST
		if (g_mode == MODE_FORCE_NEST) {
			/*
			 *   意図的なカーネル契約違反（P4）
			 *
			 *  _kernel_l1int_entryが立てたINTENABLE=0を、L1ハンドラの
			 *  内側から破ってINT29（Level-3）だけを再許可する。
			 *  PS.INTLEVELは既に0なので、この命令の直後にL3が
			 *  「L1ハンドラを中断して」配送される＝L3-on-L1ネストが起きる。
			 *
			 *  これは_kernel_l3int_entryが想定していない状態であり、
			 *  破壊が期待値である。何がどう壊れるかを実測するためだけの
			 *  コードなので、-DL3INT_FORCE_NEST時のみ有効化する。
			 *  通常ビルド・52件スイートには一切含まれない。
			 */
			uint32_t	bit = (1U << INTNO_L3SW);
			Asm("wsr.intenable %0 ; rsync" :: "a"(bit) : "memory");
		}
#endif /* L3INT_FORCE_NEST */

		/* ネストするなら、この空回しの最中にisr_l3swが走るはず */
		for (i = 0; i < 200; i++) {
		}

		/* L1側からの証言：ここまでにL3は走ったか？ */
		g_l1_l3ran_inside = g_l3_ran;
	}

	if (deep_sum(20) != 210) {	/* 1+..+20 = 210。割込みスタック上の窓健全性 */
		g_l1_errors++;
	}

	g_l1_active = 0;
	g_l1_ran++;
}

/*
 *  Level-3ソフトウェア割込み（INT29）のISR。
 *
 *  経路：ras_int(29) → ROMの_Level3Vector(0x400001c0、`xsr.excsave3 a2; jx a2`)
 *        → EXCSAVE3に仕込まれた_kernel_l3int_entry（target_timer.c:361が
 *          起動時に両コアで書込み。BTビルドに限らず常に有効）
 *        → _kernel_l3int_dispatch（target_timer.c:600、INTLEVEL3_MASKで絞込み）
 *        → _kernel_inh_handler_tbl[29] → 本関数
 */
void
isr_l3sw(EXINF exinf)
{
	/* 到達時点の状態を最優先で採取する（後続の処理で壊れる前に） */
	g_l3_ccount = read_ccount();
	g_l3_l1active_seen = g_l1_active;
	g_l3_nest_seen = (uint32_t) _kernel_xtos_intnest[MY_PRCIDX];

	intno_l3sw_clear();			/* INT29要因クリア（INTCLEAR） */

	/*
	 *  Level-3の割込みスタック上でWindow Overflow/Underflowを多重に起こし、
	 *  _kernel_l3int_entryの窓スピル／復元が壊れないことを確認する
	 *  （本プロジェクトは[SP-12]自己参照スロット未初期化・ZOL/LCOUNT退避漏れ
	 *    という窓関連バグを複数踏んでいるため、L3経路でも同じ検査を行う）。
	 */
	if (deep_sum(30) != 465) {	/* 1+..+30 = 465 */
		g_l3_errors++;
	}

	g_l3_ran++;
}

/*
 *  Level-3タイマ割込み（INT15＝CCOMPARE1）のISR（P5）
 *
 *  「タイマ割込みをLevel-3に上げる」の実体。tick(CCOMPARE0/INT6/Level-1)と
 *  同じコア内タイマ・同じCCOUNTを使いながら、ハードウェア的にLevel-3として
 *  受理される。CCOMPARE1へ次回値を書くことが要因クリアを兼ねる。
 *
 *  配送遅延 = 「実際にここへ到達した時刻」-「CCOUNTがCCOMPARE1に一致した時刻」
 *  を32bit減算（ラップ安全）で求める。L1(tick)ハンドラ実行中はINTENABLE=0で
 *  L3が静音化されるため、tickに当たった回のこの値がtickハンドラの残り時間
 *  ぶんだけ伸びる。その最大値がg_tmr_lat_max。
 */
void
isr_l3tmr(EXINF exinf)
{
	uint32_t	cc = read_ccount();
	uint32_t	lat = cc - g_tmr_target;	/* 32bit減算＝ラップ安全 */
	uint32_t	nest;

	if (lat > g_tmr_lat_max) {
		g_tmr_lat_max = lat;
	}
	g_tmr_lat_sum += lat;

	nest = (uint32_t) _kernel_xtos_intnest[MY_PRCIDX];
	if (nest > g_tmr_nest_max) {
		g_tmr_nest_max = nest;
	}

	/*
	 *  再武装。遅延した分を引きずらないよう、前回targetではなく「今」を
	 *  基準に次回値を決める（遅延が周期を超えた場合の暴走を防ぐ）。
	 *  この書込みがINT15の要因クリアを兼ねる。
	 */
	g_tmr_target = cc + L3TMR_PERIOD_CYC;
	write_ccompare1(g_tmr_target);

	/* L3経路のウィンドウ健全性（高頻度で回るので浅めにする） */
	if (deep_sum(12) != 78) {	/* 1+..+12 = 78 */
		g_tmr_errors++;
	}

	g_tmr_cnt++;
}

/*
 *  周期ハンドラ（P7のL1負荷源）
 *
 *  これはL1(tick)の実カーネル経路そのものである：
 *      CCOMPARE0(INT6, Level-1) → _kernel_l1int_entry（INTENABLE=0を書く）
 *      → _kernel_l1int_dispatch → signal_time() → 本ハンドラ
 *
 *  すなわち本ハンドラの実行中はINTENABLE=0であり、Level-3は配送されない。
 *  アラームハンドラ／周期ハンドラは仕様上「CPUロック解除状態で呼ぶ」
 *  （kernel/alarm.c、time_event.c）とされ、実際PS.INTLEVELは0（sense_lock()
 *  はfalseを返す）だが、S3のunlock_cpu()は`rsil ,0`でPS.INTLEVELしか戻さず
 *  INTENABLEには触れないため、ハードウェア的には全割込み源が止まったままで
 *  ある。P7はこの区間がL3をどれだけ遅らせるかを実測する。
 */
void
cyc1_handler(EXINF exinf)
{
	uint32_t	ie, ps;

	/* 契約違反の直接証拠を採取する（§2.1）。最初に読む */
	Asm("rsr.intenable %0" : "=a"(ie));
	Asm("rsr.ps %0" : "=a"(ps));
	g_cyc_intenable_seen = ie;
	g_cyc_psintlevel_seen = ps & 0xFU;	/* sense_lock()と同じ判定材料 */

	if (deep_sum(20) != 210) {	/* 1+..+20 = 210 */
		g_cyc_errors++;
	}
	g_cyc_ran++;
}

/*
 *  ============================ タスク ============================
 */

/*
 *  L3タイマ計測フェーズの本体（P5/P6/P7で共通）
 *
 *  L3タイマ(CCOMPARE1/INT15)を回しながら、指定のL1負荷を掛け、
 *  L3の配送遅延（CCOMPARE1一致からisr_l3tmr到達までのサイクル数）を
 *  P5_TARGET_SAMPLES回ぶん採取する。結果は g_tmr_* に残る。
 */
static void
run_l3tmr_phase(uint32_t load)
{
	uint32_t	guard = 0;

	g_tmr_cnt = 0;
	g_tmr_lat_max = 0;
	g_tmr_lat_sum = 0;
	g_tmr_nest_max = 0;
	g_tmr_errors = 0;
	g_cyc_ran = 0;
	g_cyc_errors = 0;
	g_l1_ran = 0;
	g_l1_errors = 0;
	g_mode = MODE_NONE;		/* isr_l1はL3を要求しない（P3/P4専用） */

	if (load == LOAD_CYC) {
		if (sta_cyc(CYC1) != E_OK) {
			g_tmr_errors++;
		}
	}

	/* CCOMPARE1を武装してからena_intする（順序が逆だとCCOMPARE1=0の
	   リセット値でCCOUNTラップ時に誤発火する。l3int.h参照） */
	g_tmr_target = read_ccount() + L3TMR_PERIOD_CYC;
	write_ccompare1(g_tmr_target);
	(void) ena_int(INTNO_L3TMR);

	while (g_tmr_cnt < P5_TARGET_SAMPLES && guard < P5_GUARD_ITERS) {
		if (deep_sum(12) != 78) {	/* 1+..+12 = 78 */
			g_tmr_errors++;
		}
		if (load == LOAD_L1SW && (guard & 0x3FU) == 0U) {
			(void) ras_int(INTNO1);	/* 既知durationのL1 ISRを撒く */
		}
		guard++;
	}

	(void) dis_int(INTNO_L3TMR);
	if (load == LOAD_CYC) {
		(void) stp_cyc(CYC1);
	}
}

void
task1(EXINF exinf)
{
	volatile int	i;
	ER				ercd;

	test_start(__FILE__);

	/*
	 *  ---------------- P1: タスク文脈からのLevel-3発火 ----------------
	 *  Level-3経路が生きているか（BLE blob無しで）を最初に確定させる。
	 */
	check_point(1);
	g_mode = MODE_NONE;
	g_l3_ran = 0;
	g_l3_errors = 0;
	g_l3_l1active_seen = 0xFFFFFFFFU;
	g_l3_nest_seen = 0xFFFFFFFFU;

	ercd = ras_int(INTNO_L3SW);
	check_ercd(ercd, E_OK);
	for (i = 0; i < 1000; i++) {	/* 配送を待つ（実際は即時） */
	}

	syslog_3(LOG_NOTICE, "P1: l3_ran=%d nest_seen=%d l1active_seen=%d",
			 g_l3_ran, g_l3_nest_seen, g_l3_l1active_seen);

	check_assert(g_l3_ran == 1);			/* Level-3が発火しハンドラが走った */
	check_assert(g_l3_errors == 0);			/* L3経路の窓が壊れていない */
	check_assert(g_l3_nest_seen == 1);		/* タスクを中断した1段目 */
	check_assert(g_l3_l1active_seen == 0);	/* L1は走っていない */

	/*
	 *  ---------------- P2: CPUロック中のLevel-3は保留される ----------------
	 *  PS.INTLEVEL（lock_cpu＝rsil 15）でL3が抑止できることの確認。
	 */
	check_point(2);
	g_l3_ran = 0;

	ercd = loc_cpu();
	check_ercd(ercd, E_OK);
	ercd = ras_int(INTNO_L3SW);
	check_ercd(ercd, E_OK);
	for (i = 0; i < 1000; i++) {
	}
	/* ロック中はL3が配送されないこと */
	check_assert(g_l3_ran == 0);
	ercd = unl_cpu();
	check_ercd(ercd, E_OK);

	for (i = 0; i < 1000; i++) {	/* 解除後に配送されること */
	}
	syslog_1(LOG_NOTICE, "P2: l3_ran_after_unlock=%d", g_l3_ran);
	check_assert(g_l3_ran == 1);
	check_assert(g_l3_errors == 0);

	/*
	 *  -------- P3: L1ハンドラ実行中にL3を要求したときの挙動 --------
	 *
	 *  isr_l1（Level-1、INT7）の内側からras_int(29)でLevel-3を要求する。
	 *
	 *  ここが本テストの核心。2つの独立した証人で判定する：
	 *    (a) L3側の証言 g_l3_l1active_seen … L3から見てL1は実行中だったか
	 *    (b) L1側の証言 g_l1_l3ran_inside  … L1から見てL3は走ったか
	 *
	 *  予測（コード解析による）：_kernel_l1int_entryのINTENABLE=0により
	 *  L3はネストせず、L1のイグジットでINTENABLEが復元されるまで保留される。
	 *  → (a)==0 かつ (b)==0 になるはず。
	 */
	check_point(3);
	g_l3_ran = 0;
	g_l1_ran = 0;
	g_l1_errors = 0;
	g_l1_l3ran_inside = 0xFFFFFFFFU;
	g_l3_l1active_seen = 0xFFFFFFFFU;
	g_l3_nest_seen = 0xFFFFFFFFU;
	g_mode = MODE_RAISE_L3;

	ercd = ras_int(INTNO1);			/* → isr_l1 → その中でras_int(29) */
	check_ercd(ercd, E_OK);
	for (i = 0; i < 2000; i++) {	/* L1復帰後のL3配送を待つ */
	}
	g_mode = MODE_NONE;

	syslog_2(LOG_NOTICE, "P3: l1_ran=%d l3_ran=%d", g_l1_ran, g_l3_ran);
	syslog_3(LOG_NOTICE, "P3: l3_l1active_seen=%d l3_nest_seen=%d l1_l3ran_inside=%d",
			 g_l3_l1active_seen, g_l3_nest_seen, g_l1_l3ran_inside);
	syslog_1(LOG_NOTICE, "P3: l3_defer_cyc=%d",
			 (uint32_t)(g_l3_ccount - g_l1_raise_ccount));

	check_assert(g_l1_ran == 1);
	check_assert(g_l1_errors == 0);
	check_assert(g_l3_ran == 1);		/* 保留されても最終的には配送される */
	check_assert(g_l3_errors == 0);

	/*
	 *  契約の固定化：L3はL1にネストしない（＝INTENABLE=0で構造的に防止
	 *  されている）。この4行が破れたら、L3-on-L1が実際に起きたということ
	 *  であり、_kernel_l3int_entryはその状態を扱えない（P4参照）。
	 */
	check_assert(g_l3_l1active_seen == 0);	/* (a) L3から見てL1は既に終了 */
	check_assert(g_l1_l3ran_inside == 0);	/* (b) L1から見てL3はまだ未実行 */
	check_assert(g_l3_nest_seen == 1);		/* ネストしていれば2になる */

	/*
	 *  -------- P4: L3-on-L1ネストの強制（-DL3INT_FORCE_NESTでのみ） --------
	 *
	 *  L1ハンドラの内側からINTENABLEを書き換えてL3を強制的に配送させる。
	 *  _kernel_l3int_entryがこの状態を扱えるかを実測する。
	 *  破壊が期待値。ここから先へ進めない（ハング／暴走）可能性が高いので、
	 *    到達した事実をsyslogへ残してから実行する。
	 */
	/*
	 *  check_pointを消費しない：P4は-DL3INT_FORCE_NEST時のみ存在する
	 *  「測定」であって合否判定ではない。番号を消費すると通常ビルドと
	 *  FORCE_NESTビルドでチェックポイント列が食い違い、TTSPの
	 *  「Unexpected check point」判定に引っかかる。
	 */
#ifdef L3INT_FORCE_NEST
	syslog_0(LOG_NOTICE, "P4: FORCE_NEST begin (breakage is the expected result)");
	g_l3_ran = 0;
	g_l1_ran = 0;
	g_l1_l3ran_inside = 0xFFFFFFFFU;
	g_l3_l1active_seen = 0xFFFFFFFFU;
	g_l3_nest_seen = 0xFFFFFFFFU;
	g_mode = MODE_FORCE_NEST;

	(void) ras_int(INTNO1);
	for (i = 0; i < 2000; i++) {
	}
	g_mode = MODE_NONE;

	/* ここへ到達できたら、ネストの観測値を出す（到達自体が既に情報） */
	syslog_2(LOG_NOTICE, "P4: SURVIVED l1_ran=%d l3_ran=%d", g_l1_ran, g_l3_ran);
	syslog_3(LOG_NOTICE, "P4: l3_l1active_seen=%d l3_nest_seen=%d l1_l3ran_inside=%d",
			 g_l3_l1active_seen, g_l3_nest_seen, g_l1_l3ran_inside);
	syslog_2(LOG_NOTICE, "P4: l1_errors=%d l3_errors=%d", g_l1_errors, g_l3_errors);
	/* assertしない：P4は測定であって合否判定ではない */
#endif /* L3INT_FORCE_NEST */

	/*
	 *  -------- P5: L3タイマ(CCOMPARE1/INT15)によるL3配送遅延の実測 --------
	 *
	 *  「タイマ割込みをLevel-3にしてテストする」の本体。
	 *  L1(tick)がL3を何サイクル遅らせるかを、blob無しで定量化する。
	 */
	check_point(4);
	run_l3tmr_phase(LOAD_NONE);

	syslog_2(LOG_NOTICE, "P5(no L1 load): tmr_cnt=%d tmr_errors=%d",
			 g_tmr_cnt, g_tmr_errors);
	syslog_3(LOG_NOTICE, "P5(no L1 load): lat_max=%d lat_avg=%d nest_max=%d",
			 g_tmr_lat_max,
			 (g_tmr_cnt != 0U) ? (g_tmr_lat_sum / g_tmr_cnt) : 0U,
			 g_tmr_nest_max);
	syslog_1(LOG_NOTICE, "P5: period_cyc=%d", (uint32_t) L3TMR_PERIOD_CYC);

	check_assert(g_tmr_cnt >= P5_TARGET_SAMPLES);	/* L3タイマが回った */
	check_assert(g_tmr_errors == 0);				/* L3経路の窓が壊れていない */
	check_assert(g_tmr_nest_max == 1);				/* L3はL1にネストしていない */

	/*
	 *  -------- P6: L3タイマ ＋ 自前L1 ISR負荷（duration既知） --------
	 *
	 *  P5との差分がそのまま「L1ハンドラがL3を遅らせた量」になる。
	 */
	check_point(5);
	run_l3tmr_phase(LOAD_L1SW);

	syslog_3(LOG_NOTICE, "P6(L1 sw-isr load): tmr_cnt=%d l1_ran=%d tmr_errors=%d",
			 g_tmr_cnt, g_l1_ran, g_tmr_errors);
	syslog_3(LOG_NOTICE, "P6(L1 sw-isr load): lat_max=%d lat_avg=%d nest_max=%d",
			 g_tmr_lat_max,
			 (g_tmr_cnt != 0U) ? (g_tmr_lat_sum / g_tmr_cnt) : 0U,
			 g_tmr_nest_max);

	check_assert(g_tmr_cnt >= P5_TARGET_SAMPLES);
	check_assert(g_tmr_errors == 0);
	check_assert(g_l1_errors == 0);
	check_assert(g_l1_ran > 0);				/* L1負荷が実際に掛かった */
	check_assert(g_tmr_nest_max == 1);		/* L1負荷下でもL3はネストしない */

	/*
	 *  -------- P7: L3タイマ ＋ 実カーネルtick(周期ハンドラ)負荷 --------
	 *
	 *  BLEにとって意味を持つのはこの数字である：実カーネルのtick経路
	 *  （_kernel_l1int_entry → signal_time → 周期ハンドラ）が
	 *  INTENABLE=0のままLevel-3を止めている時間の最大値。
	 */
	check_point(6);
	run_l3tmr_phase(LOAD_CYC);

	syslog_3(LOG_NOTICE, "P7(kernel tick load): tmr_cnt=%d cyc_ran=%d tmr_errors=%d",
			 g_tmr_cnt, g_cyc_ran, g_tmr_errors);
	syslog_2(LOG_NOTICE, "P7(kernel tick load): cyc_errors=%d cyc_period_us=%d",
			 g_cyc_errors, (uint32_t) P7_CYC_US);
	/*
	 *  カーネル契約違反の直接証拠（§2.1）。
	 *  ps_intlevel=0（ロック解除に見える）なのに intenable=0（全割込み停止）
	 *  なら、周期／アラームハンドラは「解除されたつもり」で全マスク下を走っている。
	 */
	syslog_2(LOG_NOTICE, "P7: in cyc handler: INTENABLE=0x%08x PS.INTLEVEL=%d",
			 g_cyc_intenable_seen, g_cyc_psintlevel_seen);
	syslog_3(LOG_NOTICE, "P7(kernel tick load): lat_max=%d lat_avg=%d nest_max=%d",
			 g_tmr_lat_max,
			 (g_tmr_cnt != 0U) ? (g_tmr_lat_sum / g_tmr_cnt) : 0U,
			 g_tmr_nest_max);

	check_assert(g_tmr_cnt >= P5_TARGET_SAMPLES);
	check_assert(g_tmr_errors == 0);
	check_assert(g_cyc_errors == 0);
	check_assert(g_cyc_ran > 0);			/* tick負荷が実際に掛かった */
	check_assert(g_tmr_nest_max == 1);		/* tick中もL3はネストしない */

	check_finish(7);
	check_point(0);
}
