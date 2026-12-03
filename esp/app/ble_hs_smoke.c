/*
 *  NimBLE hostスモークテスト（Phase BT-2／BT-3）
 *
 *  Phase BT-1（esp/app/bt_smoke.c）で確立したBLEコントローラ起動シー
 *  ケンスの上に，NimBLEホストスタックを載せる．狙いはble_hsのsync
 *  コールバック到達（＝ホストがコントローラと同期し起動完了，BT-2）．
 *
 *  Phase BT-3：sync到達後にconnectable advertisingを開始する
 *  （ble_gap_adv_start）．姉妹プロジェクトC3（asp3_esp_idf）のPhase D-2b
 *  （apps/ble_host_smoke，`ble_gap_adv_start`実装＋割込みストーム調査）
 *  からの移植．C3ではadv enable（0x200a）のcommand-completeが返らず
 *  BT_BB（source5）割込みストーム（数十万〜数百万回/秒，99.997%が
 *  status=0のspurious発火）でCPU飽和・radio starvedとなりD-2b PAUSED
 *  FINALとなった（docs/bt-shim.md 1352-1873行）．本移植はS3で同じ
 *  ストームが再現するかを確認する対照実験でもある．
 *  設計・経緯はdocs/bt-shim.md（C3側）／esp/debug/JTAG_DEBUG.md
 *  追記57（BT-2移植）・追記58（本BT-3移植）参照．
 *
 *  ホスト初期化の配線について：
 *    本ポート（hal/components/bt）のnimble_port_init()はCONFIG_BT_
 *    CONTROLLER_ENABLEDのとき*内部で*esp_bt_controller_init/enableを
 *    BT_CONTROLLER_INIT_CONFIG_DEFAULT()で行う．しかしPhase BT-1で
 *    実機検証したコントローラ設定はbt_smokeの手書きcfgであり，その値を
 *    正確に使いたい（かつコントローラ二重初期化を避けたい）ため，ここでは:
 *      esp_bt_controller_init(&cfg)  ← bt_smokeと同じ手書きcfg
 *      esp_bt_controller_enable(BLE)
 *      esp_nimble_init()             ← ホストのみ初期化（内部で
 *                                       esp_nimble_hci_initも呼ぶ．
 *                                       コントローラには触れない）
 *      ble_hs_cfg.sync_cb = on_sync
 *      nimble_port_freertos_init(ble_host_task)
 *    とする（nimble_port_init()は呼ばない＝コントローラ二重初期化回避）．
 *
 *  タスク割付け：BT_TIMER_TSK/MAIN_TASKともCLS_ALL_PRC1（コア0固定．
 *  bt_smokeと同じ）．NimBLEホストタスク自体はesp_shim_task_create経由
 *  （esp/shim/esp_shim.cfgのSHIM_TSKプール，同じくCLASS(CLS_PRC1)＝
 *  コア0固定）．
 */
#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include "ble_hs_smoke.h"

#if defined(TOPPERS_BT_AC_INTMTX_DUMP)
#include <sil.h>
/*
 *  AC-B5（非公開作業記録/20260724-camera-fullframe/AC-btshim.md）専用の計装。
 *  既定 OFF（-DA1_BT_INTMTX_AC=ON のときだけリンク）＝golden には入らない。
 *
 *  S3 割込みマトリクス（0x600C2000 起点、source*4 が MAP 番地）を BT 初期化の
 *  前後で読む。bt_shim の PRI_REG 書込みが source 92/96 の MAP を線2へ奪って
 *  いたか（＝修正が効いたか）を実機の値で確定する。
 *    0x600C2180 = USB_DEVICE(source96) の MAP … USJ 構成では sio が 17 を書く。
 *                 修正前は BT 初期化後に 2。これが本丸。
 *    0x600C2170 = source 92 の MAP           … 修正前は BT 初期化後に 2。
 *    0x600C2104 = APB_ADC(source65) の MAP   … negative control（不変=16 のはず）。
 *    0x600C2020 = RWBLE(source8) の MAP       … positive control（BT 初期化後 23）。
 *    0x600C2014 = BT_BB(source5) の MAP       … positive control（BT 初期化後 27）。
 */
static void
bt_ac_dump_intmtx(const char *when)
{
	syslog_2(LOG_NOTICE, "[BTAC] %s 0x2180(USJ/src96)=%d",
			 (intptr_t) when,
			 (int_t) sil_rew_mem((uint32_t *)(uintptr_t) 0x600C2180U));
	syslog_1(LOG_NOTICE, "[BTAC]   0x2170(src92)=%d",
			 (int_t) sil_rew_mem((uint32_t *)(uintptr_t) 0x600C2170U));
	syslog_1(LOG_NOTICE, "[BTAC]   0x2104(APB_ADC/src65,NC)=%d",
			 (int_t) sil_rew_mem((uint32_t *)(uintptr_t) 0x600C2104U));
	syslog_1(LOG_NOTICE, "[BTAC]   0x2020(RWBLE/src8,PC)=%d",
			 (int_t) sil_rew_mem((uint32_t *)(uintptr_t) 0x600C2020U));
	syslog_1(LOG_NOTICE, "[BTAC]   0x2014(BT_BB/src5,PC)=%d",
			 (int_t) sil_rew_mem((uint32_t *)(uintptr_t) 0x600C2014U));
}
#endif /* TOPPERS_BT_AC_INTMTX_DUMP */

#include "esp_bt.h"
#include "esp_shim.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_hs_id.h"
#include "host/ble_hs_adv.h"
#include "host/ble_gatt.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

/*  BT-5：bond store初期化（store/configはIDF流儀で公開ヘッダが無く、
    stock bleprphも自前externしている）  */
extern void ble_store_config_init(void);

/*
 *  CPUクロック周波数のビルド時選択（80/160/240MHz、未定義時160。
 *  クロック設定の実体と選択方法はperiph_ctrl.c esp_wifi_clock_init_pll
 *  参照。フォールバック値はperiph_ctrl.c/target_timer.hの既定と一致させる
 *  こと）。本ファイルでは1秒周期の周波数監視の期待値に使う。
 */
#ifndef TOPPERS_S3_CPU_FREQ_MHZ
#define TOPPERS_S3_CPU_FREQ_MHZ  160
#endif

/*
 *  ble_hs sync到達マーカ．実機ログ確認用（UART主体．BT有効時のRF活動中は
 *  JTAGが不安定になり得るため，診断はsyslog出力を主とする）．
 */
static volatile uint32_t	g_ble_sync_done;

/*
 *  Phase BT-3：GAPアドバタイズ観測用グローバル（C3のble_host_smoke.cを
 *  踏襲．UARTログで参照する）．
 */
static volatile uint32_t	g_adv_active;		/* 1=接続可能アドバタイズ実行中 */
static volatile int32_t	g_adv_rc = -1;		/* 最後のble_gap_adv_start戻り値 */
static volatile uint32_t	g_gap_conn_count;	/* CONNECTイベント回数 */
static volatile uint32_t	g_gap_disc_count;	/* DISCONNECTイベント回数 */
static volatile uint32_t	g_gap_event_count;	/* 全GAPイベント回数 */
static volatile uint8_t	g_own_addr_type;

/*
 *  Phase BT-5（2026-07-10、非公開作業記録/20260710-ble-bt5-security-notify/）：
 *  GATT notify用の状態。chr 0xABF2（READ|NOTIFY）のval_handleと、
 *  BLE_GAP_EVENT_SUBSCRIBEで追跡するsubscribe状態・接続ハンドル。
 *  notify送出は既存のBT-3観測ループ＋新設の定常ループ（1秒周期、
 *  main_task文脈）からsubscribe中のみ行う。カウンタはsubscribe中のみ
 *  加算するので、central側の受信欠番＝ロスと判定できる。
 */
static uint16_t			g_bt5_notify_val_handle;
static volatile uint16_t	g_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static volatile uint8_t	g_notify_enabled;	/* CCCD notifyビット */
static volatile uint32_t	g_notify_counter;	/* notify値（32bit LE） */
static volatile uint32_t	g_notify_sent;		/* 送出成功回数 */
static volatile uint32_t	g_notify_fail;		/* 送出失敗回数 */
static volatile int32_t	g_notify_last_rc;	/* 最後の失敗rc */

/*
 *  BT-5：接続5秒後に未暗号ならslave Security Request（SMP）を自装置から
 *  送る（ble_gap_security_initiate）。ペリフェラルが暗号化を要求する標準
 *  手順で、central(bluez)はこれを受けて自発的にペアリングを開始する。
 *  SMP失敗の切り分け用途も兼ねる（失敗はENC_CHANGE statusかrcで見える）。
 */
static volatile uint32_t	g_conn_secs;		/* 接続経過秒（1sループで加算） */
static volatile uint8_t	g_sec_initiated;	/* Security Request送信済み */
#ifdef BT5_EXPERIMENT_PRIV_MODE_NETWORK
static volatile uint8_t	g_priv_override_pending;	/* PAIRING_COMPLETE後の遅延上書き待ち */
static volatile uint32_t	g_priv_override_secs;		/* PAIRING_COMPLETE後の経過秒 */
#endif

#ifdef TOPPERS_ESP32_LX6
#define BLE_DEVICE_NAME		"FMP-ESP32-BLE"
#else
#define BLE_DEVICE_NAME		"FMP-ESP32S3-BLE"
#endif

#ifdef TOPPERS_S3_BT_VHCI_DIAG
/*
 *  BT-5残バグ（bond再利用＝暗号化再接続がreason=0x3D MIC failureで
 *  100%失敗）調査用の一時計装（診断ビルド限定）。vendoredソース
 *  （NimBLE本体）は変更しない方針のため、ble_store_config_init()が
 *  ble_hs_cfgへ登録するstoreコールバックをアプリ側でラップし、
 *  our_sec/peer_secのwrite/read/deleteを観測する：
 *    (a) ペアリング時に保存されるLTK（先頭4バイトのみ）とpeer addr／
 *        EDIV／Rand
 *    (b) 再接続のLTK Request処理（ble_sm_ltk_req_rx→ble_sm_retrieve_ltk→
 *        ble_store_read_our_sec）で検索に使われたアドレス（RPA/identity）
 *        と検索結果・返したLTK先頭4バイト
 *  をUARTへ出す。鍵素材は先頭4バイト以上出さない。
 */
#include "host/ble_store.h"

static ble_store_read_fn	*bt5diag_real_read;
static ble_store_write_fn	*bt5diag_real_write;
static ble_store_delete_fn	*bt5diag_real_delete;

static void
bt5diag_log_addr(const char *tag, const ble_addr_t *addr)
{
	/*  アドレスはval[5]..val[0]（表示上のMSB→LSB）の順で
	 *  %04x%08xに詰める（例: xx:xx:xx:xx:40:2c → xxxx xxxx402c）  */
	syslog(LOG_NOTICE,
		   "ble_hs_smoke: BT5DIAG %s type=%d val=%04x%08x",
		   tag, (int_t) addr->type,
		   (uint_t) (((uint_t) addr->val[5] << 8) | (uint_t) addr->val[4]),
		   (uint_t) (((uint32_t) addr->val[3] << 24)
					 | ((uint32_t) addr->val[2] << 16)
					 | ((uint32_t) addr->val[1] << 8)
					 | (uint32_t) addr->val[0]));
}

/*
 *  LTK 16 バイト全体の指紋（2026-08-07・LM-D-3）。
 *  鍵そのものは出さない。**FNV-1a の 32bit** だけを出す。
 *    先頭 4 バイトだけ一致して残りが違う、という壊れ方を検出するため
 *    （既存の ltk0_3 は設計上 4 バイトしか見ていない）。
 *  同じ関数を HCI 側（--wrap）でも使い、**同じ鍵なら同じ値になる**ことで
 *    store とコントローラへ渡る鍵が一致するかを判定する。
 */
uint32_t
bt5diag_ltk_fp(const uint8_t *ltk16)
{
	uint32_t	h = 2166136261U;
	uint_t		k;

	for (k = 0U; k < 16U; k++) {
		h ^= (uint32_t) ltk16[k];
		h *= 16777619U;
	}
	return(h);
}

static void
bt5diag_log_sec_value(const char *tag, const union ble_store_value *value)
{
	const struct ble_store_value_sec	*sec = &value->sec;

	bt5diag_log_addr(tag, &sec->peer_addr);
	syslog(LOG_NOTICE, "ble_hs_smoke: BT5DIAG %s ltkfp=%08x",
		   tag, (uint_t) bt5diag_ltk_fp(sec->ltk));
	syslog(LOG_NOTICE,
		   "ble_hs_smoke: BT5DIAG %s ediv=%u randlo=%08x ltk0_3=%08x ks=%u",
		   tag, (uint_t) sec->ediv, (uint_t) (uint32_t) sec->rand_num,
		   (uint_t) (((uint32_t) sec->ltk[0] << 24)
					 | ((uint32_t) sec->ltk[1] << 16)
					 | ((uint32_t) sec->ltk[2] << 8)
					 | (uint32_t) sec->ltk[3]),
		   (uint_t) sec->key_size);
	syslog(LOG_NOTICE,
		   "ble_hs_smoke: BT5DIAG %s ltkp=%u irkp=%u auth=%u sc=%u",
		   tag, (uint_t) sec->ltk_present, (uint_t) sec->irk_present,
		   (uint_t) sec->authenticated, (uint_t) sec->sc);
}

static int
bt5diag_store_read(int obj_type, const union ble_store_key *key,
				   union ble_store_value *value)
{
	int	rc = bt5diag_real_read(obj_type, key, value);

	if (obj_type == BLE_STORE_OBJ_TYPE_OUR_SEC
		|| obj_type == BLE_STORE_OBJ_TYPE_PEER_SEC) {
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: BT5DIAG read obj=%d rc=%d idx=%u",
			   (int_t) obj_type, (int_t) rc, (uint_t) key->sec.idx);
		bt5diag_log_addr("read-key", &key->sec.peer_addr);
		if (rc == 0) {
			bt5diag_log_sec_value("read-val", value);
		}
	}
	return rc;
}

static int
bt5diag_store_write(int obj_type, const union ble_store_value *value)
{
	int	rc = bt5diag_real_write(obj_type, value);

	if (obj_type == BLE_STORE_OBJ_TYPE_OUR_SEC
		|| obj_type == BLE_STORE_OBJ_TYPE_PEER_SEC) {
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: BT5DIAG write obj=%d rc=%d",
			   (int_t) obj_type, (int_t) rc);
		bt5diag_log_sec_value("write-val", value);
	}
	return rc;
}

static int
bt5diag_store_delete(int obj_type, const union ble_store_key *key)
{
	int	rc = bt5diag_real_delete(obj_type, key);

	if (obj_type == BLE_STORE_OBJ_TYPE_OUR_SEC
		|| obj_type == BLE_STORE_OBJ_TYPE_PEER_SEC) {
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: BT5DIAG delete obj=%d rc=%d",
			   (int_t) obj_type, (int_t) rc);
		bt5diag_log_addr("del-key", &key->sec.peer_addr);
	}
	return rc;
}

/*  接続確立時のpeer id/otaアドレス観測（RPA解決の有無の判定用）  */
static void
bt5diag_log_conn_addrs(uint16_t conn_handle)
{
	struct ble_gap_conn_desc	desc;

	if (ble_gap_conn_find(conn_handle, &desc) == 0) {
		bt5diag_log_addr("peer-id", &desc.peer_id_addr);
		bt5diag_log_addr("peer-ota", &desc.peer_ota_addr);
	}
}
#endif /* TOPPERS_S3_BT_VHCI_DIAG */

/*
 *  BT-3診断：BTコントローラISR（CPU割込み線．bt_shim.cのBT_INTR_CPU_LINE/
 *  BT_INTR_CPU_LINE2）の発火回数．esp_shim.cのshim_int_dispatch()が
 *  esp_shim_int_count[]へディスパッチ毎にカウントしている（BT-1/BT-2から
 *  WiFi用に既存の仕組み，BT専用の追加計装は不要）．adv enable前後で
 *  このカウンタの増加率を見ることでC3のBT_BB割込みストーム（数十万〜
 *  数百万回/秒）の有無を判定する．
 *
 *  2026-07-09 multi-source分離（非公開作業記録/20260709-ble-adv-storm-source/
 *  steering.md）：bt_shim.cのesp_intr_alloc()がsource 8/source 5を別々の
 *  CPU割込み線へ配線するようになったため，線1本だけでなく両線（source8と
 *  source5に1:1対応）を見る．どちらの線がstormしているかで判定表
 *  （docs/s3_ble_adv_storm_agent_prompt.md §6）を適用できる．
 */
extern volatile uint32_t	esp_shim_int_count[];

/*  bt_shim.cが記録するesp_intr_alloc()のsource番号・割当CPU線（BT-3診断，
    同ファイルコメント参照．esp_intr_alloc()自体の中でsyslog()を呼ぶと
    初期化がまれに停止する事象を踏まえ，安全な文脈からまとめてログ出力
    する）．esp_shim_bt_last_intr_line[i]がesp_shim_bt_last_intr_source[i]
    の配線先CPU線＝esp_shim_int_count[]の添字となる．  */
extern volatile int32_t	esp_shim_bt_last_intr_source[2];
extern volatile uint32_t	esp_shim_bt_last_intr_line[2];
extern volatile uint32_t	esp_shim_bt_intr_alloc_count;
#define BT_ISR_CPU_LINE		1	/* bt_shim.cのBT_INTR_CPU_LINEと同値（後方互換・1個目source用） */
#define BT_ISR_CPU_LINE2	2	/* bt_shim.cのBT_INTR_CPU_LINE2と同値（2個目source=実測source5用）．
								   esp_shim_bt_last_intr_line[]同様，診断フラグ非依存で常時有効な
								   固定配線値（BT-4調査：接続試行中のsource5活動を診断ビルド無しで見る） */

#ifdef TOPPERS_S3_BT_INTR_DIAG
/*  bt_shim.cの診断計装（TOPPERS_S3_BT_INTR_DIAG）が記録するISR起動直前の
    CPU割込みpendingビット（rsr.interrupt）のsticky OR．source0/source1
    （＝esp_shim_bt_last_intr_line[0]/[1]の線）に対応する．  */
extern volatile uint32_t	esp_shim_bt_intr_diag_sticky[2];
#endif

#ifdef TOPPERS_S3_BT_L3LAT_DIAG
/*  BT-4診断（L3応答遅延の実測）：rsil>=3マスク窓・L3 ISR実行時間・
    Level-1ディスパッチ所要のカウンタ群（実体はesp_shim.c。設計メモは
    同ファイルの計装コメント参照）。秒次max系は本タスクが読んでリセット
    する（ISRと非アトミックだが診断用途では十分）。  */
extern volatile uint32_t	l3ld_win_max, l3ld_win_max_ra;
extern volatile uint32_t	l3ld_win_gmax, l3ld_win_gmax_ra;
extern volatile uint32_t	l3ld_win_cnt, l3ld_win_hist[6];
extern volatile uint32_t	l3ld_isr_dur_max[2], l3ld_isr_dur_sum[2];
extern volatile uint32_t	l3ld_isr_gap_max[2];
extern volatile uint32_t	l3ld_l1d_max, l3ld_l1d_sum, l3ld_l1d_cnt;
#endif /* TOPPERS_S3_BT_L3LAT_DIAG */

static int gap_event_cb(struct ble_gap_event *event, void *arg);

/*
 *  接続可能アドバタイズ（undirected connectable / general discoverable）を
 *  開始する．sync完了後および切断後に呼ぶ．C3のstart_advertising()を
 *  ほぼそのまま移植（adv interval等の値はC3を踏襲，S3固有差分なし）．
 */
static void
start_advertising(void)
{
	struct ble_hs_adv_fields	fields;
	struct ble_gap_adv_params	adv_params;
	int							rc;

	/*  アドレス型を自動決定（privacy=0＝public/static）  */
	rc = ble_hs_id_infer_auto(0, (uint8_t *) &g_own_addr_type);
	if (rc != 0) {
		g_adv_rc = rc;
		syslog(LOG_ERROR, "ble_hs_smoke: id_infer_auto rc=%d", (int_t) rc);
		return;
	}

	/*  アドバタイズデータ：flags＋完全ローカル名  */
	memset(&fields, 0, sizeof(fields));
	fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
	fields.name = (const uint8_t *) BLE_DEVICE_NAME;
	fields.name_len = (uint8_t) strlen(BLE_DEVICE_NAME);
	fields.name_is_complete = 1;

	rc = ble_gap_adv_set_fields(&fields);
	if (rc != 0) {
		g_adv_rc = rc;
		syslog(LOG_ERROR, "ble_hs_smoke: adv_set_fields rc=%d", (int_t) rc);
		return;
	}

	memset(&adv_params, 0, sizeof(adv_params));
	adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
	adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;

#if defined(TOPPERS_S3_BT_FORCE_CSA1)
	/*  BT-4切り分け：adv開始直前にも再設定＋読み戻し確認（main_taskでの
	 *  設定ログはsyslogバッファ溢れで落ちることがあるため）。  */
	{
		extern uint8_t llm_csa_set(uint8_t csa);
		extern uint8_t llm_csa_get(void);
		extern char r_ip_funcs_p[];			/* ROM定義のテーブルポインタ(0x3fceff68) */
		extern char r_lld_adv_start_hook[];	/* flash側hook実体 */
		uint8_t st = llm_csa_set(1U);
		uint32_t *tab = *(uint32_t **) r_ip_funcs_p;
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: FORCE-CSA1(pre-adv) set->%u get=%u",
			   (uint_t) st, (uint_t) llm_csa_get());
		/*  hook配線検証：ip_funcsテーブルのindex512(オフセット0x800)が
		 *  flash側r_lld_adv_start_hookを指しているか（llm_csaを反映する
		 *  ADVヘッダChSelビット上書きはこのhook内のため）。  */
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: ip_funcs tab=%08x tab[512]=%08x hook=%08x",
			   (uint32_t) tab, tab[512], (uint32_t) r_lld_adv_start_hook);
	}
#endif /* TOPPERS_S3_BT_FORCE_CSA1 */

	syslog(LOG_NOTICE, "ble_hs_smoke: calling ble_gap_adv_start (int_count[%d]=%u)",
		   BT_ISR_CPU_LINE, (unsigned) esp_shim_int_count[BT_ISR_CPU_LINE]);
#ifdef BLE_WIFI_AB_NO_ADV
	/*
	 *  A/B の B 条件（2026-08-07）: **advertising を出さない**。
	 *  コントローラは初期化・有効化されたままで、電波だけ出さない。
	 *  ⇒ A（advertising 有り）との差は**BT の電波活動だけ**になる。
	 *    コード・バッファ・coex 初期化はすべて同一。
	 *  これは A/B のための構成であり、通常のビルドでは定義しない。
	 */
	syslog(LOG_NOTICE, "ble_hs_smoke: A/B B条件 — advertising を出さない");
	rc = 0;
	(void) adv_params;
#else
	rc = ble_gap_adv_start(g_own_addr_type, NULL, BLE_HS_FOREVER,
						   &adv_params, gap_event_cb, NULL);
#endif
	g_adv_rc = rc;
	syslog(LOG_NOTICE, "ble_hs_smoke: ble_gap_adv_start returned rc=%d (int_count[%d]=%u)",
		   (int_t) rc, BT_ISR_CPU_LINE, (unsigned) esp_shim_int_count[BT_ISR_CPU_LINE]);
	if (rc == 0) {
#ifdef BLE_WIFI_AB_NO_ADV
		g_adv_active = 0U;		/* B 条件: 出していないので立てない */
#else
		g_adv_active = 1U;
#endif
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: advertising started as '%s' (own_addr_type=%d)",
			   BLE_DEVICE_NAME, (int_t) g_own_addr_type);
	}
	else {
		syslog(LOG_ERROR, "ble_hs_smoke: adv_start rc=%d", (int_t) rc);
	}
}

/*
 *  GAPイベントコールバック（接続/切断/アドバタイズ完了を最小処理）．
 */
static int
gap_event_cb(struct ble_gap_event *event, void *arg)
{
	(void) arg;
	g_gap_event_count++;

	switch (event->type) {
	case BLE_GAP_EVENT_CONNECT:
		g_gap_conn_count++;
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: GAP CONNECT status=%d handle=%d",
			   (int_t) event->connect.status,
			   (int_t) event->connect.conn_handle);
		if (event->connect.status != 0) {
			/*  接続確立失敗＝再アドバタイズ  */
			g_adv_active = 0U;
			start_advertising();
		}
		else {
			/*  BT-5：notify送出先のconn_handleを記録  */
			g_conn_handle = event->connect.conn_handle;
			g_conn_secs = 0U;
			g_sec_initiated = 0U;
#ifdef BT5_EXPERIMENT_PRIV_MODE_NETWORK
			g_priv_override_pending = 0U;
			g_priv_override_secs = 0U;
#endif
#ifdef TOPPERS_S3_BT_VHCI_DIAG
			bt5diag_log_conn_addrs(event->connect.conn_handle);
#endif
#ifdef BLE_SMOKE_EXTEND_SUPERVISION_TIMEOUT
			/*
			 *  LM-D-3（2026-08-08・実験）: supervision timeout を伸ばして
			 *  「死亡時刻の一致」が因果か偶然かを切り分ける。
			 *  **既定では立たない**（`A1_BLE_EXT_SUPTO=ON` のときだけ）。golden 非影響。
			 *
			 *  何を切り分けるか:
			 *    iOS の再接続は接続確立から 787/808/815/808 ms（4 標本・独立な
			 *    2 ビルド）で `reason=0x3d` になる。iOS が提示する supervision
			 *    timeout は 72 ＝ **720 ms** で、死亡はその 67-95 ms 後に固まっている。
			 *    一方 Android（timeout=500 ＝ 5000 ms）では暗号化開始そのものが
			 *    253-260 ms で完了する。⇒ 本ポートの手順は 720 ms に収まるはずなのに
			 *    iOS のときだけ 800 ms 前後まで何かに費やされている。
			 *    **伸ばして直れば timeout が絡む。直らなければ一致は偶然。**
			 *
			 *  なぜ CONNECT の直後に撃つか:
			 *    失敗は約 800 ms 後に起きる。パラメータ更新の交渉は数接続イベント
			 *    （interval=24 ＝ 30 ms 刻み）で終わるので、間に合う見込みがある。
			 *    **ただし間に合う保証は無い**——交渉が完了する前に落ちたら、
			 *    この実験は「反証にならなかった」であって「timeout は無関係」ではない。
			 *    判定時は `Conn params` のログで**実際に timeout が変わったか**を
			 *    必ず確認すること（要求しただけで通っていない可能性がある）。
			 *
			 *  値は Android 実測と揃えた（timeout=500 ＝ 5000 ms）。Apple の
			 *  周辺機器ガイドライン（supervision timeout は 6 秒以下）にも収まる。
			 *  interval/latency は現状（24/0）を維持し、**変える変数を 1 つに絞る**。
			 */
			{
				struct ble_gap_upd_params	up;
				int							urc;

				memset(&up, 0, sizeof(up));
				up.itvl_min            = 24;	/* 現状維持（30 ms） */
				up.itvl_max            = 24;
				up.latency             = 0;		/* 現状維持 */
				up.supervision_timeout = 500;	/* 720 ms -> 5000 ms（ここだけ変える） */
				up.min_ce_len          = 0;
				up.max_ce_len          = 0;
				urc = ble_gap_update_params(event->connect.conn_handle, &up);
				syslog(LOG_NOTICE,
					   "ble_hs_smoke: EXTSUPTO request supto=500 rc=%d", (int_t) urc);
			}
#endif /* BLE_SMOKE_EXTEND_SUPERVISION_TIMEOUT */
		}
		break;
	case BLE_GAP_EVENT_DISCONNECT:
		g_gap_disc_count++;
		g_adv_active = 0U;
		g_conn_handle = BLE_HS_CONN_HANDLE_NONE;	/* BT-5 */
		g_notify_enabled = 0U;						/* BT-5 */
		g_sec_initiated = 0U;						/* BT-5 */
		syslog(LOG_NOTICE, "ble_hs_smoke: GAP DISCONNECT reason=%d",
			   (int_t) event->disconnect.reason);
		start_advertising();	/*  切断後に再アドバタイズ  */
		break;
	case BLE_GAP_EVENT_ADV_COMPLETE:
		g_adv_active = 0U;
		syslog(LOG_NOTICE, "ble_hs_smoke: GAP ADV_COMPLETE reason=%d",
			   (int_t) event->adv_complete.reason);
		break;
	case BLE_GAP_EVENT_SUBSCRIBE:
		/*  BT-5：0xABF2のCCCD変化のみ追跡（attr_handle==val_handle）。
		 *  cur_notifyの現在値をそのまま反映する（on/off両対応）。  */
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: GAP SUBSCRIBE attr=%d cur_notify=%d reason=%d",
			   (int_t) event->subscribe.attr_handle,
			   (int_t) event->subscribe.cur_notify,
			   (int_t) event->subscribe.reason);
		if (event->subscribe.attr_handle == g_bt5_notify_val_handle) {
			g_notify_enabled = (uint8_t) event->subscribe.cur_notify;
		}
		break;
	case BLE_GAP_EVENT_MTU:
		syslog(LOG_NOTICE, "ble_hs_smoke: GAP MTU value=%d",
			   (int_t) event->mtu.value);
		break;
	case BLE_GAP_EVENT_ENC_CHANGE:
		/*  BT-5：SMPペアリング/暗号化の結果（status=0が成功）  */
		syslog(LOG_NOTICE, "ble_hs_smoke: GAP ENC_CHANGE status=%d",
			   (int_t) event->enc_change.status);
		{
			struct ble_gap_conn_desc	desc;

			if (ble_gap_conn_find(event->enc_change.conn_handle,
								  &desc) == 0) {
				syslog(LOG_NOTICE,
					   "ble_hs_smoke: sec_state enc=%d auth=%d bond=%d keysz=%d",
					   (int_t) desc.sec_state.encrypted,
					   (int_t) desc.sec_state.authenticated,
					   (int_t) desc.sec_state.bonded,
					   (int_t) desc.sec_state.key_size);
			}
		}
		break;
	case BLE_GAP_EVENT_PASSKEY_ACTION:
		/*  IO=NoInputNoOutput（Just Works）では来ない想定．来たらログのみ  */
		syslog(LOG_NOTICE, "ble_hs_smoke: GAP PASSKEY_ACTION action=%d",
			   (int_t) event->passkey.params.action);
		break;
	case BLE_GAP_EVENT_REPEAT_PAIRING:
		/*  BT-5：central側が既存bondを無視して再ペアリングしてきた場合，
		 *  stock bleprphと同じく当該peerの旧bondを消してRETRYさせる
		 *  （消さないとNimBLEはBLE_SM_ERR_ALREADYで拒否する）．  */
		{
			struct ble_gap_conn_desc	desc;

			if (ble_gap_conn_find(event->repeat_pairing.conn_handle,
								  &desc) == 0) {
				ble_store_util_delete_peer(&desc.peer_id_addr);
			}
			syslog(LOG_NOTICE,
				   "ble_hs_smoke: GAP REPEAT_PAIRING -> deleted old bond, retry");
			return BLE_GAP_REPEAT_PAIRING_RETRY;
		}
	case BLE_GAP_EVENT_PARING_COMPLETE:
		/*  BT-5：SMP手続き完了（status=0成功／BLE host error code）。
		 *  注意：enc_cb系イベント（bond再利用のLTK再暗号化）でも発火する
		 *  （ble_sm.c ble_sm_process_result）ため「再ペアリングの証拠」には
		 *  ならない。  */
		syslog(LOG_NOTICE, "ble_hs_smoke: GAP PAIRING_COMPLETE status=%d",
			   (int_t) event->pairing_complete.status);
#ifdef TOPPERS_S3_BT_VHCI_DIAG
		/*  ペアリング完了後はpeer identityが確定しているはず  */
		bt5diag_log_conn_addrs(event->pairing_complete.conn_handle);
#endif
#ifdef BT5_EXPERIMENT_PRIV_MODE_NETWORK
		/*
		 *  実験（BT-5 MIC failure切り分け、非恒久）：ここでは仕掛けない。
		 *  PAIRING_COMPLETE時点ではdesc.peer_id_addrがまだRPAのまま
		 *  （NimBLE自身のAddRL+SetPrivMode(DEVICE)処理はこのコールバックの
		 *  戻り後に非同期で走る）で、上書き対象アドレスを取り違える
		 *  ことが実機で判明した（1回目の実験、rc=513でSetPrivMode自体が
		 *  失敗し無効化していた）。実際の上書きはbt5_security_tick()に
		 *  遅延実行として実装する（下記g_priv_override_pending）。
		 */
		if (event->pairing_complete.status == 0) {
			g_priv_override_pending = 1U;
			g_priv_override_secs = 0U;
		}
#endif /* BT5_EXPERIMENT_PRIV_MODE_NETWORK */
		break;
	case BLE_GAP_EVENT_NOTIFY_TX:
		/*  notify毎に発火し毎秒ログになるため沈黙（カウンタはbt5_notify_tick
		 *  側で集計済み）  */
		break;
	default:
		/*  BT-5：未処理イベントも種別だけログ（SMP系の切り分け用）  */
		syslog(LOG_NOTICE, "ble_hs_smoke: GAP event type=%d",
			   (int_t) event->type);
		break;
	}
	return 0;
}

/*
 *  BT-5：接続経過秒を加算し、接続5秒後に未暗号ならslave Security Request
 *  を1回だけ送る（1秒周期ループから呼ぶ）。
 */
static void
bt5_security_tick(void)
{
	struct ble_gap_conn_desc	desc;
	uint16_t					ch = g_conn_handle;
	int							rc;

	if (ch == BLE_HS_CONN_HANDLE_NONE) {
		return;
	}
	g_conn_secs++;
	if (g_conn_secs < 5U || g_sec_initiated != 0U) {
		return;
	}
	g_sec_initiated = 1U;
	if (ble_gap_conn_find(ch, &desc) != 0 || desc.sec_state.encrypted) {
		return;
	}
	rc = ble_gap_security_initiate(ch);
	syslog(LOG_NOTICE,
		   "ble_hs_smoke: BT5 security_initiate(slave SecReq) rc=%d", (int_t) rc);
}

#ifdef BT5_EXPERIMENT_PRIV_MODE_NETWORK
/*
 *  実験（BT-5 MIC failure切り分け、非恒久）：PAIRING_COMPLETE後
 *  3秒（NimBLE自身のAddRL+SetPrivMode(DEVICE)非同期処理が確実に完了
 *  している時間）待ってから、その時点で改めてconn descを引き直し
 *  （desc.peer_id_addrはこの時点でidentityへ正しく解決済みのはず）、
 *  Network Privacy Modeへ上書きする。vendored ble_hs_pvcy.cの
 *  ble_hs_pvcy_add_entry_hci()内の上流FIXMEコメントが想定する拡張点
 *  （vendored非改変）。非公開作業記録/20260710-ble-bt5-security-notify/
 *  steering.md §8参照。
 */
static void
bt5_priv_override_tick(void)
{
	struct ble_gap_conn_desc	desc;
	uint16_t					ch = g_conn_handle;

	if (ch == BLE_HS_CONN_HANDLE_NONE || g_priv_override_pending == 0U) {
		return;
	}
	g_priv_override_secs++;
	if (g_priv_override_secs < 3U) {
		return;
	}
	g_priv_override_pending = 0U;
	if (ble_gap_conn_find(ch, &desc) == 0) {
		extern int ble_hs_pvcy_set_mode(const ble_addr_t *addr,
										 uint8_t priv_mode);
		int rc;

		syslog(LOG_NOTICE,
			   "ble_hs_smoke: BT5EXP override-target type=%d val=%04x%08x",
			   (int_t) desc.peer_id_addr.type,
			   (unsigned) ((desc.peer_id_addr.val[5] << 8)
						   | desc.peer_id_addr.val[4]),
			   (unsigned) (((uint32_t) desc.peer_id_addr.val[3] << 24)
						   | ((uint32_t) desc.peer_id_addr.val[2] << 16)
						   | ((uint32_t) desc.peer_id_addr.val[1] << 8)
						   | (uint32_t) desc.peer_id_addr.val[0]));
		rc = ble_hs_pvcy_set_mode(&desc.peer_id_addr,
								   BLE_GAP_PRIVATE_MODE_NETWORK);
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: BT5EXP SetPrivMode(NETWORK) rc=%d", rc);
	}
}
#endif /* BT5_EXPERIMENT_PRIV_MODE_NETWORK */

/*
 *  BT-5：subscribe中なら1回notifyを送る（1秒周期ループから呼ぶ）。
 *  値は32bit LEのカウンタ（subscribe中のみ加算）。送出失敗は
 *  カウンタを進めた上でfail集計（central側の欠番として観測される）。
 */
static void
bt5_notify_tick(void)
{
	struct os_mbuf	*om;
	uint32_t		v;
	uint8_t			buf[4];
	int				rc;

	if (g_notify_enabled == 0U || g_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
		return;
	}
	v = ++g_notify_counter;
	buf[0] = (uint8_t) (v & 0xffU);
	buf[1] = (uint8_t) ((v >> 8) & 0xffU);
	buf[2] = (uint8_t) ((v >> 16) & 0xffU);
	buf[3] = (uint8_t) ((v >> 24) & 0xffU);
	om = ble_hs_mbuf_from_flat(buf, sizeof(buf));
	if (om == NULL) {
		g_notify_fail++;
		g_notify_last_rc = -1;
		syslog(LOG_ERROR, "ble_hs_smoke: BT5 notify mbuf alloc fail (v=%u)",
			   (unsigned) v);
		return;
	}
	rc = ble_gatts_notify_custom(g_conn_handle, g_bt5_notify_val_handle, om);
	if (rc == 0) {
		g_notify_sent++;
	}
	else {
		g_notify_fail++;
		g_notify_last_rc = rc;
		syslog(LOG_ERROR, "ble_hs_smoke: BT5 notify rc=%d (v=%u)",
			   (int_t) rc, (unsigned) v);
	}
}

static void
on_sync(void)
{
	g_ble_sync_done = 1U;
	syslog(LOG_NOTICE, "ble_hs_smoke: ble_hs SYNC, host up");

	/*  sync完了＝コントローラ同期済み．接続可能アドバタイズを開始する
	    （ble_gap_*はsync後のイベント文脈で呼ぶのが作法．NimBLE設計．
	    C3のon_syncと同じ配線）．  */
	start_advertising();
}

static void
on_reset(int reason)
{
	syslog(LOG_ERROR, "ble_hs_smoke: ble_hs RESET, reason=%d", (int_t) reason);
}

/*
 *  BT-4最終検証用の最小GATTサービス（2026-07-10追加）：
 *  従来本アプリはGATTサービスを一切登録しておらず（GAP/GATT標準サービス
 *  すら未登録＝ATT DBが空），centralから読めるattributeが無かったため
 *  「データチャネルでのGATT操作」をbluetoothctlで実証できなかった。
 *  stock bleprphと同様にble_svc_gap/gatt＋読み取り可能な自作
 *  characteristic（svc=0xABF0/chr=0xABF1，値"BT4-OK"）を登録し，
 *  central側から `read` で実際のATT Read Request/Responseを往復させる。
 */
static int
bt4_chr_access(uint16_t conn_handle, uint16_t attr_handle,
			   struct ble_gatt_access_ctxt *ctxt, void *arg)
{
	static const char	val[] = "BT4-OK";

	(void) conn_handle;
	(void) attr_handle;
	(void) arg;
	if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
		return(os_mbuf_append(ctxt->om, val, sizeof(val) - 1) == 0
			   ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES);
	}
	return(BLE_ATT_ERR_UNLIKELY);
}

/*
 *  BT-5：notify特性（0xABF2）のREADアクセス。現在のカウンタ値（32bit LE、
 *  notifyペイロードと同一形式）を返す。
 */
static int
bt5_notify_chr_access(uint16_t conn_handle, uint16_t attr_handle,
					  struct ble_gatt_access_ctxt *ctxt, void *arg)
{
	uint32_t	v = g_notify_counter;
	uint8_t		buf[4];

	(void) conn_handle;
	(void) attr_handle;
	(void) arg;
	if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
		buf[0] = (uint8_t) (v & 0xffU);
		buf[1] = (uint8_t) ((v >> 8) & 0xffU);
		buf[2] = (uint8_t) ((v >> 16) & 0xffU);
		buf[3] = (uint8_t) ((v >> 24) & 0xffU);
		return(os_mbuf_append(ctxt->om, buf, sizeof(buf)) == 0
			   ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES);
	}
	return(BLE_ATT_ERR_UNLIKELY);
}

static const struct ble_gatt_chr_def bt4_chrs[] = {
	{
		.uuid = BLE_UUID16_DECLARE(0xABF1),
		.access_cb = bt4_chr_access,
		.flags = BLE_GATT_CHR_F_READ,
	},
	{
		/*  BT-5：1秒周期カウンタのnotify特性  */
		.uuid = BLE_UUID16_DECLARE(0xABF2),
		.access_cb = bt5_notify_chr_access,
		.val_handle = &g_bt5_notify_val_handle,
		.flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
	},
	{ 0 }	/* 終端 */
};

static const struct ble_gatt_svc_def bt4_svcs[] = {
	{
		.type = BLE_GATT_SVC_TYPE_PRIMARY,
		.uuid = BLE_UUID16_DECLARE(0xABF0),
		.characteristics = bt4_chrs,
	},
	{ 0 }	/* 終端 */
};

/*
 *  NimBLEホストタスク本体．default event queueを処理し続ける．
 */
static void
ble_host_task(void *param)
{
	(void) param;
	syslog(LOG_NOTICE, "ble_hs_smoke: nimble host task started");
	nimble_port_run();		/*  戻らない（nimble_port_stopまで）  */
	nimble_port_freertos_deinit();
}

/*
 *  段17（2026-08-05）: 2 コアでの停止位置を割るための計装（opt-in）
 *
 *  【なぜ syslog ではないか】syslog は logtask が掃く。**logtask 自身が
 *  止まっている可能性を排除できていない**（段16 の停止位置は logtask 起動の
 *  直後）。syslog でマーカーを打つと「main_task が止まった」のか
 *  「logtask が掃けない」のかが**分離できない**。⇒ `target_fput_log()` で
 *  UART/USJ へ直接流す（`bt_classic_ctrl_smoke.c:33` の ctrl_dbg と同じ手）。
 *
 *  【なぜ prid も出すか】main_task は `CLS_ALL_PRC1`＝**移動可能クラス**なので、
 *  2 コアでは PRC2 へ移り得る（段16 が仮説として残し、測っていない）。
 *  マーカーに実行コアを載せれば**同じ 1 回の run で判定 3・7 と H-a の材料が揃う**。
 *
 *  既定では 1 バイトも増えない（`BLE_SMP_TRACE` 未定義時は空マクロ）。
 */
#ifdef BLE_SMP_TRACE
extern void	target_fput_log(char c);

/*
 *  prid の下位ビットでコアを判別してはいけない（段17 の positive control で
 *    実際に踏んだ）。S3 の `rsr.prid` は **コア0=0xCDCD / コア1=0xABAB** を返す
 *    （段13・段16 の実測ログと一致）。**両方とも奇数**なので `prid & 1` は
 *    常に 1 になり、コア欄が意味を持たない。⇒ 値そのもので判別する。
 */
#define SMP17_PRID_CORE1	0xABABU

static void
smp17_mark(char tag)
{
	uint32_t	prid;
	const char	*p = "[SMP17] m=? core=?\n";
	char		buf[24];
	int			i;

	Asm("rsr.prid %0" : "=a"(prid));
	for (i = 0; p[i] != '\0'; i++) {
		buf[i] = p[i];
	}
	buf[i] = '\0';
	buf[10] = tag;					/*  "[SMP17] m=?" の ? 位置  */
	buf[17] = ((prid & 0xFFFFU) == SMP17_PRID_CORE1) ? '1' : '0';
	for (i = 0; buf[i] != '\0'; i++) {
		target_fput_log(buf[i]);
	}
}
#define SMP17_MARK(t)	smp17_mark(t)
#else
#define SMP17_MARK(t)	((void) 0)
#endif /* BLE_SMP_TRACE */

void
main_task(EXINF exinf)
{
	esp_bt_controller_config_t	cfg;
	esp_err_t					err;

	(void) exinf;

	SMP17_MARK('0');			/*  main_task に入った  */
#ifdef TOPPERS_ESP32_LX6
	syslog(LOG_NOTICE, "ble_hs_smoke(esp32): main_task ENTER");
#endif
	esp_shim_initialize();
	SMP17_MARK('1');			/*  esp_shim_initialize 完了  */
	esp_shim_coex_adapter_register();
	SMP17_MARK('2');			/*  coex_adapter_register 完了  */
#ifdef TOPPERS_ESP32_LX6
	syslog(LOG_NOTICE, "ble_hs_smoke(esp32): after shim_init/coex");
#endif

	/*  ESP32-S3必須：SAR電源＋BBPLL/PLLクロックを設定する。未設定だとBTの
	 *  PHY較正でハングする（Phase BT-1で解決済みのS3固有事項。bt_smoke.c
	 *  と同じ）。 */
	{
		extern void sar_periph_ctrl_init(void);
		sar_periph_ctrl_init();		/* esp32分岐あり(periph_ctrl.c)。両チップ可 */
		SMP17_MARK('3');			/*  sar_periph_ctrl_init 完了  */
#ifndef TOPPERS_ESP32_LX6
		/*  esp_wifi_clock_init_pll()はS3専用（0x60000000系S3周辺アドレス／
		 *  esp_bbpll_enable_480mを直叩き）で無印ESP32では未マップアクセス
		 *  →フォルト/ハングする。無印はCPU 240MHz(W0/target_kernel_impl)＋
		 *  modem/BBクロック(esp_shim_bt_clock_init のDPORT分岐)で代替する。 */
		extern void esp_wifi_clock_init_pll(void);
		esp_wifi_clock_init_pll();
		SMP17_MARK('4');			/*  esp_wifi_clock_init_pll 完了（S3 のみ）  */
#endif
	}
#ifdef TOPPERS_ESP32_LX6
	syslog(LOG_NOTICE, "ble_hs_smoke(esp32): after sar/clock_init_pll");
#endif

	/*  S3必須：BTベースバンド／MACのクロック有効化＋リセット解除。
	 *  vendored bt.cのperiph_module_enable/reset(PERIPH_BT_MODULE)は
	 *  本ポートでno-op化されているため代替が必要（詳細はbt_shim.cの
	 *  esp_shim_bt_clock_init()コメント参照）。controller_initより前に
	 *  呼ぶこと。 */
	esp_shim_bt_clock_init();
	SMP17_MARK('5');			/*  esp_shim_bt_clock_init 完了  */
#ifdef TOPPERS_ESP32_LX6
	syslog(LOG_NOTICE, "ble_hs_smoke(esp32): after bt_clock_init");
#endif

#ifdef TOPPERS_ESP32_LX6
	/*
	 *  無印ESP32(LX6)コントローラ設定（W2）．
	 *  esp32のesp_bt_controller_config_tはS3(c3-family)と全く別レイアウト
	 *  （btdm/hli/pcm/sco系フィールド．内部専用のsend_adv_reserved_size/
	 *  controller_debug_flag等をblobが検証する）ため，v5.5 esp_bt.hの
	 *  BT_CONTROLLER_INIT_CONFIG_DEFAULT()をそのまま使う（内部値の取り違え防止）．
	 *  必要な CONFIG_*_EFF は esp/build_ble_incflags_esp32.txt で供給．
	 *  esp32はBLE4.2コントローラなのでS3のble_50_feat_supp落とし穴は非該当．
	 */
	{
		esp_bt_controller_config_t cfg_def = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
		cfg = cfg_def;
	}
	cfg.mode = ESP_BT_MODE_BLE;	/* W2はBLEモードで有効化 */
#else
	/*
	 *  BLEコントローラ設定（bt_smokeと同一の手書き値．
	 *  BT_CONTROLLER_INIT_CONFIG_DEFAULT()は使わない）．
	 */
	memset(&cfg, 0, sizeof(cfg));
	cfg.magic = ESP_BT_CTRL_CONFIG_MAGIC_VAL;
	cfg.version = ESP_BT_CTRL_CONFIG_VERSION;
	cfg.controller_task_stack_size = ESP_TASK_BT_CONTROLLER_STACK;
	cfg.controller_task_prio = ESP_TASK_BT_CONTROLLER_PRIO;
	cfg.controller_task_run_cpu = 0;
	cfg.bluetooth_mode = ESP_BT_MODE_BLE;
	cfg.ble_max_act = 6;
	cfg.sleep_mode = 0;
	cfg.sleep_clock = 0;
	cfg.ble_st_acl_tx_buf_nb = 0;
	cfg.ble_hw_cca_check = 0;
	cfg.ble_adv_dup_filt_max = 30;
	cfg.coex_param_en = false;
	cfg.ce_len_type = 0;
	cfg.coex_use_hooks = false;
	cfg.hci_tl_type = ESP_BT_CTRL_HCI_TL_VHCI;
	cfg.hci_tl_funcs = NULL;
	cfg.txant_dft = 0;
	cfg.rxant_dft = 0;
	cfg.txpwr_dft = 11;
	cfg.cfg_mask = 1;
	cfg.scan_duplicate_mode = 0;
	cfg.scan_duplicate_type = 0;
	cfg.normal_adv_size = 100;
	cfg.mesh_adv_size = 0;
	cfg.coex_phy_coded_tx_rx_time_limit = 0;
	/*  BT-4 cfg ABI監査で発見：0x01010000はESP32-C3(ECO0)用コード。
	 *  vendored esp_bt.hのBLE_HW_TARGET_CODE_CHIP_ECO0はS3では0x02010000
	 *  （esp_bt.h L242-244）。blobのbtdm_controller_initはチップコード
	 *  1(C3)/2(S3)の両方を受理してしまうため誤値でもエラーにならない。  */
	cfg.hw_target_code = 0x02010000UL;
	cfg.slave_ce_len_min = 5;
	/*  BT-4 cfg ABI監査（実験H）：stock S3のKconfig既定はAGC recorrect無効
	 *  （CONFIG_BT_CTRL_AGC_RECORRECT_EN default n → hw_recorrect_en=0）。
	 *  有効化する場合もS3ではbit2(AGC_RECORRECT_NEW)必須で値は5になる
	 *  （esp_bt.h L171-188のAGC_RECORRECT_ENマクロ）。従来の1（bit0のみ）
	 *  はC3旧ECO用エンコードでありS3では不正な組合せ。まずstock既定0で
	 *  データチャネルRX不良への影響を見る。  */
	cfg.hw_recorrect_en = 0;
	cfg.cca_thresh = 75;
	cfg.scan_backoff_upperlimitmax = 0;
	cfg.dup_list_refresh_period = 0;
	/*  BT-4根本原因の修正（2026-07-10、実験K/L1で確定）：
	 *  ble_50_feat_supp=falseだと、本blob(libbtdm_app、IDF v6.1系)は
	 *  legacy接続のデータチャネルRXが実質的に聾になる（CONNECT_IND受信・
	 *  接続イベントのanchorスケジューリング（ISR発火+6/接続試行で実測）
	 *  までは正常だが、データチャネルでRXできず6×interval後にreason=0x3E、
	 *  まれに確立してもsupervision timeout(0x08)で1〜2秒死。機序はblob
	 *  内部）。stock bleprph(v6.1-dev、S3-A実機で33秒安定・自然切断ゼロを
	 *  実証)はCONFIG_BT_NIMBLE_50_FEATURE_SUPPORT=y→本フィールドtrue。
	 *  trueにすると4/4接続成功・10秒保持・自然切断ゼロ（試行L1、
	 *  dtm_en=falseのまま＝本フィールド単独が決定変数であることを二分
	 *  探索で確認）。L3割込み発火レート・rsil>=3マスク窓計測（TOPPERS_
	 *  S3_BT_L3LAT_DIAG）でOS層のレイテンシ起因は棄却済み。  */
	cfg.ble_50_feat_supp = true;
	cfg.ble_cca_mode = 0;
	cfg.ble_data_lenth_zero_aux = 0;
	cfg.ble_chan_ass_en = 1;
	cfg.ble_ping_en = 1;
	cfg.ble_llcp_disc_flag = 0;
	cfg.run_in_flash = false;
	/*  dtm_enはBT-4二分探索（実験K→L1）でfalseのままでも接続維持に無関係と
	 *  実証済み（stockはtrueだが非本質）。従来値falseを維持する。
	 *
	 *  2026-08-11（LM-D-3候補D）：この「無関係」判定の射程は**接続維持**
	 *  であって、暗号化再接続では一度も試していない。本フィールドは
	 *  純正BT_CONTROLLER_INIT_CONFIG_DEFAULT()との機械照合で
	 *  **46フィールド中ただ1つの相違**である（純正=true、出所はKconfig
	 *  BT_CTRL_DTM_ENABLE default y）。BLE_SMOKE_DTM_STOCKで純正側へ倒す
	 *  （CMake -DA1_BLE_DTM_STOCK=ON・既定OFF・golden不変）。  */
#ifdef BLE_SMOKE_DTM_STOCK
	cfg.dtm_en = true;
#else
	cfg.dtm_en = false;
#endif
	cfg.enc_en = true;
	cfg.qa_test = false;
	cfg.connect_en = true;
	cfg.scan_en = true;
	cfg.ble_aa_check = false;
	cfg.adv_en = true;
#endif	/* TOPPERS_ESP32_LX6 */

#if defined(TOPPERS_BT_AC_INTMTX_DUMP)
	bt_ac_dump_intmtx("before controller_init");
#endif
	SMP17_MARK('6');			/*  cfg 構築完了。次が controller_init  */
#if defined(TOPPERS_S3_BT_VHCI_DIAG) && !defined(TOPPERS_ESP32_LX6)
	/*
	 *  LM-D-3（2026-08-11）：アームの「操作が効いたこと」の確認口。
	 *  アームC（supervision timeout延長）は、要求は受理されたのに
	 *  相手側の衝突で実際には値が変わらず**判定不能**に終わった。
	 *  同じ轍を踏まないよう、実際にコントローラへ渡す直前の値を出す。
	 *  この行が dtm_en=1 でなければアームは成立していない（判定不能）。
	 *  診断ビルド限定（golden不変）。LX6のcfg構造体にはdtm_en/
	 *  ble_50_feat_suppフィールドが存在しないため除外する。
	 *
	 *  syslog()ではなくtarget_fput_log()の同期出力を使う：syslog()は
	 *  logtaskの非同期キュー経由で欠落・順序入替がありうる（2026-08-08
	 *  のLM-D-4で実際に診断ログが1件も出ず誤診断しかけた）。この1行は
	 *  「アームが成立したか」の判定そのものなので、消えては困る。
	 */
	{
		char	armbuf[] = "[ARMCHK] dtm=? ble50=? enc=?\n";
		int		ai;

		armbuf[13] = cfg.dtm_en ? '1' : '0';
		armbuf[21] = cfg.ble_50_feat_supp ? '1' : '0';
		armbuf[27] = cfg.enc_en ? '1' : '0';
		for (ai = 0; armbuf[ai] != '\0'; ai++) {
			target_fput_log(armbuf[ai]);
		}
	}
#endif
	syslog(LOG_NOTICE, "ble_hs_smoke: esp_bt_controller_init");
	err = esp_bt_controller_init(&cfg);
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "ble_hs_smoke: esp_bt_controller_init -> %d",
			   (int_t) err);
		return;
	}

	syslog(LOG_NOTICE, "ble_hs_smoke: esp_bt_controller_enable(BLE)");
	err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "ble_hs_smoke: esp_bt_controller_enable -> %d",
			   (int_t) err);
		return;
	}
#if defined(TOPPERS_BT_AC_INTMTX_DUMP)
	bt_ac_dump_intmtx("after controller_enable");
#endif

	/*
	 *  BT-4調査（接続直後タイムアウト切断）で確定した事実：
	 *  esp_bt_controller_enable()内部（PHY/BB較正，calibrate_ocode()相当
	 *  の一時的なXTAL切替＋復元）を通過すると，実機でCPUクロックが
	 *  意図した80MHz PLLではなくXTAL/2(≈20MHz)に落ちたまま復帰しない
	 *  ことをJTAGで実測確認した（SYSCLK_CONF SOC_CLK_SEL=0，
	 *  PRE_DIV_CNT=1，かつ実CCOUNT/実時間比で約20.6MHzを直接計測。
	 *  非公開作業記録/20260709-ble-bt4-connection/steering.md 追記8参照）。
	 *  target_hrt_get_current()はTOPPERS_ESP_WIFI_SYSCLK_PLL指定により
	 *  80分周を前提とするため，実クロックが20MHzのままだとHRTが実時間の
	 *  約1/4の速さでしか進まず，NimBLEの接続イベント処理タイミングが
	 *  実時間から大きくずれてsupervision timeout(reason 0x08/0x3E)を
	 *  誘発し得る。esp_wifi_clock_init_pll()は冪等（他の全アプリ・
	 *  wifi_scan.c/wifi_sta.c/bt_smoke.cで初回呼出しと同じ形で再利用
	 *  実績あり）なので，controller_enable直後に再度呼び80MHz PLLへ
	 *  明示的に復帰させる。根本の「なぜ較正経路でPLLへ戻らないか」は
	 *  vendored PHY/BTブロブ内部のため未特定（次調査課題）。
	 *
	 *  無印ESP32(W2)：esp_wifi_clock_init_pll()はS3専用（0x60000000系
	 *  S3周辺アドレスを直叩き）で、esp32では未マップ領域アクセスとなり
	 *  esp_bt_controller_enable()直後にフォルト/ハングする（main_task冒頭の
	 *  sar_periph_ctrl_init()呼び出し部と同じ理由、L753-761参照）。esp32の
	 *  CPUクロックはW0で240MHz PLLに固定済みで、esp_clk_cpu_freq()も
	 *  TOPPERS_ESP32_CPU_FREQ_MHZ定数を返すスタブ（bt_stubs_esp32.c）なので
	 *  このブロック全体（検出＋re-assert）をS3限定とし、esp32では丸ごと
	 *  スキップする。
	 */
#ifndef TOPPERS_ESP32_LX6
	{
		extern int esp_clk_cpu_freq(void);
		extern void esp_wifi_clock_init_pll(void);

		syslog(LOG_NOTICE,
			   "ble_hs_smoke: cpu_freq after controller_enable = %d Hz (re-asserting PLL)",
			   esp_clk_cpu_freq());
#ifdef BLE_SMOKE_NO_PLL_AFTER_ENABLE
		/*
		 *  LM-D-3候補B（2026-08-11・実験・既定OFF）：この再アサートを外す。
		 *  純正nimble_port_init/bleprphはこの呼出しを一切しない（esp-idfに
		 *  esp_wifi_clock_init_pllという関数自体が無く、本ポート独自の
		 *  esp/wifi/hal_src/periph_ctrl.c:563）。かつS3限定なので
		 *  「FMP3かつS3のときだけ」という交差条件を満たす。
		 *  外すのはこの1回だけ——起動時の1回目（sar_periph_ctrl_init直後）は
		 *  残す（外すとS3ではPHY較正でハングする）。1秒周期の再アサートも
		 *  残す（実測で暗号化窓に重なっていないため外す理由が無い）。
		 *
		 *  操作が効いたことの確認は下のARMCHK2で出す（syslogではなく
		 *  target_fput_log()の同期出力。アームCが「操作が効かず判定不能」で
		 *  終わった教訓）。
		 */
		{
			const char	*p = "[ARMCHK2] pll_after_enable=SKIPPED\n";
			int			ai;

			for (ai = 0; p[ai] != '\0'; ai++) {
				target_fput_log(p[ai]);
			}
		}
#else /* BLE_SMOKE_NO_PLL_AFTER_ENABLE */
		esp_wifi_clock_init_pll();
#if defined(TOPPERS_S3_BT_VHCI_DIAG)
		{
			const char	*p = "[ARMCHK2] pll_after_enable=DONE\n";
			int			ai;

			for (ai = 0; p[ai] != '\0'; ai++) {
				target_fput_log(p[ai]);
			}
		}
#endif
#endif /* BLE_SMOKE_NO_PLL_AFTER_ENABLE */
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: cpu_freq after PLL re-assert = %d Hz",
			   esp_clk_cpu_freq());
	}
#endif /* !TOPPERS_ESP32_LX6 */

#if defined(TOPPERS_S3_BT_FORCE_CSA1)
	/*
	 *  BT-4切り分け実験：CSA#2ホッピング不良仮説の検証。
	 *  blob内部のllm_csa（lld_adv.o/r_lld_adv_start_hookがADV PDUヘッダの
	 *  ChSelビット(bit5)を (llm_csa-1)<<5 で強制上書きする変数。0=既定
	 *  =feature準拠でChSel=1）へ1を書き，ADVでChSel=0を広告させて
	 *  セントラルにCSA#1を使わせる。llm_csa_setはvshci_task.oの
	 *  vendor HCIコマンド(chanSel_stack_enableSetCsaVsCmd)からも呼ばれる
	 *  正規の設定経路。値域0-2（>=3はエラー18）。
	 *  呼び出しタイミング：blob BSS初期化後＝controller enable後，
	 *  かつadv開始（on_sync→start_advertising）前であること。
	 */
	{
		extern uint8_t llm_csa_set(uint8_t csa);
		extern uint8_t llm_csa_get(void);
		uint8_t st = llm_csa_set(1U);
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: FORCE-CSA1 llm_csa_set(1) -> %u, llm_csa_get=%u",
			   (uint_t) st, (uint_t) llm_csa_get());
	}
#endif /* TOPPERS_S3_BT_FORCE_CSA1 */

	/*  BT-3診断：esp_intr_alloc()が割り当てたsource番号・CPU割込み線を
	    esp_bt_controller_enable()から戻った安全な文脈でログへ出す
	    （C3のBT_BB=source5ストームと同一sourceか照合するため）。
	    2026-07-09のmulti-source分離後は，source毎に別のCPU線が付くため
	    ここでsource→line対応も出す（判定表の前提となるesp_intr_alloc
	    登録順・割当線の実測値）。  */
	syslog(LOG_NOTICE,
		   "ble_hs_smoke: bt intr sources = [%d, %d] lines = [%u, %u] (count=%u)",
		   (int_t) esp_shim_bt_last_intr_source[0],
		   (int_t) esp_shim_bt_last_intr_source[1],
		   (unsigned) esp_shim_bt_last_intr_line[0],
		   (unsigned) esp_shim_bt_last_intr_line[1],
		   (unsigned) esp_shim_bt_intr_alloc_count);

	/*
	 *  NimBLEホストスタックを初期化（コントローラは既に起動済みなので
	 *  esp_nimble_initを使い，nimble_port_initは使わない）．
	 *  esp_nimble_initは内部でesp_nimble_hci_init（VHCIブリッジ登録・
	 *  バッファ確保）を行う．
	 */
	syslog(LOG_NOTICE, "ble_hs_smoke: esp_nimble_init (host)");
	err = esp_nimble_init();
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "ble_hs_smoke: esp_nimble_init -> %d", (int_t) err);
		return;
	}

	/*
	 *  sync/resetコールバックを登録してからホストタスクを起動する．
	 */
	ble_hs_cfg.sync_cb = on_sync;
	ble_hs_cfg.reset_cb = on_reset;

	/*
	 *  BT-5：SMP（ペアリング/ボンディング）設定．Secure Connections＋
	 *  Just Works（IO=NoInputNoOutput、MITM無し）．syscfg既定値に依存せず
	 *  アプリで明示する（esp_nimble_cfg.hの既定はKEY_DIST=0）．
	 *  key distribution：SCではLTKはECDH由来で配布不要だが，bond再利用と
	 *  IRK交換のためstock bleprph（bonding時）と同じくENC|IDを双方向に設定．
	 *  bond格納先はble_store_ram（RAM保持＝再起動で消える）．
	 */
	ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;
	ble_hs_cfg.sm_bonding = 1U;
	ble_hs_cfg.sm_mitm = 0U;
	ble_hs_cfg.sm_sc = 1U;
	ble_hs_cfg.sm_our_key_dist =
		BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
	ble_hs_cfg.sm_their_key_dist =
		BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

	/*
	 *  BT-5根本原因修正：bond store（ble_store_ram）のコールバック登録。
	 *  これを呼ばないとble_hs_cfg.store_read_cb等がNULLのままで、
	 *  ペアリング要求受信直後のble_sm_chk_store_overflow→
	 *  ble_store_util_count→ble_store_read がBLE_HS_ENOTSUPで失敗し、
	 *  SMPは即時Pairing Failed(unspecified)を返す（central側は
	 *  org.bluez.Error.AuthenticationFailed・接続はreason 0x05で切断）。
	 *  stock bleprphと同じble_store_config_init()を使う
	 *  （ble_store_ram.cはBLE_USED_IN_IDF=1で空になるため使用不可。
	 *  BLE_STORE_CONFIG_PERSIST=0なのでRAM保持＝再起動で消える）。
	 */
	ble_store_config_init();

#ifdef TOPPERS_S3_BT_VHCI_DIAG
	/*  BT-5残バグ調査：storeコールバックを観測ラッパで包む
	 *  （BLE_DEVICE_NAME定義直後の計装ブロック参照）  */
	bt5diag_real_read = ble_hs_cfg.store_read_cb;
	bt5diag_real_write = ble_hs_cfg.store_write_cb;
	bt5diag_real_delete = ble_hs_cfg.store_delete_cb;
	ble_hs_cfg.store_read_cb = bt5diag_store_read;
	ble_hs_cfg.store_write_cb = bt5diag_store_write;
	ble_hs_cfg.store_delete_cb = bt5diag_store_delete;
#endif /* TOPPERS_S3_BT_VHCI_DIAG */

	/*
	 *  GATTサービス登録（BT-4最終検証。bt4_svcs定義部のコメント参照）。
	 *  stock bleprphと同じ順序：標準GAP(0x1800)/GATT(0x1801)サービス→
	 *  自作サービスのcount_cfg/add_svcs→デバイス名設定。
	 *  ble_gatts_start()はホストsync時に自動で呼ばれるため不要。
	 */
	ble_svc_gap_init();
	ble_svc_gatt_init();
	{
		int	rc;

		rc = ble_gatts_count_cfg(bt4_svcs);
		if (rc == 0) {
			rc = ble_gatts_add_svcs(bt4_svcs);
		}
		if (rc != 0) {
			syslog(LOG_ERROR, "ble_hs_smoke: gatts svc reg rc=%d", (int_t) rc);
		}
		rc = ble_svc_gap_device_name_set(BLE_DEVICE_NAME);
		if (rc != 0) {
			syslog(LOG_ERROR, "ble_hs_smoke: gap name set rc=%d", (int_t) rc);
		}
	}

	syslog(LOG_NOTICE, "ble_hs_smoke: nimble_port_freertos_init");
	nimble_port_freertos_init(ble_host_task);

	syslog(LOG_NOTICE, "ble_hs_smoke: init done, waiting for ble_hs SYNC");

	/*
	 *  sync到達を待つ（実機観測用．UARTログでg_ble_sync_done→1，
	 *  または"ble_hs SYNC"ログを見る）．
	 */
	{
		int	retry;

		for (retry = 0; retry < 100 && g_ble_sync_done == 0U; retry++) {
			(void) tslp_tsk(100000);	/* 100ms */
		}
		if (g_ble_sync_done != 0U) {
			syslog(LOG_NOTICE, "ble_hs_smoke: Phase BT-2 milestone reached");
		}
		else {
			syslog(LOG_NOTICE, "ble_hs_smoke: no SYNC yet (check on HW)");
		}
	}

	/*
	 *  Phase BT-3観測ウィンドウ：sync直後にon_syncからstart_advertising()が
	 *  既に呼ばれている（host taskコンテキスト）．ここではble_gap_adv_start
	 *  の完了有無（g_adv_rc）とBTコントローラISR発火数（esp_shim_int_count
	 *  [BT_ISR_CPU_LINE]）の推移を10秒間・1秒刻みでUARTへ記録し，C3で
	 *  観測されたBT_BBストーム（数十万〜数百万回/秒）の有無を判定する．
	 *  正常時は数十回/秒程度のはず（C3のD-2b調査，docs/bt-shim.md参照）．
	 *  非診断ビルドの出力形式は据え置き（非回帰）。TOPPERS_S3_BT_INTR_DIAG
	 *  有効時のみ，source8/source5（線1/線2）を分離した内訳を追加出力する
	 *  （docs/s3_ble_adv_storm_agent_prompt.md §13の報告フォーマット向け）。
	 */
	{
		int			i;
		uint32_t	prev = esp_shim_int_count[BT_ISR_CPU_LINE];
		/*  BT-4調査：source5(線2)は診断フラグ非依存で常時有効な固定配線
		 *  （bt_shim.cのBT_INTR_CPU_LINE2）なので，トランポリン診断
		 *  （TOPPERS_S3_BT_INTR_DIAG，esp_bt_controller_enable付近でハング
		 *  した実績あり）を使わずに素の esp_shim_int_count[] だけで見る．  */
		uint32_t	prev2 = esp_shim_int_count[BT_ISR_CPU_LINE2];
		/*  BT-4盲点解消（常時有効）：Level-3対応後のBT割込みは線23/27
		 *  （bt_shim.cのBT_INTR_CPU_LINE3_A/_B）へ配線され，従来の線1/2の
		 *  int_countは接続中も常に0のままだった（計測点がL1時代のまま）。
		 *  esp_intr_alloc()が実際に割り当てた線（esp_shim_bt_last_intr_line[]）
		 *  のカウンタを毎秒ログする．  */
		uint32_t	li0 = esp_shim_bt_last_intr_line[0];
		uint32_t	li1 = esp_shim_bt_last_intr_line[1];
		uint32_t	prevA = esp_shim_int_count[li0];
		uint32_t	prevB = esp_shim_int_count[li1];
#ifdef TOPPERS_S3_BT_INTR_DIAG
		uint32_t	line0 = esp_shim_bt_last_intr_line[0];
		uint32_t	line1 = esp_shim_bt_last_intr_line[1];
		uint32_t	prev0 = esp_shim_int_count[line0];
		uint32_t	prev1 = esp_shim_int_count[line1];

		/*  FMP3 syslogは1コール最大6引数（t_syslog_6）．超過すると後続の
		 *  引数が未フォーマットのまま出力されるため，src0/src1を別コールに
		 *  分割する（storm源同定に必須のsrc1側を確実に出す）． */
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: BT-3 DIAG src0=%d line0=%u count=%u",
			   (int_t) esp_shim_bt_last_intr_source[0], (unsigned) line0,
			   (unsigned) prev0);
		syslog(LOG_NOTICE,
			   "ble_hs_smoke: BT-3 DIAG src1=%d line1=%u count=%u adv_rc=%d",
			   (int_t) esp_shim_bt_last_intr_source[1], (unsigned) line1,
			   (unsigned) prev1, (int_t) g_adv_rc);
#endif

		syslog(LOG_NOTICE,
			   "ble_hs_smoke: BT-3 observation start int_count[%d]=%u adv_rc=%d",
			   BT_ISR_CPU_LINE, (unsigned) prev, (int_t) g_adv_rc);

		/*
		 *  合成構成（A1_BLE_WIFI・2026-08-07）: advertising が立ってから
		 *  Wi-Fi STA を起こし、**BT と Wi-Fi を同時に動かす**。
		 *
		 *  なぜここか: coex の調停は「両方が電波を使う」ときにしか働かない。
		 *  BT 単独では coex_core_lock へ到達しないことを実機で確認済み
		 *  （非公開作業記録 20260807-p13）。
		 *  ⇒ 先に BLE を advertising まで持っていき、その状態で Wi-Fi を足す。
		 *
		 *  この呼出しは合成構成でしか有効にならない。golden の 10 構成は
		 *    TOPPERS_BLE_WIFI_COEX を定義しないので**バイト不変**である。
		 */
#ifdef TOPPERS_BLE_WIFI_COEX
		{
			extern int	wifi_coex_bringup(void);

			(void) wifi_coex_bringup();
		}
#endif
		/*  BT-4調査用に90秒へ延長（一時措置）：接続試行(t≈20〜30s付近)を
		 *  この観測window内に収め，割込みレートの推移を接続確立〜失敗まで
		 *  追跡できるようにする．通常のBT-3非回帰確認は10秒で十分（要復元）．
		 *  BT-4最終検証（長時間保持×複数サイクル）用にビルドオプション
		 *  （EXTRA_OFLAGS=-DBLE_SMOKE_OBS_SEC=420等）で延長可能にする。
		 *  既定は従来通り90秒（このループが終わると毎秒のPLL再アサートも
		 *  止まるため，実質ここが検証可能時間の上限になる点に注意）。  */
#ifndef BLE_SMOKE_OBS_SEC
#define BLE_SMOKE_OBS_SEC	90
#endif
		for (i = 0; i < BLE_SMOKE_OBS_SEC; i++) {
			uint32_t	cur;

			uint32_t	cur2;

			(void) tslp_tsk(1000000);	/* 1s */

			/*
			 *  BT-4調査（追記8）：esp_bt_controller_enable直後の一度きりの
			 *  PLL再アサートだけでは不十分と判明した——実機JTAG計測で，
			 *  起動直後は80MHz PLLで正常でも，advertising継続中に何らかの
			 *  周期的な較正（calibrate_ocode相当）で再度XTAL/2(≈20MHz)へ
			 *  落ちたまま戻らない事例を観測した（steering.md参照）。
			 *  根本の較正呼出し箇所はvendored PHY/BTブロブ内部で未特定の
			 *  ため，暫定的にこの1秒周期の観測ループで毎回re-assertし，
			 *  クロック低下が数秒以上継続する窓を作らないようにする。
			 *  esp_wifi_clock_init_pll()は冪等（既存の全アプリで起動時
			 *  呼出し実績あり）で，かつ既にconnectable advertisingへ入って
			 *  いる状態への影響は無い（レジスタの再設定のみ，タスク/
			 *  ハンドル類には触れない）。
			 *
			 *  無印ESP32(W2)：上記PLL低下ワークアラウンドはS3固有
			 *  （esp_wifi_clock_init_pllがS3周辺アドレス直叩き）のため
			 *  esp32では丸ごとスキップする（main_task冒頭のガード済み
			 *  ブロックと同じ理由）。
			 */
#ifndef TOPPERS_ESP32_LX6
			{
				extern void esp_wifi_clock_init_pll(void);
				extern int esp_clk_cpu_freq(void);
				/*  BT-4切り分け（実験G）：re-assert前の実クロックを毎秒記録。
				 *  接続失敗窓（0x3E/0x08）と20MHz低下の時間相関を見る。
				 *  期待周波数時は1行に圧縮、期待外時は強調して2回出力
				 *  （UART文字落ち対策）。  */
				int freq_before = esp_clk_cpu_freq();

#ifdef BLE_SMOKE_LMW1_REAL_CLK
				/*
				 *  LM-W-1 (b)（2026-08-11・opt-in・既定OFF・非golden）：
				 *  **実クロック**をCCOUNTとget_tim()の二源で測る。
				 *
				 *  なぜ要るか：上のfreq_beforeが使うesp_clk_cpu_freq()は
				 *  s_get_cpu_freq_mhz()*MHZ＝**設定値を返す**のであって
				 *  実測ではない（esp/bt/hal/esp_clk.c:81）。
				 *  2026-07-09のBT-4調査（steering.md §8.2）は
				 *  **「このソフトウェア申告値は信用できず、JTAGでのレジスタ
				 *  直読み／CCOUNT実測が唯一の一次情報だった」**と明記して
				 *  いるのに、以後この周期ループはずっと申告値だけを見ていた。
				 *  ⇒ 「低下0件」という観測は、**低下を検出できない計器で
				 *  0件だった**という意味しか持たない。
				 *
				 *  200ms測るとBLEの周期処理を圧迫するので20msに留める
				 *  （20MHz低下なら8倍の差になるので分解能は足りる）。
				 */
				{
					uint32_t	c0, c1, us, mhz;
					SYSTIM		s0, s1;

					(void) get_tim(&s0);
					Asm("rsr.ccount %0" : "=a"(c0));
					dly_tsk(20000);			/* 20ms */
					Asm("rsr.ccount %0" : "=a"(c1));
					(void) get_tim(&s1);
					us = (uint32_t) (s1 - s0);
					mhz = (us == 0U) ? 0U : (uint32_t) ((c1 - c0) / us);
					if (mhz != 0U
						&& (mhz + 8U < (uint32_t) TOPPERS_S3_CPU_FREQ_MHZ
							|| mhz > (uint32_t) TOPPERS_S3_CPU_FREQ_MHZ + 8U)) {
						syslog(LOG_NOTICE,
							   "ble_hs_smoke: REALCLK-DROP t=%ds meas=%uMHz expect=%dMHz",
							   i + 1, mhz, (int) TOPPERS_S3_CPU_FREQ_MHZ);
					}
					else {
						syslog(LOG_NOTICE,
							   "ble_hs_smoke: realclk t=%ds meas=%uMHz", i + 1, mhz);
					}
				}
#endif /* BLE_SMOKE_LMW1_REAL_CLK */
				/* 期待周波数はビルド時選択のTOPPERS_S3_CPU_FREQ_MHZ
				 * （80/160/240、未定義時80。periph_ctrl.c参照） */
				if (freq_before != TOPPERS_S3_CPU_FREQ_MHZ * 1000000) {
					syslog(LOG_NOTICE,
						   "ble_hs_smoke: CPUFREQ-DROP t=%ds freq=%d",
						   i + 1, freq_before);
					syslog(LOG_NOTICE,
						   "ble_hs_smoke: CPUFREQ-DROP t=%ds freq=%d (repeat)",
						   i + 1, freq_before);
				}
				else {
					syslog(LOG_NOTICE,
						   "ble_hs_smoke: cpufreq t=%ds ok%d", i + 1,
						   (int) TOPPERS_S3_CPU_FREQ_MHZ);
				}
#ifdef BLE_SMOKE_LMW1_NO_PERIODIC_REASSERT
				/*
				 *  LM-W-1 (b)：周期の再アサートを外す。これを外さないと
				 *  「1秒ごとに80/160MHzへ戻し続ける」ので、**低下が起きても
				 *  次の観測までに直ってしまい、再現するかどうかを問えない**。
				 *  起動時の1回目とcontroller_enable直後は残す（外すと
				 *  そもそも立ち上がらない／別の変数が増える）。
				 */
				{
					extern void target_fput_log(char c);
					static uint8_t	said;
					const char		*m = "[ARMCHK4] periodic pll reassert SKIPPED\n";

					if (said == 0U) {
						said = 1U;
						while (*m != '\0') {
							target_fput_log(*m++);
						}
					}
				}
#else
				esp_wifi_clock_init_pll();
#endif
			}
#endif /* !TOPPERS_ESP32_LX6 */

			/*  BT-5：接続5秒後のslave Security Request＋
			 *  subscribe中なら1秒毎にカウンタをnotify  */
			bt5_security_tick();
#ifdef BT5_EXPERIMENT_PRIV_MODE_NETWORK
			bt5_priv_override_tick();
#endif
			bt5_notify_tick();

			cur = esp_shim_int_count[BT_ISR_CPU_LINE];
			cur2 = esp_shim_int_count[BT_ISR_CPU_LINE2];
			syslog(LOG_NOTICE,
				   "ble_hs_smoke: BT-3 t=%ds int_count[%d]=%u delta/s=%u adv_rc=%d",
				   i + 1, BT_ISR_CPU_LINE, (unsigned) cur,
				   (unsigned) (cur - prev), (int_t) g_adv_rc);
			syslog(LOG_NOTICE,
				   "ble_hs_smoke: BT-3 t=%ds int_count[%d]=%u delta/s=%u",
				   i + 1, BT_ISR_CPU_LINE2, (unsigned) cur2,
				   (unsigned) (cur2 - prev2));
			syslog(LOG_NOTICE,
				   "ble_hs_smoke: BT-3 t=%ds adv_active=%u conn=%u disc=%u gapev=%u",
				   i + 1, (unsigned) g_adv_active, (unsigned) g_gap_conn_count,
				   (unsigned) g_gap_disc_count, (unsigned) g_gap_event_count);
#if defined(TOPPERS_BT_AC_INTMTX_DUMP)
			/*  AC-btshim2.md B2-5：実体化した enable/disable/free を blob が
			 *  何回呼んだか。dis_calls>0 かつ上の delta/s が 0 に張り付くなら
			 *  実体化が割込みを止めた＝回帰（AC §4）。 */
			{
				extern volatile uint32_t esp_shim_bt_ena_calls;
				extern volatile uint32_t esp_shim_bt_dis_calls;
				extern volatile uint32_t esp_shim_bt_free_calls;

				syslog_3(LOG_NOTICE,
						 "[BTAC] t? ena_calls=%u dis_calls=%u free_calls=%u",
						 (intptr_t)(unsigned) esp_shim_bt_ena_calls,
						 (intptr_t)(unsigned) esp_shim_bt_dis_calls,
						 (intptr_t)(unsigned) esp_shim_bt_free_calls);
			}
#endif
			/*  BT-5：notify状態の毎秒サマリ  */
			syslog(LOG_NOTICE,
				   "ble_hs_smoke: BT5 t=%ds ntf on=%u sent=%u fail=%u",
				   i + 1, (unsigned) g_notify_enabled,
				   (unsigned) g_notify_sent, (unsigned) g_notify_fail);
			prev = cur;
			prev2 = cur2;

			/*  L3線（実割当線23/27）の発火レート（常時有効。BT-4盲点解消）  */
			{
				uint32_t	curA = esp_shim_int_count[li0];
				uint32_t	curB = esp_shim_int_count[li1];

				syslog(LOG_NOTICE,
					   "ble_hs_smoke: L3 t=%ds d[%u]=%u d[%u]=%u",
					   i + 1, (unsigned) li0, (unsigned) (curA - prevA),
					   (unsigned) li1, (unsigned) (curB - prevB));
				prevA = curA;
				prevB = curB;
			}
#if defined(ESP_SHIM_HEAP_STATS) && defined(TOPPERS_APP_HEAP_REPORT)
			/*
			 *  BL-E-1（2026-08-07）: シムヒープの高水位。10 秒ごとに出す。
			 *  高水位は単調なので、途中で落ちても最後に出た値までは言える。
			 *  読み出し口は esp/shim/esp_shim.c（既定 OFF・golden 不変）。
			 */
			if (((i + 1) % 10) == 0) {
				extern size_t	esp_shim_heap_total(void);
				extern size_t	esp_shim_heap_peak_used(void);
				size_t			hp_total = esp_shim_heap_total();
				size_t			hp_peak  = esp_shim_heap_peak_used();

				if (hp_peak == (size_t) -1) {
					syslog(LOG_NOTICE,
						   "[SHIM-HEAP] t=%ds total=%u peak=NEVER_ALLOCATED",
						   (int_t) (i + 1), (uint_t) hp_total);
				}
				else {
					syslog(LOG_NOTICE,
						   "[SHIM-HEAP] t=%ds total=%u peak=%u minfree=%u",
						   (int_t) (i + 1), (uint_t) hp_total, (uint_t) hp_peak,
						   (uint_t) (hp_total - hp_peak));
				}
			}
#endif /* ESP_SHIM_HEAP_STATS && TOPPERS_APP_HEAP_REPORT */

#ifdef TOPPERS_BLE_WIFI_COEX
			{
				extern void	wifi_coex_report(uint32_t t_sec);
				extern void	wifi_coex_tick(void);

				wifi_coex_tick();				/* 毎秒（接続秒数を数える） */
				if (((i + 1) % 10) == 0) {		/* 10 秒ごと（氾濫させない） */
					wifi_coex_report((uint32_t) (i + 1));
				}
			}
#endif

#ifdef TOPPERS_S3_BT_L3LAT_DIAG
			/*  L3応答遅延診断：秒次のマスク窓最大・ISR実行時間・L1
			 *  ディスパッチ所要をまとめて出力し，秒次max系をリセットする。
			 *  単位は全てCCOUNTサイクル（80MHz: 12000cycle=150μs）。
			 *  FMP3 syslogは可変引数5個までのため複数行に分割。  */
			{
				uint32_t	w = l3ld_win_max, wra = l3ld_win_max_ra;
				uint32_t	i23d = l3ld_isr_dur_max[0], i23g = l3ld_isr_gap_max[0];
				uint32_t	i27d = l3ld_isr_dur_max[1], i27g = l3ld_isr_gap_max[1];
				uint32_t	l1m = l3ld_l1d_max, l1c = l3ld_l1d_cnt, l1s = l3ld_l1d_sum;

				l3ld_win_max = 0U; l3ld_win_max_ra = 0U;
				l3ld_isr_dur_max[0] = 0U; l3ld_isr_dur_max[1] = 0U;
				l3ld_isr_gap_max[0] = 0U; l3ld_isr_gap_max[1] = 0U;
				l3ld_l1d_max = 0U;

#ifdef TOPPERS_BLH6_L3ENTRY
				/*  BL-H-6: L3 入口->出口の所要（動的ISR化のコストはここに出る。
				 *  内側の i23 dmax では見えない＝計測窓の外だった）。  */
				{
					extern volatile uint32_t	blh6_l3e_max, blh6_l3e_sum, blh6_l3e_cnt;
					uint32_t					m = blh6_l3e_max;
					uint32_t					c = blh6_l3e_cnt;
					uint32_t					s2 = blh6_l3e_sum;

					blh6_l3e_max = 0U;
					syslog(LOG_NOTICE,
						   "ble_hs_smoke: BLH6 l3e t=%ds max=%u cnt=%u sum=%u",
						   i + 1, (unsigned) m, (unsigned) c, (unsigned) s2);
				}
#endif
				syslog(LOG_NOTICE,
					   "ble_hs_smoke: L3D t=%ds w=%u wra=%08x gw=%u",
					   i + 1, (unsigned) w, (unsigned) wra,
					   (unsigned) l3ld_win_gmax);
				syslog(LOG_NOTICE,
					   "ble_hs_smoke: L3D t=%ds gwra=%08x wcnt=%u",
					   i + 1, (unsigned) l3ld_win_gmax_ra, (unsigned) l3ld_win_cnt);
				syslog(LOG_NOTICE,
					   "ble_hs_smoke: L3D t=%ds h=%u/%u/%u/%u",
					   i + 1, (unsigned) l3ld_win_hist[0], (unsigned) l3ld_win_hist[1],
					   (unsigned) l3ld_win_hist[2], (unsigned) l3ld_win_hist[3]);
				syslog(LOG_NOTICE,
					   "ble_hs_smoke: L3D t=%ds h45=%u/%u",
					   i + 1, (unsigned) l3ld_win_hist[4], (unsigned) l3ld_win_hist[5]);
				syslog(LOG_NOTICE,
					   "ble_hs_smoke: L3D t=%ds i23 dmax=%u gmax=%u",
					   i + 1, (unsigned) i23d, (unsigned) i23g);
				syslog(LOG_NOTICE,
					   "ble_hs_smoke: L3D t=%ds i27 dmax=%u gmax=%u",
					   i + 1, (unsigned) i27d, (unsigned) i27g);
				syslog(LOG_NOTICE,
					   "ble_hs_smoke: L3D t=%ds l1 max=%u cnt=%u sum=%u",
					   i + 1, (unsigned) l1m, (unsigned) l1c, (unsigned) l1s);
			}
#endif /* TOPPERS_S3_BT_L3LAT_DIAG */
#ifdef TOPPERS_S3_BT_VHCI_DIAG
			/*  LM-D-3（2026-08-07）: HCI フロー制御セマフォの失敗計数。
			 *  take が失敗すると HCI コマンドは送られずに捨てられる
			 *    （esp_nimble_hci.c: rc=BLE_HS_ETIMEOUT_HCI）。
			 *  give が失敗すると次の take が待たされる。
			 *  10 秒ごとに出す（毎秒だと氾濫する）。 */
			if (((i + 1) % 10) == 0) {
				syslog(LOG_NOTICE,
					   "ble_hs_smoke: SEMDIAG t=%ds take=%u/%u give=%u/%u",
					   i + 1,
					   (unsigned) esp_shim_semdiag_take_fail,
					   (unsigned) esp_shim_semdiag_take_n,
					   (unsigned) esp_shim_semdiag_give_fail,
					   (unsigned) esp_shim_semdiag_give_n);
			}
#endif /* TOPPERS_S3_BT_VHCI_DIAG */
#ifdef TOPPERS_S3_BT_INTR_DIAG
			{
				uint32_t	cur0 = esp_shim_int_count[line0];
				uint32_t	cur1 = esp_shim_int_count[line1];

				syslog(LOG_NOTICE,
					   "ble_hs_smoke: BT-3 DIAG t=%ds "
					   "src0(line%u)=%u delta/s=%u sticky0=0x%x",
					   i + 1, (unsigned) line0, (unsigned) cur0,
					   (unsigned) (cur0 - prev0),
					   (unsigned) esp_shim_bt_intr_diag_sticky[0]);
				syslog(LOG_NOTICE,
					   "ble_hs_smoke: BT-3 DIAG t=%ds "
					   "src1(line%u)=%u delta/s=%u sticky1=0x%x",
					   i + 1, (unsigned) line1, (unsigned) cur1,
					   (unsigned) (cur1 - prev1),
					   (unsigned) esp_shim_bt_intr_diag_sticky[1]);
				prev0 = cur0;
				prev1 = cur1;
			}
#endif
		}
	}
	syslog(LOG_NOTICE, "ble_hs_smoke: done");

	/*
	 *  BT-5定常ループ（2026-07-10）：従来はここでmain_taskが終わり、
	 *  毎秒のPLL re-assert（BT-4 §8：BT較正がCPUクロックをXTAL/2へ落とす
	 *  問題のワークアラウンド）も止まるため、BLE_SMOKE_OBS_SECが実質の
	 *  検証可能時間の上限だった。BT-5からは常用イメージとして無期限に
	 *  advertising/接続/notifyを続けられるよう、1秒周期の定常ループへ
	 *  移行する（PLL re-assert＋notify送出を継続、ログは60秒毎の
	 *  ハートビート＋クロック異常時のみに抑制）。
	 */
	syslog(LOG_NOTICE, "ble_hs_smoke: BT5 steady-state loop (1s period)");
	{
		uint32_t	t = 0U;

		for (;;) {
			(void) tslp_tsk(1000000);	/* 1s */
			t++;
			/*  無印ESP32(W2)：PLL低下ワークアラウンドはS3固有のためesp32
			 *  では丸ごとスキップする（main_task冒頭・観測ループと同じ
			 *  理由）。CPUクロックはW0の240MHz PLLで固定済み。  */
#ifndef TOPPERS_ESP32_LX6
			{
				extern void esp_wifi_clock_init_pll(void);
				extern int esp_clk_cpu_freq(void);
				int		freq_before = esp_clk_cpu_freq();

				if (freq_before != TOPPERS_S3_CPU_FREQ_MHZ * 1000000) {
					syslog(LOG_NOTICE,
						   "ble_hs_smoke: BT5 CPUFREQ-DROP ss t=%us freq=%d",
						   (unsigned) t, freq_before);
				}
#ifndef BLE_SMOKE_LMW1_NO_PERIODIC_REASSERT
				esp_wifi_clock_init_pll();
#endif
			}
#endif /* !TOPPERS_ESP32_LX6 */
			bt5_security_tick();
#ifdef BT5_EXPERIMENT_PRIV_MODE_NETWORK
			bt5_priv_override_tick();
#endif
			bt5_notify_tick();
			if ((t % 60U) == 0U) {
				syslog(LOG_NOTICE,
					   "ble_hs_smoke: BT5 ss t=%us conn=%u disc=%u ntf=%u/%u",
					   (unsigned) t, (unsigned) g_gap_conn_count,
					   (unsigned) g_gap_disc_count,
					   (unsigned) g_notify_sent, (unsigned) g_notify_fail);
			}
		}
	}
}

/*
 *  ============================================================================
 *  段16（2026-08-05）: コア1 のアプリタスク（射程 (i) 共存）
 *  ============================================================================
 *  AC: 非公開作業記録/20260805-dcre-stage16-blob-smp/AC.md
 *
 *  段13 は同じ (i) を `seam-s3-m5` で取ったが、あれは **blob の無い構成**だった。
 *  本タスクは **BT コントローラと NimBLE ホストが走っている隣**で回る。
 *
 *  役割は 4 つ:
 *   (1) **コア1 が実際に走っている直接証拠**を出す（`rsr.prid` の生値。
 *       「起動したはず」にしない＝判定 2）。
 *   (2)(3) **シムのヒープ**を 2 経路から触る——**これが blob が実際に使う
 *       ヒープ**であり、段12＋段15 のロックの対象である。blob 構成で
 *       (i) を主張するなら、ここを触らずには言えない。
 *   (4) パターンを書いて読み返し、**壊れたら数える**（判定 3）。
 *
 *  **本構成の `malloc` は newlib ではない**（R-3 の実測で判明）:
 *    `esp/shim/esp_shim_libc.c:45` が `malloc`→`esp_shim_malloc`、
 *    `free`→`esp_shim_free` へ写している（逆アセンブルで確認）。
 *    ⇒ 下の 2 つのループは**同じヒープ**を叩く（経路が違うだけ）。
 *    ⇒ 段10 の `__wrap___malloc_lock` は本構成の ELF に**存在しない**——
 *      newlib の `_malloc_r` が呼ばれないので**未参照として捨てられる**。
 *      これは欠落ではない。当初 `(2)` を「newlib 側」と書いていたのは
 *      **誤り**だったので訂正した（段16 の実測による）。
 *
 *  シム側を**小さく・即解放**にしている理由: `ESP_SHIM_HEAP_SIZE` は blob が
 *    使う本番のヒープである。ここを食い潰すと「SMP で壊れた」のか
 *    「私がヒープを食った」のか**分離できなくなる**。ゆえに 2 ブロック・
 *    64B 以下・毎周回で解放し、**枯渇したら数えて先へ進む**（止めない）。
 */
#if TNUM_PRCID >= 2

#include <stdlib.h>				/* 段16: newlib malloc/free */

#define C1_ROUNDS	3000U		/* 段12 の前例: 実機 200 周では足りず 3000 周で壊れた */
/*
 *  寸法は**1 回目の実測で決め直した**（段16 の測定事故 1）。
 *  初版は 6 ブロック×最大 192B を保持したまま確保していたが、本構成の
 *  `malloc` は `esp_shim_malloc` に写る（上記）ので、**BLE スタックの初期化と
 *  同じ 124KB ヒープを奪い合って `free=0` まで食い潰した**
 *  （実機ログ `hw-smp2-fix.log`: `esp_shim: malloc(61) failed (free=0)`）。
 *  ⇒ 「SMP で壊れた」のではなく**私がヒープを食った**。AC 冒頭で自分が
 *    警告した交絡を、自分で踏んだ。
 *
 *  対処は 2 つ:
 *   (a) **blob の初期化が終わるまで触らない**（下の `C1_WARMUP_US`）。
 *   (b) **同時保持量を落とす**（3×最大 64B ＝ 最大 192B。旧 1,152B から）。
 *  競合密度は**回数**で決まる（3000 周 × 5 操作 = 15,000 回）ので、
 *    寸法を落としても NC の成立性は損なわれない。
 */
#define C1_WARMUP_US	20000000U	/* 20s。1 コア基準線は 31s 走って adv_active=1 */
#define C1_NBLK		3U
#define C1_MINSZ	16U
#define C1_MAXSZ	64U
#define C1_SHIM_NBLK	2U
#define C1_SHIM_SZ		32U

static volatile uint32_t	c1_prid;
static volatile uint_t		c1_round;
static volatile uint_t		c1_alloc;
static volatile uint_t		c1_null;
static volatile uint_t		c1_corrupt;
static volatile uint_t		c1_shim_alloc;
static volatile uint_t		c1_shim_null;
static volatile uint_t		c1_shim_corrupt;
static volatile uint_t		c1_done;

void
core1_task(EXINF exinf)
{
	uint_t		r, i;
	uint32_t	lcg = 0x2468ACE0U;
	void		*p[C1_NBLK];
	size_t		sz[C1_NBLK];
	void		*sp[C1_SHIM_NBLK];

	(void) exinf;

	/*  (1) 自分がどのコアで走っているかを**ハードから**読む  */
	Asm("rsr.prid %0" : "=a"(c1_prid));
	syslog_1(LOG_NOTICE, "SMP16 core1 start: prid=0x%08x", (int_t) c1_prid);

	/*
	 *  blob の初期化が終わるまでヒープを触らない（上記の測定事故 1）。
	 *  ここで待たないと、BLE スタックの初期化確保と奪い合って `free=0` になり、
	 *  「SMP の欠陥」と「私のヒープ食い」が分離できなくなる。
	 */
	(void) tslp_tsk(C1_WARMUP_US);
	syslog_0(LOG_NOTICE, "SMP16 core1 warmup done; start hammering heap");

	for (r = 0U; r < C1_ROUNDS; r++) {
		/*  (2) malloc/free 経由（本構成では esp_shim_malloc へ写る）  */
		for (i = 0U; i < C1_NBLK; i++) {
			lcg = (lcg * 1103515245U) + 12345U;
			sz[i] = C1_MINSZ + (size_t)((lcg >> 16) % (C1_MAXSZ - C1_MINSZ));
			p[i] = malloc(sz[i]);
			if (p[i] == NULL) {
				c1_null++;
			}
			else {
				c1_alloc++;
				(void) memset(p[i], 0xC1, sz[i]);
			}
		}
		/*  全部確保してから読み返す（重なりを検出する）  */
		for (i = 0U; i < C1_NBLK; i++) {
			if (p[i] != NULL) {
				const uint8_t	*q = (const uint8_t *) p[i];
				size_t			k;

				for (k = 0U; k < sz[i]; k++) {
					if (q[k] != 0xC1U) {
						c1_corrupt++;
						break;
					}
				}
				free(p[i]);
			}
		}

		/*  (3) esp_shim_malloc 直呼び（同じヒープ・別経路）。小さく・即解放  */
		for (i = 0U; i < C1_SHIM_NBLK; i++) {
			sp[i] = esp_shim_malloc(C1_SHIM_SZ);
			if (sp[i] == NULL) {
				c1_shim_null++;
			}
			else {
				c1_shim_alloc++;
				(void) memset(sp[i], 0xD1, C1_SHIM_SZ);
			}
		}
		for (i = 0U; i < C1_SHIM_NBLK; i++) {
			if (sp[i] != NULL) {
				const uint8_t	*q = (const uint8_t *) sp[i];
				size_t			k;

				for (k = 0U; k < C1_SHIM_SZ; k++) {
					if (q[k] != 0xD1U) {
						c1_shim_corrupt++;
						break;
					}
				}
				esp_shim_free(sp[i]);
			}
		}

		c1_round = r + 1U;
		if (((r + 1U) % 500U) == 0U) {
			syslog_2(LOG_NOTICE, "SMP16 core1 hb round=%d alloc=%d",
					 (int_t)(r + 1U), (int_t) c1_alloc);
		}
	}

	c1_done = 1U;
	syslog_3(LOG_NOTICE, "SMP16 core1 viaMalloc: alloc=%d null=%d corrupt=%d",
			 (int_t) c1_alloc, (int_t) c1_null, (int_t) c1_corrupt);
	syslog_3(LOG_NOTICE, "SMP16 core1 viaShim: alloc=%d null=%d corrupt=%d",
			 (int_t) c1_shim_alloc, (int_t) c1_shim_null, (int_t) c1_shim_corrupt);
	/*  null は判定に入れない——シム側の枯渇は「食い過ぎ」であって競合ではない  */
	syslog_2(LOG_NOTICE, "SMP16 CORE1_RESULT %s round=%d",
			 ((c1_corrupt == 0U) && (c1_shim_corrupt == 0U) && (c1_null == 0U))
				 ? "PASS" : "FAIL",
			 (int_t) c1_round);

	(void) slp_tsk();
}
#endif /* TNUM_PRCID >= 2 */
