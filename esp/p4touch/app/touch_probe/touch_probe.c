/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5 タッチ（Sitronix ST712x）の実機 probe（段T6）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  何を測るか（判定は `非公開作業記録/20260818-tab5-t6-touch/AC.md §3`）
 *  ============================================================================
 *  T6-2  タッチ IC の同定（FW version / Status / 解像度 / 最大点数 ＋ 判別力の実演）
 *  T6-3  **無タッチ時に「0 点」が安定して読めること**（200 回・化け 0）
 *        ＋ 復号器そのものが 1 点を数えられることの実演（合成バイト列）
 *  T6-4  INT 線（GPIO23）が無タッチ中は動かないこと
 *
 *  **「指で触ったらどうなるか」は主張しない。** 指が要る判定は
 *  最後の待機ループでユーザーに依頼する（AC §8）。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>

#include <stdint.h>
#include <stddef.h>

#include "p4shim.h"
#include "p4disp_i2c.h"
#include "p4disp_tab5.h"
#include "p4gfx_api.h"
#include "p4touch_st7123.h"
#include "esp_shim_intr_clic.h"
#include "touch_probe.h"

extern void		target_fput_log(char c);
extern int64_t	esp_timer_get_time(void);

#define GFX_W		720U
#define GFX_H		1280U

/*  無タッチ観測の反復回数と間隔（AC T6-3a）  */
#define POLL_N		200
#define POLL_US		10000U

#define DSI_BRG_SRC		86		/* ブリッジ割込み＝ underrun（段T5/段BLUE） */

static int	tp_pass, tp_fail;

/*  ------------------------------------------------------------------ */
/*  出力（同期・target_fput_log 直呼び）                                 */
/*  ------------------------------------------------------------------ */
/*
 *  段P4TS（`非公開作業記録/20260817-p4-target-uart-spin/`）で target 層の
 *  10 ms スピンは直ったが、**1 行まるごと loc_cpu() で囲う必要はもう無い**
 *  ので囲わない（段BLUE の教訓: 観測のための割込み禁止が事故を作る）。
 */
static void
tp_puts(const char *s)
{
	while (*s != '\0') {
		target_fput_log(*s++);
	}
	target_fput_log('\n');
}

static void
tp_judge(const char *name, int ok)
{
	const char *p = name;

	while (*p != '\0') {
		target_fput_log(*p++);
	}
	target_fput_log(' ');
	if (ok) {
		target_fput_log('P'); target_fput_log('A');
		target_fput_log('S'); target_fput_log('S');
	}
	else {
		target_fput_log('F'); target_fput_log('A');
		target_fput_log('I'); target_fput_log('L');
	}
	target_fput_log('\n');
	if (ok) {
		tp_pass++;
	}
	else {
		tp_fail++;
	}
}

/*  16 進 1 バイトを出す（生バイト列を「値そのもの」で見せるため）  */
static void
tp_hex_line(const char *tag, const uint8_t *b, int n)
{
	static const char	hx[] = "0123456789abcdef";
	const char		   *p = tag;
	int					i;

	while (*p != '\0') {
		target_fput_log(*p++);
	}
	for (i = 0; i < n; i++) {
		target_fput_log(' ');
		target_fput_log(hx[(b[i] >> 4) & 0x0F]);
		target_fput_log(hx[b[i] & 0x0F]);
	}
	target_fput_log('\n');
}

static uint32_t
isr_count_of(int want_src)
{
	int			i, src, line;
	uint32_t	nisr, ncall;
	int			ns = esp_shim_clic_intr_nslot();

	for (i = 0; i < ns; i++) {
		if (esp_shim_clic_intr_slot_info(i, &src, &line, &nisr, &ncall)) {
			if (src == want_src) {
				return nisr;
			}
		}
	}
	return 0xFFFFFFFFU;
}

/*  ------------------------------------------------------------------ */
/*  本体                                                                */
/*  ------------------------------------------------------------------ */
void
touch_probe_task(EXINF exinf)
{
	int					rc, i;
	p4touch_info_t		info;
	p4touch_point_t		pts[P4TOUCH_MAX_POINTS];
	uint8_t				id43 = 0U;
	uint32_t			brg0;

	(void) exinf;

	tp_puts("TOUCHPROBE begin");
	p4shim_psram_report();

	if (p4shim_psram_rc != 0) {
		tp_puts("TOUCHPROBE PSRAM が立っていない。"
				" [TTSP_RESULT: FAIL(psram)]");
		return;
	}

	/*  ---- 表示（段T5 と同じ立ち上げ。触ると座標が出る画面を作るため）---- */
	p4disp_i2c_init(31, 32);
	(void) p4disp_i2c_read_reg(0x43, 0x01, &id43);
	p4shim_put_kv("TOUCHPROBE i2c id43(期待 0xa0=160)", (uint32_t) id43);

	/*
	 *  **拡張器へ 1 バイトも書く前**の ACK マップ（段T6 run4 の宿題）。
	 *  run4 で 0x36（カメラ）が 3 枚のマップすべてで ACK しなかった。
	 *  段T2 は ACK すると実測しているが、あちらは **ESP-IDF の
	 *  ハードウェア I2C マスタ**で採った。違いは 2 つある——
	 *  (1) マスタの実装（ビットバン vs ハード）、(2) 表示/タッチの
	 *  立ち上げが先に走っていること。**ここで撮れば (2) を切り離せる。**
	 */
	{
		static const uint8_t	amap0[10] = {
			0x10, 0x28, 0x32, 0x36, 0x40, 0x41, 0x43, 0x44, 0x55, 0x68
		};
		uint8_t		a0[10];
		int			k;

		for (k = 0; k < 10; k++) {
			a0[k] = p4disp_i2c_probe(amap0[k]) ? 1U : 0U;
		}
		tp_hex_line("TOUCHPROBE Z0 addr(10):", amap0, 10);
		tp_hex_line("TOUCHPROBE Z0 ack_before_any_write:", a0, 10);
	}

	rc = p4disp_tab5_display_init();
	p4shim_put_kv("TOUCHPROBE display_init rc(0=OK)", (uint32_t) rc);
	tp_judge("TOUCHPROBE D-a display_init", rc == 0);
	if (rc != 0) {
		p4shim_put_kv("TOUCHPROBE pass", (uint32_t) tp_pass);
		p4shim_put_kv("TOUCHPROBE fail", (uint32_t) tp_fail);
		tp_puts("TOUCHPROBE done. [TTSP_RESULT: FAIL(display_init)]");
		return;
	}
	rc = p4gfx_init();
	p4shim_put_kv("TOUCHPROBE p4gfx_init rc(0=OK)", (uint32_t) rc);
	tp_judge("TOUCHPROBE D-b m5gfx_init", rc == 0);

	brg0 = isr_count_of(DSI_BRG_SRC);
	p4shim_put_kv("TOUCHPROBE isr_brg_at_start", brg0);

	/*
	 *  ================================================================
	 *  K1 — TP_RST（0x43 bit5）でタッチ IC をリセットする
	 *  ================================================================
	 *  0x44 は**この段でも 1 バイトも書かない**。書込み前後の読み比べで示す。
	 */
	{
		volatile uint32_t	e44b[8], e44a[8];
		static const uint8_t regs[8] = {0x01,0x03,0x05,0x07,0x09,0x0B,0x0D,0x0F};
		uint8_t				v;
		int					same = 1;

		for (i = 0; i < 8; i++) {
			e44b[i] = p4disp_i2c_read_reg(0x44, regs[i], &v) ? v : 0xFFFFFFFFU;
		}

		rc = p4touch_reset();
		p4shim_put_kv("TOUCHPROBE K1-a reset rc(0=OK)", (uint32_t) rc);
		tp_judge("TOUCHPROBE K1-a tp_reset", rc == 0);

		for (i = 0; i < 8; i++) {
			e44a[i] = p4disp_i2c_read_reg(0x44, regs[i], &v) ? v : 0xFFFFFFFFU;
		}
		for (i = 0; i < 7; i++) {		/* 入力状態(0x0F)は外部要因で動く */
			if (e44b[i] != e44a[i]) {
				same = 0;
			}
		}
		tp_judge("TOUCHPROBE AC-0c exp44_untouched", same);

		/*  0x43 の現在値も出す（bit5 が 1 に戻っていること）  */
		if (p4disp_i2c_read_reg(0x43, 0x05, &v)) {
			p4shim_put_kv("TOUCHPROBE exp43_out_after", (uint32_t) v);
			tp_judge("TOUCHPROBE K1-b tp_rst_released",
					 (v & P4TOUCH_TP_RST_BIT) != 0U);
		}
		else {
			tp_judge("TOUCHPROBE K1-b tp_rst_released", 0);
		}
	}

	/*
	 *  ================================================================
	 *  K2 — 同定（T6-2）
	 *  ================================================================
	 */
	tp_judge("TOUCHPROBE K2-a addr55_ack", p4disp_i2c_probe(P4TOUCH_ADDR) ? 1 : 0);

	info.fw_version = 0xFFU; info.status = 0xFFU;
	info.res_x = 0U; info.res_y = 0U; info.max_touches = 0U;
	info.fw_rev[0] = info.fw_rev[1] = info.fw_rev[2] = info.fw_rev[3] = 0xFFU;
	{
		bool	ok = p4touch_read_info(&info);

		p4shim_put_kv("TOUCHPROBE fw_version", (uint32_t) info.fw_version);
		p4shim_put_kv("TOUCHPROBE status_raw", (uint32_t) info.status);
		p4shim_put_kv("TOUCHPROBE   device_status(0=Normal)",
					  (uint32_t) (info.status & 0x0FU));
		p4shim_put_kv("TOUCHPROBE   error_code(0=NoError)",
					  (uint32_t) ((info.status >> 4) & 0x0FU));
		p4shim_put_kv("TOUCHPROBE res_x", (uint32_t) info.res_x);
		p4shim_put_kv("TOUCHPROBE res_y", (uint32_t) info.res_y);
		p4shim_put_kv("TOUCHPROBE max_touches", (uint32_t) info.max_touches);
		tp_hex_line("TOUCHPROBE fw_rev(0x000C..0x000F):", info.fw_rev, 4);
		tp_judge("TOUCHPROBE K2-b info_read_ok", ok ? 1 : 0);
	}
	/*  T6-2b: FW version = 1 ＝ M5GFX が ST7121 と呼ぶ値  */
	tp_judge("TOUCHPROBE K2-c fw_version_is_1", info.fw_version == 1U);
	/*  T6-2c: Status が Normal / No Error  */
	tp_judge("TOUCHPROBE K2-d status_normal_noerror", info.status == 0x00U);
	/*  T6-2d: 解像度・最大点数が [doc] の幅に収まる  */
	tp_judge("TOUCHPROBE K2-e geometry_in_spec",
			 info.res_x > 0U && info.res_x <= 4095U
			 && info.res_y > 0U && info.res_y <= 4095U
			 && info.max_touches >= 1U
			 && info.max_touches <= (uint8_t) P4TOUCH_MAX_POINTS);

	/*
	 *  T6-2f — **判別力の実演**: 同じ 16bit 読みを「居ないアドレス」へ撃つと失敗する。
	 *  0x54 は段T2 の ACK マップ（10 個）に無い。
	 */
	{
		uint8_t	b = 0xAAU;
		bool	ok = p4touch_read_at(0x54, P4TOUCH_REG_FW_VERSION, &b, 1U);

		p4shim_put_kv("TOUCHPROBE nc_0x54_read_ok(期待 0)", ok ? 1U : 0U);
		tp_judge("TOUCHPROBE K2-f nc_absent_addr_fails", ok ? 0 : 1);
	}
	/*
	 *  T6-2g — **判別力の実演 その2**: 同じ読みを 0x43（PI4IOE5V6408・同定済み）へ
	 *  撃つ。0x43 は 8bit アドレスのデバイスなので、この 2 バイトは
	 *  「レジスタ 0x00 へ 0x00 を書く」と解釈されうる——**それは避けたい**ので、
	 *  **書込みを伴わない `wlen=0` の生読み**にする（レジスタポインタを送らない）。
	 *  期待: 0x55 の FW version と同じ値の組にはならない。
	 */
	{
		uint8_t	b[5] = {0U, 0U, 0U, 0U, 0U};
		bool	ok = p4disp_i2c_write_read(0x43, NULL, 0U, b, 5U);
		int		differs;

		p4shim_put_kv("TOUCHPROBE nc_0x43_rawread_ok", ok ? 1U : 0U);
		tp_hex_line("TOUCHPROBE nc_0x43_rawread:", b, 5);
		differs = (b[0] != info.fw_version)
				|| (b[1] != (uint8_t) (info.res_x >> 8))
				|| (b[2] != (uint8_t) (info.res_x & 0xFFU));
		tp_judge("TOUCHPROBE K2-g nc_other_dev_differs", differs);
	}

	/*
	 *  ================================================================
	 *  K3 — 無タッチ時「0 点」の安定読取（T6-3）
	 *  ================================================================
	 *  **positive control を先に撃つ。** 「全部 0 点」は復号器が常に 0 を
	 *  返しても得られるので、まず**合成した 1 点ぶんのバイト列**を同じ
	 *  復号器へ通し、1 点として数え、座標も合成値どおりに出ることを実演する。
	 */
	{
		uint8_t	synth[P4TOUCH_BYTES_PER_PT * 2];
		int		n;

		for (i = 0; i < (int) sizeof(synth); i++) {
			synth[i] = 0U;
		}
		/*  点0 = Valid・X=0x0123・Y=0x0456・area=0x12・intensity=0x34  */
		synth[0] = (uint8_t) (0x80U | 0x01U);	/* Valid + X_H=0x01 */
		synth[1] = 0x23U;
		synth[2] = 0x04U;
		synth[3] = 0x56U;
		synth[4] = 0x12U;
		synth[5] = 0x34U;
		/*  点1 = Valid でない（0 のまま）  */
		n = p4touch_decode(synth, 2, pts, P4TOUCH_MAX_POINTS);
		p4shim_put_kv("TOUCHPROBE pc_decode_n(期待 1)", (uint32_t) n);
		p4shim_put_kv("TOUCHPROBE pc_decode_x(期待 291=0x123)",
					  n > 0 ? (uint32_t) pts[0].x : 0xFFFFFFFFU);
		p4shim_put_kv("TOUCHPROBE pc_decode_y(期待 1110=0x456)",
					  n > 0 ? (uint32_t) pts[0].y : 0xFFFFFFFFU);
		tp_judge("TOUCHPROBE K3-pc decoder_counts_one_point",
				 n == 1 && pts[0].x == 0x0123U && pts[0].y == 0x0456U
				 && pts[0].area == 0x12U && pts[0].intensity == 0x34U);
	}

	{
		uint32_t	nack0 = p4disp_i2c_n_nack;
		uint32_t	fail0 = p4touch_n_read_fail;
		uint8_t		sc[2];
		uint32_t	sens0 = 0U, sens1 = 0U;
		int			n_read_fail = 0, n_nonzero = 0, n_fwmismatch = 0;
		int			n_withcoord = 0;
		int			int_lv0, n_int_change = 0, int_lv;
		uint8_t		adv = 0U, fwv = 0U;
		int			npts;

		if (p4touch_read(P4TOUCH_REG_SENS_CNT_H, sc, 2U)) {
			sens0 = ((uint32_t) sc[0] << 8) | sc[1];
		}
		p4touch_int_input();
		int_lv0 = p4touch_int_level();

		for (i = 0; i < POLL_N; i++) {
			npts = p4touch_poll(pts, P4TOUCH_MAX_POINTS, &adv, NULL, NULL);
			if (npts < 0) {
				n_read_fail++;
			}
			else if (npts > 0) {
				n_nonzero++;
			}
			if ((adv & 0x08U) != 0U) {
				n_withcoord++;
			}
			if (!p4touch_read(P4TOUCH_REG_FW_VERSION, &fwv, 1U)
					|| fwv != info.fw_version) {
				n_fwmismatch++;
			}
			int_lv = p4touch_int_level();
			if (int_lv != int_lv0) {
				n_int_change++;
			}
			dly_tsk(POLL_US);
		}
		if (p4touch_read(P4TOUCH_REG_SENS_CNT_H, sc, 2U)) {
			sens1 = ((uint32_t) sc[0] << 8) | sc[1];
		}

		p4shim_put_kv("TOUCHPROBE poll_iterations", (uint32_t) POLL_N);
		p4shim_put_kv("TOUCHPROBE poll_read_fail", (uint32_t) n_read_fail);
		p4shim_put_kv("TOUCHPROBE poll_nonzero_points", (uint32_t) n_nonzero);
		p4shim_put_kv("TOUCHPROBE poll_with_coord_flag", (uint32_t) n_withcoord);
		p4shim_put_kv("TOUCHPROBE poll_fw_mismatch", (uint32_t) n_fwmismatch);
		p4shim_put_kv("TOUCHPROBE poll_nack_delta", p4disp_i2c_n_nack - nack0);
		p4shim_put_kv("TOUCHPROBE poll_readfail_delta",
					  p4touch_n_read_fail - fail0);
		p4shim_put_kv("TOUCHPROBE sensing_counter_before", sens0);
		p4shim_put_kv("TOUCHPROBE sensing_counter_after", sens1);
		p4shim_put_kv("TOUCHPROBE int_level_idle", (uint32_t) int_lv0);
		p4shim_put_kv("TOUCHPROBE int_level_changes", (uint32_t) n_int_change);

		tp_judge("TOUCHPROBE K3-a no_read_failure", n_read_fail == 0);
		tp_judge("TOUCHPROBE K3-b zero_points_always", n_nonzero == 0);
		tp_judge("TOUCHPROBE K3-c fw_stable", n_fwmismatch == 0);
		tp_judge("TOUCHPROBE K3-d no_nack",
				 (p4disp_i2c_n_nack - nack0) == 0U);
		/*  走査カウンタは 16bit で折り返すので「不一致」を進行の証拠にする  */
		tp_judge("TOUCHPROBE K3-e sensing_counter_advances", sens1 != sens0);
		/*  T6-4b: 無タッチ中に INT が動かない  */
		tp_judge("TOUCHPROBE K4-a int_level_constant", n_int_change == 0);
	}

	/*
	 *  T6-4c — 読み口の判別力: **別の GPIO を同じ読み口で読むと違う値が出る**
	 *  ことを実演する。GPIO22 はバックライト制御で、直前に
	 *  `p4disp_backlight()` を呼ぶまでは出力 Low のはずである
	 *  ——ここでは**駆動せず**、内部プルダウン無しの入力として読む。
	 *  実演できなければ「読み口の判別力は未実証」と正直に記録する（AC T6-4c）。
	 */
	{
		int	lv_int_pu = p4touch_gpio_level_in(P4TOUCH_INT_GPIO, true);
		int	lv_int_np = p4touch_gpio_level_in(P4TOUCH_INT_GPIO, false);
		int	lv_bl;

		p4shim_put_kv("TOUCHPROBE int_level_with_pullup", (uint32_t) lv_int_pu);
		p4shim_put_kv("TOUCHPROBE int_level_no_pullup", (uint32_t) lv_int_np);
		/*
		 *  内部プルアップの有無で値が変わらないなら、線は**外部で吊られている**
		 *  （それ自体は事実の観測であって失敗ではない）。ただしそれだけでは
		 *  「読み口が本当にピンを見ているのか」が分からない。
		 *  ⇒ **同じ読み口で、状態の違う別のピンを読む**。
		 *
		 *  GPIO22 = `LCD_BL_GPIO22`（バックライト enable・ME2212 の入力）。
		 *  ここでは**駆動をやめて入力にして読む**だけである
		 *  （バックライトが一瞬消えるが、直後に `p4disp_backlight(true)` で
		 *   点け直す。ME2212 側は enable なので害は無い）。
		 *  期待: GPIO23 と**違う値**が出る＝読み口はピンごとの状態を見ている。
		 */
		lv_bl = p4touch_gpio_level_in(22, false);
		p4shim_put_kv("TOUCHPROBE gpio22_level_no_pullup", (uint32_t) lv_bl);
		tp_judge("TOUCHPROBE K4-b reader_distinguishes_pins",
				 lv_bl != lv_int_np);
		p4disp_backlight(true);			/* GPIO22 を出力へ戻して点灯 */
		p4touch_int_input();			/* GPIO23 はプルアップ有りへ戻す */
	}

	/*
	 *  無タッチ時の座標テーブルの**生の姿**を 1 回だけ残す
	 *  （「0 点」が復号の結果であることを、生バイト列でも見せる）。
	 */
	{
		uint8_t	raw[P4TOUCH_MAX_POINTS * P4TOUCH_BYTES_PER_PT];
		uint8_t	adv = 0U;

		if (p4touch_read(P4TOUCH_REG_ADV_INFO, &adv, 1U)) {
			p4shim_put_kv("TOUCHPROBE adv_info_raw", (uint32_t) adv);
		}
		if (p4touch_read(P4TOUCH_REG_COORD0, raw,
						 (uint32_t) (2 * P4TOUCH_BYTES_PER_PT))) {
			tp_hex_line("TOUCHPROBE coord_raw_pt0_pt1:", raw,
						2 * P4TOUCH_BYTES_PER_PT);
		}
	}

	/*  0x28（段T2 からの持ち越し）: **ACK の有無だけ**を見る。
	 *  根拠のあるレジスタ候補が無いので、レジスタポインタは送らない（AC §4）。  */
	p4shim_put_kv("TOUCHPROBE addr_0x28_ack",
				  p4disp_i2c_probe(0x28) ? 1U : 0U);

	/*
	 *  ================================================================
	 *  Z — 「0x28 はどこに居るか」（AC §4-bis。**実測前に期待値を固定済み**）
	 *  ================================================================
	 *  回路図の数え上げで「基板上に 0x28 になり得る IC は無い」ことが分かった。
	 *  残る居場所はコネクタの先（J3=LCD+タッチ FPC / J4=カメラ FPC /
	 *  J7 / BUS1）である。**`TP_RST` は J3 の先だけを殺す**
	 *  （回路図: `TP_RST` は U6-5 と J3-7 の 2 ピンだけの網。カメラの
	 *   リセット `CAM_RST` は U6 の別ビット P6 で、触らない）。
	 *  ⇒ TP_RST を assert したまま ACK マップを採れば、**居場所**が分かる。
	 *
	 *  0x28 へは ACK 確認しか撃たない（レジスタポインタは送らない）。
	 */
	{
		static const uint8_t	amap[10] = {
			0x10, 0x28, 0x32, 0x36, 0x40, 0x41, 0x43, 0x44, 0x55, 0x68
		};
		uint8_t		before[10], during[10], after[10];
		int			k, keep8 = 1;

		for (k = 0; k < 10; k++) {
			before[k] = p4disp_i2c_probe(amap[k]) ? 1U : 0U;
		}
		/*  TP_RST assert（bit5=0）。**bit5 以外は触らない**  */
		if (!p4touch_tp_rst_set(false)) {
			tp_judge("TOUCHPROBE Z-0 tp_rst_assert", 0);
		}
		else {
			dly_tsk(50000U);			/* 50 ms */
			for (k = 0; k < 10; k++) {
				during[k] = p4disp_i2c_probe(amap[k]) ? 1U : 0U;
			}
			(void) p4touch_tp_rst_set(true);	/* 解除 */
			dly_tsk(100000U);			/* 100 ms（>= 初期化 20 ms） */
			for (k = 0; k < 10; k++) {
				after[k] = p4disp_i2c_probe(amap[k]) ? 1U : 0U;
			}
			tp_hex_line("TOUCHPROBE Z addr(10):", amap, 10);
			tp_hex_line("TOUCHPROBE Z ack_before:", before, 10);
			tp_hex_line("TOUCHPROBE Z ack_during_tprst:", during, 10);
			tp_hex_line("TOUCHPROBE Z ack_after:", after, 10);

			/*  Z-1（positive control）: 0x55 は TP_RST 中に黙るはず  */
			tp_judge("TOUCHPROBE Z-1 pc_0x55_silent_in_reset",
					 before[8] == 1U && during[8] == 0U);
			/*  Z-2（negative control）: 基板上の 8 個は生き続けるはず
			 *  （0x28 = index 1 を除く 9 個のうち、0x55 = index 8 も除く）  */
			for (k = 0; k < 10; k++) {
				if (k == 1 || k == 8) {
					continue;
				}
				if (before[k] != 1U || during[k] != 1U) {
					keep8 = 0;
				}
			}
			tp_judge("TOUCHPROBE Z-2 nc_board_devices_survive", keep8);
			/*  Z-3: 復帰  */
			tp_judge("TOUCHPROBE Z-3 0x55_returns", after[8] == 1U);
			/*  Z-4: 判定はしない（**どちらでも意味がある**）。値を出すだけ  */
			p4shim_put_kv("TOUCHPROBE Z-4 0x28_before", (uint32_t) before[1]);
			p4shim_put_kv("TOUCHPROBE Z-4 0x28_during_tprst",
						  (uint32_t) during[1]);
			p4shim_put_kv("TOUCHPROBE Z-4 0x28_after", (uint32_t) after[1]);
		}
	}

	/*  underrun が増えていないこと（AC §5-2 の裏取り）  */
	{
		uint32_t	brg = isr_count_of(DSI_BRG_SRC);

		p4shim_put_kv("TOUCHPROBE isr_brg_after_poll", brg);
		tp_judge("TOUCHPROBE K5-a no_underrun_during_poll", brg == brg0);
	}

	p4shim_put_kv("TOUCHPROBE pass", (uint32_t) tp_pass);
	p4shim_put_kv("TOUCHPROBE fail", (uint32_t) tp_fail);
	if (tp_fail == 0) {
		tp_puts("TOUCHPROBE done. [TTSP_RESULT: PASS]");
	}
	else {
		tp_puts("TOUCHPROBE done. [TTSP_RESULT: FAIL]");
	}

	/*
	 *  ================================================================
	 *  待機ループ — **ユーザーに触ってもらう状態**（AC §8）
	 *  ================================================================
	 *  画面に依頼文を出し、触られたら座標を画面と UART の両方へ出す。
	 *  **ここから先の判定は人の指と目に依存する**ので、本 probe は
	 *  「何が起きたか」を出すだけで PASS/FAIL を言わない。
	 */
	p4gfx_fill_screen(0x0000U);
	p4gfx_set_text_color(0xFFFFU, 0x0000U);
	p4gfx_set_text_size(4);
	p4gfx_draw_string("TOUCH THE SCREEN", 40, 200);
	p4gfx_draw_string("1 finger: a box follows it", 40, 260);
	p4gfx_draw_string("4 corners: check orientation", 40, 300);
	p4gfx_draw_string("2 fingers: 2 boxes", 40, 340);
	p4disp_backlight(true);

	for (i = 0; ; i++) {
		uint8_t		adv = 0U;
		uint8_t		raw[P4TOUCH_MAX_POINTS * P4TOUCH_BYTES_PER_PT];
		int			raw_len = 0;
		int			n = p4touch_poll(pts, P4TOUCH_MAX_POINTS, &adv,
									 raw, &raw_len);
		int			k;

		if (n > 0) {
			p4shim_put_kv("TOUCHPROBE touch_n", (uint32_t) n);
			for (k = 0; k < n; k++) {
				p4shim_put_kv("TOUCHPROBE   id", (uint32_t) pts[k].id);
				p4shim_put_kv("TOUCHPROBE   x", (uint32_t) pts[k].x);
				p4shim_put_kv("TOUCHPROBE   y", (uint32_t) pts[k].y);
				p4shim_put_kv("TOUCHPROBE   area", (uint32_t) pts[k].area);
			}
			if (raw_len > 0) {
				tp_hex_line("TOUCHPROBE   raw:", raw,
							raw_len > 14 ? 14 : raw_len);
			}
			/*  触られた場所へ印を出す（**座標変換はしない**。生値をそのまま
			 *  画面座標として扱う——向きが合うかどうかがユーザー確認事項）  */
			p4gfx_fill_screen(0x0000U);
			for (k = 0; k < n; k++) {
				int	x = (int) pts[k].x;
				int	y = (int) pts[k].y;

				if (x >= 0 && x < (int) GFX_W && y >= 0 && y < (int) GFX_H) {
					p4gfx_fill_rect(x - 20, y - 20, 40, 40,
									(k == 0) ? 0x07E0U : 0x001FU);
				}
			}
			p4gfx_set_text_color(0xFFFFU, 0x0000U);
			p4gfx_set_text_size(4);
			p4gfx_draw_string("TOUCH THE SCREEN", 40, 40);
		}
		/*  10 秒ごとに生存を出す（採取側が「止まっていない」と分かるように）  */
		if ((i % 500) == 499) {
			p4shim_put_kv("TOUCHPROBE alive_poll", (uint32_t) (i + 1));
			p4shim_put_kv("TOUCHPROBE alive_refresh", p4disp_n_refresh_done);
			p4shim_put_kv("TOUCHPROBE alive_isr_brg_underrun",
						  isr_count_of(DSI_BRG_SRC));
			p4shim_put_kv("TOUCHPROBE alive_int_level",
						  (uint32_t) p4touch_int_level());
		}
		dly_tsk(20000U);
	}
}
