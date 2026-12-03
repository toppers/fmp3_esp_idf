/*
 *  TOPPERS/FMP3 ESP32-S3/LX6 移植 — BL-E-2: 製品構成で `del_tsk` が回るかの実測
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  ========================================================================
 *  何を測るか（`docs/status.md` BL-E-2、`非公開作業記録/20260814-deltsk-measure/`）
 *  ========================================================================
 *  台帳 BL-E-2 の主張は「製品構成で `del_tsk` が回る手段が無い」で、種別は
 *  **未測定**である。出典（`非公開作業記録/20260805-handoff/README.md` の
 *  「測っていない」節）は `seam-s3-m5-factory` が `Speaker.begin()` を 1 回
 *  呼ぶだけで `end()` を呼ばないことを根拠にしており、**Wi-Fi/BT blob 側が
 *  `_task_delete` を叩くかどうかは測られていない**。
 *
 *  本ファイルは、実ワークロード中の以下 3 者を区別して数える:
 *    (A) `esp_shim_task_delete()` が**そもそも呼ばれない**
 *        ⇒ `esp_shim_deltsk_calls == 0`
 *    (B) 呼ばれるが `del_tsk` まで**届かない**
 *        ⇒ `calls > 0` かつ `esp_shim_tsk_reaped` が増えない
 *           （自己終了で `pend_del` が立ったまま、次の生成が来ない）
 *    (C) `del_tsk` が**実際に走る**
 *        ⇒ `esp_shim_tsk_reaped` が進む
 *
 *  ========================================================================
 *  positive control（判定器が always-pass でないことの実演）
 *  ========================================================================
 *  「0 回だった」は**計装が壊れていても得られる**。よって本ファイルは
 *  ワークロード計測のあとに、**明示的に 1 本作って 1 本消す**自己試験を
 *  行い、カウンタが実際に動くことをその場で実演する
 *  （壊れた検証は成功と同じ顔をする＝positive control が要る）。
 *  自己試験は**本物の生成/削除 API**（`esp_shim_task_create` /
 *  `esp_shim_task_delete`）を叩く——プローブ専用の別実装を作ると、
 *  試験しているコードが本番と一致しない（BL-E-3 のプローブと同じ作法）。
 *
 *  opt-in・既定 OFF（`-DA1_DELTSK_COUNT=ON`）。golden 構成には 1 バイトも
 *  入らない（本ファイルごとリンクされない）。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <stdint.h>

#ifdef M5_DELTSK_COUNT

/*
 *  `esp_shim.h` は include しない——m5 app の TU にはシムの include 路が
 *  通っていない（`m5_tsk_reap_probe.c` も同じ理由で extern 宣言を並べる）。
 *  宣言は `esp/shim/esp_shim.h:176`／`:196`／`esp_shim_public.h:113` と一致させること。
 */
extern int32_t		esp_shim_task_create(void (*entry)(void *), const char *name,
										 uint32_t stack_size, void *param,
										 uint32_t freertos_prio,
										 void **task_handle);
extern void			esp_shim_task_delete(void *task_handle);
extern void			esp_shim_task_delay(uint32_t tick);

extern void			m5_log_now(const char *msg);
extern void			m5_log_now_u32(const char *msg, unsigned int v);

/*  計装カウンタ（実体は `esp/shim/esp_shim.c`。`ESP_SHIM_DELTSK_COUNT` 側）。 */
extern volatile uint32_t	esp_shim_deltsk_calls;
extern volatile uint32_t	esp_shim_deltsk_self;
extern volatile uint32_t	esp_shim_deltsk_other;
extern volatile uint32_t	esp_shim_deltsk_pend_set;
extern volatile uint32_t	esp_shim_deltsk_badhandle;

/*  既存の常設カウンタ（`esp/shim/esp_shim_tsk.c`。opt-in ではない）。 */
extern volatile uint32_t	esp_shim_tsk_live;
extern volatile uint32_t	esp_shim_tsk_reaped;
extern volatile uint32_t	esp_shim_tsk_acre_fail;
extern volatile uint32_t	esp_shim_tsk_mact_fail;
extern volatile uint32_t	esp_shim_tsk_del_fail;

/*
 *  キュー写像先の診断（BL-G-3 の等価判定に使う。同じ run で採れるものは
 *  同じ run で採る＝実機の焼き直し回数を増やさない）。
 *  `esp_shim_isr_ctx.c` の常設カウンタ。**「ISR／CPU ロック中から受信を
 *  試みて畳まれた」回数**であり、これが 0 なら「Wi-Fi 系統でこの穴は
 *  踏まれていない」ことの実測になる。
 */
/*  2026-08-15（BL-G-3 段3）: `ectx_q_recv` / `_blk` / `ectx_q_count` は
 *  **消えた**（DTQ 実装ごと撤去され、数える相手が無くなった）。
 *  最後の実測は 2 ワークロードとも 0（`非公開作業記録/20260814-deltsk-measure/`）。
 *  キュー側の観測はリングのカウンタ（下の ring_*）へ一本化された。 */
extern volatile uint32_t	esp_shim_isr_ctx_ectx_sem_take;
extern volatile uint32_t	esp_shim_isr_ctx_ectx_sem_take_blk;
extern volatile uint32_t	esp_shim_isr_ctx_ectx_sem_give;

/*
 *  BL-G-3 段1（2026-08-14）: Wi-Fi 系統の写像先が `esp_shim_ring_*` になった
 *  ので、リング側の診断カウンタも同じ報告で読む。**移行前後の等価判定**
 *  （`非公開作業記録/20260814-ring-unification/AC.md` A-6）に使う。
 *  `esp_shim_ring.c` は wifi 系構成に必ずリンクされる（未定義参照にならない）。
 */
extern volatile uint32_t	esp_shim_ring_n_create;
extern volatile uint32_t	esp_shim_ring_n_create_fail;
extern volatile uint32_t	esp_shim_ring_n_send_full;
extern volatile uint32_t	esp_shim_ring_n_recv_isrctx;
extern volatile uint32_t	esp_shim_ring_n_wake_deferred;
extern volatile uint32_t	esp_shim_ring_n_wake_flushed;
extern volatile uint32_t	esp_shim_ring_n_waiter_conflict;
extern volatile uint32_t	esp_shim_ring_n_recv_nowait_ctx;

void	m5_deltsk_count_report(const char *tag);
void	m5_deltsk_count_selftest(void);

void
m5_deltsk_count_report(const char *tag)
{
	m5_log_now("[DTC] ---- del_tsk 計装 ----");
	m5_log_now(tag);
	m5_log_now_u32("[DTC] deltsk_calls=", (unsigned int) esp_shim_deltsk_calls);
	m5_log_now_u32("[DTC] deltsk_self=", (unsigned int) esp_shim_deltsk_self);
	m5_log_now_u32("[DTC] deltsk_other=", (unsigned int) esp_shim_deltsk_other);
	m5_log_now_u32("[DTC] deltsk_pend_set=",
				   (unsigned int) esp_shim_deltsk_pend_set);
	m5_log_now_u32("[DTC] deltsk_badhandle=",
				   (unsigned int) esp_shim_deltsk_badhandle);
	m5_log_now_u32("[DTC] tsk_live=", (unsigned int) esp_shim_tsk_live);
	m5_log_now_u32("[DTC] tsk_reaped=", (unsigned int) esp_shim_tsk_reaped);
	m5_log_now_u32("[DTC] tsk_acre_fail=",
				   (unsigned int) esp_shim_tsk_acre_fail);
	m5_log_now_u32("[DTC] tsk_mact_fail=",
				   (unsigned int) esp_shim_tsk_mact_fail);
	m5_log_now_u32("[DTC] tsk_del_fail=",
				   (unsigned int) esp_shim_tsk_del_fail);
	m5_log_now_u32("[DTC] ectx_sem_take=",
				   (unsigned int) esp_shim_isr_ctx_ectx_sem_take);
	m5_log_now_u32("[DTC] ectx_sem_take_blk=",
				   (unsigned int) esp_shim_isr_ctx_ectx_sem_take_blk);
	m5_log_now_u32("[DTC] ectx_sem_give=",
				   (unsigned int) esp_shim_isr_ctx_ectx_sem_give);
	m5_log_now_u32("[DTC] ring_create=",
				   (unsigned int) esp_shim_ring_n_create);
	m5_log_now_u32("[DTC] ring_create_fail=",
				   (unsigned int) esp_shim_ring_n_create_fail);
	m5_log_now_u32("[DTC] ring_send_full=",
				   (unsigned int) esp_shim_ring_n_send_full);
	m5_log_now_u32("[DTC] ring_recv_isrctx=",
				   (unsigned int) esp_shim_ring_n_recv_isrctx);
	m5_log_now_u32("[DTC] ring_wake_deferred=",
				   (unsigned int) esp_shim_ring_n_wake_deferred);
	m5_log_now_u32("[DTC] ring_wake_flushed=",
				   (unsigned int) esp_shim_ring_n_wake_flushed);
	m5_log_now_u32("[DTC] ring_waiter_conflict=",
				   (unsigned int) esp_shim_ring_n_waiter_conflict);
	m5_log_now_u32("[DTC] ring_recv_nowait_ctx=",
				   (unsigned int) esp_shim_ring_n_recv_nowait_ctx);
}

/*
 *  positive control 用の犠牲タスク。**自己終了しない**——他タスク削除
 *  （`esp_shim_task_delete(handle != NULL)`）経路を通したいので、
 *  ここで寝続けて呼び手に `ter_tsk`+`del_tsk` させる。
 */
static void
deltsk_pc_victim(void *param)
{
	(void) param;
	for (;;) {
		esp_shim_task_delay(1000U);		/* 1s */
	}
}

/*
 *  positive control。「0 回だった」を主張する前に、**同じカウンタが
 *  実際に増えること**を同じ run で実演する。
 *
 *  検査する差分（期待値は呼出し 1 回あたり）:
 *    deltsk_calls  +1
 *    deltsk_other  +1（handle != NULL の経路）
 *    tsk_reaped    +1（`ter_tsk` が同期的に休止させるので `del_tsk` が通る）
 *    tsk_live      +-0（生成で +1、回収で -1）
 */
void
m5_deltsk_count_selftest(void)
{
	void		*h = NULL;
	int32_t		r;
	uint32_t	c0, o0, rp0, lv0;

	m5_log_now("[DTC-PC] positive control 開始（明示的に 1 本 create/delete）");
	c0 = esp_shim_deltsk_calls;
	o0 = esp_shim_deltsk_other;
	rp0 = esp_shim_tsk_reaped;
	lv0 = esp_shim_tsk_live;

	r = esp_shim_task_create(deltsk_pc_victim, "dtcpc", 2048U, NULL, 5U, &h);
	m5_log_now_u32("[DTC-PC] create ret(expect 1)=", (unsigned int) r);
	if ((r != 1) || (h == NULL)) {
		m5_log_now("[DTC-PC] 生成できなかった＝positive control は成立しない");
		return;
	}
	m5_log_now_u32("[DTC-PC] live delta after create(expect 1)=",
				   (unsigned int) (esp_shim_tsk_live - lv0));
	/*  犠牲タスクが実際に走り出してから消す（休止のまま消すと
	 *  `ter_tsk` 経路の実演にならない）。 */
	esp_shim_task_delay(50U);

	esp_shim_task_delete(h);

	m5_log_now_u32("[DTC-PC] calls delta(expect 1)=",
				   (unsigned int) (esp_shim_deltsk_calls - c0));
	m5_log_now_u32("[DTC-PC] other delta(expect 1)=",
				   (unsigned int) (esp_shim_deltsk_other - o0));
	m5_log_now_u32("[DTC-PC] reaped delta(expect 1)=",
				   (unsigned int) (esp_shim_tsk_reaped - rp0));
	m5_log_now_u32("[DTC-PC] live delta(expect 0)=",
				   (unsigned int) (esp_shim_tsk_live - lv0));
	m5_log_now("[DTC-PC] positive control 終了");
}

#endif /* M5_DELTSK_COUNT */
