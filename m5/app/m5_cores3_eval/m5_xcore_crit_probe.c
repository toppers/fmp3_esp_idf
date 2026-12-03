/*
 *  TOPPERS/FMP3 ESP32-S3/LX6 移植 — 段3-2b: esp_shim_bt_crit_wifi.c の
 *  2 コア臨界区間（段3-2a・esp/shim/esp_shim_xcore_crit.h）が、実機の
 *  2 コアから本当に相互排除として機能することを直接確かめる計装。
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  なぜ Wi-Fi API 経由で試さないか（段3-4b の advisor 助言）
 *
 *  esp/app/wifi_scan_run.c は自前で esp_wifi_init を呼ぶ（自己完結）。
 *  PRC1 の wifi_sta_run() が esp_wifi_init 済みの間に PRC2 から
 *  esp_wifi_scan_start 等を叩くと、二重初期化や未定義の重なりが起き、
 *  壊れても「mux の設計が悪い」のか「Wi-Fi ドライバの二重初期化」のか
 *  切り分けられない（段13 の NC_INCONCLUSIVE と同型の帰属不能）。
 *
 *  本ファイルは esp_shim_bt_crit_wifi.c が公開する
 *  esp_shim_bt_enter_critical/exit_critical を、periph_ctrl.c/phy_init.c
 *  とは無関係な**自前の mux**に対して直接叩く。Wi-Fi ドライバの意味論を
 *  一切通らないので、結果は段3-2a のコードそのものの性質だけを表す。
 *
 *  mux は 2 種類の free 値（owner=0 と owner=0xB33FFFFF）を両方用意する
 *  （esp_shim_xcore_crit.h 冒頭参照。periph_ctrl.c の static な
 *  periph_spinlock には触れないため、同じレイアウトの mux を自前で持つ）。
 */

#include <kernel.h>
#include <t_syslog.h>

/*
 *  opt-in・既定 OFF（`-DA1_M5_XCP_PROBE=ON`）。TNUM_PRCID >= 2 だけを
 *  ゲートにすると、m5_wifi_smoke.cfg を使う将来の他の 2 コア実験
 *  （このプローブを望まないもの）にまで常時このタスクが生えてしまう。
 *  m5_cores3_eval.cfg の CORE1_TASK は同 cfg 専用で衝突しないが、
 *  m5_wifi_smoke.cfg は Q1(i-b) 本題の作業場でもあるため、
 *  A1_M5_H6_NC 等と同じ「2 段ゲート・既定 OFF」の作法を踏襲する。
 */
#if (TNUM_PRCID >= 2) && defined(M5_XCP_PROBE)

extern void	esp_shim_bt_enter_critical(void *mux);
extern void	esp_shim_bt_exit_critical(void *mux);
extern uint32_t	esp_shim_bt_crit_viol_exit_owner(void);

extern void	m5_log_now(const char *msg);
extern void	m5_log_now_u32(const char *msg, unsigned int val);

/*  esp/shim/esp_shim_xcore_crit.h の esp_shim_xcore_mux、
 *  esp/bt/stub/include/freertos/FreeRTOS.h の portMUX_TYPE と
 *  同一レイアウト（owner, count の2 uint32_t）。ヘッダを共有せず独立定義
 *  とする方針は本ポート既存の作法（同ヘッダ冒頭コメント参照）。 */
struct m5_xcp_mux {
	volatile uint32_t	owner;
	volatile uint32_t	count;
};

/*  (a) 我々の stub 由来の free 値 */
static struct m5_xcp_mux	xcp_mux_a = { 0U, 0U };
/*  (b) ESP-IDF の SPINLOCK_INITIALIZER 由来の free 値
 *  （esp-idf/components/esp_hw_support/include/spinlock.h:31） */
static struct m5_xcp_mux	xcp_mux_b = { 0xB33FFFFFU, 0U };

/*  PRC1→PRC2 の一方向ハンドシェイク。PRC1 が mux を取得した**後**に立てる
 *  （取得前に立てると、PRC2 が先に CAS に勝ってしまい得る＝競合を保証できない）。
 *  ラウンドごとに別変数を使う（reset window での競合を避けるため）。 */
static volatile uint32_t	xcp_ready_a;
static volatile uint32_t	xcp_ready_b;
static volatile uint32_t	xcp_occupied_a;
static volatile uint32_t	xcp_occupied_b;

/*  PRC2 の観測結果 */
static volatile uint32_t	xcp_wait_cycles_a;
static volatile uint32_t	xcp_wait_cycles_b;
static volatile uint32_t	xcp_saw_occupied_a;	/* enter() 復帰直後の occupied。
							 * 相互排除が効いていれば常に 0
							 * （PRC1 は exit の前に必ず 0 へ
							 * 戻すため）。1 なら排除が破れている。 */
static volatile uint32_t	xcp_saw_occupied_b;
static volatile uint32_t	xcp_prc2_done;

/*  PRC1 が保持する長さ（サイクル）。PRC2 の待ちループの上限より十分小さく、
 *  かつ PRC2 の CAS リトライが確実に何周かする程度に大きい値。 */
#define XCP_HOLD_ITERS	400000U
/*  PRC2 が PRC1 の ready を待つ上限（有界。無限待ちにしない——
 *  PRC1 側が来ない異常時に PRC2 が無言でハングするのを防ぐ）。 */
#define XCP_WAIT_MAX	4000000U

static uint32_t
xcp_ccount(void)
{
	uint32_t	c;

	Asm("rsr.ccount %0" : "=a"(c));
	return(c);
}

static void
xcp_run_prc1_round(struct m5_xcp_mux *mux, volatile uint32_t *ready,
					volatile uint32_t *occupied)
{
	uint32_t	i;

	esp_shim_bt_enter_critical(mux);
	/*  取得**した後**に ready を立てる。PRC2 はこれを見てから enter する
	 *  ので、PRC2 の enter は必ず「PRC1 が既に保持している」状態へ入る
	 *  ＝真の競合を保証する（段13 の NC_INCONCLUSIVE＝密度不足を避ける）。 */
	*occupied = 1U;
	Asm("memw" ::: "memory");
	*ready = 1U;
	for (i = 0U; i < XCP_HOLD_ITERS; i++) {
		Asm("" ::: "memory");	/* 最適化で消えない空ループ */
	}
	*occupied = 0U;
	Asm("memw" ::: "memory");
	esp_shim_bt_exit_critical(mux);
}

void
m5_xcore_crit_probe_prc1(void)
{
	m5_log_now("[XCP] PRC1: 相互排除プローブ開始（段3-2b）");
	xcp_run_prc1_round(&xcp_mux_a, &xcp_ready_a, &xcp_occupied_a);
	xcp_run_prc1_round(&xcp_mux_b, &xcp_ready_b, &xcp_occupied_b);
	/*  段3-4c 後の advisor 助言により削除: この直後の PRC2 側ログ（両ラウンド
	 *  の測定結果 4 行）と時間的に近接し、コンソール割込み込み出力の競合
	 *  （USJ_DROP とは別の未解決欠陥。非公開作業記録/20260806-phase3-2b-hw-mutex-probe/
	 *  RESULT.md 参照）で mux_a の測定行が失われる主因だった。本行自体は
	 *  情報を持たない（「両方終わった」以上を言わない）ので、削るだけで
	 *  実測条件を変えずに衝突点をずらせる。 */
}

static void
xcp_run_prc2_round(struct m5_xcp_mux *mux, volatile uint32_t *ready,
					volatile uint32_t *occupied,
					volatile uint32_t *saw_occupied,
					volatile uint32_t *wait_cycles)
{
	uint32_t	n, t0, t1;

	for (n = 0U; n < XCP_WAIT_MAX && *ready == 0U; n++) {
		Asm("" ::: "memory");
	}
	t0 = xcp_ccount();
	esp_shim_bt_enter_critical(mux);
	t1 = xcp_ccount();
	*wait_cycles = t1 - t0;
	*saw_occupied = *occupied;
	esp_shim_bt_exit_critical(mux);
}

void
core1_xcp_task(EXINF exinf)
{
	(void) exinf;

	xcp_run_prc2_round(&xcp_mux_a, &xcp_ready_a, &xcp_occupied_a,
						&xcp_saw_occupied_a, &xcp_wait_cycles_a);
	xcp_run_prc2_round(&xcp_mux_b, &xcp_ready_b, &xcp_occupied_b,
						&xcp_saw_occupied_b, &xcp_wait_cycles_b);
	xcp_prc2_done = 1U;

	m5_log_now_u32("[XCP] PRC2 mux_a wait_cycles=", xcp_wait_cycles_a);
	m5_log_now_u32("[XCP] PRC2 mux_a saw_occupied(expect 0)=", xcp_saw_occupied_a);
	m5_log_now_u32("[XCP] PRC2 mux_b wait_cycles=", xcp_wait_cycles_b);
	m5_log_now_u32("[XCP] PRC2 mux_b saw_occupied(expect 0)=", xcp_saw_occupied_b);
	m5_log_now_u32("[XCP] PRC2 mux_a hold_iters(参考。この程度以上ならブロックした)=",
				   (unsigned int) XCP_HOLD_ITERS);
	m5_log_now_u32("[XCP] esp_shim_bt_crit_wifi.c viol_exit_owner(expect 0)=",
				   esp_shim_bt_crit_viol_exit_owner());

	for (;;) {
		(void) dly_tsk(1000000U);	/* 1s */
	}
}

#endif /* TNUM_PRCID >= 2 */
