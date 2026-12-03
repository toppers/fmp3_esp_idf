/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — Tab5 最小表示の実機 probe（段v-2 フェーズB）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  何を測るか（判定は `非公開作業記録/20260816-tab5-display-v2/AC.md` §3-2）
 *  ============================================================================
 *  B-0 拡張器の書込み列（前後の全ポート読み値。**0x44 は不変であること**）
 *  B-2 自前 I2C が働いていること（0x43/0x44 の Device ID＝0xa0／
 *      居ない番地は NACK＝negative control）
 *  B-4 割込みが実利用者を得たこと（C-1 シムのカウンタ）
 *  B-5 フレームが流れ続けていること（on_refresh_done の単調増加）
 *  B-6 フレームバッファの読み戻し（赤→緑→青→カラーバー）
 *  B-7 DSI 内蔵テストパターン（FB 非依存の切り分け）
 *  B-8 バックライト（GPIO22）の on/off と INA226 の電流差（§3-4）
 *  B-9 60 秒安定
 *
 *  **「画面に何が見えたか」は主張しない。** 目視はユーザーへ依頼する（AC §0）。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>

#include <stdint.h>
#include <stddef.h>

#include "p4shim.h"
#include "p4disp_i2c.h"
#include "p4disp_tab5.h"
#include "esp_shim_intr_clic.h"
#include "dsi_probe.h"

extern void	target_fput_log(char c);

static int	dp_pass, dp_fail;

static void
dp_puts(const char *s)
{
	(void) loc_cpu();
	while (*s != '\0') {
		target_fput_log(*s++);
	}
	target_fput_log('\n');
	(void) unl_cpu();
}

static void
dp_judge(const char *name, int ok)
{
	(void) loc_cpu();
	while (*name != '\0') {
		target_fput_log(*name++);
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
	(void) unl_cpu();
	if (ok) {
		dp_pass++;
	}
	else {
		dp_fail++;
	}
}

void
dsi_probe_task(EXINF exinf)
{
	int			rc;
	uint8_t		id43 = 0U, id44 = 0U;
	bool		ack45;
	uint32_t	r0, r1, r2;
	uint16_t	sh_off = 0U, bus_off = 0U, sh_on = 0U, bus_on = 0U;
	int			i;

	(void) exinf;

	dp_puts("DSIPROBE begin");
	p4shim_psram_report();

	/*  PSRAM が無ければ FB が取れないので、そこで止める（原因を混ぜない）  */
	if (p4shim_psram_rc != 0) {
		dp_puts("DSIPROBE PSRAM が立っていない。表示はやらない。"
				" [TTSP_RESULT: FAIL(psram)]");
		return;
	}

	/*  ---- B-2 の準備: I2C を開いて positive/negative control ---- */
	p4disp_i2c_init(31, 32);
	(void) p4disp_i2c_read_reg(0x43, 0x01, &id43);
	(void) p4disp_i2c_read_reg(0x44, 0x01, &id44);
	ack45 = p4disp_i2c_probe(0x45);		/* 居ないはずの番地 */
	p4shim_put_kv("DSIPROBE i2c id43(期待 0xa0=160)", (uint32_t) id43);
	p4shim_put_kv("DSIPROBE i2c id44(期待 0xa0=160)", (uint32_t) id44);
	p4shim_put_kv("DSIPROBE i2c ack45(期待 0)", (uint32_t) (ack45 ? 1U : 0U));
	dp_judge("DSIPROBE B-2a i2c_id43_a0", id43 == 0xA0U);
	dp_judge("DSIPROBE B-2b i2c_id44_a0", id44 == 0xA0U);
	dp_judge("DSIPROBE B-2n i2c_absent_nack", !ack45);

	/*  ---- 表示の立ち上げ（拡張器の書込みはこの中・AC §3-3 の表どおり）---- */
	rc = p4disp_tab5_display_init();
	p4shim_put_kv("DSIPROBE display_init rc(0=OK)", (uint32_t) rc);
	p4disp_report();
	dp_judge("DSIPROBE B-1 display_init", rc == 0);

	/*  ---- B-0: 0x44 が書込み前後で不変であること ---- */
	{
		int	same = 1;

		for (i = 0; i < 8; i++) {
			/*  入力状態レジスタ(0x0F)は外部要因で変わり得るので除外する  */
			if (i == 7) {
				continue;
			}
			if (p4disp_exp44_before[i] != p4disp_exp44_after[i]) {
				same = 0;
			}
		}
		dp_judge("DSIPROBE B-0 exp44_untouched", same);
	}

	if (rc != 0) {
		p4shim_put_kv("DSIPROBE pass", (uint32_t) dp_pass);
		p4shim_put_kv("DSIPROBE fail", (uint32_t) dp_fail);
		dp_puts("DSIPROBE done. [TTSP_RESULT: FAIL(init)]");
		return;
	}

	/*
	 *  ---- B-4: 割込みが実利用者を得たか ----
	 *  「配線した」ではなく **MAP レジスタの読み返し**と `n_isr` の増加で見る
	 *  （C-1 の作法）。DSI は 2 本使う: ブリッジ(86) と DW-GDMA(24)。
	 */
	{
		int			src, line, used = 0;
		uint32_t	nisr, ncall;
		int			ns = esp_shim_clic_intr_nslot();

		for (i = 0; i < ns; i++) {
			if (esp_shim_clic_intr_slot_info(i, &src, &line, &nisr, &ncall)) {
				used++;
				p4shim_put_kv("DSIPROBE clic slot_src", (uint32_t) src);
				p4shim_put_kv("DSIPROBE clic slot_line", (uint32_t) line);
				p4shim_put_kv("DSIPROBE clic map_readback",
							  esp_shim_clic_intr_read_map(src));
				p4shim_put_kv("DSIPROBE clic n_isr", nisr);
			}
		}
		p4shim_put_kv("DSIPROBE clic used_slots(期待 2)", (uint32_t) used);
		dp_judge("DSIPROBE B-4 clic_two_users", used == 2);
	}

	/*  ---- B-5: フレームが流れているか（1 秒あけて 2 回読む）---- */
	r0 = p4disp_n_refresh_done;
	dly_tsk(1000000U);
	r1 = p4disp_n_refresh_done;
	dly_tsk(1000000U);
	r2 = p4disp_n_refresh_done;
	p4shim_put_kv("DSIPROBE refresh_t0", r0);
	p4shim_put_kv("DSIPROBE refresh_t1(+1s)", r1);
	p4shim_put_kv("DSIPROBE refresh_t2(+2s)", r2);
	dp_judge("DSIPROBE B-5 frames_advance", (r1 > r0) && (r2 > r1));

	/*  ---- B-6: 4 パターンを書いて読み戻す ---- */
	p4disp_fill_rgb565(0xF800U);				/* 赤 */
	dp_judge("DSIPROBE B-6a fb_red", p4disp_fb_verify_fill(0xF800U));
	dly_tsk(1000000U);
	p4disp_fill_rgb565(0x07E0U);				/* 緑 */
	dp_judge("DSIPROBE B-6b fb_green", p4disp_fb_verify_fill(0x07E0U));
	dly_tsk(1000000U);
	p4disp_fill_rgb565(0x001FU);				/* 青 */
	dp_judge("DSIPROBE B-6c fb_blue", p4disp_fb_verify_fill(0x001FU));
	dly_tsk(1000000U);
	p4disp_color_bars();
	dp_judge("DSIPROBE B-6d fb_bars", p4disp_fb_verify_bars());

	/*  塗り替えの間もフレームが進んでいること（止まっていないことの確認）  */
	{
		uint32_t	r3 = p4disp_n_refresh_done;

		dly_tsk(1000000U);
		p4shim_put_kv("DSIPROBE refresh_after_draw", p4disp_n_refresh_done);
		dp_judge("DSIPROBE B-5b frames_advance_after_draw",
				 p4disp_n_refresh_done > r3);
	}

	/*  ---- B-8: バックライトと INA226 ---- */
	p4disp_backlight(false);
	dly_tsk(300000U);
	(void) p4disp_ina226_read(&sh_off, &bus_off);
	p4disp_backlight(true);
	dly_tsk(300000U);
	(void) p4disp_ina226_read(&sh_on, &bus_on);
	p4shim_put_kv("DSIPROBE ina226_shunt_bl_off", (uint32_t) sh_off);
	p4shim_put_kv("DSIPROBE ina226_shunt_bl_on", (uint32_t) sh_on);
	p4shim_put_kv("DSIPROBE ina226_bus_bl_off", (uint32_t) bus_off);
	p4shim_put_kv("DSIPROBE ina226_bus_bl_on", (uint32_t) bus_on);
	/*
	 *  **期待は「on の方が大きい」の 1 点だけ**（AC §3-4。何 mA かは予測しない）。
	 *
	 *  **符号を間違えると偽 PASS になる**（本段で実際に踏んだ）。
	 *  INA226 の Shunt Voltage(0x01) は **符号つき 16bit**（2 の補数・2.5uV/LSB）で、
	 *  最初これを `uint16_t` のまま比較していたため
	 *    off=0（0uV） / on=65534（**-2 LSB＝-5uV**）
	 *  という「電流がわずかに減った」実測に対して `65534 > 0` で **PASS を出した**。
	 *  ⇒ `int16_t` へ落としてから比べる。**通る方へ倒さない。**
	 */
	{
		int16_t	s_off = (int16_t) sh_off;
		int16_t	s_on  = (int16_t) sh_on;

		p4shim_put_kv("DSIPROBE ina226_shunt_off_abs",
					  (uint32_t) ((s_off < 0) ? -s_off : s_off));
		p4shim_put_kv("DSIPROBE ina226_shunt_on_abs",
					  (uint32_t) ((s_on < 0) ? -s_on : s_on));
		dp_judge("DSIPROBE B-8 backlight_current_differs", s_on > s_off);
	}

	/*  ---- B-7: DSI 内蔵テストパターン（FB 非依存）---- */
	{
		int	pr = p4disp_set_pattern(1);		/* MIPI_DSI_PATTERN_BAR_VERTICAL */

		p4shim_put_kv("DSIPROBE set_pattern rc", (uint32_t) pr);
		dp_judge("DSIPROBE B-7 dsi_internal_pattern", pr == 0);
		dly_tsk(3000000U);					/* 3 秒だけ内蔵パターンを出す */
		(void) p4disp_set_pattern(0);		/* MIPI_DSI_PATTERN_NONE へ戻す */
	}

	/*  ---- 最終状態: カラーバーを出したままにする（ユーザーの目視用）---- */
	p4disp_color_bars();
	p4disp_backlight(true);

	/*  ---- B-10: 呼ばれないはずのスタブ ---- */
	dp_judge("DSIPROBE B-10 no_stub_hit", p4disp_n_stub_hit == 0U);

	p4disp_report();
	p4shim_put_kv("DSIPROBE pass", (uint32_t) dp_pass);
	p4shim_put_kv("DSIPROBE fail", (uint32_t) dp_fail);
	if (dp_fail == 0) {
		dp_puts("DSIPROBE done. [TTSP_RESULT: PASS]");
	}
	else {
		dp_puts("DSIPROBE done. [TTSP_RESULT: FAIL]");
	}

	/*  ---- B-9: 60 秒（0.5 秒ごとに生存とフレーム数）---- */
	for (i = 0; ; i++) {
		dly_tsk(500000U);
		p4shim_put_kv("DSIPROBE alive_refresh", p4disp_n_refresh_done);
	}
}
