/*
 *  Cardputer ADV デモ（ESP32-S3）：自動再起動とウォッチドッグ
 *
 *  Tab5 版（esp/demo_tab5/demo_restart.h）と同じ方式:
 *    - RTC_CNTL の RWDT を表示タスクが周期的に餌付けし，途絶えたらシステムリセット。
 *    - sample1 の `Q`／`Z` でカーネルが終了したら，終了フックはバックライトを消して待つ。
 *      表示タスクが止まるので同じ RWDT がリセットする。
 *    - 終了フックは RTC_CNTL_STORE6（システムリセットで消えない）に印を書き，
 *      次の起動で demo_reset_reason_str() が理由を読み分ける。
 */
#ifndef DEMO_RESTART_S3_H
#define DEMO_RESTART_S3_H

#include <stdint.h>

#define DEMO_WDT_TIMEOUT_MS		5000U

extern void			demo_wdt_start(uint32_t timeout_ms);
extern void			demo_wdt_feed(void);
extern const char	*demo_reset_reason_str(void);	/* 1 回目の呼出しで印を消す */

#endif /* DEMO_RESTART_S3_H */
