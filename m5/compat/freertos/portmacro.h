/*
 *  TOPPERS/FMP3 ESP32-S3/LX6 移植 — M5ライブラリ用 FreeRTOS portmacro.h 互換ヘッダ
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  一部の ESP-IDF/M5 コードは freertos/portmacro.h を直接 include する。
 *  クリティカルセクション・portMUX_TYPE・型は FreeRTOS.h に集約済みなので
 *  それを取り込むだけ。加えて xPortGetCoreID を提供する（design.md §2）。
 */

#ifndef TOPPERS_M5_FREERTOS_PORTMACRO_H
#define TOPPERS_M5_FREERTOS_PORTMACRO_H

#include "freertos/FreeRTOS.h"

/*
 *  実行中コアの ID（0 起点）。esp_shim_get_core_id（→kernel.h の get_pid，
 *  1起点PRCIDを0起点へ変換）へ写像する（kernel.h由来のID/get_pidをC++
 *  翻訳単位から直接使うとalignof/offsetofマクロ汚染が起きるため、esp_shim
 *  経由に変更。esp_shim_public.h参照）。
 *  get_my_prcidx()（アーキ層のstatic inline関数）を使う実装を最初に
 *    試したが，blob構成（S3-BLE等）のesp_shim.oリンクでundefined
 *    referenceになったため get_pid()（通常のexternカーネルサービス
 *    コール）へ変更（詳細は esp_shim.c の esp_shim_get_core_id コメント）。
 *  M5 は原則コア0固定（SHIM_LOCK 規約）のため通常は 0 を返す。M5GFX 単体
 *    経路では未使用（M0 棚卸し）。
 */
static inline BaseType_t
xPortGetCoreID(void)
{
	return (BaseType_t) esp_shim_get_core_id();
}


/*  `portENTER_CRITICAL_SAFE` / `portEXIT_CRITICAL_SAFE`
 *  （ESP-IDF の I2S ドライバが使う。実測で判明）。
 *  IDF 版は「タスク文脈なら通常版・ISR 文脈なら ISR 版」を選ぶが、
 *  本ポートは**どちらも同じ実体**で足りる。
 *  spinlock 引数は常に無視する（2026-08-08 時点）。1コア構成では従来どおり
 *  「m5 は単一コアで動く」前提で足り、2コア構成（TNUM_PRCID>=2）では
 *  esp_shim_m5_enter/exit_critical 自体が per-core の割込み状態退避へ
 *  切り替わっている（m5/compat/esp_shim_m5_ext.c）——これで割込み禁止
 *  ネストの破損（B-3型）は構造的に無くなったが，mux を渡さない設計なので
 *  **コア間の相互排他はそれとは別問題として「M5 はコア0固定」規約に
 *  依存したまま**である（periph_ctrl 等の両コア共有資源の保護は
 *  M5CRIT の役割ではなく，そもそも対象外）。破れる条件の詳細は
 *  esp_shim_m5_ext.c 冒頭コメント参照。
 *
 *  2026-07-27（レビュー m5-2）：旧定義 `loc_cpu()`/`unl_cpu()` 直写像は
 *    **ネスト安全でない**（`unl_cpu` はネスト深さを持たず `rsil 0` で
 *    INTLEVEL を無条件に 0 へ落とすため、内側 EXIT が外側の区間ごと
 *    ロックを解く）。旧コメントの「`loc_cpu`/`unl_cpu` はネスト可」は
 *    **誤り**で、実体を読めばそうなっていない（sys_manage.c:536-580 と
 *    core_kernel_impl.h:284-302）。B-3 で一度直した欠陥型の再導入だった。
 *    ⇒ ネストカウンタ付きの `esp_shim_m5_enter_critical`/`_exit_critical`
 *      （m5/compat/esp_shim_m5_ext.c）へ差し替える。詳しい根拠と、
 *      「ISR で E_CTX＝排他ゼロ」というレビュー原文の主張が本ポートでは
 *      成り立たないことの実測は **freertos/FreeRTOS.h の同マクロのコメント**
 *      に集約した（本ヘッダは冒頭で FreeRTOS.h を include している）。
 *
 *  注意（現状の実効性）：本ヘッダは L21 で `freertos/FreeRTOS.h` を先に
 *    include するので、下の 4 つは `#ifndef` により**常に既定義扱い＝実際には
 *    使われない**。それでも FreeRTOS.h と食い違ったまま放置すると、include
 *    順が変わった瞬間に古い（壊れた）定義が復活する。**両方を同時に直す。** */
#ifndef portENTER_CRITICAL_SAFE
#define portENTER_CRITICAL_SAFE(mux)	do { (void)(mux); esp_shim_m5_enter_critical(); } while (0)
#define portEXIT_CRITICAL_SAFE(mux)		do { (void)(mux); esp_shim_m5_exit_critical(); } while (0)
#endif


/*
 *  `portENTER_CRITICAL_ISR` / `portEXIT_CRITICAL_ISR`（2026-07-26 追加）。
 *  ESP-IDF の `spi_master.c` が ISR 文脈の排他に使う
 *    （`spi_master.c:939 spi_post_sct_trans`＝`SPI_MASTER_ISR_ATTR`）。
 *  2026-07-27（m5-2）: `portENTER_CRITICAL_SAFE` と同じ流儀のまま、写像先を
 *    ネスト安全な実体へ差し替えた（理由は直前のコメント／FreeRTOS.h 参照）。
 */
#ifndef portENTER_CRITICAL_ISR
#define portENTER_CRITICAL_ISR(mux)   do { (void)(mux); portENTER_CRITICAL_SAFE(mux); } while (0)
#endif
#ifndef portEXIT_CRITICAL_ISR
#define portEXIT_CRITICAL_ISR(mux)    do { (void)(mux); portEXIT_CRITICAL_SAFE(mux); } while (0)
#endif

#endif /* TOPPERS_M5_FREERTOS_PORTMACRO_H */
