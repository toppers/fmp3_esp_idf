/*
 *  ESP32-P4 Wi-Fi モジュール統合(フェーズ2) - esp_event コンポーネント上書き
 *
 *  【方針・経緯】
 *  fmp_loader（方式a、libfmp3.a を IDF app へリンク）では FMP3 が
 *  toppers_start() を握り、IDF の FreeRTOS スケジューラは実質動作しない。
 *  本物の IDF `esp_event` コンポーネント（default_event_loop.c）はバック
 *  グラウンドの FreeRTOS イベント配送タスク（xEventGroupWaitBits/
 *  xQueueReceive で駆動）に依存するため、素直に REQUIRES すると配送タスクが
 *  実際には走らず WIFI_EVENT/IP_EVENT が黙って配送されない実害が出る。
 *  よって本コンポーネントは、ディレクトリ名を `esp_event` にして
 *  `EXTRA_COMPONENT_DIRS` 経由で IDF 組込みの本物 esp_event を丸ごと上書き
 *  し（IDF のコンポーネント名衝突解決規則: 後から登録された同名
 *  コンポーネントが前のものを置き換える。詳細は
 *  esp_hosted_core/CMakeLists.txt 付近のコメント参照）、実装を
 *  「静的レジストリ＋呼び出し元コンテキストでの同期直接呼出し」方式に
 *  差し替える。
 *
 *  ロジック自体は `wifi_p4_module/esp_event_port/esp_event_shim.c`
 *  （FMP3側 configure.rb/make 経由の既存ビルド、fmp_osi_probe 等が使用中で
 *  無改変を維持する必要がある）と実質同一の設計だが、以下の点を変更した
 *  独立実装である（同じファイルを2つのビルド経路で共有すると型定義
 *  （esp_event_shim.h の暫定型 vs 本物 esp_event.h）が衝突するため、
 *  あえて分離している）:
 *    - ヘッダは本物の esp_event.h/esp_event_base.h（include/ へ無改変で
 *      vendoring 済み。esp-idf v5.5 由来、PROVENANCE.md 参照）を使う。
 *    - WIFI_EVENT/IP_EVENT の base シンボル定義はここでは行わない
 *      （本物 esp_wifi（wifi_init.c）・esp_netif（esp_netif_objects.c）が
 *      それぞれ ESP_EVENT_DEFINE_BASE 済みの実体を提供するため、二重定義に
 *      なる）。
 *
 *  本ファイルは FMP3 の <kernel.h> サービスコール（loc_cpu/unl_cpu、CPU
 *  ロックによる排他）を直接使う（esp_event_shim.c と同じ方式）。
 */
#include "esp_event.h"

#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include <stdbool.h>

#ifndef HOSTED_EVENT_MAX_HANDLERS
#define HOSTED_EVENT_MAX_HANDLERS	24
#endif

#ifndef HOSTED_EVENT_MAX_DATA_SIZE
#define HOSTED_EVENT_MAX_DATA_SIZE	128
#endif

typedef struct {
	bool				used;
	esp_event_base_t	base;
	int32_t				id;
	esp_event_handler_t	handler;
	void				*arg;
} evt_slot_t;

static evt_slot_t evt_registry[HOSTED_EVENT_MAX_HANDLERS];

static bool default_loop_created = false;

typedef struct {
	uint_t				slot;		/* dispatch 直前の再検証用（レジストリ添字） */
	esp_event_handler_t	handler;
	void				*arg;
} evt_dispatch_entry_t;

/*
 *  【排他に関する注意（2026-07-10 追記）】
 *  本レジストリの保護は FMP3 の loc_cpu/unl_cpu（CPU ロック）による。これは
 *  【自 PE のみ】に有効で、クロスコアの排他は提供しない。本構成では
 *  Wi-Fi モジュール関連の全タスク（esp-hosted プールタスク・lwIP スレッド
 *  プール・アプリタスク）を cfg で CLS_PRC1（PRC1 固定）に置くことで
 *  単一 PE 前提を成立させている（fmp3_hosted_osi.cfg / fmp3_lwip_pools.cfg
 *  のコメント参照）。マルチ PE 化する場合はスピンロックへの見直しが必要。
 *
 *  loc_cpu/unl_cpu は冪等（既ロック中に unl_cpu すると【外側の】保護区間まで
 *  解除される）なため、sns_loc() で「呼出し前に既にロック済みだったか」を
 *  記録し、自分がロックを取った場合のみ解除する（lwip_port/sys_arch.c の
 *  sys_arch_protect と同じ手法。旧実装は素の loc_cpu/unl_cpu 対で、CPU
 *  ロック中の呼出しで外側の保護を壊すバグがあった）。
 */
#define EVT_LOCK_DECL	bool_t evt_already_locked
#define EVT_LOCK() \
	do { \
		evt_already_locked = sns_loc(); \
		if (!evt_already_locked) { (void) loc_cpu(); } \
	} while (0)
#define EVT_UNLOCK() \
	do { \
		if (!evt_already_locked) { (void) unl_cpu(); } \
	} while (0)

static int
esp_event_base_equal(esp_event_base_t a, esp_event_base_t b)
{
	if (a == b) {
		return 1;
	}
	if (a == NULL || b == NULL) {
		return 0;
	}
	return (strcmp(a, b) == 0) ? 1 : 0;
}

esp_err_t
esp_event_loop_create_default(void)
{
	esp_err_t ret;
	EVT_LOCK_DECL;

	EVT_LOCK();
	if (default_loop_created) {
		ret = ESP_ERR_INVALID_STATE;
	} else {
		default_loop_created = true;
		ret = ESP_OK;
	}
	EVT_UNLOCK();

	return ret;
}

esp_err_t
esp_event_loop_delete_default(void)
{
	esp_err_t ret;
	EVT_LOCK_DECL;

	EVT_LOCK();
	if (!default_loop_created) {
		ret = ESP_ERR_INVALID_STATE;
	} else {
		default_loop_created = false;
		ret = ESP_OK;
	}
	EVT_UNLOCK();

	return ret;
}

/*
 *  登録の実体（legacy フラグで本物 esp_event の2系統の契約を作り分ける）
 *
 *  【本物の契約（esp-idf v5.5 `components/esp_event/esp_event.c` で確認）】
 *  `handler_instances_add(..., bool legacy)` が唯一の登録路で、
 *    - `esp_event_handler_register(_with)`          → legacy = true
 *    - `esp_event_handler_instance_register(_with)` → legacy = false
 *  として呼び分けられる（同 esp_event.c:849/856）。legacy=true のときだけ、
 *  同一 base/id の既登録リストを走査して
 *      if (event_handler == it->handler_ctx->handler) {
 *          it->handler_ctx->arg = event_handler_arg;
 *          ESP_LOGW(TAG, "handler already registered, overwriting");
 *          ... return ESP_OK;      ← 新規ノードを作らない
 *      }
 *  という重複登録のデデュープを行う（同 esp_event.c:174-182）。
 *  照合は **handler ポインタのみ**で、arg は比較せず「上書き」される点に注意。
 *
 *  【旧実装のバグ（レビュー指摘 M-3）】`esp_event_handler_register()` を
 *  デデュープ無しの instance 版へそのまま委譲していたため、同一ハンドラを
 *  同一 base/id へ二重登録すると**スロットを2つ消費し、dispatch で2回発火**
 *  していた（本物は1回のまま arg だけ更新）。本 override は Ethernet 側の
 *  `esp_eth_start() -> 263` 修正でも再利用されており影響範囲が広いため、
 *  本物の契約に揃える。
 */
static esp_err_t
evt_handler_register_body(esp_event_base_t event_base, int32_t event_id,
		esp_event_handler_t event_handler, void *event_handler_arg,
		esp_event_handler_instance_t *instance, bool legacy)
{
	uint_t	i;
	esp_err_t ret = ESP_ERR_NO_MEM;
	evt_slot_t *slot = NULL;
	bool	overwritten = false;
	EVT_LOCK_DECL;

	if (event_handler == NULL) {
		return ESP_ERR_INVALID_ARG;
	}
	/*
	 *  ESP_EVENT_ANY_BASE(=NULL) の catch-all 登録を本物の esp_event と同様に
	 *  許容する（実 IDF の契約: ANY_BASE は ANY_ID との組でのみ有効）。
	 *  旧実装は NULL base を一律拒否しており、汎用イベントロガー等を持つ
	 *  IDF コンポーネントの登録が黙って失敗する非互換があった（レビュー指摘）。
	 */
	if (event_base == ESP_EVENT_ANY_BASE && event_id != ESP_EVENT_ANY_ID) {
		return ESP_ERR_INVALID_ARG;
	}

	EVT_LOCK();
	if (legacy) {
		/*  本物の legacy デデュープ（上記コメント参照）。同一 base/id へ同一
		 *  handler が既登録なら、スロットを消費せず arg だけ上書きする。 */
		for (i = 0U; i < HOSTED_EVENT_MAX_HANDLERS; i++) {
			if (evt_registry[i].used
					&& esp_event_base_equal(evt_registry[i].base, event_base)
					&& evt_registry[i].id == event_id
					&& evt_registry[i].handler == event_handler) {
				evt_registry[i].arg = event_handler_arg;
				slot = &evt_registry[i];
				ret = ESP_OK;
				overwritten = true;
				break;
			}
		}
	}
	if (!overwritten) {
		for (i = 0U; i < HOSTED_EVENT_MAX_HANDLERS; i++) {
			if (!evt_registry[i].used) {
				/*
				 *  used=true は【最後に】書く。used を先に立てると、別文脈の
				 *  dispatch スキャンが「used だが handler 未設定」の中間状態を
				 *  観測し NULL/stale ハンドラを呼び得る（レビュー指摘）。
				 */
				evt_registry[i].base = event_base;
				evt_registry[i].id = event_id;
				evt_registry[i].handler = event_handler;
				evt_registry[i].arg = event_handler_arg;
				evt_registry[i].used = true;
				slot = &evt_registry[i];
				ret = ESP_OK;
				break;
			}
		}
	}
	EVT_UNLOCK();

	if (ret != ESP_OK) {
		syslog(LOG_WARNING,
				"esp_event(override): handler registry full (max=%d), base=%s id=%d",
				(int_t) HOSTED_EVENT_MAX_HANDLERS,
				(event_base != NULL) ? event_base : "ANY_BASE", (int_t) event_id);
		return ret;
	}
	if (overwritten) {
		/*  本物も ESP_LOGW("handler already registered, overwriting") を出す。 */
		syslog(LOG_WARNING,
				"esp_event(override): handler already registered, overwriting arg. base=%s id=%d",
				(event_base != NULL) ? event_base : "ANY_BASE", (int_t) event_id);
	}

	if (instance != NULL) {
		*instance = (esp_event_handler_instance_t) slot;
	}
	return ESP_OK;
}

esp_err_t
esp_event_handler_instance_register(esp_event_base_t event_base, int32_t event_id,
		esp_event_handler_t event_handler, void *event_handler_arg,
		esp_event_handler_instance_t *instance)
{
	/*  instance 版はデデュープしない（本物: legacy=false, esp_event.c:856）。
	 *  呼出し側は毎回ユニークな instance ハンドルを得る契約。 */
	return evt_handler_register_body(event_base, event_id, event_handler,
			event_handler_arg, instance, false);
}

esp_err_t
esp_event_handler_register(esp_event_base_t event_base, int32_t event_id,
		esp_event_handler_t event_handler, void *event_handler_arg)
{
	/*  legacy 版はデデュープする（本物: legacy=true, esp_event.c:849）。 */
	return evt_handler_register_body(event_base, event_id, event_handler,
			event_handler_arg, NULL, true);
}

esp_err_t
esp_event_handler_unregister(esp_event_base_t event_base, int32_t event_id,
		esp_event_handler_t event_handler)
{
	uint_t	i;
	esp_err_t ret = ESP_ERR_NOT_FOUND;
	EVT_LOCK_DECL;

	if (event_handler == NULL) {
		return ESP_ERR_INVALID_ARG;
	}

	EVT_LOCK();
	for (i = 0U; i < HOSTED_EVENT_MAX_HANDLERS; i++) {
		if (evt_registry[i].used
				&& esp_event_base_equal(evt_registry[i].base, event_base)	/* ANY_BASE(NULL)同士は a==b で一致 */
				&& evt_registry[i].id == event_id
				&& evt_registry[i].handler == event_handler) {
			evt_registry[i].used = false;
			evt_registry[i].base = NULL;
			evt_registry[i].id = 0;
			evt_registry[i].handler = NULL;
			evt_registry[i].arg = NULL;
			ret = ESP_OK;
			break;
		}
	}
	EVT_UNLOCK();

	return ret;
}

esp_err_t
esp_event_handler_instance_unregister(esp_event_base_t event_base, int32_t event_id,
		esp_event_handler_instance_t instance)
{
	evt_slot_t *slot = (evt_slot_t *) instance;
	esp_err_t ret = ESP_ERR_NOT_FOUND;
	EVT_LOCK_DECL;

	if (slot == NULL) {
		return ESP_ERR_INVALID_ARG;
	}
	if (slot < &evt_registry[0] || slot >= &evt_registry[HOSTED_EVENT_MAX_HANDLERS]) {
		return ESP_ERR_INVALID_ARG;
	}

	EVT_LOCK();
	if (slot->used
			&& esp_event_base_equal(slot->base, event_base)
			&& slot->id == event_id) {
		slot->used = false;
		slot->base = NULL;
		slot->id = 0;
		slot->handler = NULL;
		slot->arg = NULL;
		ret = ESP_OK;
	}
	EVT_UNLOCK();

	return ret;
}

static void
esp_event_dispatch_sync(esp_event_base_t event_base, int32_t event_id,
		const void *event_data, size_t event_data_size)
{
	evt_dispatch_entry_t matched[HOSTED_EVENT_MAX_HANDLERS];
	uint_t	i;
	uint_t	n = 0U;
	uint8_t	databuf[HOSTED_EVENT_MAX_DATA_SIZE];
	void	*data_for_handler = NULL;

	if (event_data != NULL && event_data_size > 0U) {
		if (event_data_size > sizeof(databuf)) {
			syslog(LOG_WARNING,
					"esp_event(override): event_data too large (%d > %d), truncated. base=%s id=%d",
					(int_t) event_data_size, (int_t) sizeof(databuf),
					event_base, (int_t) event_id);
			event_data_size = sizeof(databuf);
		}
		memcpy(databuf, event_data, event_data_size);
		data_for_handler = databuf;
	}

	EVT_LOCK_DECL;

	EVT_LOCK();
	for (i = 0U; i < HOSTED_EVENT_MAX_HANDLERS; i++) {
		if (evt_registry[i].used
				&& (evt_registry[i].base == ESP_EVENT_ANY_BASE	/* catch-all 登録 */
					|| esp_event_base_equal(evt_registry[i].base, event_base))
				&& (evt_registry[i].id == ESP_EVENT_ANY_ID || evt_registry[i].id == event_id)) {
			matched[n].slot = i;
			matched[n].handler = evt_registry[i].handler;
			matched[n].arg = evt_registry[i].arg;
			n++;
		}
	}
	EVT_UNLOCK();

	/*
	 *  ロック外で登録順に呼ぶ（CPU ロック保持中のコールバック実行は危険）。
	 *  ただし各呼出しの【直前】に登録が生きているかを再検証する: スナップ
	 *  ショット後に unregister された場合（特に同一 dispatch 内の先行ハンドラが
	 *  後続を unregister した場合）に、解放済みの arg で stale ハンドラを呼ぶ
	 *  use-after-free を防ぐ（レビュー指摘）。検証と呼出しの間の窓は同期
	 *  ディスパッチ方式の原理上ゼロにはできないが、実用上問題になる
	 *  「dispatch 内 unregister」は確実に防がれる。
	 */
	for (i = 0U; i < n; i++) {
		bool still_valid;

		EVT_LOCK();
		still_valid = evt_registry[matched[i].slot].used
				&& evt_registry[matched[i].slot].handler == matched[i].handler
				&& evt_registry[matched[i].slot].arg == matched[i].arg;
		EVT_UNLOCK();

		if (still_valid) {
			matched[i].handler(matched[i].arg, event_base, event_id, data_for_handler);
		}
	}
}

/*
 *  【レビュー指摘①・本家契約（esp-idf v5.5 `components/esp_event/
 *  default_event_loop.c` で確認）】
 *  実物の esp_event_post() は次の通り、デフォルトループ未作成
 *  （s_default_loop == NULL）を検出して ESP_ERR_INVALID_STATE を返す
 *  （同ファイル68-77行、esp_event_handler_register/unregister 系の
 *  ラッパも同様に先頭で s_default_loop==NULL をチェックしている）：
 *      esp_err_t esp_event_post(...)
 *      {
 *          if (s_default_loop == NULL) {
 *              return ESP_ERR_INVALID_STATE;
 *          }
 *          return esp_event_post_to(s_default_loop, ...);
 *      }
 *  旧実装は event_base != NULL であれば常に dispatch していたため、
 *  esp_event_loop_create_default() を呼ばずに post しても ESP_OK が
 *  返る非互換があった。本チェックを追加して本家契約に揃える。
 */
esp_err_t
esp_event_post(esp_event_base_t event_base, int32_t event_id,
		const void *event_data, size_t event_data_size, TickType_t ticks_to_wait)
{
	(void) ticks_to_wait;

	if (event_base == NULL) {
		return ESP_ERR_INVALID_ARG;
	}
	if (!default_loop_created) {
		return ESP_ERR_INVALID_STATE;
	}

	esp_event_dispatch_sync(event_base, event_id, event_data, event_data_size);

	return ESP_OK;
}
