/*
 *  BT Classic(BR/EDR)：BlueDroidホスト静的統合スモークテスト
 *  （無印ESP32/LX6、W3ミッション②の実機到達目標）。
 *
 *  bt_classic_ctrl_smoke.c（③到達済み：コントローラ単体でCLASSIC_BT
 *  モード有効化＋VHCI経由HCI Reset往復を確認）の続き。本ファイルは
 *  esp_vhci_host_*を自前で叩く代わりに、コントローラ有効化後
 *  esp_bluedroid_init()→esp_bluedroid_enable()を呼び、BlueDroidホスト
 *  （hci_hal_h4.c経由でesp_vhci_host_*を自動的に使う）が正常に立ち上がる
 *  ことを確認する。②の完了条件＝esp_bluedroid_enable()がESP_OKで完走し、
 *  esp_bluedroid_get_status()がESP_BLUEDROID_STATUS_ENABLEDになること。
 */
#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include "bt_classic_bluedroid_smoke.h"

#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_shim.h"

void
main_task(EXINF exinf)
{
	esp_bt_controller_config_t	cfg;
	esp_err_t					err;
	esp_bluedroid_status_t		status;
	int							retry;

	(void) exinf;

	esp_shim_initialize();
	esp_shim_coex_adapter_register();

	/*  無印ESP32必須：BTベースバンド／MACのクロック有効化＋リセット解除
	 *  （esp_shim_bt_clock_init()のTOPPERS_ESP32_LX6分岐）。
	 *  controller_initより前に呼ぶこと。 */
	esp_shim_bt_clock_init();

	syslog(LOG_NOTICE, "bt_bluedroid: esp_bt_controller_init (CLASSIC_BT)");

	/*
	 *  bt_classic_ctrl_smoke.cと同じ設定（レビュー方針：CLASSIC_BT単独，
	 *  SPP MVP前提のパラメータ）。
	 */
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

	err = esp_bt_controller_init(&cfg);
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_bluedroid: esp_bt_controller_init -> %d", (int_t) err);
		return;
	}

	syslog(LOG_NOTICE, "bt_bluedroid: esp_bt_controller_enable(CLASSIC_BT)");
	err = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_bluedroid: esp_bt_controller_enable -> %d", (int_t) err);
		return;
	}

	/*
	 *  ここがbt_classic_ctrl_smoke.cとの分岐点：esp_vhci_host_register_
	 *  callback()を自前で呼ばず、BlueDroidホストに委ねる
	 *  （hci_hal_h4.cのhal_open()が内部でhci_host_register_callback()→
	 *  esp_vhci_host_register_callback()を呼ぶ）。
	 */
	syslog(LOG_NOTICE, "bt_bluedroid: esp_bluedroid_init()");
	err = esp_bluedroid_init();
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_bluedroid: esp_bluedroid_init -> %d", (int_t) err);
		return;
	}

	syslog(LOG_NOTICE, "bt_bluedroid: esp_bluedroid_enable()");
	err = esp_bluedroid_enable();
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_bluedroid: esp_bluedroid_enable -> %d", (int_t) err);
		/*  失敗しても状態は見ておく（部分的にどこまで進んだか診断用） */
		status = esp_bluedroid_get_status();
		syslog(LOG_NOTICE, "bt_bluedroid: status after enable failure = %d", (int_t) status);
		return;
	}

	/*  esp_bluedroid_enable()はbtc_transfer_context経由でBTCタスクへ
	 *  依頼しfuture_await()で完了を待つ同期API。ここに到達した時点で
	 *  ESP_OKならBTU/BTCタスク起動含め完了しているはずだが、念のため
	 *  status確認と少し待ってから最終ログを出す。 */
	for (retry = 0; retry < 20; retry++) {
		status = esp_bluedroid_get_status();
		if (status == ESP_BLUEDROID_STATUS_ENABLED) {
			break;
		}
		(void) tslp_tsk(100000);	/* 100ms */
	}

	status = esp_bluedroid_get_status();
	if (status == ESP_BLUEDROID_STATUS_ENABLED) {
		syslog(LOG_NOTICE,
			   "bt_bluedroid: W3 (2) MILESTONE REACHED - "
			   "esp_bluedroid_init/enable completed (status=ENABLED)");
	}
	else {
		syslog(LOG_ERROR, "bt_bluedroid: FAILED - status=%d (expected ENABLED=%d)",
			   (int_t) status, (int_t) ESP_BLUEDROID_STATUS_ENABLED);
	}
	syslog(LOG_NOTICE, "bt_bluedroid: done");
}
