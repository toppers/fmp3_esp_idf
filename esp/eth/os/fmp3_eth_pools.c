/*
 *  ESP32-P4 Unit PoE-P4 Ethernet 対応 - esp_eth OS シム FMP3 実装
 *  静的プール実装（詳細設計は fmp3_eth_pools.h 冒頭コメント参照）
 */
#include "fmp3_eth_pools.h"
#include <t_syslog.h>

/*
 *  =====================================================================
 *  cfg 生成 ID のフォールバック前方宣言
 *  =====================================================================
 *  【最頻バグ・必読】lwip_port/fmp3_lwip_pools.c・os_adapter/
 *  fmp3_hosted_pools.c・ble_port/fmp3_npl_pools.c と全く同じ罠に注意:
 *  本ファイルは実ビルドでも kernel_cfg.h/kernel_id.h を #include しない設計
 *  であるため、configure.rb が生成する本物の ID 定数は本 TU に見えず、
 *  **常にこのフォールバック値がそのままコンパイルされ使われる**。
 *
 *  したがって、値が configure.rb の実採番とズレると CRE_ 済みの実オブジェクトと
 *  異なる ID を掴んだまま act_tsk/tloc_mtx/sig_sem 等が E_ID で黙って失敗し、
 *  RX タスク/ミューテックスが機能しないまま気づかない（過去に P4 で3回踏んだ
 *  最頻バグ）。**必ず configure.rb を通した kernel_cfg.h の実 ID と照合する
 *  ガード**を probe のビルドスクリプト（build_eth_probe.sh、build_wifi_scan_probe.sh
 *  の ID 自動照合が雛形）で回すこと。
 *
 *  下記の値は fmp_eth_probe.cfg の構成（syslog/banner/serial/logtask +
 *  fmp3_eth_pools.cfg + CRE_TSK(PROBE_TASK) の順で INCLUDE）で configure.rb を
 *  通して確定した実採番。cfg 構成が変われば再照合・更新が必要。
 */
#ifndef FMP3_ETH_MTX1
#define FMP3_ETH_MTX1			1
#define FMP3_ETH_MTX2			2
#define FMP3_ETH_MTX3			3
#define FMP3_ETH_MTX4			4
#endif

#ifndef FMP3_ETH_POOL_META_MTX
#define FMP3_ETH_POOL_META_MTX	5
#endif

#ifndef FMP3_ETH_TSK1
#define FMP3_ETH_TSK1			2
#define FMP3_ETH_TSK2			3
#endif

/*  esp_timer 周期タスク / RX ポーラの専用タスク ID（fmp3_eth_pools.cfg の
 *  CRE_TSK と共有。LOGTASK=1, FMP3_ETH_TSK1=2, FMP3_ETH_TSK2=3 の次に採番）。 */
#ifndef FMP3_ETH_TIMER_TASK
#define FMP3_ETH_TIMER_TASK		4
#define FMP3_ETH_RXPOLL_TASK	5
#endif

/*  【cfg ID 照合結果 2026-07-14（実機 first light 準備で timer/rxpoll 追加後）】
 *  fmp_eth_probe.cfg（syslog/banner/serial/logtask + fmp3_eth_pools.cfg +
 *  fmp3_lwip_pools.cfg + CRE_TSK(ETH_PROBE_TASK)）を configure.rb に通した
 *  kernel_cfg.h の実採番:
 *    SEM: SERIAL_RCV_SEM1=1, SERIAL_SND_SEM1=2, NTFSEM1=3, NTFSEM2=4
 *    MTX: FMP3_ETH_MTX1..4=1..4, FMP3_ETH_POOL_META_MTX=5
 *    TSK: LOGTASK=1, FMP3_ETH_TSK1=2, FMP3_ETH_TSK2=3,
 *         FMP3_ETH_TIMER_TASK=4, FMP3_ETH_RXPOLL_TASK=5,（以降 lwip thread/ETH_PROBE_TASK）
 *  通知セマフォは serial の2本(1,2)の後に採番されるため 3/4（タスク追加では
 *  変わらない）。timer/rxpoll は fmp3_eth_pools.cfg で TSK2 の直後に CRE_TSK した
 *  ため 4/5。cfg 構成（INCLUDE 順・タスク追加）が変われば要再照合（build_eth_probe.sh
 *  のステップ1ガードで機械照合する）。 */
#ifndef FMP3_ETH_NTFSEM1
#define FMP3_ETH_NTFSEM1		3
#define FMP3_ETH_NTFSEM2		4
#endif

/*
 *  =====================================================================
 *  mutex プール
 *  =====================================================================
 */
typedef struct {
	bool_t	used;
	ID		mtxid;
} fmp3_eth_mutex_slot_t;

static fmp3_eth_mutex_slot_t g_fmp3_eth_mutex_pool[FMP3_ETH_POOL_NUM_MUTEX] = {
	{ false, FMP3_ETH_MTX1 }, { false, FMP3_ETH_MTX2 },
	{ false, FMP3_ETH_MTX3 }, { false, FMP3_ETH_MTX4 },
};

void *
fmp3_eth_pool_mutex_alloc(void)
{
	int i;
	fmp3_eth_mutex_slot_t *slot = NULL;

	loc_mtx(FMP3_ETH_POOL_META_MTX);
	for (i = 0; i < FMP3_ETH_POOL_NUM_MUTEX; i++) {
		if (!g_fmp3_eth_mutex_pool[i].used) {
			g_fmp3_eth_mutex_pool[i].used = true;
			slot = &g_fmp3_eth_mutex_pool[i];
			break;
		}
	}
	unl_mtx(FMP3_ETH_POOL_META_MTX);

	if (slot == NULL) {
		syslog(LOG_ERROR, "fmp3_eth: mutex pool exhausted (increase FMP3_ETH_POOL_NUM_MUTEX)");
		return NULL;
	}
	return (void *) slot;
}

/*
 *  【契約・注意】呼出し元は、対象ミューテックスを自身も他タスクもロック
 *  保持していない状態でのみ本関数を呼ぶこと。別タスクがロック保持中に
 *  free するのは契約違反だが、強制チェックは行わない（防御的な
 *  unl_mtx 試行のみ。下記参照）。
 */
void
fmp3_eth_pool_mutex_free(void *handle)
{
	fmp3_eth_mutex_slot_t *slot = (fmp3_eth_mutex_slot_t *) handle;

	if (slot == NULL) {
		return;
	}
	/* 呼び出し元がロック保持中に破棄するのは規約違反だが、防御的に unl_mtx を
	 * 試みる（既にアンロック済みなら失敗するだけで無害）。 */
	(void) unl_mtx(slot->mtxid);

	loc_mtx(FMP3_ETH_POOL_META_MTX);
	slot->used = false;
	unl_mtx(FMP3_ETH_POOL_META_MTX);
}

ER
fmp3_eth_pool_mutex_lock(void *handle, TMO tmo)
{
	fmp3_eth_mutex_slot_t *slot = (fmp3_eth_mutex_slot_t *) handle;

	if (slot == NULL) {
		return E_PAR;
	}
	return tloc_mtx(slot->mtxid, tmo);
}

ER
fmp3_eth_pool_mutex_unlock(void *handle)
{
	fmp3_eth_mutex_slot_t *slot = (fmp3_eth_mutex_slot_t *) handle;

	if (slot == NULL) {
		return E_PAR;
	}
	return unl_mtx(slot->mtxid);
}

/*
 *  =====================================================================
 *  task プール
 *  =====================================================================
 */
typedef struct {
	bool_t	used;
	ID		tskid;
	ID		ntfsemid;			/* ISR→タスク通知用バイナリセマフォ */
	void	(*entry)(void *arg);
	void	*arg;
} fmp3_eth_task_slot_t;

static fmp3_eth_task_slot_t g_fmp3_eth_task_pool[FMP3_ETH_POOL_NUM_TASK] = {
	{ false, FMP3_ETH_TSK1, FMP3_ETH_NTFSEM1, NULL, NULL },
	{ false, FMP3_ETH_TSK2, FMP3_ETH_NTFSEM2, NULL, NULL },
};

/*
 *  CRE_TSK のエントリ（exinf=プール添字, 0起点）。os_adapter の
 *  hosted_pool_task_trampoline と同じ配線方式。優先度は cfg の CRE_TSK で
 *  FMP3_ETH_RX_TASK_PRI に固定済みのため、ここでは chg_pri しない。
 */
void
fmp3_eth_pool_task_trampoline(EXINF exinf)
{
	uint_t idx = (uint_t) exinf;
	fmp3_eth_task_slot_t *slot;
	void (*entry)(void *arg);
	void *arg;

	if (idx >= (uint_t) FMP3_ETH_POOL_NUM_TASK) {
		(void) ext_tsk();
		return;
	}
	slot = &g_fmp3_eth_task_pool[idx];

	entry = slot->entry;
	arg = slot->arg;

	if (entry != NULL) {
		entry(arg);		/* emac_esp32_rx_task 等。通常は無限ループで戻らない */
	}

	/* 万一戻ってきたらプールへ返却してダーマントへ。 */
	loc_mtx(FMP3_ETH_POOL_META_MTX);
	slot->used = false;
	unl_mtx(FMP3_ETH_POOL_META_MTX);

	(void) ext_tsk();
	/* ext_tsk は戻らない */
}

void *
fmp3_eth_pool_task_alloc(void (*entry)(void *arg), void *arg)
{
	int i;
	fmp3_eth_task_slot_t *slot = NULL;

	if (entry == NULL) {
		return NULL;
	}

	loc_mtx(FMP3_ETH_POOL_META_MTX);
	for (i = 0; i < FMP3_ETH_POOL_NUM_TASK; i++) {
		if (!g_fmp3_eth_task_pool[i].used) {
			g_fmp3_eth_task_pool[i].used = true;
			g_fmp3_eth_task_pool[i].entry = entry;
			g_fmp3_eth_task_pool[i].arg = arg;
			slot = &g_fmp3_eth_task_pool[i];
			break;
		}
	}
	unl_mtx(FMP3_ETH_POOL_META_MTX);

	if (slot == NULL) {
		syslog(LOG_ERROR, "fmp3_eth: task pool exhausted (increase FMP3_ETH_POOL_NUM_TASK)");
		return NULL;
	}

	/* 通知セマフォの残数を0まで空読み（前回利用者の持ち越し防止）。 */
	while (pol_sem(slot->ntfsemid) == E_OK) {
		/* drain */
	}

	(void) act_tsk(slot->tskid);

	return (void *) slot;
}

void
fmp3_eth_pool_task_free(void *handle)
{
	fmp3_eth_task_slot_t *slot = (fmp3_eth_task_slot_t *) handle;

	if (slot == NULL) {
		return;
	}

	/*
	 *  esp_eth の RX タスクは通常無限ループで自発終了しないが、
	 *  emac_esp_free_driver_obj() から vTaskDelete で消される。ter_tsk で
	 *  強制終了する（TODO: 対象タスクがロック保持中だと不整合になり得る点は
	 *  os_adapter の hosted_pool_thread_cancel と同じ既知の注意点。フェーズ2
	 *  で協調終了方式を検討）。
	 */
	loc_mtx(FMP3_ETH_POOL_META_MTX);
	if (slot->used) {
		(void) ter_tsk(slot->tskid);
		slot->used = false;
		slot->entry = NULL;
		slot->arg = NULL;
	}
	unl_mtx(FMP3_ETH_POOL_META_MTX);
}

void
fmp3_eth_pool_task_notify_give(void *handle)
{
	fmp3_eth_task_slot_t *slot = (fmp3_eth_task_slot_t *) handle;

	if (slot == NULL) {
		return;
	}
	/*
	 *  EMAC ISR（非タスク文脈）から呼ばれる。kernel.h は
	 *  #define isig_sem(semid) sig_sem(semid) であり、専用版は無い
	 *  （lwip_port/os_adapter/ble_port で確認済みの事実）。バイナリセマフォ
	 *  （max 1）なので複数回 give してもカウントは飽和し、RX タスクの
	 *  ulTaskNotifyTake(clear=pdTRUE) 契約（受信で0クリア）と整合する。
	 */
	(void) sig_sem(slot->ntfsemid);
}

ER
fmp3_eth_pool_task_notify_take(void *handle, TMO tmo)
{
	fmp3_eth_task_slot_t *slot = (fmp3_eth_task_slot_t *) handle;

	if (slot == NULL) {
		return E_PAR;
	}
	return twai_sem(slot->ntfsemid, tmo);
}

ER
fmp3_eth_pool_current_task_notify_take(TMO tmo)
{
	ID self = TSK_NONE;
	int i;

	(void) get_tid(&self);
	for (i = 0; i < FMP3_ETH_POOL_NUM_TASK; i++) {
		if (g_fmp3_eth_task_pool[i].used && g_fmp3_eth_task_pool[i].tskid == self) {
			return twai_sem(g_fmp3_eth_task_pool[i].ntfsemid, tmo);
		}
	}
	/* 自タスクがプール外（RX タスク以外が誤って ulTaskNotifyTake を呼んだ等）。 */
	return E_OBJ;
}

/*
 *  =====================================================================
 *  esp_timer 周期タスク / RX ポーラの起動
 *  =====================================================================
 *  タスク本体は eth_os_fmp3.c（fmp3_eth_timer_task / fmp3_eth_rxpoll_task）。
 *  cfg では TA_NULL（ダーマント）で生成されているため、ここで act_tsk する。
 *  アプリ（probe）が fmp3_eth_os_mark_active() 後・esp_eth_start() 直前に
 *  一度だけ呼ぶ（fmp3_eth_pools.h の宣言コメント参照）。
 */
void
fmp3_eth_start_pollers(void)
{
	ER ercd;

	ercd = act_tsk(FMP3_ETH_TIMER_TASK);
	if (ercd != E_OK) {
		syslog(LOG_ERROR, "fmp3_eth: act_tsk(timer_task) -> %d (ID 照合を確認)", (int) ercd);
	}
	/*
	 *  【2026-07-14 実機確認済み】実 EMAC 割込み配線後、rxpoll_task の起動を
	 *  一時的にコメントアウトした版で実機確認し、「割込みだけで RX が正常に
	 *  動く」ことを確認済み（isr_count が rx とほぼ1:1で追従し、DHCP/IP取得も
	 *  成功。ストーム・クラッシュ無し、90秒以上観測）。ポーリングは
	 *  フォールバックとして常設する方針のため、この act_tsk は維持する
	 *  （割込みは「追加」であり「置換」ではない）。
	 */
	ercd = act_tsk(FMP3_ETH_RXPOLL_TASK);
	if (ercd != E_OK) {
		syslog(LOG_ERROR, "fmp3_eth: act_tsk(rxpoll_task) -> %d (ID 照合を確認)", (int) ercd);
	}
}
