/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — M5Stack Tab5 タッチのイベント駆動化（段T8）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ==========================================================================
 *  何をするか（段T8・判定基準 `非公開作業記録/20260818-tab5-m5-consolidation/AC.md`）
 *  ==========================================================================
 *  段T6/段T7 のタッチは **20 ms ごとの無条件ポーリング**だった。無タッチでも
 *  毎回 I2C を 1 回叩く（レジスタ 0x0010 の 1 バイト読み）。
 *  本層は INT 線（GPIO23）の割込みで「点が在るときだけ読む」形にする。
 *
 *  ==========================================================================
 *  段T6 が見送った理由と、本段の解き方
 *  ==========================================================================
 *  段T6 §6-4 は「指が無いと『上がらない ISR』と『登録されていない ISR』が
 *  区別できない（positive control が作れない）」としてイベント駆動化を見送った。
 *
 *  **本段は指を使わず、合成でもなく、割込みの種別を変えることで解く。**
 *  GPIO23 は無タッチ中 **High で一定**である（段T6 K4-a の実測。外部プルアップ
 *  R92=5.1K が回路図に実在する）。ゆえに:
 *
 *    - `int_type = GPIO_INTR_HIGH_LEVEL` … 線が**実際に High だから**上がる。
 *    - `int_type = GPIO_INTR_LOW_LEVEL`  … 線が**実際に High だから**上がらない。
 *
 *  この 2 つが期待どおりに出れば、「ISR が登録されている」だけでなく
 *  **「割込みが GPIO23 の実レベルで駆動されている」**ことまで言える。
 *  片方だけでは「常に上がる」「常に上がらない」と区別がつかないので、
 *  **両方を撃つ**（`p4touch_irq_pc_level()`）。
 *
 *  **ピンを 1 本も出力にしない。** 段T6 は INT の極性も駆動方式（open-drain か
 *  push-pull か）も断定していない。断定できていない相手の出力段へ、こちらから
 *  線を叩きに行く根拠が無い。⇒ レベル種別を変えるだけで済ませる。
 *
 *  **言わないこと**: 本層は「立下りエッジを検出できた」とは主張しない。
 *  立下りは指でしか作れない（ユーザー確認へ回す）。
 *
 *  ==========================================================================
 *  レベル割込みの storm 対策（構造）
 *  ==========================================================================
 *  レベル割込みは、状態をクリアしても条件が続く限り即座に再アサートする。
 *  上の positive control をレベルで撃つと ISR が無限に入場しうる。
 *  ⇒ ISR は「一発モード」フラグが立っているとき、状態をクリアしたうえで
 *    **そのピンの割込みを自分で禁止する**。⇒ 入場は高々 1 回。
 *
 *  ==========================================================================
 *  取りこぼし対策（構造）
 *  ==========================================================================
 *  [doc] §6.6 は「host が最後の点の最後のレジスタまで読むと INT をクリアする」
 *  と言う。つまり INT は**読み切るまでアサートされたまま**である。
 *  常用は `GPIO_INTR_NEGEDGE` だが、万一エッジを取り逃すと INT が Low のまま
 *  固まり、以後 1 回もエッジが来ない（永久に読まない）。
 *  ⇒ `p4touch_poll_event()` は読み切ったあとに INT 線をもう一度読み、
 *    **まだ Low なら保留を立て直す**（I2C を 1 回も余分に使わない塞ぎ方）。
 *
 *  ==========================================================================
 *  割込みソース番号
 *  ==========================================================================
 *  `ETS_GPIO_INTR0_SOURCE`。seam は ESP-IDF を 1 本もリンクしないので直値で
 *  持つしかない。**直値は腐る**ので `cmake/a1_p4_intr_source_audit.sh` が
 *  configure のたびに pin した esp-idf の enum と突き合わせる
 *  （本ヘッダの `SRC_GPIO_INTR0` はその検査の対象である。書式を変えないこと）。
 *
 *  P4 の GPIO 割込みソースは 4 本（INTR0..3）あるが、IDF の LL は core_id を
 *  無視して **INTR0 しか使わない**（`hal/esp32p4/include/hal/gpio_ll.h:209`
 *  `gpio_ll_intr_enable_on_core` の `TODO: IDF-7995`）。本層も INTR0 を使う。
 */

#ifndef P4TOUCH_IRQ_H
#define P4TOUCH_IRQ_H

#include <stdint.h>
#include <stdbool.h>

#include "p4touch_st7123.h"

/*
 *  ETS_GPIO_INTR0_SOURCE。**この行の書式は `cmake/a1_p4_intr_source_audit.sh`
 *  が正規表現で読む**（`#define SRC_<NAME> <数>` -> `ETS_<NAME>_SOURCE`）。
 */
#define SRC_GPIO_INTR0			74

/*  `gpio_int_type_t` の値（IDF `hal/gpio_types.h:81-86` と同じ）  */
#define P4TOUCH_INTR_DISABLE	0
#define P4TOUCH_INTR_POSEDGE	1
#define P4TOUCH_INTR_NEGEDGE	2
#define P4TOUCH_INTR_ANYEDGE	3
#define P4TOUCH_INTR_LOW_LEVEL	4
#define P4TOUCH_INTR_HIGH_LEVEL	5

/*
 *  割込みを立ち上げる。**GPIO23 は入力のまま**（`p4touch_int_input()` 相当）。
 *  戻り値 0 = 成功。負値は落ちた段:
 *    -1  `esp_intr_alloc()` が失敗した（戻り値は `p4touch_irq_alloc_rc`）
 *    -2  割込みマトリクスの MAP 読み返しが割当て線と食い違った
 *    -3  到達不能（C++ 側とのマクロ整合の証人。食い違えばリンクが通らない）
 */
int			p4touch_irq_init(void);

/*  立ち上がっているか（0/1）。ビルドされていない構成では 0  */
int			p4touch_irq_ready(void);

/*
 *  イベント駆動の 1 回。**保留が立っていなければ I2C を 1 バイトも読まない。**
 *  引数・戻り値は `p4touch_poll()` と同じ（-1 = 読み失敗 / >=0 = 有効点数）。
 *  保留が無いときは 0 を返す。
 */
int			p4touch_poll_event(p4touch_point_t *tp, int max, uint8_t *adv_out,
							   uint8_t *raw_out, int *raw_len_out);

/*  保留が立っているか（0/1）。**この関数は I2C を触らない**  */
int			p4touch_irq_pending(void);

/*  ------------------------------------------------------------------ */
/*  判別力の実演（positive / negative control）— 判定は持たない          */
/*  ------------------------------------------------------------------ */
/*
 *  (1) ソフト注入: `GPIO_STATUS_W1TS` に GPIO23 のビットを立てる。
 *      配線（割込みマトリクス）・CLIC 線・ISR の登録までを実演する。
 *      **pad には触らない。**
 *      C-1 の `clicintr_probe` が同じ手で 128/128 到達を実測している。
 */
void		p4touch_irq_pc_inject(void);

/*
 *  (2) 実レベル: `int_type` を `type` にして一発モードで `us` マイクロ秒待ち、
 *      その間の ISR 入場回数を返す。呼出し後は必ず既定
 *      （`NEGEDGE`・許可・状態クリア）へ戻す。
 *      `type = HIGH_LEVEL` -> 1 が返るはず（線は High）
 *      `type = LOW_LEVEL`  -> 0 が返るはず（線は High）
 */
uint32_t	p4touch_irq_pc_level(int type, uint32_t us);

/*
 *  (3) negative control: **ピンの割込みを禁止したまま**ソフト注入する。
 *      その間の ISR 入場回数を返す（0 が返るはず）。
 */
uint32_t	p4touch_irq_nc_masked_inject(void);

/*  ------------------------------------------------------------------ */
/*  診断（外から読めるように非 static）                                  */
/*  ------------------------------------------------------------------ */
extern volatile uint32_t	p4touch_irq_n_isr;			/* ISR 入場回数 */
extern volatile uint32_t	p4touch_irq_n_hit;			/* うち GPIO23 のビットが立っていた回数 */
extern volatile uint32_t	p4touch_irq_n_other;		/* 他ピンのビットが立っていた回数 */
extern volatile uint32_t	p4touch_irq_n_relatch;		/* 読み切っても Low で立て直した回数 */
extern volatile int			p4touch_irq_alloc_rc;		/* esp_intr_alloc() の戻り値 */
extern volatile int			p4touch_irq_line;			/* 割り当たった CLIC 線（-1 = 未 */
extern volatile uint32_t	p4touch_irq_map;			/* MAP レジスタの読み返し */

#endif /* P4TOUCH_IRQ_H */
