/*
 *  BT Classic(BR/EDR)コントローラ起動＋VHCIループバックのスモークテスト
 *  （無印ESP32/LX6、W3ミッションの前倒しチェックポイント）
 *
 *  非公開作業記録/20260714-esp32-classic-wifi-bt/ のW3(BT Classic/SPP)は
 *  ①esp_timer実装 → ②esp_bluedroid_init/enable完走 → ③RAM実測
 *  の順で進める方針だが、②の下請けである「コントローラをCLASSIC_BT単独
 *  モードで有効化できるか」はW2(BLE)がまだ検証未了のLX6上での**独立した
 *  未知数**（BLEでの実績がそのままBR/EDRモードに転用できる保証は無い＝
 *  esp_bt_controller_config_tのmode切替、patch_apply()のBR/EDR分岐、
 *  BR/EDR用RAM領域(SOC_MEM_BT_EM_BREDR_*)の確保など）。そこで本ファイルは
 *  BlueDroidホストに触れる前に、esp_bt_controller_init/enable単体を
 *  CLASSIC_BTモードで検証する（bt_smoke.c=BLE版と対をなす最小テスト）。
 *
 *  esp32のesp_bt_controller_config_t（controller/esp32/../include/esp32/
 *  esp_bt.h）はS3系（esp32c3/esp32s3共通ヘッダ）と構造体レイアウトが
 *  異なる（フィールド名がbluetooth_modeでなくmode、ble_hw_cca_check等の
 *  BLE専用フィールドが無い、bt_max_acl_conn/bt_max_sync_conn等BR/EDR
 *  専用フィールドがある）ため、BT_CONTROLLER_INIT_CONFIG_DEFAULT()
 *  マクロ（menuconfig依存）は使わず全フィールドを直接埋める
 *  （bt_smoke.cと同じ方針）。
 */
#include <kernel.h>
#include <t_syslog.h>
#include <string.h>
#include "bt_classic_ctrl_smoke.h"

#include "esp_bt.h"
#include "esp_shim.h"

/*  W3④③↔④切り分け用の同期マーカ（logtask非経由・取りこぼし無し）。  */
extern void target_fput_log(char c);
static void ctrl_dbg(const char *s) { while (*s != '\0') { target_fput_log(*s++); } }

static volatile bool_t	hci_reset_done;

static void
vhci_notify_host_send_available(void)
{
	/*  何もしない（送信は本デモでは1回のみ）  */
}

static int
vhci_notify_host_recv(uint8_t *data, uint16_t len)
{
	int	i;

	syslog(LOG_NOTICE, "bt_classic_ctrl: VHCI recv %d bytes", (int_t) len);
	for (i = 0; i < (int) len && i < 16; i++) {
		syslog(LOG_NOTICE, "bt_classic_ctrl:   [%d] = 0x%02x", i, (int_t) data[i]);
	}
	if (len >= 2 && data[0] == 0x04 && data[1] == 0x0E) {
		syslog(LOG_NOTICE,
			   "bt_classic_ctrl: HCI Command Complete received -> "
			   "controller alive (CLASSIC_BT mode), VHCI loopback OK");
		hci_reset_done = true;
	}
	return(0);
}

static const esp_vhci_host_callback_t	vhci_cb = {
	.notify_host_send_available = vhci_notify_host_send_available,
	.notify_host_recv = vhci_notify_host_recv,
};

void
main_task(EXINF exinf)
{
	esp_bt_controller_config_t	cfg;
	esp_err_t					err;
	uint8_t						hci_reset[4] = { 0x01, 0x03, 0x0C, 0x00 };
	int							retry;

	(void) exinf;

	esp_shim_initialize();
	esp_shim_coex_adapter_register();

	/*  無印ESP32必須：BTベースバンド／MACのクロック有効化＋リセット解除
	 *  （esp_shim_bt_clock_init()のTOPPERS_ESP32_LX6分岐、W2で確立済み）。
	 *  controller_initより前に呼ぶこと。CPU 240MHz化はW0で完了済み。 */
	esp_shim_bt_clock_init();

	syslog(LOG_NOTICE, "bt_classic_ctrl: esp_bt_controller_init (CLASSIC_BT)");

	/*
	 *  BT_CONTROLLER_INIT_CONFIG_DEFAULT()はmenuconfig生成の
	 *  CONFIG_BTDM_CTRL_*_EFF一式に依存するため使わず，フィールドを
	 *  直接埋める（値はesp_bt.h(esp32)のフィールド説明のデフォルトに倣う）
	 */
	memset(&cfg, 0, sizeof(cfg));
	cfg.controller_task_stack_size = ESP_TASK_BT_CONTROLLER_STACK;
	cfg.controller_task_prio = ESP_TASK_BT_CONTROLLER_PRIO;
	cfg.hci_uart_no = 1;
	cfg.hci_uart_baudrate = 921600;
	cfg.scan_duplicate_mode = 0;		/* SCAN_DUPLICATE_MODE_NORMAL_ADV_ONLY相当 */
	cfg.scan_duplicate_type = 0;
	cfg.normal_adv_size = 100;
	cfg.mesh_adv_size = 0;
	cfg.send_adv_reserved_size = 0;
	cfg.controller_debug_flag = 0;
	cfg.mode = ESP_BT_MODE_CLASSIC_BT;	/* レビュー方針：CLASSIC_BT単独 */
	cfg.ble_max_conn = 0;				/* BLE不使用 */
	cfg.bt_max_acl_conn = 1;			/* SPP MVP＝1接続で十分 */
	cfg.bt_sco_datapath = 0;			/* HCI経由（SCO/eSCO未使用） */
	cfg.auto_latency = false;
	cfg.bt_legacy_auth_vs_evt = true;	/* BR/EDR/Dualの実際の既定 */
	cfg.bt_max_sync_conn = 0;			/* SPPはSCO不要 */
	cfg.ble_sca = 1;					/* 250ppm（既定） */
	cfg.pcm_role = 0;
	cfg.pcm_polar = 0;
	cfg.pcm_fsyncshp = 0;
	cfg.hli = false;
	cfg.enc_key_sz_min = 7;				/* 既定 */
	cfg.dup_list_refresh_period = 0;
	cfg.ble_scan_backoff = false;
	cfg.ble_llcp_disc_flag = 0;
	cfg.ble_aa_check = false;
	cfg.ble_chan_ass_en = 1;
	cfg.ble_ping_en = 1;
	cfg.magic = ESP_BT_CONTROLLER_CONFIG_MAGIC_VAL;

	err = esp_bt_controller_init(&cfg);
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_classic_ctrl: esp_bt_controller_init -> %d", (int_t) err);
		return;
	}

	syslog(LOG_NOTICE, "bt_classic_ctrl: esp_bt_controller_enable(CLASSIC_BT)");
	err = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
	if (err != ESP_OK) {
		syslog(LOG_ERROR, "bt_classic_ctrl: esp_bt_controller_enable -> %d", (int_t) err);
		return;
	}

	ctrl_dbg("<<CTRL before vhci_register>>\r\n");
	err = esp_vhci_host_register_callback(&vhci_cb);
	if (err != ESP_OK) {
		ctrl_dbg("<<CTRL vhci_register FAIL>>\r\n");
		syslog(LOG_ERROR, "bt_classic_ctrl: esp_vhci_host_register_callback -> %d",
			   (int_t) err);
		return;
	}
	ctrl_dbg("<<CTRL vhci_register OK - vhci_env non-NULL>>\r\n");

	syslog(LOG_NOTICE, "bt_classic_ctrl: controller enabled, sending HCI Reset");
	for (retry = 0; retry < 50 && !esp_vhci_host_check_send_available(); retry++) {
		(void) tslp_tsk(100000);	/* 100ms */
	}
	esp_vhci_host_send_packet(hci_reset, sizeof(hci_reset));

	for (retry = 0; retry < 30 && !hci_reset_done; retry++) {
		(void) tslp_tsk(200000);	/* 200ms */
	}

	if (hci_reset_done) {
		syslog(LOG_NOTICE, "bt_classic_ctrl: W3 controller-only milestone reached (CLASSIC_BT)");
	}
	else {
		syslog(LOG_NOTICE, "bt_classic_ctrl: FAILED (no HCI Command Complete)");
	}
	syslog(LOG_NOTICE, "bt_classic_ctrl: done");
}
