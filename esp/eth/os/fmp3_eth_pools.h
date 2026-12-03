/*
 *  ESP32-P4 Unit PoE-P4 Ethernet 対応 - esp_eth OS シム FMP3 実装
 *  静的プール公開ヘッダ
 *
 *  esp_eth（IDF v5.5、無改変流用）は xTaskCreatePinnedToCore /
 *  xSemaphoreCreateMutex 等で実行時にオブジェクトを"生成"する前提だが、FMP3 は
 *  完全な静的コンフィギュレーションのカーネルであり動的生成 API を持たない。
 *  本モジュールは姉妹実装 `wifi_p4_module/ble_port/fmp3_npl_pools.*`・
 *  `wifi_p4_module/os_adapter/fmp3_hosted_pools.c` と同じ「静的プール払い出し
 *  方式」を踏襲する:
 *    - `fmp3_eth_pools.cfg` で「あらかじめ決めた個数 N」だけ CRE_ しておく。
 *    - `fmp3_eth_pool_*_alloc()` が空きスロットを1つ確保し、スロットへの
 *      ポインタ（不透明ハンドル）を返す。esp_eth 側の SemaphoreHandle_t /
 *      TaskHandle_t はこのスロットポインタとして扱う（ble_port が ID を
 *      直接返したのに対し、こちらは os_adapter と同じ「スロットポインタを
 *      ハンドルにする」方式。esp_eth のハンドルが不透明ポインタ型のため）。
 *    - `fmp3_eth_pool_*_free()` はスロットをプールへ返却する。
 *    - 確保/返却（used ビットマップ操作）は `FMP3_ETH_POOL_META_MTX` で保護する。
 *
 *  【ハンドル整合の設計判断（重要・plan §4 / mapping.md §3）】
 *  esp_eth が本シムの xTaskCreatePinnedToCore / xSemaphoreCreateMutex 等を
 *  呼ぶのは、すべて g_fmp3_active 成立後（`toppers_start()` 到達後、FMP3 が
 *  CPU を掌握してから）である。IDF 起動中（g_fmp3_active 未設定）に real
 *  FreeRTOS が生成したハンドルを、FMP3 掌握後に本シム経由で操作することは
 *  無い（FreeRTOS スケジューラは凍結し IDF コードは走らないため）。よって
 *  「g_fmp3_active 成立後にシムが配るハンドルは常に自前プール由来」で整合し、
 *  real ハンドルと本プールのハンドルが混線しない（eth_os_fmp3.c の
 *  __wrap_* が g_fmp3_active で分岐する根拠）。
 *
 *  【ISR / 非タスク文脈】FMP3 で非タスク文脈から呼べるのは sig_sem(→isig_sem)
 *  と loc_cpu/unl_cpu/sns_loc のみ（ble_port/os_adapter で確認済み）。
 *  EMAC ISR → RX タスク起床は `fmp3_eth_pool_task_notify_give()`（isig_sem、
 *  非タスク文脈可）で行う。`fmp3_eth_pool_task_notify_take()`（twai_sem）は
 *  タスク文脈専用（RX タスク自身が呼ぶ）。
 */
#ifndef FMP3_ETH_POOLS_H
#define FMP3_ETH_POOLS_H

#include <kernel.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 *  =====================================================================
 *  静的プールのサイズ（集中管理）
 *  =====================================================================
 *  esp_eth 単一ポート構成での実使用数:
 *    - mutex: multi_reg_mutex(1) + transmit_mutex(CONFIG_ETH_TRANSMIT_MUTEX
 *      有効時のみ +1)。既定は前者のみ。
 *    - task : emac_esp32_rx_task(1)。
 *  いずれも余裕を見た値。変更時は fmp3_eth_pools.cfg の CRE_ 一覧と
 *  fmp3_eth_pools.c のフォールバック ID 一覧も手動で個数を合わせること。
 */
#ifndef FMP3_ETH_POOL_NUM_MUTEX
#define FMP3_ETH_POOL_NUM_MUTEX		4	/* xSemaphoreCreateMutex の静的プール数 */
#endif
#ifndef FMP3_ETH_POOL_NUM_TASK
#define FMP3_ETH_POOL_NUM_TASK		2	/* xTaskCreatePinnedToCore の静的プール数 */
#endif

/*
 *  RX タスクの固定優先度・スタックサイズ（cfg の CRE_TSK と共有）。
 *  【必須制約・plan §8 / HANDOFF §31】RX タスクは lwIP の tcpip_thread(PRI=9)
 *  より必ず低優先にする。FMP3 は「数値が小さいほど高優先」なので、PRI=9 より
 *  大きい 11 を用いる（RX が tcpip_thread を出し抜いて PBUF_POOL/
 *  MEMP_TCPIP_MSG_INPKT を枯渇させる優先度逆転を避ける）。
 */
#ifndef FMP3_ETH_RX_TASK_PRI
#define FMP3_ETH_RX_TASK_PRI		11
#endif
#ifndef FMP3_ETH_RX_TASK_STACK
#define FMP3_ETH_RX_TASK_STACK		4096
#endif

/*
 *  =====================================================================
 *  mutex プール
 *  =====================================================================
 *  FMP3 ミューテックスは非再帰。esp_eth は transmit_mutex / multi_reg_mutex
 *  とも「取得→短い処理→解放」の単純なロックにしか使わず、同一タスクからの
 *  再帰取得はしないため、ble_port のようなソフト再帰ラッパは不要
 *  （esp_eth ソースを精読して確認）。
 *
 *  戻り値は不透明ハンドル（void*、スロットポインタ）。NULL = プール枯渇。
 */
extern void *	fmp3_eth_pool_mutex_alloc(void);
extern void		fmp3_eth_pool_mutex_free(void *handle);
extern ER		fmp3_eth_pool_mutex_lock(void *handle, TMO tmo);	/* tloc_mtx。タスク文脈専用 */
extern ER		fmp3_eth_pool_mutex_unlock(void *handle);			/* unl_mtx */

/*
 *  =====================================================================
 *  task プール
 *  =====================================================================
 *  各タスクスロットは「静的 CRE_TSK の ID」＋「ISR→タスク通知用の
 *  バイナリセマフォ ID」を持つ。優先度は cfg の CRE_TSK で固定（tcpip_thread
 *  PRI=9 より必ず低優先＝数値を大きく、FMP3_ETH_RX_TASK_PRI で規定）。
 *  esp_eth から渡される FreeRTOS 優先度引数は**使わない**（FreeRTOS と FMP3 で
 *  優先度の大小が逆のため機械変換は事故る。plan §8 の教訓）。
 */
extern void *	fmp3_eth_pool_task_alloc(void (*entry)(void *arg), void *arg);	/* act_tsk まで行う */
extern void		fmp3_eth_pool_task_free(void *handle);							/* ter_tsk + 返却 */
extern void		fmp3_eth_pool_task_notify_give(void *handle);					/* isig_sem。非タスク文脈可 */
extern ER		fmp3_eth_pool_task_notify_take(void *handle, TMO tmo);			/* twai_sem。タスク文脈専用 */

/*
 *  現在走行中の FMP3 タスク（get_tid）から、そのタスクが属するプールスロットの
 *  通知セマフォを twai_sem で待つ。esp_eth の ulTaskNotifyTake はタスクハンドル
 *  引数を取らず「自タスクの通知」を待つ契約のため、RX タスク自身が呼ぶ本 API で
 *  自スロットを解決する。タスク文脈専用。自タスクがプール外（見つからない）なら
 *  E_OBJ を返す。
 */
extern ER		fmp3_eth_pool_current_task_notify_take(TMO tmo);

/*
 *  =====================================================================
 *  EMAC 割込み（CLIC 外部線）
 *  =====================================================================
 *  実 EMAC 割込み（割込みマトリクスソース ETS_ETH_MAC_INTR_SOURCE=92、
 *  soc/interrupts.h で確認済み）を CLIC 外部線 46 へ静的配線する。
 *
 *  【線番号の根拠（重要）】このプロジェクトには過去に踏んだ割込みストーム事故が
 *  ある: wifi_p4_module/sdio_host/fmp3_sdmmc.h 参照。SDMMC を当初 CLIC 線17へ
 *  配線したところ、ESP-IDF の crosscore ソフトウェア割込み（source 79）が同じ
 *  線に着地しており、SDMMC ISR がそれを認識・アクノリッジできず秒間82万回の
 *  疑似ストームになった。対策として SDMMC は IDF の動的割込みアロケータが
 *  使わないと見込まれる末尾の線（47）へ移設した。EMAC には同じ理由で 47 の隣、
 *  末尾側の 46 を割り当てる（プロジェクト内の使用線: 16(SIO/USB)・
 *  17(crosscore)・47(SDMMC)・46(EMAC、本ファイル)）。
 *
 *  実際のマトリクス配線（sil_wrw_mem による 0x500D6000+92*4 への書込み）と
 *  esp_intr_reserve() は eth_os_fmp3.c の __wrap_esp_intr_alloc が
 *  esp_eth_driver_install() 実行時（ETS_ETH_MAC_INTR_SOURCE を捕捉した時点）に
 *  行う。CFG_INT/CRE_ISR での本線の静的有効化は fmp3_eth_pools.cfg で行う。
 */
#define INTNO_EMAC		UINT_C(46)	/* CLIC 外部線（SDMMC=47の隣、末尾側） */
#define INTPRI_EMAC		(-4)		/* 割込み優先度（SIO/SDMMC と同レベル） */

/*  CFG_INT/CRE_ISR で INTNO_EMAC に静的登録するトランポリン（eth_os_fmp3.c）。
 *  esp_eth_driver_install() 実行時に __wrap_esp_intr_alloc が捕捉した IDF 実
 *  ISR ハンドラ（esp_eth_mac_esp.c の emac_isr_default_handler、無改変流用）を
 *  呼び出す橋渡し。ハンドラ未捕捉（driver_install 完了前の残留ペンディング等）
 *  ならガードして何もしない。 */
extern void fmp3_emac_isr_trampoline(EXINF exinf);

/*  トランポリンの累積呼出し回数（ストーム検知用の診断カウンタ。恒久的に維持
 *  してよい統計）。eth_stat: ログへ isr_count として出力する想定
 *  （fmp_eth_probe.c 側）。 */
extern uint32_t fmp3_eth_isr_count(void);

/*
 *  =====================================================================
 *  初期化・トランポリン
 *  =====================================================================
 */
/* g_fmp3_active を立てる（eth_os_fmp3.c 側のフラグ）。FMP3 掌握後の初期化
 * フェーズで一度だけ呼ぶ想定（呼び出し箇所は統合時に確定。README 参照）。 */
extern void fmp3_eth_os_mark_active(void);

/* fmp3_eth_pools.cfg の CRE_TSK から exinf=プール添字(0起点) で呼ばれる
 * タスクトランポリン。アプリからは通常呼ばない。 */
extern void fmp3_eth_pool_task_trampoline(EXINF exinf);

/*
 *  =====================================================================
 *  esp_timer 周期 / RX ポーラの専用タスク（本体は eth_os_fmp3.c）
 *  =====================================================================
 *  いずれも cfg（fmp3_eth_pools.cfg）で TA_NULL（ダーマント）生成され、
 *  fmp3_eth_start_pollers() が act_tsk で起こす。
 *    - fmp3_eth_timer_task : esp_timer(check_link_timer) の周期満了を判定し
 *      callback（PHY リンクポーリング）をタスク文脈で呼ぶ。
 *    - fmp3_eth_rxpoll_task: EMAC RX 割込みが stub の間、周期的に RX タスクを
 *      notify_give で起こして DMA 記述子を drain させる。
 */
extern void fmp3_eth_timer_task(EXINF exinf);
extern void fmp3_eth_rxpoll_task(EXINF exinf);

/*
 *  esp_timer 周期タスク・RX ポーラを起動する（アプリが esp_eth_start() の
 *  直前に一度だけ呼ぶ想定。fmp3_eth_os_mark_active() 後に呼ぶこと）。
 */
extern void fmp3_eth_start_pollers(void);

#ifdef __cplusplus
}
#endif

#endif /* FMP3_ETH_POOLS_H */
