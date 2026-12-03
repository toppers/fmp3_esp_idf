/*
 *  TOPPERS/FMP3 ESP32-S3/LX6 移植 — BL-E-3: SMP での del_tsk 回収窓プローブ
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  何を確かめるか（`docs/status.md` BL-E-2/BL-E-3、`esp/shim/esp_shim_tsk.c`
 *  「自己削除と回収」節の申し送りへの対応）
 *
 *  `esp_shim_tsk.c` 自身のコメントが記す既知の窓:
 *    `get_tst` が `TTS_DMT`（休止）を返した瞬間，そのタスクはまだ数命令だけ
 *    自分のスタック上で走っている（`exit_and_dispatch()` の残り）。
 *    単一コアでは，掃除役が動ける時点で終了中タスクは必ずこれを終えている
 *    （同一コアで同時に2つは走らない）ため窓は構造的に閉じている。
 *    `TNUM_PRCID >= 2` では，掃除役（別コア）が `TTS_DMT` を観測する
 *    タイミングと，終了中タスクが実際にスタックを触り終えるタイミングの
 *    間に，**真の窓が存在し得る**——「SMP のシムを作る人はここを読むこと」
 *    という申し送り（同ファイル冒頭）への対応が本ファイルである。
 *
 *  ■なぜ独自の削除経路を作らないか
 *    本物の生成/削除 API（`esp_shim_task_create_pinned`/`esp_shim_task_delete`）
 *    をそのまま叩く。回収（`shim_tsk_reap_pending()`）は
 *    `esp_shim_task_create_pinned()` の**先頭**でしか走らないので，
 *    「PRC1 で高頻度に create を回す・victim は PRC2 で即座に自己終了する」
 *    という単純な往復だけで，本番と同じスロット（`ESP_SHIM_NUM_TSK` 本の
 *    静的プール）を高頻度に再利用させられる——プローブ専用の別実装を
 *    複製すると，試験しているコードが本番と一致しない。
 *
 *  ■何を検出できて，何を検出できないか（正直に書く）
 *    検出できる: (a) クラッシュ／ハング（この種の低レベル破損の典型的な
 *    症状——本ポートの既知バグ史でも「Window Overflow 例外ハンドラ用
 *    タスクスタック自己参照スロット未初期化」等，同型の破損は無音停止か
 *    例外として現れた），(b) `esp_shim_tsk_*` 診断カウンタの不整合
 *    （`acre_fail`/`mact_fail`/`del_fail` が 0 でない，`live`/`reaped` が
 *    期待値と食い違う），(c) victim へ渡した世代番号がパラメタ受け渡し
 *    経路で破損すること（弱い検査だが無償）。
 *    検出**できない**: スタックメモリの微妙な破損で，かつ (a)(b)(c) の
 *    いずれにも現れないもの（例えば，破損した値がたまたま無害な位置に
 *    書かれて実行に影響しない場合）。反復回数を増やしても「窓が存在
 *    しない証拠」にはならない——`非公開作業記録/20260805-dcre-stage7-audio/`
 *    が同じ理由で「7 サイクル回して破れなかったが証明にはならない」と
 *    書いたのと同じ限界がここにもある。
 *
 *  opt-in・既定 OFF（`-DA1_M5_DELTSK_PROBE=ON`）。`M5_XCP_PROBE` と同じ
 *  作法——`TNUM_PRCID >= 2` だけをゲートにすると，他の 2 コア実験にまで
 *  常時この負荷が乗ってしまう。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <stdint.h>

#if (TNUM_PRCID >= 2) && defined(M5_DELTSK_PROBE)

/*  esp/shim/esp_shim.h の宣言と衝突しないよう同一シグネチャを複製する
 *  （本ファイルは esp_shim.h を include しない——M5_USE_ESP_SHIM 構成でのみ
 *  リンクされる前提を呼出し側 cfg/CMake が保証しており，esp_shim.h が
 *  引き込む依存を本ファイルへ持ち込みたくないため。m5_xcore_crit_probe.c
 *  と同じ方針）。 */
extern int32_t	esp_shim_task_create_pinned(void (*entry)(void *), const char *name,
											 uint32_t stack_size, void *param,
											 uint32_t freertos_prio, void **task_handle,
											 uint32_t core_id);
extern void		esp_shim_task_delete(void *task_handle);

/*  esp/shim/esp_shim_tsk.c が公開する診断カウンタ（生値・翻訳しない）。 */
extern volatile uint32_t	esp_shim_tsk_acre_fail;
extern volatile uint32_t	esp_shim_tsk_mact_fail;
extern volatile uint32_t	esp_shim_tsk_del_fail;
extern volatile uint32_t	esp_shim_tsk_live;
extern volatile uint32_t	esp_shim_tsk_reaped;

extern void	m5_log_now(const char *msg);
extern void	m5_log_now_u32(const char *msg, unsigned int val);

/*  反復回数。dcre-stage7 の「5 回以上成功」を大きく上回る回数にする一方，
 *  1 回ごとに `esp_shim_task_create_pinned` が syslog(LOG_NOTICE) を 1 行
 *  出す（本番コードそのまま。抑制しない）ので，多すぎると採取時間・
 *  ログ量が膨れる。まずこの規模で実測し，必要なら見直す。 */
#define DTP_ITERS		500U
/*  victim のスタック（ESP_SHIM_TSK_STKSZ 以下であること。両チップとも
 *  6656B 以上あるので十分余裕がある）。 */
#define DTP_STACK_SIZE	2048U
/*  victim を必ず PRC2（0 起点）へ固定する。 */
#define DTP_CORE_ID		1U

/*  driver（PRC1）→victim（PRC2）の世代番号受け渡し。victim は
 *  esp_shim_task_create_pinned の `param` 経由で受け取る——kernel の
 *  引数渡し機構（`exinf`）を経由するので，ここが食い違えば
 *  パラメタ受け渡し自体の破損を意味する。 */
static volatile uint32_t	dtp_entries;		/* victim が実際に起動した回数 */
static volatile uint32_t	dtp_gen_mismatch;	/* 受け取った世代番号が期待と違った回数 */

static void
dtp_victim_entry(void *param)
{
	uint32_t	got = (uint32_t)(uintptr_t) param;

	dtp_entries++;
	Asm("memw" ::: "memory");
	/*  param はカーネルの引数渡し機構（exinf）を経由するので、本来
	 *  ここで検出したいスタック再利用レースとは別経路である（弱い検査、
	 *  上のコメント参照）。通常の反復は 0..DTP_ITERS-1、flush 呼び出しは
	 *  DTP_ITERS を渡す。それ以外の値は明らかな異常として数える。 */
	if (got > DTP_ITERS) {
		dtp_gen_mismatch++;
	}
	esp_shim_task_delete(NULL);	/*  自己終了。ここには戻らない。 */
}

/*
 *  PRC1 側の駆動本体。`esp_shim_heap_init_once()` の直後・
 *  `wifi_sta_run()` より前（main_task 最初期）に 1 回だけ呼ぶ。
 *  この位置なら shim タスクプールは空の状態から始まるので、
 *  スロット再利用の挙動が Wi-Fi 自身の blob タスクと干渉しない。
 */
void
m5_tsk_reap_probe_run(void)
{
	uint32_t	n;
	uint32_t	create_fail = 0U;
	void		*flush_handle = NULL;

	m5_log_now("[DTP] del_tsk 回収窓プローブ開始（BL-E-3）");
	m5_log_now_u32("[DTP] iterations=", DTP_ITERS);

	for (n = 0U; n < DTP_ITERS; n++) {
		void	*h = NULL;

		/*  esp_shim_task_create_pinned() の**先頭**で shim_tsk_reap_pending()
		 *  が走り、前回 victim（PRC2 で自己終了済みのはず）の回収を試みる。
		 *  窓が実在するなら、まさにこの呼び出しの中で踏む。 */
		if (!esp_shim_task_create_pinned(dtp_victim_entry, "dtp_victim",
										  DTP_STACK_SIZE, (void *)(uintptr_t) n,
										  5U, &h, DTP_CORE_ID)) {
			create_fail++;
		}
		/*  待たない・yield しない。driver（PRC1）は回り続け、victim
		 *  （PRC2）は非同期に走って自己終了する——両者が実際に競合する
		 *  ことを妨げない（ここで dly_tsk 等を挟むと窓を自分で閉じてしまう）。 */
	}

	/*  最後の victim は「次の create」が無いと回収されないので、
	 *  ダミーの create をもう 1 回撃って回収を強制し、そのダミー自身は
	 *  他タスクとして即座に削除して後始末する（esp_shim_tsk_live を
	 *  0 へ戻す）。 */
	if (esp_shim_task_create_pinned(dtp_victim_entry, "dtp_flush",
									 DTP_STACK_SIZE, (void *)(uintptr_t) DTP_ITERS,
									 5U, &flush_handle, DTP_CORE_ID)) {
		/*  flush 自身は自己終了レースに使わない。self-terminate する前に
		 *  他タスクとして強制終了・回収する（esp_shim_task_delete の
		 *  「他タスク削除」経路＝ter_tsk は同期的に休止へ落とすので、
		 *  del_tsk がそのまま通る）。 */
		esp_shim_task_delete(flush_handle);
	}

	m5_log_now_u32("[DTP] create_fail(expect 0)=", create_fail);
	m5_log_now_u32("[DTP] victim entries(expect iterations+1)=", dtp_entries);
	m5_log_now_u32("[DTP] gen mismatch(expect 0)=", dtp_gen_mismatch);
	m5_log_now_u32("[DTP] esp_shim_tsk_acre_fail(expect 0)=", esp_shim_tsk_acre_fail);
	m5_log_now_u32("[DTP] esp_shim_tsk_mact_fail(expect 0)=", esp_shim_tsk_mact_fail);
	m5_log_now_u32("[DTP] esp_shim_tsk_del_fail(expect 0)=", esp_shim_tsk_del_fail);
	m5_log_now_u32("[DTP] esp_shim_tsk_live(expect 0)=", esp_shim_tsk_live);
	m5_log_now_u32("[DTP] esp_shim_tsk_reaped(expect iterations+1)=", esp_shim_tsk_reaped);
	m5_log_now("[DTP] del_tsk 回収窓プローブ終了");
}

#endif /* (TNUM_PRCID >= 2) && defined(M5_DELTSK_PROBE) */
