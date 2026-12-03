/*
 *  BT Classic(BR/EDR)：SPPプロファイル・スモークテスト
 *  （無印ESP32/LX6、W3ミッション④の実機到達目標）。
 *
 *  bt_classic_bluedroid_smoke.c（②到達済み：esp_bluedroid_init()→
 *  esp_bluedroid_enable()完走を確認）の続き。BlueDroidホストが
 *  ENABLED状態になった後、esp_spp_register_callback()→
 *  esp_spp_enhanced_init()→（コールバックのESP_SPP_INIT_EVTを受けて）
 *  esp_spp_start_srv()でRFCOMM SPPサーバを起動する。
 *
 *  design.md W3完了条件：「BT Classic SPPで、ホスト（PC等）とRFCOMMシリアル
 *  の双方向データ疎通を1回以上実証」。本アプリはESP_SPP_MODE_CB（コール
 *  バックモード、design.mdの想定どおりesp_spp_write/受信コールバック）で
 *  動作し、受信したデータをそのままesp_spp_write()でエコーバックする
 *  ことで双方向疎通を実証する（ホスト側のrfcommターミナルで送信した文字列が
 *  そのまま返ってくることを目視確認する運用を想定）。
 *
 *  MVPスコープ（design.md「最小スコープ」方針）：
 *    - SSP（Secure Simple Pairing）はJust Works、認証・暗号化は要求しない
 *      （esp_spp_start_srv()のsec_mask=ESP_SPP_SEC_NONE）。
 *    - サーバは1本のみ（local_scn=0=任意チャネル割当）、role=SLAVE
 *      （ホストPCからの接続を受け付ける、本機から発信はしない）。
 *    - VFS（ファイルディスクリプタ経由read/write）は使わない
 *      （esp_vfs.hはコンパイル専用スタブ、実体未実装）。
 */
#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include "bt_classic_spp_smoke.h"

#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_spp_api.h"
#include "esp_shim.h"

/*
 *  W3④診断計装（同期マーカ）：target_fput_log()はポーリングUART0の
 *  低レベル同期出力（バナー出力と同じ経路。logtaskを経由しないため
 *  logtask starvation/syslogリングオーバーフローで隠れない）。
 *  esp_bluedroid_init/enableのどこで実行が止まるかを確定するため、
 *  各チェックポイントを<<Kn>>で同期出力する。app内のみの変更（非回帰）。
 */
extern void target_fput_log(char c);

static void
dbg_mark(const char *s)
{
	while (*s != '\0') {
		target_fput_log(*s++);
	}
}

/*  現在オープン中のSPP接続ハンドル（0=無し）。本スモークテストは
 *  同時1接続のみを想定する単純な実装（複数接続の管理はSPP MVPの
 *  スコープ外、design.md「最小スコープ」方針）。 */
static volatile uint32_t	g_spp_handle;

/*
 *  GAPコールバック（BR/EDR認証・SSPペアリングの可視化と自動許可）。
 *  esp_spp_start_srv()のsec_mask=ESP_SPP_SEC_NONEでも、ホスト(PC/スマホ)側が
 *  接続時にSSP(Secure Simple Pairing)を開始する場合があり、ESP側が何も応答
 *  しないとペアリングが停止してRFCOMMまで到達しない（かつESP側ログが無いと
 *  盲目になる）。本ハンドラで認証系イベントをすべてログし、確認要求
 *  (CFM_REQ)は自動許可、レガシPIN要求は"1234"で応答する。IO capabilityは
 *  NoInputNoOutput（Just Works、下のset_security_param）に設定する。
 *  ※BTアドレスはログ4バイト以下にマスク（鍵/アドレス秘匿方針）。 */
static void
bt_classic_gap_cb(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param)
{
	switch (event) {
	case ESP_BT_GAP_AUTH_CMPL_EVT:
		syslog(LOG_NOTICE, "bt_spp: GAP AUTH_CMPL stat=%d (peer ..%02x:%02x)",
			   (int_t) param->auth_cmpl.stat,
			   (unsigned) param->auth_cmpl.bda[4],
			   (unsigned) param->auth_cmpl.bda[5]);
		break;

	case ESP_BT_GAP_CFM_REQ_EVT:
		syslog(LOG_NOTICE, "bt_spp: GAP CFM_REQ num=%u -> auto-accept",
			   (unsigned) param->cfm_req.num_val);
		esp_bt_gap_ssp_confirm_reply(param->cfm_req.bda, true);
		break;

	case ESP_BT_GAP_KEY_NOTIF_EVT:
		syslog(LOG_NOTICE, "bt_spp: GAP KEY_NOTIF (passkey shown on peer)");
		break;

	case ESP_BT_GAP_PIN_REQ_EVT:
		syslog(LOG_NOTICE, "bt_spp: GAP PIN_REQ min16=%d -> reply 1234",
			   (int_t) param->pin_req.min_16_digit);
		{
			esp_bt_pin_code_t	pin = { '1', '2', '3', '4' };
			esp_bt_gap_pin_reply(param->pin_req.bda, true, 4, pin);
		}
		break;

	default:
		syslog(LOG_NOTICE, "bt_spp: GAP event=%d", (int_t) event);
		break;
	}
}

static void
bt_classic_spp_cb(esp_spp_cb_event_t event, esp_spp_cb_param_t *param)
{
	switch (event) {
	case ESP_SPP_INIT_EVT:
		dbg_mark("<<CB SPP_INIT_EVT>>\r\n");
		syslog(LOG_NOTICE, "bt_spp: SPP_INIT_EVT status=%d", (int_t) param->init.status);
		if (param->init.status == ESP_SPP_SUCCESS) {
			esp_err_t	err;

			err = esp_spp_start_srv(ESP_SPP_SEC_NONE, ESP_SPP_ROLE_SLAVE, 0,
									 "FMP3-SPP");
			syslog(LOG_NOTICE, "bt_spp: esp_spp_start_srv -> %d", (int_t) err);
		}
		break;

	case ESP_SPP_START_EVT:
		dbg_mark("<<CB SPP_START_EVT>>\r\n");
		syslog(LOG_NOTICE, "bt_spp: SPP_START_EVT status=%d scn=%d handle=%u",
			   (int_t) param->start.status, (int_t) param->start.scn,
			   (unsigned) param->start.handle);
		if (param->start.status == ESP_SPP_SUCCESS) {
			esp_err_t	gerr;

			/*
			 *  discoverable/connectable化（AC-W3の前提）：
			 *  esp_spp_start_srv()成功だけではホストから見えない。標準の
			 *  BlueDroid SPPアクセプタと同様、SPPサーバ起動完了(START_EVT)で
			 *  GAPのデバイス名とスキャンモードを設定してはじめてホスト
			 *  （スマホ等）から発見・接続できるようになる。
			 *  device_nameはホストの一覧に表示される名前（SPPサービス名
			 *  "FMP3-SPP"とは別物）。
			 */
			gerr = esp_bt_gap_set_device_name("FMP3-SPP");
			syslog(LOG_NOTICE, "bt_spp: esp_bt_gap_set_device_name -> %d",
				   (int_t) gerr);
			gerr = esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE,
											ESP_BT_GENERAL_DISCOVERABLE);
			syslog(LOG_NOTICE, "bt_spp: esp_bt_gap_set_scan_mode -> %d",
				   (int_t) gerr);
			syslog(LOG_NOTICE,
				   "bt_spp: W3 (4) SERVER STARTED - discoverable/connectable, "
				   "waiting for RFCOMM connection");
		}
		break;

	case ESP_SPP_SRV_OPEN_EVT:
		g_spp_handle = param->srv_open.handle;
		syslog(LOG_NOTICE, "bt_spp: SPP_SRV_OPEN_EVT status=%d handle=%u",
			   (int_t) param->srv_open.status, (unsigned) g_spp_handle);
		syslog(LOG_NOTICE,
			   "bt_spp: W3 (4) MILESTONE REACHED - RFCOMM connection established "
			   "(handle=%u)", (unsigned) g_spp_handle);
		break;

	case ESP_SPP_DATA_IND_EVT:
		syslog(LOG_NOTICE, "bt_spp: SPP_DATA_IND_EVT handle=%u len=%u",
			   (unsigned) param->data_ind.handle, (unsigned) param->data_ind.len);
		/*
		 *  受信データをそのままエコーバックする（W3完了条件：双方向データ
		 *  疎通の実証）。esp_spp_write()はESP_SPP_MODE_CB専用API。
		 */
		if (param->data_ind.len > 0U && param->data_ind.data != NULL) {
			esp_err_t	err;

			err = esp_spp_write(param->data_ind.handle,
								 (int) param->data_ind.len, param->data_ind.data);
			syslog(LOG_NOTICE, "bt_spp: echo esp_spp_write(len=%u) -> %d",
				   (unsigned) param->data_ind.len, (int_t) err);
		}
		break;

	case ESP_SPP_WRITE_EVT:
		syslog(LOG_NOTICE, "bt_spp: SPP_WRITE_EVT status=%d len=%d cong=%d",
			   (int_t) param->write.status, param->write.len,
			   (int_t) param->write.cong);
		if (param->write.status == ESP_SPP_SUCCESS) {
			syslog(LOG_NOTICE,
				   "bt_spp: W3 (4) MILESTONE REACHED - echo write completed "
				   "(bidirectional RFCOMM data confirmed)");
		}
		break;

	case ESP_SPP_CONG_EVT:
		syslog(LOG_NOTICE, "bt_spp: SPP_CONG_EVT handle=%u cong=%d",
			   (unsigned) param->cong.handle, (int_t) param->cong.cong);
		break;

	case ESP_SPP_CLOSE_EVT:
		syslog(LOG_NOTICE, "bt_spp: SPP_CLOSE_EVT handle=%u async=%d",
			   (unsigned) param->close.handle, (int_t) param->close.async);
		if (param->close.handle == g_spp_handle) {
			g_spp_handle = 0U;
		}
		break;

	case ESP_SPP_SRV_STOP_EVT:
		syslog(LOG_NOTICE, "bt_spp: SPP_SRV_STOP_EVT status=%d scn=%d",
			   (int_t) param->srv_stop.status, (int_t) param->srv_stop.scn);
		break;

	default:
		syslog(LOG_NOTICE, "bt_spp: event=%d (unhandled)", (int_t) event);
		break;
	}
}

void
main_task(EXINF exinf)
{
	esp_bt_controller_config_t	cfg;
	esp_err_t					err;
	esp_bluedroid_status_t		status;
	esp_spp_cfg_t				spp_cfg;
	int							retry;

	(void) exinf;

	esp_shim_initialize();
	esp_shim_coex_adapter_register();

	/*  無印ESP32必須：BTベースバンド／MACのクロック有効化＋リセット解除
	 *  （esp_shim_bt_clock_init()のTOPPERS_ESP32_LX6分岐）。
	 *  controller_initより前に呼ぶこと。 */
	esp_shim_bt_clock_init();

	syslog(LOG_NOTICE, "bt_spp: esp_bt_controller_init (CLASSIC_BT)");

	memset(&cfg, 0, sizeof(cfg));
	cfg.controller_task_stack_size = ESP_TASK_BT_CONTROLLER_STACK;
	cfg.controller_task_prio = ESP_TASK_BT_CONTROLLER_PRIO;
	cfg.hci_uart_no = 1;
	cfg.hci_uart_baudrate = 921600;
	cfg.scan_duplicate_mode = 0;
	cfg.scan_duplicate_type = 0;
	cfg.normal_adv_size = 100;
	cfg.mesh_adv_size = 0;
	cfg.send_adv_reserved_size = 0;
	cfg.controller_debug_flag = 0;
	cfg.mode = ESP_BT_MODE_CLASSIC_BT;	/* レビュー方針：CLASSIC_BT単独 */
	cfg.ble_max_conn = 0;
	cfg.bt_max_acl_conn = 1;
	cfg.bt_sco_datapath = 0;
	cfg.auto_latency = false;
	cfg.bt_legacy_auth_vs_evt = true;
	cfg.bt_max_sync_conn = 0;
	cfg.ble_sca = 1;
	cfg.pcm_role = 0;
	cfg.pcm_polar = 0;
	cfg.pcm_fsyncshp = 0;
	cfg.hli = false;
	cfg.enc_key_sz_min = 7;
	cfg.dup_list_refresh_period = 0;
	cfg.ble_scan_backoff = false;
	cfg.ble_llcp_disc_flag = 0;
	cfg.ble_aa_check = false;
	cfg.ble_chan_ass_en = 1;
	cfg.ble_ping_en = 1;
	cfg.magic = ESP_BT_CONTROLLER_CONFIG_MAGIC_VAL;

	dbg_mark("\r\n<<K1 before ctrl_init>>\r\n");
	err = esp_bt_controller_init(&cfg);
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_spp: esp_bt_controller_init -> %d", (int_t) err);
		return;
	}
	dbg_mark("<<K2 ctrl_init ret>>\r\n");

	syslog(LOG_NOTICE, "bt_spp: esp_bt_controller_enable(CLASSIC_BT)");
	err = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_spp: esp_bt_controller_enable -> %d", (int_t) err);
		return;
	}
	dbg_mark("<<K3 ctrl_enable ret>>\r\n");

	/*
	 *  W3④：VHCIコールバックはBlueDroidのhci_hal(hal_open→
	 *  hci_host_register_callback)が唯一の登録者でなければならない。
	 *  コントローラのVHCIは登録スロットが1つのみで、ここでアプリが
	 *  esp_vhci_host_register_callbackを先に呼ぶと、後段のBlueDroidの
	 *  登録が失敗し hci_start_up()→bte_main_enableが「Start HCI Host
	 *  Layer Failure」で停止する（＝esp_bluedroid_init永久ハング）。
	 *  よって旧・③↔④切り分けプローブ（enable直後register）は削除した。 */

	syslog(LOG_NOTICE, "bt_spp: esp_bluedroid_init()");
	dbg_mark("<<K4 before bluedroid_init>>\r\n");
	err = esp_bluedroid_init();
	dbg_mark("<<K5 bluedroid_init RET>>\r\n");
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_spp: esp_bluedroid_init -> %d", (int_t) err);
		return;
	}

	syslog(LOG_NOTICE, "bt_spp: esp_bluedroid_enable()");
	dbg_mark("<<K6 before bluedroid_enable>>\r\n");
	err = esp_bluedroid_enable();
	dbg_mark("<<K7 bluedroid_enable RET>>\r\n");
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_spp: esp_bluedroid_enable -> %d", (int_t) err);
		status = esp_bluedroid_get_status();
		syslog(LOG_NOTICE, "bt_spp: status after enable failure = %d", (int_t) status);
		return;
	}

	for (retry = 0; retry < 20; retry++) {
		status = esp_bluedroid_get_status();
		if (status == ESP_BLUEDROID_STATUS_ENABLED) {
			break;
		}
		(void) tslp_tsk(100000);	/* 100ms */
	}

	status = esp_bluedroid_get_status();
	if (status != ESP_BLUEDROID_STATUS_ENABLED) {
		syslog(LOG_ERROR, "bt_spp: FAILED - bluedroid status=%d (expected ENABLED=%d)",
			   (int_t) status, (int_t) ESP_BLUEDROID_STATUS_ENABLED);
		return;
	}
	dbg_mark("<<K8 bluedroid ENABLED>>\r\n");
	syslog(LOG_NOTICE, "bt_spp: bluedroid ENABLED, proceeding to SPP init");
	/*  RAM予算の実測（AC-W3の壁＝内蔵DRAMヒープ）：BlueDroid enable後の
	 *  esp_shimヒープ（96KB）の空きを記録する。SPP init前後の差分と最小空き
	 *  ブロックが実行時RAM余裕の指標。 */
	syslog(LOG_NOTICE, "bt_spp: heap free after bluedroid enable = %u B (largest=%u B)",
		   (unsigned) esp_shim_heap_free_size(),
		   (unsigned) esp_shim_heap_largest_free_block());

	/*
	 *  GAPコールバック登録＋IO capability=NoInputNoOutput（Just Works）。
	 *  ホスト接続時のSSPペアリングをESP側で自動処理し、盲目を避ける
	 *  （AC-W3ワンパス完走のため）。SPP init前に設定する。
	 */
	err = esp_bt_gap_register_callback(bt_classic_gap_cb);
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_spp: esp_bt_gap_register_callback -> %d", (int_t) err);
		return;
	}
	{
		esp_bt_io_cap_t	iocap = ESP_BT_IO_CAP_NONE;
		err = esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &iocap,
											sizeof(iocap));
		syslog(LOG_NOTICE, "bt_spp: set_security_param(IOCAP_NONE) -> %d",
			   (int_t) err);
	}

	/*
	 *  ここがbt_classic_bluedroid_smoke.cとの分岐点：SPPプロファイルを
	 *  登録・初期化する。esp_spp_start_srv()はコールバックの
	 *  ESP_SPP_INIT_EVT受信後に呼ぶ設計（esp_spp_api.hのコメント参照）。
	 */
	err = esp_spp_register_callback(bt_classic_spp_cb);
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_spp: esp_spp_register_callback -> %d", (int_t) err);
		return;
	}

	memset(&spp_cfg, 0, sizeof(spp_cfg));
	spp_cfg.mode = ESP_SPP_MODE_CB;
	spp_cfg.enable_l2cap_ertm = true;
	spp_cfg.tx_buffer_size = ESP_SPP_MIN_TX_BUFFER_SIZE;	/* CBモードでは未使用だが
														 	   VFS専用フィールドの
														 	   ドキュメント通り最小値 */

	dbg_mark("<<K9 before spp_enhanced_init>>\r\n");
	syslog(LOG_NOTICE, "bt_spp: esp_spp_enhanced_init()");
	err = esp_spp_enhanced_init(&spp_cfg);
	dbg_mark("<<KA spp_enhanced_init RET>>\r\n");
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_spp: esp_spp_enhanced_init -> %d", (int_t) err);
		return;
	}
	syslog(LOG_NOTICE, "bt_spp: heap free after spp_enhanced_init = %u B (largest=%u B)",
		   (unsigned) esp_shim_heap_free_size(),
		   (unsigned) esp_shim_heap_largest_free_block());

	/*
	 *  以降のSPPサーバ起動・接続受付・データ送受信はすべて
	 *  bt_classic_spp_cb()（BTCタスクのコンテキストから呼ばれる）が
	 *  非同期に駆動する。main_taskはハートビートログのみ出し続ける。
	 */
	dbg_mark("<<KB main loop entered - all sync calls returned>>\r\n");
	for (;;) {
		(void) tslp_tsk(5000000);	/* 5秒毎 */
		dbg_mark("<<KH hb>>\r\n");
		syslog(LOG_NOTICE, "bt_spp: heartbeat (spp_handle=%u)", (unsigned) g_spp_handle);
	}
}
