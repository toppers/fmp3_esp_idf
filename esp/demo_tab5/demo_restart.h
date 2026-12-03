/*
 *  Tab5 sample1 デモ：自動再起動とウォッチドッグ
 *
 *  展示中に「電源の入れ直しが要る状態」で止まらないための仕組み。
 *    - RWDT（LP 側のウォッチドッグ）を表示タスクが周期的に餌付けする。
 *      餌が途絶えて timeout を過ぎるとシステムリセット（stage0 = RESET_SYSTEM）。
 *    - sample1 の `Q`／`Z` でカーネルが終了すると，software_term_hook() が
 *      画面を暗くして（バックライト消灯）待つ。表示タスクは止まっているので，
 *      同じ RWDT が timeout 後にリセットする（再起動の手段は 1 つだけ）。
 *    - 終了フックは LP_STORE6（システムリセットでは消えない）に印を書く。
 *      次の起動で demo_reset_reason_str() が印とリセット要因を読み分ける。
 */
#ifndef DEMO_RESTART_H
#define DEMO_RESTART_H

#include <stdbool.h>
#include <stdint.h>

#define DEMO_WDT_TIMEOUT_MS		5000U

extern volatile bool	kbd_enabled;	/* 定義は表示タスク側 */

extern void			demo_wdt_start(uint32_t timeout_ms);
extern void			demo_wdt_feed(void);
extern const char	*demo_reset_reason_str(void);	/* 1 回目の呼出しで印を消す */

/* 終了フックから画面を暗くするための口（表示タスク側が定義する） */
extern void			demo_show_restart_message(void);

#endif /* DEMO_RESTART_H */
