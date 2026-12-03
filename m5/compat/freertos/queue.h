/*
 *  TOPPERS/FMP3 ESP32-S3/LX6 移植 — M5ライブラリ用 FreeRTOS queue.h 互換ヘッダ
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  写像先は既存 esp_shim_queue_*（esp/shim/esp_shim.c）。design.md §2。
 *  M5GFX 単体経路では未使用（M0 棚卸し：queue は0件）。段階3の M5Unified
 *    に備えた最小写像。
 */

#ifndef TOPPERS_M5_FREERTOS_QUEUE_H
#define TOPPERS_M5_FREERTOS_QUEUE_H

#include "freertos/FreeRTOS.h"

typedef void *QueueHandle_t;

/*  ISR 文脈からのキュー受信の計数（下の xQueueReceiveFromISR で使う。
 *  実体は m5/shim/m5_kernel_shim.c）。 */
extern volatile uint32_t	m5_qrecv_isr_n_call;
extern volatile uint32_t	m5_qrecv_isr_n_empty;

/*
 *  ============================================================================
 *  写像先の選択（2026-08-03・H4 の根治。AC=非公開作業記録/20260803-lx6-sd-h4/AC.md）
 *  ============================================================================
 *  本ヘッダのキューを使うのは **ESP-IDF のドライバ**（SPI マスタ・SD・I2S）である。
 *  そのうち SPI マスタは **ISR から `xQueueReceiveFromISR()` で次の転送を取り出す**
 *  （`spi_master.c:1066,1070`）。
 *
 *  ところが合成構成（`M5_USE_ESP_SHIM`）の写像先 `esp_shim_queue_recv()` は
 *  FMP3 の**データキュー**が実体で、`trcv_dtq`/`prcv_dtq` は
 *  **タスク文脈専用**（`CHECK_TSKCTX_UNL_MYSTATE`・`dataqueue.c:586`）である。
 *  ⇒ ISR から呼ぶと E_CTX で失敗し、**「キューが空」と区別が付かない**。
 *    SPI の ISR は仕事なしと誤判断して割込みを閉じ、転送は永久に始まらない
 *    （H4。実測は `非公開作業記録/20260803-lx6-sd-h4/RESULT.md`）。
 *
 *  `m5/shim/m5_kernel_shim.c` のリングバッファ実装（`m5_que_*`）は
 *  **ISR 文脈で正しく動く**（`get_tid` は `CHECK_UNL_MYSTATE` のみ）。
 *  ⇒ **IDF ドライバのキューはそちらへ写す。** blob（Wi-Fi/BT）のキューは
 *    `wifi_osi_funcs`/bt シム経由で `esp_shim_queue_*` を直接呼ぶので混ざらない。
 *
 *  2026-08-03（第2段）: 写し替えを **`M5_SDSPI` の有無に関係なく常に**行うことにした。
 *    【なぜ限定をやめたか】写像先をマクロで切り替えると、**この関数を呼ぶ翻訳単位が
 *      どちらでコンパイルされたか**で実体が変わる。ところが呼ぶのは
 *      事前生成の `esp/lib` の .a（`libsdspi.a`・`libi2s.a`）であり、
 *      **ビルドスクリプト側に `-D` を渡し忘れると .a だけが DTQ 側を参照する**。
 *      合成構成では `esp_shim_queue_*` が実在するので**リンクは通ってしまい、
 *      H4 が黙って復活する**（実際に一度踏んだ）。⇒ 分岐そのものを無くす。
 *    【同じ穴は I2S にも在った】`esp-idf/components/esp_driver_i2s/i2s_common.c:639,679,724,769`
 *      は「キューが満杯なら `xQueueReceiveFromISR` で1つ捨ててから送る」という書き方で、
 *      受信が失敗すると**捨てられず、続く送信も失敗して標本が落ちる**。
 *      音声（台帳5）は Wi-Fi 同居＝合成構成で建てる予定なので、SD と同じ理由で壊れる。
 *    【非合成構成への影響は無い】あちらは元々この実装（名前が `esp_shim_queue_*` だった
 *      だけ）なので、写像先を `m5_que_*` に統一しても**同じ関数を呼ぶ**。
 *
 *  2026-08-15（BL-G-3 段2・リング一本化）: 写像先を `m5_que_*` から
 *    **`esp_shim_ring_*`（`esp/shim/esp_shim_ring.c`）へ移した**。
 *    【なぜ】同じ役目（ISR 文脈で受信できるシム所有リング）の実装が
 *      `m5_que_*` と `esp_shim_ring_*` の 2 本在り、片方だけ直す事故が起きうる
 *      状態だった（段1 で Wi-Fi 系統は既に `esp_shim_ring_*` へ移してある）。
 *    【差分は全数を洗ってから移した】`非公開作業記録/20260814-ring-unification/RESULT.md` §11
 *      （等価 4・改善 4・退行リスク 4）。改善の内訳は
 *        (1) `xQueueSendToFront` が本当に前へ入る（旧 `m5_que_send` は
 *            `to_front=true` を**未実装＝必ず失敗**にしていた）、
 *        (2) 寸法が静的上限（len<=8 / item<=24）からヒープへ、
 *        (3) 受信待ちの登録が「後勝ちで上書き」から「衝突を数えて諦める」へ、
 *        (4) CPU ロック中の起床が保留されて後で流れる（旧実装は E_CTX を捨てていた）。
 *    【写像先に分岐を作らない】は不変（`1765759`＝H4 第2段の教訓）。
 *      番人も不変: `esp/boot/build_{sdspi,i2s}_lib_espidf_esp32{,s3}.sh` 末尾の
 *      `nm` 検査（要求記号を `esp_shim_ring_recv` へ更新した）。
 */
#include "esp_shim_ring.h"

#define M5_QUE_FN(name)		esp_shim_ring_##name

static inline QueueHandle_t
xQueueCreate(UBaseType_t uxQueueLength, UBaseType_t uxItemSize)
{
	return (QueueHandle_t) M5_QUE_FN(create)((uint32_t) uxQueueLength,
												 (uint32_t) uxItemSize);
}

static inline void
vQueueDelete(QueueHandle_t xQueue)
{
	M5_QUE_FN(delete)(xQueue);
}

static inline BaseType_t
xQueueSend(QueueHandle_t xQueue, const void *pvItemToQueue, TickType_t xTicksToWait)
{
	return (BaseType_t) M5_QUE_FN(send)(xQueue, (void *) pvItemToQueue,
										 (uint32_t) xTicksToWait, false);
}
#define xQueueSendToBack	xQueueSend

static inline BaseType_t
xQueueSendToFront(QueueHandle_t xQueue, const void *pvItemToQueue,
				  TickType_t xTicksToWait)
{
	return (BaseType_t) M5_QUE_FN(send)(xQueue, (void *) pvItemToQueue,
										 (uint32_t) xTicksToWait, true);
}

static inline BaseType_t
xQueueSendFromISR(QueueHandle_t xQueue, const void *pvItemToQueue, BaseType_t *woken)
{
	if (woken != NULL) {
		*woken = pdFALSE;
	}
	return (BaseType_t) M5_QUE_FN(send_from_isr)(xQueue, (void *) pvItemToQueue);
}

static inline BaseType_t
xQueueReceive(QueueHandle_t xQueue, void *pvBuffer, TickType_t xTicksToWait)
{
	return (BaseType_t) M5_QUE_FN(recv)(xQueue, pvBuffer, (uint32_t) xTicksToWait);
}

static inline UBaseType_t
uxQueueMessagesWaiting(QueueHandle_t xQueue)
{
	return (UBaseType_t) M5_QUE_FN(msg_waiting)(xQueue);
}

static inline UBaseType_t
uxQueueSpacesAvailable(QueueHandle_t xQueue)
{
	return (UBaseType_t) M5_QUE_FN(spaces_available)(xQueue);
}

static inline void
xQueueReset(QueueHandle_t xQueue)
{
	M5_QUE_FN(reset)(xQueue);
}


/*
 *  ESP-IDF の "WithCaps" 拡張（`freertos/idf_additions.h` 相当）。
 *  **IDF の `idf_additions.h` を include すると `freertos/stream_buffer.h` まで
 *  要求され、IDF の FreeRTOS カーネル本体を引き込むことになる**（我々の互換層と衝突する）。
 *  ⇒ ESP-IDF の i2s ドライバが実際に使う 5 本だけをここで供給する（実測で確定）:
 *    xQueueCreateWithCaps / vQueueDeleteWithCaps /
 *    xSemaphoreCreateBinaryWithCaps / xSemaphoreCreateMutexWithCaps / vSemaphoreDeleteWithCaps
 *  `uxMemoryCaps`（配置メモリの指定）は**無視する**。本ポートは
 *  シム側のプールから確保するので、caps を選ぶ余地が無い。
 *  これは「機能を削った」のではなく「選択肢が 1 つしかない」という意味である。
 */
static inline QueueHandle_t
xQueueCreateWithCaps(UBaseType_t uxQueueLength, UBaseType_t uxItemSize,
					 UBaseType_t uxMemoryCaps)
{
	(void) uxMemoryCaps;
	return xQueueCreate(uxQueueLength, uxItemSize);
}

static inline void
vQueueDeleteWithCaps(QueueHandle_t xQueue)
{
	vQueueDelete(xQueue);
}


/*  ISR 文脈からの受信／満杯判定（ESP-IDF の I2S ドライバが使う。実測で判明）。
 *  `pxHigherPriorityTaskWoken` は本ポートでは**使わない**（`iwup_tsk` が
 *  起床要求を出すので、ISR 出口での明示的な yield は不要）。
 *  呼び出し側が参照するので**触らずに残す**（勝手に pdTRUE にしない）。 */
static inline BaseType_t
xQueueReceiveFromISR(QueueHandle_t xQueue, void *pvBuffer,
					 BaseType_t *pxHigherPriorityTaskWoken)
{
	(void) pxHigherPriorityTaskWoken;
	/*
	 *  タイムアウト 0 ＝ 待たない、ノンブロッキングなポーリング取り出しとして
	 *  ISR から使える（「ISR から待つことはできない」という一般則の帰結であり，
	 *  「ISR からは呼べない」という意味ではない）。
	 *
	 *  根拠：**リングバッファ実装（`m5_que_*`）の** `get_tid` が E_CTX を返すのは
	 *  **CPU ロック中のみ**（FMP3 の CHECK_UNL_MYSTATE 意味論）。本ポートの
	 *  L1/L3 割込みの C ディスパッチは INTLEVEL=0 で走る（CPU ロックしていない）
	 *  ため，ISR 文脈でも `get_tid` は成功し，timeout=0 の非ブロッキング呼び出し
	 *  として正しく動作する。
	 *
	 *  2026-07-27 のレビュー（m5-1）は「ISR から呼ぶと `get_tid`→E_CTX で
	 *  必ず失敗する」と指摘したが，着手前の敵対的検証で上記の理由により反証
	 *  済み（`非公開作業記録/20260727-fable-fixes-batch1/part1-1.md`）。
	 *
	 *  2026-08-03 訂正：**この根拠が成り立つのはリングバッファ実装だけである。**
	 *  かつてここは「`esp_shim_queue_recv` は ISR から正しく動作する」と書いて
	 *  いたが、**合成構成の写像先（`esp/shim/esp_shim.c`・DTQ 実体）では成り立たない**。
	 *  あちらは `trcv_dtq`/`prcv_dtq` を呼び、**どちらも `CHECK_TSKCTX_UNL_MYSTATE`
	 *  ＝タスク文脈専用**（`dataqueue.c:586`）なので ISR からは必ず E_CTX で失敗し、
	 *  **「空」と区別が付かない形で 0 を返す**。これが H4 の真因だった
	 *  （実測 `非公開作業記録/20260803-lx6-sd-h4/RESULT.md`）。
	 *  ⇒ 上の `M5_QUE_FN` で **IDF ドライバのキューだけ**をリングバッファ実装へ
	 *    写し替えてある。**写像先を戻すときは必ずここを読むこと。**
	 */
	/*
	 *  2026-08-03（H4 の機序確認・診断専用）: 呼出し回数と「取り出せなかった」
	 *  回数を数える。実体は `m5/shim/m5_kernel_shim.c`（m5 構成で常にリンク
	 *  される TU。`esp/shim/esp_shim.c` へは置かない＝golden 5 保護構成を
	 *  1 バイトも動かさないため）。AC = `非公開作業記録/20260803-lx6-sd-h4/AC.md`。
	 */
	{
		BaseType_t	r;

		m5_qrecv_isr_n_call++;
		r = (BaseType_t) M5_QUE_FN(recv)(xQueue, pvBuffer, 0U);
		if (r == 0) {
			m5_qrecv_isr_n_empty++;
		}
		return(r);
	}
}

static inline BaseType_t
xQueueIsQueueFullFromISR(QueueHandle_t xQueue)
{
	return (BaseType_t)((M5_QUE_FN(spaces_available)(xQueue) == 0U) ? 1 : 0);
}

#endif /* TOPPERS_M5_FREERTOS_QUEUE_H */
