/*
 *  TOPPERS/FMP3 ESP32-S3 移植 — M5 CoreS3 センサ読み出し（診断アプリの一部）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  2026-07-22：`m5_unified_smoke.cpp` から分離した。
 *
 *  【なぜ分けたか】分離前の `m5_unified_smoke.cpp` は 1,352 行あり、
 *    (a) 段階2 の中核（M5.begin() の到達確認・AC 収集・S6-a 描画・S6-b タッチ）
 *    (b) 2026-07-22 に足したセンサ読み出し（IMU/RTC/RTC 生レジスタ/AW9523/LTR-553）
 *  という**由来も目的も違うものが同居**していた。(b) だけで 391 行あり、
 *  今後センサが増えるほど (a) が読めなくなる。
 *
 *  **本ファイルは「診断」側である**（デモではない）。VERDICT 判定・両側分岐・
 *    read-only の徹底といった検証の作法はここに残す。
 *    「使い方を示すデモ」は `m5/app/m5_cores3_demo/` にある。
 */

#include <M5Unified.h>
#include <esp_rom_sys.h>			/* esp_rom_delay_us */
#if defined(M5_CAM_SAVE)
/*  カメラのフレームを外へ渡すアクセサ（実体は m5_cam_capture.c）。
 *  C++ のリンケージ指定は**名前空間スコープのみ**なのでここに置く（ブロック内では書けない）。 */
extern "C" const void  *m5_cam_frame_ptr(void);
extern "C" unsigned int m5_cam_frame_bytes(void);
extern "C" unsigned int m5_cam_frame_hash(void);
/*  カードが使える状態か（実体は m5_sdcard_idf.c の m5_sd_card_get）。
 *  型（sdmmc_card_t）を持ち込まないよう void* で受ける。 */
extern "C" void *m5_sd_card_get_pub(void);
#endif

#if defined(M5_SD_LOG)
#include <esp_timer.h>				/* esp_timer_get_time（単調増加 μs）＝ログの systim 列 */
#include "m5_sd_log.h"				/* SD への CSV 追記ログ（C の API） */
#endif

#include <stdint.h>
#include <stdio.h>

extern "C" void m5_log_now(const char *msg);

#if defined(M5_SD_LOG)
/*
 *  中央値（平均を使わない）。n が小さいので挿入ソートで足りる。
 *  AC-log2.md 判定 2 で使う。**外れ値 1 本で結論が動かないようにする**ため中央値にする。
 */
static unsigned int
m5_med_u32(const unsigned int *v, unsigned int n)
{
	unsigned int	tmp[16];
	unsigned int	i, j, t;

	if ((n == 0U) || (n > 16U)) {
		return 0U;
	}
	for (i = 0U; i < n; i++) {
		tmp[i] = v[i];
	}
	for (i = 1U; i < n; i++) {
		t = tmp[i];
		j = i;
		while ((j > 0U) && (tmp[j - 1U] > t)) {
			tmp[j] = tmp[j - 1U];
			j--;
		}
		tmp[j] = t;
	}
	return ((n & 1U) != 0U) ? tmp[n / 2U] : ((tmp[(n / 2U) - 1U] + tmp[n / 2U]) / 2U);
}
#endif /* M5_SD_LOG */

extern "C" void m5_log_now_u32(const char *msg, unsigned int v);
/*  D-0c（2026-07-26）: 割込みスロットの総覧。source を**推測しない**ための口。 */
extern "C" int esp_shim_intr_nslot(void);
extern "C" int esp_shim_intr_slot_info(int idx, int *source,
									   unsigned int *n_isr, unsigned int *n_call);

/*  LTR-553ALS 最小ドライバ（m5/shim/m5_ltr553.cpp）。 */
extern "C" bool m5_ltr553_probe_id(unsigned int *part_id, unsigned int *manufac_id);
extern "C" bool m5_ltr553_als_enable(unsigned int gain_code);
extern "C" bool m5_ltr553_read_contr(unsigned int *contr);
extern "C" bool m5_ltr553_read_als(unsigned int *ch0, unsigned int *ch1, unsigned int *status);
extern "C" bool m5_ltr553_status_data_valid(unsigned int status);
extern "C" bool m5_ltr553_status_data_new(unsigned int status);
extern "C" bool m5_ltr553_ps_enable(unsigned int led_current_code, unsigned int n_pulses);
extern "C" bool m5_ltr553_read_ps(unsigned int *ps, unsigned int *saturated);

extern "C" {

/*  本ファイル内で先に呼ぶので前方宣言（定義は下方）。 */
void m5_ltr553_readout(void);
void m5_dlight_readout(void);

/*  G-1: GDMA memory-to-memory ブリングアップ（m5/app/.../m5_gdma_m2m.c）。 */
extern "C" void m5_gdma_m2m_bringup(void);
/*
 *  §38（2026-07-27）: 診断が借りた **GDMA ch0** を持ち主（SPI2＝SD/LCD）へ返す
 *  （実体・理由とも `m5_gdma_m2m.c` の §38 コメント）。`M5_SDSPI` のときだけ実体が在る。
 *  宣言だけならコード生成は無い＝既定 m5 ビルドはバイト不変。
 */
extern "C" void m5_gdma_ch0_restore(void);

/*  GC0308（内蔵カメラ）SCCB アクセス層（m5/shim/m5_gc0308.cpp）。read-only。 */
extern "C" bool m5_gc0308_read_reg(unsigned int addr, unsigned int reg, unsigned int *out);
extern "C" bool m5_gc0308_write_reg(unsigned int addr, unsigned int reg, unsigned int val);
extern "C" bool m5_gc0308_probe(unsigned int addr);
extern "C" bool m5_gc0308_read_id(unsigned int addr, unsigned int *id);
extern "C" unsigned int m5_gc0308_expected_id(void);
extern "C" unsigned int m5_gc0308_default_addr(void);
void m5_gc0308_readout(void);
void m5_cam_signal_probe(void);
void m5_cam_stream_try(void);

/*  G-3c: LCD_CAM+GDMA で画素を運ぶ（m5/app/.../m5_cam_capture.c）。 */
extern "C" void m5_cam_capture_try(void);

/*  P-1-1: 捕捉したフレームを LCD へ出す（m5_cam_capture.c の getter）。 */
extern "C" const uint8_t *m5_cam_frame_buf(void);
extern "C" unsigned int m5_cam_frame_w(void);
extern "C" unsigned int m5_cam_frame_h(void);
extern "C" unsigned int m5_cam_grab_for_display(bool colorbar_on);
/*  VSYNC 待ち修正（AC-C2 の P3/P4）を camdraw 側で検証するための取り出し口。 */
extern "C" unsigned int m5_cam_last_start_vsync(void);
extern "C" unsigned int m5_cam_last_vsync_spin(void);
extern "C" void m5_cam_draw_frames(void);
/*  AW9523B ドライバ検査（m5/shim/m5_aw9523.cpp）。目標の律速項目。 */
extern "C" void m5_aw9523_driver_check(void);
/*  判定の自己検査は `m5_cam_draw_frames()` の中で行う（案 A）。
 *  旧 `m5_cam_gate_selfcheck` / `m5_cam_selfcheck_state` は削除済み。 */
extern "C" void m5_cam_stream_off_after_display(void);

/*  P-2-1: 電池・充電監視（本ファイル末尾で定義）。 */
extern "C" void m5_batt_sample(unsigned int idx);
extern "C" void m5_batt_verdict(void);

/*  P-1-2: 連続ストリーミング（m5_cam_capture.c）。レイアウトは同ファイルの
 *  `struct cam_stream_stat` と一致させること（片方だけ変えると黙って壊れる）。 */
struct cam_stream_stat {
	uint32_t	nframe;
	uint32_t	nchunk;
	uint32_t	n_late;
	uint32_t	n_badframe;
	uint32_t	us_total;		/* µs（フレーム毎の差を積算。CCOUNT ラップ回避） */
	uint8_t		first4[4];		/* フレーム先頭チャンクの先頭 4 バイト（診断） */
	uint32_t	us_push;		/* on_chunk に費やした総 µs（表示の実コスト） */
	uint32_t	us_push_max;	/* その最大値（取りこぼしを決めるのは最悪値） */
	uint32_t	hb_prints;		/* 区間中の [HB] UART 出力回数 */
	uint32_t	n_hwhalf;		/* リング面を HW から導けた回数 */
	uint32_t	n_swhalf;		/* 退避した回数（0 が期待値） */
	uint32_t	n_idx[4];		/* EOF を打った desc index の分布 */
	uint16_t	sig_off[8];		/* 既知署名 f8 0a の offset（0xFFFF=無し） */
	uint32_t	n_rearm;		/* VSYNC ごとの張り直し回数 */
};
extern "C" void m5_cam_stream_chunks(unsigned int nframes, bool colorbar_on,
		void (*on_chunk)(unsigned int y0, const uint8_t *p, unsigned int lines),
		struct cam_stream_stat *st);
extern "C" void m5_cam_stream_frames(void);
extern "C" unsigned int m5_cam_grab_fast(bool colorbar_on);

/*  Unit DLight（BH1750FVI）最小ドライバ（m5/shim/m5_dlight.cpp）。 */
extern "C" bool m5_dlight_begin(void);
extern "C" bool m5_dlight_bus_ready(void);
extern "C" bool m5_dlight_probe(unsigned int addr);
extern "C" bool m5_dlight_power_on(unsigned int addr);
extern "C" bool m5_dlight_power_down(unsigned int addr);
extern "C" bool m5_dlight_set_mode(unsigned int addr, unsigned int mode, unsigned int *wait_ms);
extern "C" bool m5_dlight_read_raw(unsigned int addr, unsigned int *raw);
extern "C" unsigned int m5_dlight_raw_to_lux(unsigned int raw);

/*
 *  ============================================================================
 *  2026-07-22：**既にドライバがあるのに一度も呼んでいなかった**センサの値取得
 *  ============================================================================
 *
 *  【なぜこれが最も安い作業か】新規ドライバはゼロ。M5Unified に実装があり、
 *  リンクも済んでいる（`IMU_Class` / `RTC_Class`）のに、本アプリはこれまで
 *  **一度も値を取っていなかった**。S6-c は「地磁気の値が実際に取れるかは未実測」
 *  （`S6c-plan.md` §3-4）と正直に残しており、本関数がその宿題を閉じる。
 *
 *  【ここで確かめたい本命：地磁気（BMM150）】
 *  CoreS3 の BMM150 は **BMI270 の Sensor Hub aux I2C 配下**にあり、
 *  メイン I2C バスには現れない（2026-07-22 の全域掃引で 0x10-0x13 全て ack=0＝実測）。
 *  `BMI270_Class::begin()` は aux を設定して BMM150 を初期化するコードを持つ
 *  （`BMI270_Class.cpp:73-84`）が、**それが実際に値を返すかは別問題**である。
 *  ⇒ `getMag()` の**返り値**が決定的な証拠になる。
 *    true  … aux 経由の地磁気が生きている
 *    false … コードは在るが機能していない（＝潜在バグの確定）
 *  「コードが在る」と「機能する」を混同しない（本プロジェクトが繰り返し踏んだ型。
 *    直近では arch-comparison が死コードを「フレームに含まれる」と書いていた）。
 *
 *  【float の扱い】getAccel/getGyro/getMag は float を返す。
 *  **本関数を呼ぶタスクには `TA_FPU` が要る**（段階1 の 1-16＝FPU 命令で
 *    EXCCAUSE=32 → ROM の `j .` で沈黙停止、の真因）。seam・QEMU とも
 *    MAIN_TASK に TA_FPU を付けてある（cfg 側にも理由を書いた）。
 *  出力は **float を printf に渡さず整数へ変換**する。newlib の浮動小数点書式が
 *    この構成でリンクされている保証が無く、「値が出ない」のか「書式が無い」のかを
 *    切り分けられなくなるため。milli 単位の整数なら自前 printf の %d で足りる。
 *
 *  【安全性】すべて read-only（I2C レジスタ読み出しのみ）。設定は変更しない。
 */
void
m5_unified_read_sensors(void)
{
	m5_log_now("==== [SENS] 既存ドライバによるセンサ値取得 BEGIN ====");

	/*  P-2-1: 電池の 1 回目のサンプル（2 回目は本関数の末尾）。§AC-BAT2 の
	 *  positive control は「充電中なら時間が経つと電圧が上がる」で、両サンプルの
	 *  間にカメラ作業が入ることを利用する。
	 *  間隔は実測 **約 100 秒**（[HB] alive の 1s 周期カウンタで t0∈(10,20)s・
	 *  t1∈(110,120)s と挟み込んだ。AC.md が実装前に書いた「約 50 秒」は外れ）。
	 *  QEMU から外す: AXP2101 が無く（AW9523/LTR/DLight と同じ理由）、加えて
	 *  **本ハーネスは DRAM が一杯で載せると .bss が溢れてリンクが落ちる**
	 *  （実測 1,188 バイト超過。同ファイル :306-307 のコメントと同じ罠）。 */
#ifndef M5_QEMU_HARNESS
	m5_batt_sample(0U);
#endif

	/* ---- IMU（BMI270 加速度・ジャイロ／BMM150 地磁気は aux 経由）---- */
	{
		const bool en = M5.Imu.isEnabled();

		m5_log_now_u32("[SENS] Imu.isEnabled()=", en ? 1U : 0U);
		if (en) {
			float	x = 0.0f, y = 0.0f, z = 0.0f;
			bool	ok;

			ok = M5.Imu.getAccel(&x, &y, &z);
			m5_log_now_u32("[SENS] Imu.getAccel() rc=", ok ? 1U : 0U);
			if (ok) {
				printf("[SENS]   accel mg: x=%d y=%d z=%d\n",
					   (int)(x * 1000.0f), (int)(y * 1000.0f), (int)(z * 1000.0f));
			}

			ok = M5.Imu.getGyro(&x, &y, &z);
			m5_log_now_u32("[SENS] Imu.getGyro()  rc=", ok ? 1U : 0U);
			if (ok) {
				printf("[SENS]   gyro mdps: x=%d y=%d z=%d\n",
					   (int)(x * 1000.0f), (int)(y * 1000.0f), (int)(z * 1000.0f));
			}

			/*  本命：aux 経由の地磁気が生きているか。 */
			x = y = z = 0.0f;
			ok = M5.Imu.getMag(&x, &y, &z);
			m5_log_now_u32("[SENS] Imu.getMag()  rc=", ok ? 1U : 0U);
			if (ok) {
				/*  2026-07-22 訂正：単位は **µT ではなく生 LSB**。
				 *  CoreS3 の mag は BMI270 の aux 経由で来るが、
				 *  `BMI270_Class.cpp:146-148` は生レジスタ値をシフトして入れるだけで、
				 *    data->mag.x = buf[0] >> 2;  y も同様、z は & 0xFFFE
				 *  **物理単位への変換も BMM150 のトリム補償も行っていない**。
				 *  初版は "uT*1000" と書いてしまい、1371 µT（地球磁場の 20 倍超）という
				 *  不自然な値に見えた。AC-S2（加速度）には妥当性検査を入れたのに
					 AC-S3（地磁気）には入れなかったため、焼く前に気づけなかった。 */
				printf("[SENS]   mag raw LSB*1000: x=%d y=%d z=%d\n",
					   (int)(x * 1000.0f), (int)(y * 1000.0f), (int)(z * 1000.0f));
				m5_log_now("[SENS] VERDICT mag=PASS_AUX_ALIVE "
						   "(BMI270 aux 経由の BMM150 が値を返した)");
			}
			else {
				m5_log_now("[SENS] VERDICT mag=FAIL_NO_VALUE "
						   "(BMI270_Class に aux 初期化コードは在るが値が返らない"
						   "＝潜在バグ確定。地磁気は現到達集合で未使用なのでブロッカーではない)");
			}
		}
		else {
			m5_log_now("[SENS] VERDICT imu=DISABLED (IMU_Class が無効＝検出に失敗している)");
		}
	}

	/* ---- RTC（BM8563／PCF8563 系）---- */
	{
		const bool en = M5.Rtc.isEnabled();

		m5_log_now_u32("[SENS] Rtc.isEnabled()=", en ? 1U : 0U);
		if (en) {
			m5::rtc_date_t	d;
			m5::rtc_time_t	t;

			if (M5.Rtc.getDateTime(&d, &t)) {
				printf("[SENS]   rtc: %04d-%02d-%02d %02d:%02d:%02d\n",
					   (int)d.year, (int)d.month, (int)d.date,
					   (int)t.hours, (int)t.minutes, (int)t.seconds);
				m5_log_now("[SENS] VERDICT rtc=PASS_READ "
						   "(値の妥当性は別問題。電池未装着なら 2000-01-01 等になる)");
			}
			else {
				m5_log_now("[SENS] VERDICT rtc=FAIL_READ (getDateTime が false)");
			}
		}
		else {
			m5_log_now("[SENS] VERDICT rtc=DISABLED");
		}

		/*
		 *  RTC の生レジスタダンプ（2026-07-22 追加・read-only）
		 *
		 *  【なぜ要るか】直前の run で `getDateTime()` が **2000-00-00** を返した。
		 *  month=0 / date=0 は PCF8563(BM8563) の仕様上あり得ない（month は 1-12、
		 *  date は 1-31）。初期値の 2000-01-01 とも違う。
		 *  デコード側（`PCF8563_Class::getDateTime`）を読んだ限り BCD 変換・マスクは
		 *  正しいので、**生レジスタが 0 なのか、デコードで壊れているのか**を切り分ける。
		 *
		 *  【決定的な手掛かり：VL ビット】
		 *  PCF8563 のレジスタ 0x02(VL_seconds) の **bit7 は VL（Voltage Low）**で、
		 *  「電源が落ちたので時刻の完全性は保証されない」ことを示す。
		 *  ところが `PCF8563_Class` は `& 0x7f` でこれを**捨てており、
		 *    上位へ一度も報告しない**（PCF8563_Class.cpp:53）。
		 *  ⇒ VL=1 なら「バックアップ電池が無い／切れていて、時刻は一度も設定されて
		 *     いない」で全て説明がつき、**ドライバのバグではない**と言える。
		 *     VL=0 なのに month=0 なら、それは**本当の異常**である。
		 *
		 *  これは read-only（レジスタ読み出しのみ）。RTC への書込みはしない。
		 */
#ifndef M5_QEMU_HARNESS
		/*  QEMU には RTC が無いので外す（同上）。 */
		{
			unsigned char	raw[7] = { 0U, 0U, 0U, 0U, 0U, 0U, 0U };

			if (M5.In_I2C.readRegister(0x51, 0x02, raw, 7U, 400000U)) {
				m5_log_now("[RTC-RAW] BM8563 レジスタ 0x02-0x08 の生値:");
				m5_log_now_u32("[RTC-RAW]   0x02 VL_seconds =", raw[0]);
				m5_log_now_u32("[RTC-RAW]   0x03 minutes    =", raw[1]);
				m5_log_now_u32("[RTC-RAW]   0x04 hours      =", raw[2]);
				m5_log_now_u32("[RTC-RAW]   0x05 days       =", raw[3]);
				m5_log_now_u32("[RTC-RAW]   0x06 weekdays   =", raw[4]);
				m5_log_now_u32("[RTC-RAW]   0x07 months     =", raw[5]);
				m5_log_now_u32("[RTC-RAW]   0x08 years      =", raw[6]);
				m5_log_now_u32("[RTC-RAW] VL ビット(0x02 bit7)=",
							   ((raw[0] & 0x80U) != 0U) ? 1U : 0U);

				if ((raw[0] & 0x80U) != 0U) {
					m5_log_now("[RTC-RAW] VERDICT rtc_vl=SET_POWER_WAS_LOST "
							   "(VL=1＝電源喪失を検出。時刻は未設定で正常。"
							   "2000-00-00 はドライバのバグではない。"
							   "PCF8563_Class は VL を & 0x7f で捨てて報告しない)");
				}
				else if ((raw[5] & 0x1FU) == 0U) {
					m5_log_now("[RTC-RAW] VERDICT rtc_vl=CLEAR_BUT_MONTH_ZERO "
							   "(VL=0 なのに month レジスタが 0＝**本当の異常**。要調査)");
				}
				else {
					m5_log_now("[RTC-RAW] VERDICT rtc_vl=CLEAR_OK "
							   "(VL=0 かつ month が有効。時刻は信頼してよい)");
				}
			}
			else {
				m5_log_now("[RTC-RAW] 生レジスタの読み出しに失敗（I2C）");
			}
		}
#endif /* M5_QEMU_HARNESS */
	}

	/*
	 *  ============================================================================
	 *  AW9523B(0x58) の状態ダンプ（2026-07-22・**read-only**）
	 *  ============================================================================
	 *
	 *  【なぜドライバを書かずにダンプなのか】
	 *  AW9523B は **BUS_EN / BOOST_EN / USB_OTG_EN / カメラ reset / LCD reset** を握って
	 *  いる（下表）。**書込みは基板の電源や表示を落とし得る**ので、消費者が居ない段階で
	 *  ドライバを書くのは危険かつ「先回り」（`m5_unified_stubs.c` 冒頭の原則）。
	 *  一方、**現在の状態を読むことには即座の価値がある**：
	 *    (1) ピン対応表（下記）が**実機と合っているか**の裏取り
	 *    (2) 出典が食い違っている P0_6/P0_7・P1_4..P1_6 を**実測で決着**できる
	 *
	 *  【ピン対応】`非公開作業記録/20260722-m5-library-coverage/README.md` の調査による。
	 *  複数の独立ソース（M5GFX/M5Unified/Power_Class・esphome-yaml・CoreS3-Box・esp-bsp）
	 *  を突き合わせた結果:
	 *    P0_0 TOUCH(FT6336) reset   P0_1 BUS_OUT_EN        P0_2 AW88298 reset
	 *    P0_3 ES7210 割込み(in)     P0_4 TF/SD 検出(in)    P0_5 USB_OTG_EN
	 *    P0_6/P0_7 不明（出典が食い違う）
	 *    P1_0 カメラ reset          P1_1 LCD reset          P1_2 TOUCH_INT(in)
	 *    P1_3 AW88298 割込み(in)    P1_4..P1_6 不明        P1_7 SY7088 BOOST_EN
	 *
	 *  【レジスタ】0x00/0x01=入力ポート、0x02/0x03=出力、0x04/0x05=CONFIG(1=入力)、
	 *  0x10=チップ ID（期待値 0x23）。**全て読み出しのみ。書込みは一切しない。**
	 */
#ifndef M5_QEMU_HARNESS
	/*  QEMU には AW9523B が無いので外す（LTR と同じ理由。加えて本ハーネスは
	 *  DRAM が容量一杯で、載せると .bss が溢れてリンクが落ちる）。 */
	{
		unsigned char	id = 0U;
		unsigned char	r[6] = { 0U, 0U, 0U, 0U, 0U, 0U };

		m5_log_now("---- [AW9523] IO エキスパンダの状態（read-only）----");
		if (M5.In_I2C.readRegister(0x58, 0x10, &id, 1U, 400000U)
			&& M5.In_I2C.readRegister(0x58, 0x00, r, 6U, 400000U)) {
			m5_log_now_u32("[AW9523] ID(0x10, 期待0x23)=", id);
			m5_log_now_u32("[AW9523] IN  P0(0x00)=", r[0]);
			m5_log_now_u32("[AW9523] IN  P1(0x01)=", r[1]);
			m5_log_now_u32("[AW9523] OUT P0(0x02)=", r[2]);
			m5_log_now_u32("[AW9523] OUT P1(0x03)=", r[3]);
			m5_log_now_u32("[AW9523] CFG P0(0x04, 1=入力)=", r[4]);
			m5_log_now_u32("[AW9523] CFG P1(0x05, 1=入力)=", r[5]);

			/*  出典が食い違っていたビットの方向を実測で決着する。 */
			m5_log_now_u32("[AW9523] P0_6 方向(1=入力)=", (r[4] >> 6) & 1U);
			m5_log_now_u32("[AW9523] P0_7 方向(1=入力)=", (r[4] >> 7) & 1U);
			m5_log_now_u32("[AW9523] P1_4 方向(1=入力)=", (r[5] >> 4) & 1U);
			m5_log_now_u32("[AW9523] P1_5 方向(1=入力)=", (r[5] >> 5) & 1U);
			m5_log_now_u32("[AW9523] P1_6 方向(1=入力)=", (r[5] >> 6) & 1U);
			/*  既知ピンの現在値（表の裏取り）。 */
			m5_log_now_u32("[AW9523] P0_1 BUS_OUT_EN 出力値=", (r[2] >> 1) & 1U);
			m5_log_now_u32("[AW9523] P0_5 USB_OTG_EN 出力値=", (r[2] >> 5) & 1U);
			m5_log_now_u32("[AW9523] P1_0 カメラreset 出力値=", (r[3] >> 0) & 1U);
			m5_log_now_u32("[AW9523] P1_1 LCD reset  出力値=", (r[3] >> 1) & 1U);
			m5_log_now_u32("[AW9523] P1_7 BOOST_EN   出力値=", (r[3] >> 7) & 1U);
			m5_log_now_u32("[AW9523] P0_4 TF/SD検出  入力値=", (r[0] >> 4) & 1U);

			if (id == 0x23U) {
				m5_log_now("[AW9523] VERDICT aw9523=PASS_ID (ID=0x23 一致)");
			}
			else {
				m5_log_now("[AW9523] VERDICT aw9523=FAIL_ID "
						   "(ID が 0x23 でない。別チップか I2C 異常)");
			}
		}
		else {
			m5_log_now("[AW9523] VERDICT aw9523=FAIL_IO (I2C 読み出しに失敗)");
		}
	}

	/*  AW9523B のドライバ検査（read-only ダンプの次段）。
	 *  書くのは P0_2（AW88298 RST）だけ。LCD/カメラ/タッチの RST は
	 *  ドライバ側の許可表が拒否する。 */
	m5_aw9523_driver_check();
#endif /* M5_QEMU_HARNESS */

	/* ---- LTR-553ALS（環境光）: 最小ドライバ（m5/shim/m5_ltr553.cpp）----
	 *  QEMU ハーネスからは外す。理由は 2 つあり、どちらも実測に基づく：
	 *   (1) **QEMU に LTR-553A は存在しない**ので、確かめられるのは「I2C が失敗し
	 *       id=FAIL を返す」ことだけ＝得られる情報が小さい。
	 *   (2) **QEMU ハーネスの DRAM が容量一杯**で、本ドライバを呼ぶと
	 *       `.bss` が **1,108 バイト溢れてリンクが落ちる**（実測）。
	 *       同ハーネスは SRAM 実行のため元々きつく、S6-c で PRC2 タスクを足した
	 *       ときも同じ制約に当たってスタックを 1024B へ削っている。
	 *  ⇒ 呼ばなければ --gc-sections がドライバごと落とすので容量問題は起きない。
	 *  **実機側（seam）では常に呼ぶ**ので、検証は実機 run で行う。
	 *    QEMU で確かめられないことを「確かめた」と書かないための明示的な除外である。 */
#ifndef M5_QEMU_HARNESS
	m5_ltr553_readout();
	m5_dlight_readout();		/*  Unit DLight（外部 Port A）。同じ理由で QEMU から外す  */
	/*  G-1: GDMA M2M ブリングアップ（m5_gdma_m2m.c）。外部 HW 不要だが
	 *  QEMU の GDMA モデルは未確認なので実機のみで回す。
	 *  2026-08-08: m5_gdma_m2m.c は S3 限定になった（LX6 は GDMA を持たず、
	 *  カメラ付き M5 をサポートする計画も無い、ユーザー決定）。
	 *  本TUはkernel.h（TOPPERS_ESP32_LX6の定義元）を include しない
	 *  M5Unified/IDF-compat側なので、判定はESP-IDF自身のターゲット
	 *  マクロ（sdkconfig.h由来）を使う。 */
#ifndef CONFIG_IDF_TARGET_ESP32
	m5_gdma_m2m_bringup();
#endif
	m5_gc0308_readout();		/*  カメラ土台（read-only）。QEMU に GC0308 は無い  */
	m5_cam_signal_probe();		/*  G-3a：センサが画素を吐いているか（read-only）  */
	m5_cam_stream_try();		/*  G-3b：2 レジスタでストリームさせられるか  */
	/*  G-3e A/B（2026-07-23・実施済/復帰済）: capture 直前の stream_try を一時無効化して
	 *  も vsobs=NO_VSYNC は不変だった＝「stream_try が frame FSM を汚す」仮説は反証。
	 *  詳細は 非公開作業記録/20260722-g3-camera/RESULT-G3d.md。 */
	m5_cam_capture_try();		/*  G-3c：LCD_CAM+GDMA で画素を運ぶ  */
	/*
	 *  判定の自己検査（手順 4）。**`m5_cam_capture_try()` の後**に置く。
	 *
	 *  2026-07-25 実機 p25 で修正（初版のバグ）: 初版は
	 *  「`camstride`/`camstatic` は capture_try の中で判定されるので、汚染規則を
	 *  適用するには結果が先に要る」と考えて**前**に置いた。しかし
	 *  `m5_cam_grab_for_display()` の doc コメントが
	 *  「**`cam_fullframe_try()` の後に呼ばれることを前提とする**」と明記していた
	 *  （LCD_CAM の上流構成・GC0308 の初期化列・ピン経路がすべて capture_try の内側）。
	 *  ⇒ 前に置いた結果、**6 捕捉すべてが len=0** になり、自己検査は
	 *  「0 == 0 == 0」から `NO_DIFF`（安心に聞こえる名前）を出していた
	 *  ＝**自己検査自身が always-pass だった**。
	 *  同一 run 内の CAMDRAW（capture_try の後）は 4/4 完全長だったので、
	 *  原因はハードではなく**呼び出し順序**と確定した。
	 *
	 *  **したがって本 run では `camstride`/`camstatic` を汚染できない**
	 *  （それらは capture_try の内側で、自己検査より先に判定が出てしまう）。
	 *  真因は**測定と判定が同じ関数に癒着していること**であり、
	 *  その分離は手順 5 の作業として起票した。**できないことを「できた」と書かない。**
	 */
	/*  案 A で**別パスの自己検査は廃止した**（2 度不合格・`RESULT-step4.md`）。
	 *  自己検査は `m5_cam_draw_frames()` の中で、**camdraw 自身の反復を標本**として行う。
	 *  ⇒ 再現の失敗（時間条件が違う）と判定中立性の問題が同時に消える。 */
	m5_cam_draw_frames();		/*  P-1-1：捕捉フレームを LCD へ出す（下記）  */
	m5_cam_stream_frames();		/*  P-1-2：連続ストリーミング（下記）  */
#if defined(M5_SDSPI)
	/*
	 *  §38（2026-07-27・根本原因の修正）: **カメラ段が終わったここで GDMA ch0 を
	 *  持ち主（SPI2）へ返す**。
	 *  【なぜここか】カメラは `m5_cam_capture_try()` が張った ch0 設定を
	 *  `m5_cam_draw_frames()` / `m5_cam_stream_frames()` が**引き継いで**使う。
	 *  各関数の出口で戻すと**カメラ自身が壊れる**（試験の退行）。⇒ カメラ段の
	 *  最後、かつ SD（`m5_sd_idf_probe`・本関数のずっと下）より前のここが唯一正しい位置。
	 *  【何を直すか】カメラ診断は `m5_cam_capture.c:121` の `CAM_CH 0` 決め打ちで
	 *  ch0 の `IN_PERI_SEL` を 5(LCD_CAM) にしたまま返しており、SPI2 の RX 結線が
	 *  奪われて microSD の応答が届かなかった（README §36-結果の実機レジスタ diff）。
	 *  カメラの判定はこの時点で全部出ている（上の 4 行）ので、戻しても判定は変わらない。
	 */
	m5_gdma_ch0_restore();
#endif
#endif

	/*  P-2-1: 電池の 2 回目のサンプルと判定（1 回目は本関数の冒頭）。
	 *  上記と同じ理由で QEMU から外す。 */
#ifndef M5_QEMU_HARNESS
	m5_batt_sample(1U);
	m5_batt_verdict();
#endif

	/*
	 *  A1_M5_AUDIO_PROBE（opt-in・既定 OFF）— **リンク要求集合を測るためだけの計装**。
	 *
	 *  【なぜ要るか】`M5U_WITH_AUDIO=ON` にすると**リンクは通る**。しかしそれは
	 *  **音声 API を誰も呼んでいないから**で、`--gc-sections` が i2s を触る経路を
	 *  丸ごと落としているだけである（実測: Speaker/Mic のシンボルは 22 個 ELF に
	 *  居るのに **i2s シンボルは 1 つも無い**・未定義参照 0）。
	 *  ⇒ **「リンクが通る」は「音声が動く」ではない。**
	 *  ⇒ 本当の要求集合を知るには**呼び出しを作って参照を生かす**必要がある。
	 *
	 *  これは音声機能ではなく**見積りのための計装**である。音は出さない
	 *  （`tone()` を呼ぶが、リンクが通らなければそこまで到達しない）。
	 */
#if defined(M5_AUDIO_PROBE)
	/*
	 *  段 D: 実機で音声が起動するかを測る。
	 *  リンクが通っただけでは「使える」ではない（本プロジェクトは
	 *  「リンクは通ったのに i2s シンボルが 0 個」を既に踏んでいる）。
	 *  ⇒ **実機で `begin()` が成功するか**を判定にする。
	 *  それでも「音が鳴った」は主張しない——**マイクで録るまでは人の耳が要る**。
	 */
	{
		bool	ack_before, ack_after, spk_ok, mic_ok, playing;
		uint8_t	dummy = 0U;

		m5_log_now("==== [AUDIO] 段D 実機で音声を起動する ====");
		/*  AW88298(0x36) が ACK するか＝リセットが外れているか（AW9523 の成果）  */
		ack_before = M5.In_I2C.readRegister(0x36U, 0x00U, &dummy, 1U, 400000U);
		m5_log_now_u32("[AUDIO] AW88298(0x36) ACK（begin 前・1=ACK）=",
					   (unsigned int)(ack_before ? 1U : 0U));

		spk_ok = M5.Speaker.begin();
		m5_log_now_u32("[AUDIO] M5.Speaker.begin() の戻り値=", (unsigned int)(spk_ok ? 1U : 0U));
		/*  `isEnabled()` は **成功を意味しない**（実機 p36 の指摘）。
		 *  `Speaker_Class.hpp:97` は `_cfg.pin_data_out >= 0` を返すだけの
		 *  **設定の確認**であって、`begin()` の成否とは無関係。
		 *  ⇒ 誤読を招くので「設定値」であることを明記して出す。 */
		m5_log_now_u32("[AUDIO]   Speaker.isEnabled()（設定の確認。成否ではない）=",
					   (unsigned int)(M5.Speaker.isEnabled() ? 1U : 0U));

		/*  2026-08-01: 既定音量（M5Unified _master_volume=64）に頼らず、
		 *  明示的に安全な音量へ落としてから鳴らす。 */
		M5.Speaker.setVolume(24);
		M5.Speaker.setAllChannelVolume(24);
		/*  440Hz を 200ms 鳴らす。「鳴った」は主張しない（人の耳が要る）。 */
		(void) M5.Speaker.tone(440.0f, 200);
		playing = M5.Speaker.isPlaying();
		m5_log_now_u32("[AUDIO] tone 直後の isPlaying()（1=再生中）=",
					   (unsigned int)(playing ? 1U : 0U));

		/*
		 *  ============================================================
		 *  段 S-1〜S-5 は **CoreS3(S3) 専用**である（BL-B-2・2026-08-13）
		 *  ============================================================
		 *  理由は 2 つある。
		 *
		 *  (1) **番地とピン番号が S3 のもの**。以下のブロックは GPIO_IN
		 *      (0x6000403C/0x60004040)・IO_MUX(0x60009000)・GPIO_ENABLE
		 *      (0x60004020/0x6000402C)・GPIO_FUNCn_OUT_SEL(0x60004554) を
		 *      **直に**読む。
		 *      初版のこのコメントは「LX6 では 0x6000_xxxx は未マップだから
		 *        読んだ瞬間に例外」と書いていたが、**それは誤りだった**——
		 *        同じ関数の `[CAMSIG]` 段が LX6 実機で同じ番地を読んで
		 *        **例外を出さず値を返している**（2026-08-13 実測・
		 *        `非公開作業記録/20260813-blb2-spksig/logs/lx6-audio-run2.log`）。
		 *        無印 ESP32 も周辺空間を 0x6000_0000 側に持つ
		 *        （IDF 自身の `soc/esp32/include/soc/regi2c_defs.h` が
		 *         `ANA_CONFIG_REG 0x6000E044` と書いている）。
		 *      ⇒ **落ちないぶん、むしろ悪い**。GPIO_IN/IO_MUX/GPIO_ENABLE は
		 *        オフセットまで S3 と一致する（IDF の gpio_reg.h 実測: 両チップとも
		 *        +0x3C/+0x40/+0x20/+0x2C）が、`GPIO_FUNCn_OUT_SEL_CFG` は
		 *        **LX6=+0x530 / S3=+0x554 で違う**し、そもそも見ているピン番号
		 *        （DOUT=13・BCK=34・WS=33・NC=SCL11）は**CoreS3 の配線**である。
		 *        LX6 で撃てば **例外も出さずに無意味な数**が出て、
		 *        判定名だけが FAIL/PASS の顔をする。
		 *  (2) **観測対象そのものが存在しない**（こちらは単独で決定的）。M5Stack Core Basic の
		 *      スピーカは `M5Unified.cpp` の `board_M5Stack` 枝が示すとおり
		 *      **内蔵 DAC (GPIO25) + NS4148 アンプ**（`use_dac=true`,
		 *      `i2s_port=I2S_NUM_0`）で、**デジタルの DOUT 線が無い**。
		 *      S-1/S-2/S-3/S-5 が測っているのは「I2S の SD_OUT ピンの
		 *      ビットが遷移するか」なので、LX6 では**測る対象が無い**——
		 *      FAIL でも PASS でもなく **NA（適用外）**である。
		 *  ⇒ LX6 では判定名を出すが、値は `NA_*` で、FAIL とは別語にする
		 *     （FAIL を出すと「LX6 で音が壊れている」と読まれる）。
		 */
#if !defined(CONFIG_IDF_TARGET_ESP32)
		/*
		 *  段 S-1: **スピーカのデータ線が鳴っている間だけ動くか**を見る。
		 *
		 *  【なぜこれで良いか】マイク側で **同じ道具（GPIO_IN の高速直読み）が
		 *  実機で FAIL を返した実績**がある（`micsig=FAIL_SDIN_STATIC`・p44）。
		 *  ⇒ **always-pass の計器ではない**ことが実証済み。
		 *
		 *  CoreS3 のスピーカは `bck=34 / ws=33 / data_out=**13** / I2S_NUM_1`
		 *  （`M5Unified.cpp:2262-2266`。マイクと BCK/WS/ポートを共有する）。
		 *  **positive control**: BCK(34) は ESP32 が駆動するので鳴っていても
		 *  黙っていてもトグルする。**本命の対比**は「**tone 中**は DOUT が動き、
		 *  **無音**では止まる」——これは**クロックではなくデータ**を見ている証拠になる。
		 *  **negative control**: 内蔵 I2C SCL(11) は静止。
		 *
		 *  これでも「**音が出た**」とは名乗らない。名乗れるのは
		 *  「**ESP32 がアンプへ音のデータを送り出している**」までである。
		 */
		{
			volatile uint32_t *const in0   = (volatile uint32_t *)(uintptr_t)0x6000403CU;
			volatile uint32_t *const in1   = (volatile uint32_t *)(uintptr_t)0x60004040U;
			volatile uint32_t *const iomux = (volatile uint32_t *)(uintptr_t)0x60009000U;
			const unsigned int	NS = 4096U;
			unsigned int		k;
			unsigned int		t_dout = 0U, t_bck = 0U, t_ctl = 0U;
			unsigned int		q_dout = 0U, q_bck = 0U;
			unsigned int		ie_dout = (iomux[13 + 1] >> 9) & 1U;

			for (k = 0U; k < NS; ++k) {		/* ---- tone 中 ---- */
				const uint32_t	s0 = *in0, s1 = *in1;

				if ((s0 >> 13) & 1U) { t_dout++; }
				if ((s1 >> (34 - 32)) & 1U) { t_bck++; }
				if ((s0 >> 11) & 1U) { t_ctl++; }
			}
			esp_rom_delay_us(400000U);		/* 鳴り終わるまで待つ */
			for (k = 0U; k < NS; ++k) {		/* ---- 無音（begin 済み・停止後）---- */
				const uint32_t	s0 = *in0, s1 = *in1;

				if ((s0 >> 13) & 1U) { q_dout++; }
				if ((s1 >> (34 - 32)) & 1U) { q_bck++; }
			}

			m5_log_now_u32("[AUDIO]   S-1 サンプル数=", NS);
			m5_log_now_u32("[AUDIO]   S-1 FUN_IE DOUT(13)=", ie_dout);
			m5_log_now_u32("[AUDIO]   S-1 tone 中 DOUT(13) の 1 回数=", t_dout);
			m5_log_now_u32("[AUDIO]   S-1 無音   DOUT(13) の 1 回数=", q_dout);
			m5_log_now_u32("[AUDIO]   S-1 tone 中 BCK(34)（PC）=", t_bck);
			m5_log_now_u32("[AUDIO]   S-1 無音   BCK(34)（PC）=", q_bck);
			m5_log_now_u32("[AUDIO]   S-1 NC 内蔵SCL(11)=", t_ctl);

			if ((t_ctl != 0U) && (t_ctl != NS)) {
				m5_log_now("[AUDIO] VERDICT spksig=FAIL_NC_STATIC_PIN_TOGGLES "
						   "(静止のはずの内蔵 SCL がトグルして見える＝**測り方が壊れている**)");
			}
			else if (ie_dout == 0U) {
				m5_log_now("[AUDIO] VERDICT spksig=UNOBSERVABLE_IE_OFF "
						   "(DOUT(13) の FUN_IE が 0＝GPIO_IN は常に 0 を読む。"
						   "「静止」と区別がつかない。失敗ではなく**観測不能**)");
			}
			else if ((t_bck == 0U) || (t_bck == NS)) {
				m5_log_now("[AUDIO] VERDICT spksig=FAIL_NO_BCK "
						   "(ESP32 が駆動するはずの BCK が tone 中に動いていない＝"
						   "I2S がクロックを出していない)");
			}
			else if ((t_dout == 0U) || (t_dout == NS)) {
				m5_log_now("[AUDIO] VERDICT spksig=FAIL_DOUT_STATIC "
						   "(BCK は動いているのに tone 中の DOUT が静止＝"
						   "**アンプへデータが送られていない**)");
			}
			else if ((q_dout != 0U) && (q_dout != NS)) {
				m5_log_now("[AUDIO] VERDICT spksig=INCONCLUSIVE_DOUT_ALWAYS_MOVES "
						   "(無音でも DOUT が動いている＝動きを tone に帰属できない。"
						   "試験の不成立であって失敗ではない)");
			}
			else {
				m5_log_now("[AUDIO] VERDICT spksig=PASS_DOUT_MOVES_ONLY_WITH_TONE "
						   "(tone 中だけ DOUT が動き無音では止まる＝**ESP32 が"
						   "アンプへ音のデータを送り出している**。"
						   "それでも「音が出た」とは名乗らない——空気の振動は見ていない)");
			}
		}
		m5_log_now_u32("[AUDIO]   400ms 後の isPlaying()（0 が期待）=",
					   (unsigned int)(M5.Speaker.isPlaying() ? 1U : 0U));

		/*
		 *  段 S-2（2026-07-26・**実機 p46 の結果を受けて**）:
		 *  `spksig=FAIL_DOUT_STATIC` の**原因を 2 つに割る**。
		 *
		 *  p46 の実測: FUN_IE(13)=1（観測可能）・NC 静止・BCK は tone 中も無音も
		 *  トグル（2032/2048 と 2048/4096）——**なのに DOUT(13) は両方とも 0/4096**。
		 *  ⇒ 「アンプへ届いていない」と書いたが、実は**2 通りある**:
		 *   (a) **ピンが I2S1 の SD_OUT に繋がっていない**（GPIO マトリクスの配線）
		 *   (b) **繋がっているが送っているデータが全部 0**（音量・チャネル音量が 0 等）
		 *  どちらかで次の手が全く違うので、**推測せずに割る**。
		 *
		 *  (a) は `GPIO_FUNCn_OUT_SEL_CFG`（0x60004554 + 4n）の下位 9 ビットを読む。
		 *      `I2S1O_SD_OUT_IDX=30`・`I2S1O_BCK_OUT_IDX=28`（`soc/gpio_sig_map.h`）。
		 *      **PC は BCK(34)**——実際にトグルしている線なので、その out_sel が 28 で
		 *      あることは**レジスタの読み方が正しいことの実演**になる。
		 *  (b) は音量を最大にして**もう一度鳴らして測り直す**。
		 *      変われば音量が原因、変わらなければ違う。
		 */
		{
			volatile uint32_t *const outsel = (volatile uint32_t *)(uintptr_t)0x60004554U;
			volatile uint32_t *const in0    = (volatile uint32_t *)(uintptr_t)0x6000403CU;
			volatile uint32_t *const in1    = (volatile uint32_t *)(uintptr_t)0x60004040U;
			const unsigned int	NS = 4096U;
			unsigned int		os13 = outsel[13] & 0x1ffU;
			unsigned int		os34 = outsel[34] & 0x1ffU;
			unsigned int		k, v_dout = 0U, v_bck = 0U, v_ctl = 0U;

			m5_log_now_u32("[AUDIO]   S-2 out_sel[13]（期待 30=I2S1O_SD_OUT）=", os13);
			m5_log_now_u32("[AUDIO]   S-2 out_sel[34]（PC・期待 28=I2S1O_BCK_OUT）=", os34);
			m5_log_now_u32("[AUDIO]   S-2 Speaker.getVolume()=",
						   (unsigned int) M5.Speaker.getVolume());

			if (os34 != 28U) {
				m5_log_now("[AUDIO] VERDICT spkroute=INCONCLUSIVE_PC_ROUTE_UNEXPECTED "
						   "(トグルしている BCK の out_sel が 28 でない＝**レジスタの"
						   "読み方が違う**。DOUT 側の値も信用できない)");
			}
			else if (os13 != 30U) {
				m5_log_now("[AUDIO] VERDICT spkroute=FAIL_DOUT_NOT_ROUTED "
						   "(DOUT(13) が I2S1 の SD_OUT に繋がっていない＝"
						   "**GPIO マトリクスの配線が入っていない**。データの中身以前の問題)");
			}
			else {
				m5_log_now("[AUDIO] VERDICT spkroute=PASS_DOUT_ROUTED_TO_I2S "
						   "(配線は入っている＝静止の原因は**送っているデータが 0** の側)");
			}

			/*
			 *  ---- (b) 音量を上げて鳴らし直す ----
			 *  2026-08-01: DOUT の判定は**ビット遷移の有無**を見ているだけで
			 *  音量（サンプル振幅）には依存しない。実機で耳に聞こえる音量として
			 *  安全な値（既定 255 → 24）に下げる。診断の意味は変わらない。
			 */
			M5.Speaker.setVolume(24);
			M5.Speaker.setAllChannelVolume(24);
			(void) M5.Speaker.tone(440.0f, 300);
			for (k = 0U; k < NS; ++k) {
				const uint32_t	s0 = *in0, s1 = *in1;

				if ((s0 >> 13) & 1U) { v_dout++; }
				if ((s1 >> (34 - 32)) & 1U) { v_bck++; }
				if ((s0 >> 11) & 1U) { v_ctl++; }
			}
			esp_rom_delay_us(400000U);
			m5_log_now_u32("[AUDIO]   S-2 音量最大 tone 中 DOUT(13)=", v_dout);
			m5_log_now_u32("[AUDIO]   S-2 音量最大 tone 中 BCK(34)（PC）=", v_bck);
			m5_log_now_u32("[AUDIO]   S-2 NC 内蔵SCL(11)=", v_ctl);

			/*
			 *  段 S-5（2026-07-26・**私が同じ罠に落ちたことに気づいて**）:
			 *  **鳴り始めるまで待ってから、時間をずらして何度も測る。**
			 *
			 *  【なぜ】p48 で `spkwrite=PASS_NONZERO_PAYLOAD` が出た——
			 *  `i2s_channel_write` は **267 回**呼ばれ、**非ゼロのバイトが 106,716**
			 *  ドライバへ入り、**74,368 バイトが実際に書けている**。
			 *  ⇒ **データは確かに流れている**。なのに DOUT は 0/4096 だった。
			 *
			 *  思い当たったのは**マイクで踏んだのと同じ罠**である: `tone()` は
			 *  **非同期**で、私は**呼んだ直後の数百マイクロ秒**しか見ていなかった。
			 *  マイクは `begin()` から **約 120 tick** 必要だった。
			 *  ⇒ **スピーカにも立ち上がりがあるなら、私の窓は早すぎる。**
			 *
			 *  ⇒ 500ms 鳴らし、**20 tick 間隔で 6 回**測る。1 回でも動けば「動いた」。
			 *  これは「測り方が悪かった」と「本当に静止している」を分ける。
			 */
			{
				volatile uint32_t *const in0 = (volatile uint32_t *)(uintptr_t)0x6000403CU;
				volatile uint32_t *const in1 = (volatile uint32_t *)(uintptr_t)0x60004040U;
				const unsigned int	NS = 4096U;
				unsigned int		w, k, moved = 0U, bckmoved = 0U;

				M5.Speaker.setVolume(24);		/* 2026-08-01: 255→24（安全な音量。DOUT判定は振幅非依存） */
				M5.Speaker.setAllChannelVolume(24);
				(void) M5.Speaker.tone(880.0f, 500);
				for (w = 0U; w < 6U; w++) {
					unsigned int	d = 0U, b = 0U;

					vTaskDelay(20);		/* 譲る。ビジーウェイトでは spk_task が走れない */
					for (k = 0U; k < NS; ++k) {
						const uint32_t	s0 = *in0, s1 = *in1;

						if ((s0 >> 13) & 1U) { d++; }
						if ((s1 >> (34 - 32)) & 1U) { b++; }
					}
					m5_log_now_u32("[AUDIO]   S-5 窓（20 tick 刻み）=", w);
					m5_log_now_u32("[AUDIO]     DOUT(13) の 1 回数=", d);
					m5_log_now_u32("[AUDIO]     BCK(34) の 1 回数（PC）=", b);
					if ((d != 0U) && (d != NS)) { moved++; }
					if ((b != 0U) && (b != NS)) { bckmoved++; }
				}
				m5_log_now_u32("[AUDIO]   S-5 DOUT が動いた窓の数（6 中）=", moved);
				m5_log_now_u32("[AUDIO]   S-5 BCK が動いた窓の数（PC・6 のはず）=", bckmoved);
				esp_rom_delay_us(300000U);

				if (bckmoved == 0U) {
					m5_log_now("[AUDIO] VERDICT spkwave=INCONCLUSIVE_NO_BCK_ANY_WINDOW "
							   "(PC の BCK がどの窓でも動かない＝I2S が鳴っていないか"
							   "測り方が壊れている。DOUT の値は読めない)");
				}
				else if (moved > 0U) {
					m5_log_now("[AUDIO] VERDICT spkwave=PASS_DOUT_MOVES_IN_SOME_WINDOW "
							   "(時間をずらしたら DOUT が動いた＝**前の静止は"
							   "私の窓が早すぎただけ**。ESP32 はアンプへ音のデータを"
							   "送り出している。それでも「音が出た」とは名乗らない)");
				}
				else {
					m5_log_now("[AUDIO] VERDICT spkwave=FAIL_DOUT_STATIC_ALL_WINDOWS "
							   "(500ms のあいだ 6 窓とも DOUT が静止＝**窓の位置の"
							   "問題ではない**。書き込みは通っているのに線が動かない)");
				}
			}

			/*
			 *  段 S-3（2026-07-26・**p47 の結果を受けて**）:
			 *  配線（`out_sel[13]=30`）も音量も原因ではなかった。残る筋は
			 *  **そもそもピンが出力になっていない**（GPIO の出力許可 OE）。
			 *
			 *  GPIO マトリクスの `out_sel` は「どの信号を出すか」で、
			 *  **出すか出さないか**は `GPIO_ENABLE_REG`（0x60004020／32 番以上は
			 *  0x6000402C）の当該ビットである。**両方揃って初めて線が動く。**
			 *  OE が 0 なら、信号は繋がっていてもピンは入力のままで **0 を読む**——
			 *  今まさに見えている像と一致する。
			 *
			 *  **PC は BCK(34)**: 実際にトグルしている線なので **OE は必ず 1**。
			 *  そうでなければ私のレジスタの読み方が違う。
			 */
			{
				volatile uint32_t *const en0 = (volatile uint32_t *)(uintptr_t)0x60004020U;
				volatile uint32_t *const en1 = (volatile uint32_t *)(uintptr_t)0x6000402CU;
				unsigned int	oe13 = (unsigned int)((*en0 >> 13) & 1U);
				unsigned int	oe34 = (unsigned int)((*en1 >> (34 - 32)) & 1U);
				unsigned int	oe33 = (unsigned int)((*en1 >> (33 - 32)) & 1U);

				m5_log_now_u32("[AUDIO]   S-3 OE DOUT(13)（1=出力許可）=", oe13);
				m5_log_now_u32("[AUDIO]   S-3 OE BCK(34)（PC・1 のはず）=", oe34);
				m5_log_now_u32("[AUDIO]   S-3 OE WS(33)=", oe33);
				if (oe34 == 0U) {
					m5_log_now("[AUDIO] VERDICT spkoe=INCONCLUSIVE_PC_OE_UNEXPECTED "
							   "(トグルしている BCK の OE が 0 に見える＝**レジスタの"
							   "読み方が違う**。DOUT 側の値も信用できない)");
				}
				else if (oe13 == 0U) {
					m5_log_now("[AUDIO] VERDICT spkoe=FAIL_DOUT_OE_OFF "
							   "(DOUT(13) の出力許可が落ちている＝信号は結線されている"
							   "のに**ピンが出力になっていない**。これなら線が 0 のままで当然)");
				}
				else {
					m5_log_now("[AUDIO] VERDICT spkoe=PASS_DOUT_OE_ON "
							   "(出力許可も入っている＝配線・音量・OE のいずれでもない。"
							   "**送っているデータそのものが 0**である線が濃くなった)");
				}
			}

			if ((v_ctl != 0U) && (v_ctl != NS)) {
				m5_log_now("[AUDIO] VERDICT spkvol=FAIL_NC_STATIC_PIN_TOGGLES "
						   "(測り方が壊れている)");
			}
			else if ((v_bck == 0U) || (v_bck == NS)) {
				m5_log_now("[AUDIO] VERDICT spkvol=FAIL_NO_BCK "
						   "(BCK が動いていない＝I2S が鳴らしていない)");
			}
			else if ((v_dout != 0U) && (v_dout != NS)) {
				m5_log_now("[AUDIO] VERDICT spkvol=PASS_MAX_VOLUME_MOVES_DOUT "
						   "(音量を最大にしたら DOUT が動いた＝**静止の原因は音量**"
						   "だった。既定の 64 では 0 に量子化されていた疑い)");
			}
			else {
				m5_log_now("[AUDIO] VERDICT spkvol=FAIL_STILL_STATIC "
						   "(音量を最大にしても DOUT は静止＝**音量ではない**。"
						   "spkroute の値を見て次を決めること)");
			}
		}
#else	/* CONFIG_IDF_TARGET_ESP32（LX6・Core Basic） */
		/*
		 *  LX6 側: 上のブロックは撃たない。**測る対象が無い**ことを明示して、
		 *  代わりに**チップ非依存で意味のある観測**だけを残す:
		 *   ・`Speaker.begin()` の戻り値（上で既に出している）
		 *   ・`isPlaying()` の 1→0 遷移（下）
		 *   ・`spkwrite`（`i2s_channel_write` を --wrap で数えた実データ量。下段）
		 *  これらは「アンプへデータが渡った」までしか言わない。
		 *  **Core Basic には内蔵マイクが無い**（`board_M5Stack` 枝の
		 *    `mic_cfg` は M5GO ベース底面の ADC マイク GPIO34 前提）ので、
		 *    S3 で使えた positive control（`audiopc`＝tone でマイク実測値が
		 *    上がる）は **LX6 では成立しない**。
		 *  ⇒ **LX6 で「音が出た」を機械で確かめる手段は現状無い。人の耳が要る。**
		 */
		m5_log_now("[AUDIO] VERDICT spksig=NA_DAC_NO_DIGITAL_DOUT "
				   "(Core Basic のスピーカは内蔵DAC(GPIO25)+NS4148 で"
				   "デジタル DOUT 線が無い＝この判定は適用外。FAIL ではない)");
		m5_log_now("[AUDIO] VERDICT spkwave=NA_DAC_NO_DIGITAL_DOUT "
				   "(同上)");
		m5_log_now("[AUDIO] VERDICT spkroute=NA_DAC_NO_DIGITAL_DOUT "
				   "(同上)");
		m5_log_now("[AUDIO] VERDICT spkoe=NA_DAC_NO_DIGITAL_DOUT "
				   "(同上)");
		m5_log_now("[AUDIO] VERDICT spkvol=NA_DAC_NO_DIGITAL_DOUT "
				   "(同上)");
		esp_rom_delay_us(400000U);	/* 鳴り終わるまで待つ（S3 側 S-1 と同じ間・**譲らない**） */
		m5_log_now_u32("[AUDIO]   400ms ビジー待ち後の isPlaying()（0 が期待）=",
					   (unsigned int)(M5.Speaker.isPlaying() ? 1U : 0U));
		/*  譲ってからもう一度見る。ビジー待ちでは spk_task が走れない
		 *  （S3 側 段S-5 が同じ罠を記録している）ので、**譲る/譲らない**を
		 *  分けないと「鳴っていない」と「測り方が悪い」が混ざる。 */
		vTaskDelay(60);
		m5_log_now_u32("[AUDIO]   vTaskDelay(60) 後の isPlaying()（0 が期待）=",
					   (unsigned int)(M5.Speaker.isPlaying() ? 1U : 0U));
		/*  チップ非依存の観測: `i2s_channel_write` へ実データが入ったか
		 *  （--wrap の計数。S3 側 段S-4 と同じ変数を、LX6 でも早い段階で読む）。 */
		{
			extern volatile uint32_t	m5_i2s_wr_calls;
			extern volatile uint32_t	m5_i2s_wr_bytes;
			extern volatile uint32_t	m5_i2s_wr_written;
			extern volatile uint32_t	m5_i2s_wr_nonzero;
			extern volatile uint32_t	m5_i2s_wr_err;
			unsigned int	wc = (unsigned int) m5_i2s_wr_calls;
			unsigned int	wn = (unsigned int) m5_i2s_wr_nonzero;

			m5_log_now_u32("[AUDIO]   LX6 i2s_channel_write 呼出し回数=", wc);
			m5_log_now_u32("[AUDIO]     要求バイト累計=", (unsigned int) m5_i2s_wr_bytes);
			m5_log_now_u32("[AUDIO]     実際に書けたバイト累計=",
						   (unsigned int) m5_i2s_wr_written);
			m5_log_now_u32("[AUDIO]     非ゼロのバイト数=", wn);
			m5_log_now_u32("[AUDIO]     エラー回数=", (unsigned int) m5_i2s_wr_err);
			if (wc == 0U) {
				m5_log_now("[AUDIO] VERDICT spkwrite=FAIL_NO_WRITE "
						   "(i2s_channel_write が一度も呼ばれていない＝"
						   "spk_task が走っていないか tone が届いていない)");
			}
			else if (wn == 0U) {
				m5_log_now("[AUDIO] VERDICT spkwrite=FAIL_ALL_ZERO_PAYLOAD "
						   "(呼ばれているが中身が全部 0)");
			}
			else {
				m5_log_now("[AUDIO] VERDICT spkwrite=PASS_NONZERO_PAYLOAD "
						   "(非ゼロのデータが I2S ドライバへ入った。"
						   "空気が振動したことは主張しない——人の耳が要る)");
			}
		}
		/*
		 *  LM-N-6 切り分け（2026-08-13）: 候補 (a)＝割込みが確保・配送
		 *  されているかを esp_shim_intr.c の帳簿で直接数える。
		 *
		 *  机上の予想（撃つ前に固定）: seam-lx6-m5-wifi の cfg
		 *  （m5_wifi_smoke.cfg）は LX6 でスロット登録ブロックを
		 *  `#ifndef TOPPERS_ESP32_LX6` で除外している（音声が来る前の
		 *  「SD-SPI を使わないから不要」という判断）。生成物 kernel_cfg.c に
		 *  esp_shim_intr_isr への参照が 0 件であることを確認済み。
		 *  ⇒ 予想: alloc=1（確保は成功）・ena_fail=1（線4 が cfg に無い）・
		 *    isr[0]=0（配送されない）。これが出れば候補 (a) 確定。
		 *  syslog の同種の行は前回採取で欠落した（非同期落ち）ので、
		 *  ここで m5_log_now（同期）により読む。
		 */
		{
			extern volatile uint32_t	esp_shim_intr_n_alloc;
			extern volatile uint32_t	esp_shim_intr_n_alloc_fail;
			extern volatile uint32_t	esp_shim_intr_n_ena_fail;
			extern volatile uint32_t	esp_shim_intr_n_isr[];
			extern volatile uint32_t	esp_shim_intr_n_call[];

			m5_log_now_u32("[AUDIO] INTR alloc(成功)=",
						   (unsigned int) esp_shim_intr_n_alloc);
			m5_log_now_u32("[AUDIO] INTR alloc_fail(枯渇)=",
						   (unsigned int) esp_shim_intr_n_alloc_fail);
			m5_log_now_u32("[AUDIO] INTR ena_fail(線がcfgに無い疑い)=",
						   (unsigned int) esp_shim_intr_n_ena_fail);
			m5_log_now_u32("[AUDIO] INTR isr[0](配送された回数)=",
						   (unsigned int) esp_shim_intr_n_isr[0]);
			m5_log_now_u32("[AUDIO] INTR call[0](handler呼出し回数)=",
						   (unsigned int) esp_shim_intr_n_call[0]);
		}
#endif	/* !CONFIG_IDF_TARGET_ESP32 */
		ack_after = M5.In_I2C.readRegister(0x36U, 0x00U, &dummy, 1U, 400000U);
		m5_log_now_u32("[AUDIO] AW88298 ACK（tone 後）=", (unsigned int)(ack_after ? 1U : 0U));
		/*  どこで止まったかを一意にするための印（2026-08-13・BL-B-2）。
		 *  LX6 の初回 run はこの直後から一切出力が無くなった＝
		 *  `Speaker.end()` から戻っていない疑いを、印で切り分ける。 */
		m5_log_now("[AUDIO] --- M5.Speaker.end() 呼出し直前 ---");
		M5.Speaker.end();
		m5_log_now("[AUDIO] --- M5.Speaker.end() から復帰 ---");

		mic_ok = M5.Mic.begin();
		m5_log_now_u32("[AUDIO] M5.Mic.begin() の戻り値=", (unsigned int)(mic_ok ? 1U : 0U));
		m5_log_now_u32("[AUDIO]   Mic.isEnabled()=",
					   (unsigned int)(M5.Mic.isEnabled() ? 1U : 0U));
		M5.Mic.end();

		/*  ---- 判定 ----
		 *  名前には観測した事実だけを書く。「音が出た」とは名乗らない。 */
		/*  LX6(Core Basic) では `ack_before` を門にしない（BL-B-2・2026-08-13）。
		 *  Core Basic のアンプは **NS4148**——**I2C を持たないアナログアンプ**であり、
		 *  AW88298(0x36) が ACK しないのは**当然**である。ここを門にすると
		 *  「Speaker.begin() が成功していても常に INCONCLUSIVE_NO_AMP」という
		 *  always-inconclusive の判定になる（＝測っていないのに測った顔をする）。
		 *  ⇒ LX6 では `spk_ok` を主判定にする。ただし Core Basic には
		 *    内蔵マイクが無いので `mic_ok` は期待値が偽であり、
		 *    `PASS_SPK_AND_MIC_BEGAN` は LX6 では出ない（出たらむしろ怪しい）。 */
#if !defined(CONFIG_IDF_TARGET_ESP32)
		if (!ack_before) {
			m5_log_now("[AUDIO] VERDICT audio=INCONCLUSIVE_NO_AMP "
					   "(AW88298 が最初から ACK しない＝試験の不成立。失敗ではない)");
		}
		else if (spk_ok && mic_ok) {
#else
		if (spk_ok && mic_ok) {
#endif
			m5_log_now("[AUDIO] VERDICT audio=PASS_SPK_AND_MIC_BEGAN "
					   "(Speaker/Mic とも begin() が成功した。"
					   "音が出たことは主張しない——人の耳が要る)");
		}
		else if (spk_ok) {
			m5_log_now("[AUDIO] VERDICT audio=PARTIAL_SPK_ONLY "
					   "(Speaker だけ成功。Mic は失敗。値は上のログ)");
		}
		else {
			/*  文言を直した（実機 p36 の指摘）。初版は「I2S かクロックを疑う」と
			 *  書いていたが、実際の失敗は**セマフォ確保**で、I2S 周辺には到達すら
			 *  していなかった。判定文字列だけ読んだ人が**別のサブシステムを
			 *  追いかける**ことになる。⇒ **原因を決めつけず、ログを見ろと書く。** */
			m5_log_now("[AUDIO] VERDICT audio=FAIL_SPK_BEGIN "
					   "(Speaker.begin() が失敗した。原因は決めつけない——"
					   "直前の i2s_common / m5_shim のログ行を読むこと)");
		}
		/*
		 *  ============================================================
		 *  段 D-0: **マイク単独**——「マイクが何か拾えるか」だけを測る
		 *  ============================================================
		 *
		 *  なぜこれを**先に**やるのか（3 run 無駄にした反省）:
		 *  PC v1/v2 は「tone を鳴らして振幅が上がるか」という**合成問題**だった。
		 *  ⇒ Speaker が I2S を握ると `Mic.begin()` が落ちるので、**判定が
		 *  `INCONCLUSIVE_NO_RECORD` で短絡**し、より手前の問い——
		 *  **そもそもマイクは 1 サンプルでもデータを吐くのか**——に
		 *  **一度も答えられていない**（実機 p38/p39/p40 の 3 run）。
		 *  しかも (1) 単独では `record()=1・256 サンプル全 0` が**2 run 連続**で
		 *  取れているのに、判定がそれを**見ていなかった**。
		 *  ⇒ **単独で成立する問いを、合成問題より先に置く。**
		 *
		 *  Speaker は**一切開かない**（CoreS3 は Mic も Speaker も同じ
		 *  `I2S_NUM_1` を使うので、開いた時点で交絡する）。
		 *
		 *  「全 0」の原因は 2 通りあり、**区別しないと次の手が決まらない**:
		 *   (a) `mic_task` が走っていない（我々のシムの task/notify が届いていない）
		 *       ⇒ バッファは誰も書かないので当然 0
		 *   (b) `mic_task` は走ったが I2S/ES7210 が 0 を返している
		 *  ⇒ `isRecording()` の 0→1→0 遷移を**観測して**区別する。
		 *  `_is_recording` は **`mic_task` の中でしか変わらない**
		 *  （`Mic_Class.cpp`）ので、**1 を見たことは task が走った証拠**である。
		 */
		{
			static int16_t	rec_a[256], rec_b[256];
			int32_t			amp_a = 0, amp_b = 0;
			int				nz_a = 0, nz_b = 0, diff = 0;
			bool			mb, ra, rb, saw_rec = false;
			int				i, waits;
			/*  D-0b（ES7210 が設定されたか）用  */
			bool			es_ack = false;
			int				es_bck = -1;
			uint8_t			es_r01 = 0U, es_r4c = 0U;
			/*  D-0c（I2S/GDMA の割込みが発火したか）用  */
			bool			slot_before[8], slot_new[8];
			unsigned int	isr_at_rec[8];
			int				nslot, si, n_newslot = 0, n_fired = 0;
			/*  D-0w（ES7210 の暖機時間）用  */
			int				warm_k = -1;

			m5_log_now("[AUDIO] ---- 段D-0: マイク単独（Speaker は開かない）----");
			for (i = 0; i < 256; i++) { rec_a[i] = 0; rec_b[i] = 0; }

			/*
			 *  段 D-0b（2026-07-26 追加）: **ES7210 が設定されたのか**を測る。
			 *
			 *  【なぜ要るか】D-0 初回の実機で `micraw=FAIL_ALL_ZERO_SAMPLES` が出た
			 *  ——`mic_task` は走った（`isRecording()` が 1 を経由・16 tick で自然終了）
			 *  のに **256 標本すべて 0**。⇒ 原因は**シムではなく I2S/ES7210 側**に絞れた。
			 *
			 *  M5Unified の ES7210 初期化 `_microphone_enabled_cb_cores3` は
			 *  **`cfg.pin_bck == GPIO_NUM_34` でしか走らない**（`M5Unified.cpp:753`）。
			 *  ⇒ ピンマップが違えば **I2C を 1 バイトも書かずに true を返す**。
			 *  ELF には初期化表（29 エントリ・58 バイト）が実在することは確認済みなので、
			 *  「コンパイルで消えた」ではない。**呼ばれたか／書けたか**が問題。
			 *
			 *  測り方は **レジスタ読み返し**にする（「呼んだはず」ではなく「書けた」）:
			 *  初期化表の最後は `{0x01, 0x14}`（CLK_ON_OFF）・途中に `{0x4C, 0xFF}`。
			 *  ⇒ `begin()` 後にこの 2 本を読んで一致するなら**書き込みは届いている**。
			 */
			{
				auto	mc = M5.Mic.config();
				uint8_t	r01 = 0U, r4c = 0U;
				bool	ack0;

				m5_log_now_u32("[AUDIO]   D-0b Mic cfg pin_bck（34 でないと ES7210 初期化が走らない）=",
							   (unsigned int) mc.pin_bck);
				m5_log_now_u32("[AUDIO]   D-0b Mic cfg pin_ws=",       (unsigned int) mc.pin_ws);
				m5_log_now_u32("[AUDIO]   D-0b Mic cfg pin_data_in=",  (unsigned int) mc.pin_data_in);
				m5_log_now_u32("[AUDIO]   D-0b Mic cfg pin_mck=",      (unsigned int) mc.pin_mck);
				m5_log_now_u32("[AUDIO]   D-0b Mic cfg i2s_port=",     (unsigned int) mc.i2s_port);
				m5_log_now_u32("[AUDIO]   D-0b Mic cfg sample_rate=",  (unsigned int) mc.sample_rate);
				m5_log_now_u32("[AUDIO]   D-0b Mic cfg dma_buf_len=",  (unsigned int) mc.dma_buf_len);
				m5_log_now_u32("[AUDIO]   D-0b Mic cfg dma_buf_count=",(unsigned int) mc.dma_buf_count);

				ack0 = M5.In_I2C.readRegister(0x40U, 0x01U, &r01, 1U, 400000U);
				m5_log_now_u32("[AUDIO]   D-0b ES7210(0x40) ACK（begin 前・1=ACK）=",
							   (unsigned int)(ack0 ? 1U : 0U));
				m5_log_now_u32("[AUDIO]   D-0b ES7210 reg0x01（begin 前）=", (unsigned int) r01);
				es_ack = ack0;
				es_bck = mc.pin_bck;
			}

			/*
			 *  段 D-0c: **I2S/GDMA の割込みが録音中に発火したか**を数える。
			 *
			 *  【なぜ】D-0b で ES7210 の設定は**読み返しで確認できた**のに標本は 0 だった。
			 *  ⇒ 残る筋の一つが「**割込みが上がらず `i2s_channel_read` が時間切れし、
			 *  `calloc` されたままの 0 がそのまま返っている**」。
			 *  時間切れは**エラーとして表に出てこない**（`mic_task` は戻り値を捨てる）ので、
			 *  **黙って 0 になる**——今まさに見えている像と一致する。
			 *
			 *  **source 番号を推測しない**（ログの `source=66` が I2S1 か GDMA かを
			 *  当てにいかない）。`Mic.begin()` の**前後でスロット集合を比べて
			 *  増えたスロット**を「マイクのもの」とする。 */
			nslot = esp_shim_intr_nslot();
			if (nslot > 8) { nslot = 8; }
			for (si = 0; si < nslot; si++) {
				slot_before[si] = esp_shim_intr_slot_info(si, NULL, NULL, NULL);
				slot_new[si] = false;
				isr_at_rec[si] = 0U;
			}

			mb = M5.Mic.begin();
			m5_log_now_u32("[AUDIO]   D-0 Mic.begin()=", (unsigned int)(mb ? 1U : 0U));

			/*  D-0b の読み返し: 初期化表の値が**本当にレジスタに載ったか**。
			 *  表の最後は `{0x01,0x14}`（CLK_ON_OFF）、途中に `{0x4C,0xFF}`（MIC34_PDN）。
			 *  「呼んだはず」ではなく「**書けた**」で判定する。 */
			(void) M5.In_I2C.readRegister(0x40U, 0x01U, &es_r01, 1U, 400000U);
			(void) M5.In_I2C.readRegister(0x40U, 0x4CU, &es_r4c, 1U, 400000U);
			m5_log_now_u32("[AUDIO]   D-0b ES7210 reg0x01（begin 後・期待 0x14）=",
						   (unsigned int) es_r01);
			m5_log_now_u32("[AUDIO]   D-0b ES7210 reg0x4C（begin 後・期待 0xFF）=",
						   (unsigned int) es_r4c);

			/*  ---- 判定 es7210 ----
			 *  分岐の順は「試験の不成立 → 前提の不一致 → 結果」。 */
			if (!es_ack) {
				m5_log_now("[AUDIO] VERDICT es7210=INCONCLUSIVE_NO_ACK "
						   "(ES7210(0x40) が I2C で応答しない＝居ないか held-reset。"
						   "レジスタの話に進めない＝試験の不成立)");
			}
			else if (es_bck != 34) {
				m5_log_now("[AUDIO] VERDICT es7210=FAIL_PINMAP_GATES_INIT "
						   "(Mic の pin_bck が 34 でない。M5Unified の "
						   "_microphone_enabled_cb_cores3 は pin_bck==34 でしか "
						   "ES7210 を初期化しない＝**I2C を 1 バイトも書かずに true を返す**)");
			}
			else if ((es_r01 == 0x14U) && (es_r4c == 0xFFU)) {
				m5_log_now("[AUDIO] VERDICT es7210=PASS_INIT_REGS_READBACK "
						   "(初期化表の値がレジスタから読み返せた＝**設定は届いている**。"
						   "それでも標本が 0 なら、疑うのは I2S/クロック側)");
			}
			else {
				m5_log_now("[AUDIO] VERDICT es7210=FAIL_INIT_NOT_APPLIED "
						   "(ACK はするのに初期化表の値が載っていない＝"
						   "**コールバックが呼ばれていない**か書込みが落ちている)");
			}

			/*  D-0c: begin() で**増えた**スロットを特定し、録音直前の ISR 回数を控える。 */
			for (si = 0; si < nslot; si++) {
				int			src = -1;
				unsigned int	ni = 0U, nc = 0U;

				if (esp_shim_intr_slot_info(si, &src, &ni, &nc)) {
					if (!slot_before[si]) {
						slot_new[si] = true;
						n_newslot++;
						m5_log_now_u32("[AUDIO]   D-0c begin() で増えた割込みスロットの source=",
									   (unsigned int) src);
					}
					isr_at_rec[si] = ni;
				}
			}
			m5_log_now_u32("[AUDIO]   D-0c begin() で増えたスロット数=", (unsigned int) n_newslot);


			/*
			 *  段 D-0w（2026-07-26・**実機 p44 で判明した事実に基づく**）:
			 *  **ES7210 は begin() 直後には音を出さない。暖機が要る。**
			 *
			 *  【根拠】p44 で (a) は 256 標本すべて 0 だったのに、
			 *  **(b)（およそ 200 tick あと）は 255/256 が非ゼロ・最大 0x16f**
			 *  だった。同じ run・同じ設定・同じバッファ長で、**違うのは時刻だけ**。
			 *  同時に測っていた SD_IN(14) は (a) の最中は **4096 回すべて 0**、
			 *  一方 BCK/WS/MCLK は**トグルしていた**（＝ESP32 側は正常に鳴らしている）。
			 *  ⇒ **ES7210 の ADC が立ち上がるまでの間、線に 0 が乗っている**。
			 *
			 *  ここで「待てばいい」で済ませず、**何 tick 要るのかを測る**。
			 *  数字が無ければ、次に誰かが同じ罠を踏む。
			 */
			warm_k = -1;
			if (mb) {
				int	wk;

				for (wk = 0; wk < 20; wk++) {
					int	nz = 0;

					for (i = 0; i < 256; i++) { rec_a[i] = 0; }
					if (!M5.Mic.record(rec_a, 256, 16000)) { break; }
					vTaskDelay(20);
					for (i = 0; i < 256; i++) { if (rec_a[i] != 0) { nz++; } }
					m5_log_now_u32("[AUDIO]   D-0w 試行（20 tick 刻み）=", (unsigned int) wk);
					m5_log_now_u32("[AUDIO]     非ゼロ標本数=", (unsigned int) nz);
					if (nz > 0) { warm_k = wk; break; }
				}
			}
			if (!mb) {
				m5_log_now("[AUDIO] VERDICT micwarm=INCONCLUSIVE_NO_BEGIN "
						   "(Mic.begin() が失敗＝暖機の話に進めない。試験の不成立)");
			}
			else if (warm_k < 0) {
				m5_log_now("[AUDIO] VERDICT micwarm=FAIL_NEVER_NONZERO_IN_20_TRIES "
						   "(20 回×20 tick = 400 tick 待っても非ゼロ標本が出ない。"
						   "p44 で出たのだから、**出ないのは回帰**である)");
			}
			else if (warm_k == 0) {
				m5_log_now("[AUDIO] VERDICT micwarm=PASS_NO_WARMUP_NEEDED "
						   "(最初の試行で非ゼロ＝暖機不要だった。p44 の観測と食い違うので"
						   "**どちらが正しいか**を次で詰めること)");
			}
			else {
				m5_log_now("[AUDIO] VERDICT micwarm=PASS_WARMUP_MEASURED "
						   "(何回目で非ゼロになったかは直前の「試行」の値。"
						   "**これが ES7210 の暖機時間の実測値**である)");
			}

			ra = mb ? M5.Mic.record(rec_a, 256, 16000) : false;
			m5_log_now_u32("[AUDIO]   D-0 (a)record()=", (unsigned int)(ra ? 1U : 0U));


			/*  `isRecording()` を**追う**。256 サンプル @16kHz = 16ms なので
			 *  200 tick も待てば十分すぎる。待ちは譲る形（`vTaskDelay`）。
			 *  **打ち切った回数も出す**（「待ち足りなかった」を後から判別するため）。 */
			for (waits = 0; waits < 200; waits++) {
				if (M5.Mic.isRecording()) { saw_rec = true; }
				else if (saw_rec)		  { break; }	/* 1 を見てから 0 に戻った */
				vTaskDelay(1);
			}
			m5_log_now_u32("[AUDIO]   D-0 isRecording() が 1 になるのを見た（1=見た）=",
						   (unsigned int)(saw_rec ? 1U : 0U));
			m5_log_now_u32("[AUDIO]   D-0 待った tick 数（200=打ち切り）=", (unsigned int) waits);

			/*  D-0c の判定: 録音の窓の間に、begin() で増えたスロットが発火したか。 */
			for (si = 0; si < nslot; si++) {
				int			src = -1;
				unsigned int	ni = 0U, nc = 0U;

				if (esp_shim_intr_slot_info(si, &src, &ni, &nc)) {
					if (slot_new[si]) {
						m5_log_now_u32("[AUDIO]   D-0c 新スロット source=", (unsigned int) src);
						m5_log_now_u32("[AUDIO]     録音中に増えた ISR 回数=",
									   (unsigned int)(ni - isr_at_rec[si]));
						m5_log_now_u32("[AUDIO]     ISR 累計=", (unsigned int) ni);
						m5_log_now_u32("[AUDIO]     handler 呼出し累計（フィルタ後）=",
									   (unsigned int) nc);
						if (ni > isr_at_rec[si]) { n_fired++; }
					}
				}
			}
			if (!mb) {
				m5_log_now("[AUDIO] VERDICT micintr=INCONCLUSIVE_NO_BEGIN "
						   "(Mic.begin() が失敗＝割込みの話に進めない。試験の不成立)");
			}
			else if (n_newslot == 0) {
				m5_log_now("[AUDIO] VERDICT micintr=FAIL_NO_SLOT_ALLOCATED "
						   "(Mic.begin() で割込みスロットが 1 つも増えていない＝"
						   "**I2S/GDMA が割込みを確保していない**)");
			}
			else if (n_fired > 0) {
				m5_log_now("[AUDIO] VERDICT micintr=PASS_ISR_FIRED_DURING_REC "
						   "(録音の窓の間に I2S/GDMA の ISR が発火した＝"
						   "**割込み経路は生きている**。標本が 0 なら疑うのは"
						   "その先——スロット設定・ピン結線・ES7210 の出力)");
			}
			else {
				m5_log_now("[AUDIO] VERDICT micintr=FAIL_NO_ISR_DURING_REC "
						   "(スロットは確保されたのに録音中に ISR が 1 回も上がらない＝"
						   "**i2s_channel_read が時間切れし calloc の 0 がそのまま返っている**"
						   "疑いが濃い。時間切れは mic_task が戻り値を捨てるので表に出ない)");
			}

			/*  (b) もう一度録る（「同じ値の焼き付き」ではないことを見るため）  */
			rb = mb ? M5.Mic.record(rec_b, 256, 16000) : false;
			m5_log_now_u32("[AUDIO]   D-0 (b)record()=", (unsigned int)(rb ? 1U : 0U));
			/*
			 *  段 D-0d: **録音中に線が動いているか**を直接見る。
			 *
			 *  【なぜ】D-0c で `micintr=PASS_ISR_FIRED_DURING_REC` が出て
			 *  **予測が外れた**（`FAIL_NO_ISR_DURING_REC` と書いていた）。
			 *  割込みは録音の窓で 4 回発火し、累計 88 回。⇒ **GDMA は動いている**。
			 *  ES7210 の設定も読み返しで確認済み。それでも標本は全 0。
			 *  ⇒ 残るのは「**線に 0 しか乗っていない**」か「**線は動いているが
			 *  読み方が違う**」のどちらか。これは GPIO を直読みすれば分かる。
			 *
			 *  測り方は既存の `[CAMSIG]` と同じ（`GPIO_IN0/IN1` を高速に読む）。
			 *  **positive control が内蔵されている**: BCK(34)/WS(33) は
			 *  **ESP32 自身が駆動する**のでトグルして当然。しなければ
			 *  「マイクが静か」ではなく**測り方か I2S が壊れている**。
			 *  **negative control**: 内蔵 I2C SCL(GPIO11) はアイドル High で静止のはず。
			 *
			 *  `FUN_IE`（IO_MUX bit9）が 0 の線は `GPIO_IN` が常に 0 を読むだけで、
			 *  「静止」と区別がつかない ⇒ その場合は FAIL ではなく **UNOBSERVABLE**。
			 */
			/*  S3 専用（BL-B-2・2026-08-13）: 下は GPIO_IN/IO_MUX を直読みし、
			 *  ピン番号（SDIN=46・BCK=34・WS=33）は **CoreS3 の配線**である。
			 *  LX6 でも番地は読めてしまう（上の段 S-1 の注記参照）ので、
			 *  撃つと**無意味な数に判定名が付く**。加えて Core Basic は
			 *  内蔵マイクを持たない（M5GO ベース底面の ADC マイク前提）ので、
			 *  測る対象も無い。 */
#if !defined(CONFIG_IDF_TARGET_ESP32)
			{
				volatile uint32_t *const in0   = (volatile uint32_t *)(uintptr_t)0x6000403CU;
				volatile uint32_t *const in1   = (volatile uint32_t *)(uintptr_t)0x60004040U;
				volatile uint32_t *const iomux = (volatile uint32_t *)(uintptr_t)0x60009000U;
				const unsigned int	NS = 4096U;
				unsigned int		n_mclk = 0U, n_ws = 0U, n_bck = 0U, n_sd = 0U, n_ctl = 0U;
				unsigned int		k;
				unsigned int		ie_bck, ie_ws, ie_sd, ie_mclk;

				ie_mclk = (iomux[0  + 1] >> 9) & 1U;
				ie_ws   = (iomux[33 + 1] >> 9) & 1U;
				ie_bck  = (iomux[34 + 1] >> 9) & 1U;
				ie_sd   = (iomux[14 + 1] >> 9) & 1U;

				for (k = 0U; k < NS; ++k) {
					const uint32_t	s0 = *in0;
					const uint32_t	s1 = *in1;

					if ((s0 >>  0) & 1U) { n_mclk++; }
					if ((s1 >> (33 - 32)) & 1U) { n_ws++; }
					if ((s1 >> (34 - 32)) & 1U) { n_bck++; }
					if ((s0 >> 14) & 1U) { n_sd++; }
					if ((s0 >> 11) & 1U) { n_ctl++; }
				}

				m5_log_now_u32("[AUDIO]   D-0d サンプル数=", NS);
				m5_log_now_u32("[AUDIO]   D-0d FUN_IE mclk(0)/ws(33)/bck(34)/sdin(14)=",
							   (ie_mclk << 3) | (ie_ws << 2) | (ie_bck << 1) | ie_sd);
				m5_log_now_u32("[AUDIO]   D-0d 1 の回数 MCLK(0)=",  n_mclk);
				m5_log_now_u32("[AUDIO]   D-0d 1 の回数 WS(33)=",   n_ws);
				m5_log_now_u32("[AUDIO]   D-0d 1 の回数 BCK(34)=",  n_bck);
				m5_log_now_u32("[AUDIO]   D-0d 1 の回数 SD_IN(14)=", n_sd);
				m5_log_now_u32("[AUDIO]   D-0d NC 内蔵SCL(11) の 1 回数=", n_ctl);

				/*  NC を**先に**判定する（測り方が壊れていたら以降は無意味）。 */
				if ((n_ctl != 0U) && (n_ctl != NS)) {
					m5_log_now("[AUDIO] VERDICT micsig=FAIL_NC_STATIC_PIN_TOGGLES "
							   "(静止のはずの内蔵 SCL がトグルして見える＝**測り方が壊れている**。"
							   "以降の線の判定は信用しないこと)");
				}
				else if ((ie_bck == 0U) || (ie_sd == 0U)) {
					m5_log_now("[AUDIO] VERDICT micsig=UNOBSERVABLE_IE_OFF "
							   "(FUN_IE が 0 の線があり GPIO_IN は常に 0 を読む＝"
							   "「静止」と区別がつかない。失敗ではなく**観測不能**)");
				}
				else if ((n_bck == 0U) || (n_bck == NS)) {
					m5_log_now("[AUDIO] VERDICT micsig=FAIL_NO_BCK "
							   "(**ESP32 自身が駆動するはずの BCK が動いていない**＝"
							   "マイクが静かなのではなく I2S がクロックを出していない)");
				}
				else if ((n_sd == 0U) || (n_sd == NS)) {
					m5_log_now("[AUDIO] VERDICT micsig=FAIL_SDIN_STATIC "
							   "(BCK は動いているのに **SD_IN が静止**＝"
							   "ES7210 がデータを駆動していないか、ピンが結線されていない。"
							   "DMA が 0 を運んでいるのは当然の帰結)");
				}
				else {
					m5_log_now("[AUDIO] VERDICT micsig=PASS_BCK_AND_SDIN_TOGGLE "
							   "(線にはデータが乗っている＝疑うのは**読み方**"
							   "（スロット幅・スロットマスク・バイト順）)");
				}
			}
#else	/* CONFIG_IDF_TARGET_ESP32（LX6・Core Basic） */
			m5_log_now("[AUDIO] VERDICT micsig=NA_NO_INTERNAL_MIC "
					   "(Core Basic に内蔵マイクは無く、線の直読みも S3 番地依存＝適用外)");
#endif	/* !CONFIG_IDF_TARGET_ESP32 */
			vTaskDelay(80);
			M5.Mic.end();

			for (i = 0; i < 256; i++) {
				int32_t va = rec_a[i], vb = rec_b[i];
				if (va != 0) { nz_a++; }
				if (vb != 0) { nz_b++; }
				if (va != vb) { diff++; }
				if (va < 0) { va = -va; }
				if (vb < 0) { vb = -vb; }
				if (va > amp_a) { amp_a = va; }
				if (vb > amp_b) { amp_b = vb; }
			}
			m5_log_now_u32("[AUDIO]   D-0 (a) 非ゼロ標本数（256 中）=", (unsigned int) nz_a);
			m5_log_now_u32("[AUDIO]   D-0 (a) 最大絶対値=", (unsigned int) amp_a);
			m5_log_now_u32("[AUDIO]   D-0 (b) 非ゼロ標本数（256 中）=", (unsigned int) nz_b);
			m5_log_now_u32("[AUDIO]   D-0 (b) 最大絶対値=", (unsigned int) amp_b);
			m5_log_now_u32("[AUDIO]   D-0 (a)(b) が違う標本数（0=完全一致）=", (unsigned int) diff);
			/*  生値も少し出す（0 か、直流オフセットか、雑音かを人が見分けられるように） */
			for (i = 0; i < 8; i++) {
				m5_log_now_u32("[AUDIO]     D-0 rec_a 生値=", (unsigned int)(uint16_t) rec_a[i]);
			}

			/*  ---- 判定 ----
			 *  分岐の順序に注意: **短絡で潰さない**。
			 *  「試験が成立しなかった」と「マイクが 0 を返した」を**別名**にする
			 *  （v2 はこれを混ぜたので `ALL_ZERO` が到達不能だった）。 */
			if (!mb) {
				m5_log_now("[AUDIO] VERDICT micraw=INCONCLUSIVE_NO_BEGIN "
						   "(Mic.begin() が失敗＝試験の不成立。失敗ではない)");
			}
			else if (!ra) {
				m5_log_now("[AUDIO] VERDICT micraw=INCONCLUSIVE_NO_RECORD "
						   "(record() が false＝内部 begin() で落ちた。試験の不成立)");
			}
			else if (nz_a > 0) {
				m5_log_now("[AUDIO] VERDICT micraw=PASS_MIC_DELIVERS_DATA "
						   "(マイクが非ゼロの標本を返した＝ES7210→I2S→DMA→バッファが"
						   "**実際に繋がっている**。何の音かは主張しない)");
			}
			else if (!saw_rec) {
				m5_log_now("[AUDIO] VERDICT micraw=FAIL_TASK_NEVER_RAN "
						   "(isRecording() が一度も 1 にならず全 0＝**mic_task が走って"
						   "いない**疑い。次に見るのは我々のシムの task 生成/notify であって"
						   "I2S ではない)");
			}
			else {
				m5_log_now("[AUDIO] VERDICT micraw=FAIL_ALL_ZERO_SAMPLES "
						   "(mic_task は走った（isRecording が 1 を経由した）のに 256 標本"
						   "すべて 0＝**I2S/ES7210 側がデータを出していない**)");
			}

			/*  焼き付き検査（negative control 的）: 2 回の録音が**完全一致**なら、
			 *  それは「静か」ではなく「**バッファが更新されていない**」疑いが濃い。 */
			if (!mb || !ra || !rb) {
				m5_log_now("[AUDIO] VERDICT micvary=INCONCLUSIVE_NO_TWO_RECORDS "
						   "(2 回録れていない。試験の不成立)");
			}
			else if ((nz_a == 0) && (nz_b == 0)) {
				m5_log_now("[AUDIO] VERDICT micvary=INCONCLUSIVE_BOTH_ZERO "
						   "(両方とも全 0 なので「変化するか」は問えない)");
			}
			else if (diff > 0) {
				m5_log_now("[AUDIO] VERDICT micvary=PASS_TWO_RECORDS_DIFFER "
						   "(2 回の録音が違う＝**毎回 DMA が書き直している**"
						   "＝焼き付きではない)");
			}
			else {
				m5_log_now("[AUDIO] VERDICT micvary=FAIL_IDENTICAL_BUFFERS "
						   "(2 回の録音がビット単位で完全一致。非ゼロでも"
						   "**更新されていない**疑い＝PASS_MIC_DELIVERS_DATA を信用しないこと)");
			}
		}

		/*
		 *  段 D の positive control: **マイクでスピーカ音を録る**（v2）。
		 *
		 *  【なぜ機械で確かめられるのか】CoreS3 は **AEC 用にスピーカ出力を
		 *  ES7210 の MIC3 へ帰還**させている（回路図一次確認・目録 §14）。
		 *
		 *  2026-07-25 実機 p38 で **v1 は構造的に合格し得ない**と判明した:
		 *   (A) `M5.Speaker.end()` を**録音を開く前**に呼んでいた。`end()` は内部で
		 *       `stop()` する（`Speaker_Class.cpp:952-956`）ので、**録音窓はスピーカを
		 *       止めた後にしか開かない**。⇒ **`PASS` は回路ではなくコード順序の時点で
		 *       到達不能**だった。これは「到達不能な判定分岐」であり、本セッションで
		 *       何度も狩ってきた欠陥と同じ型である（今回は always-**fail** 側）。
		 *   (B) `record()` は**非同期**（内部 `begin()` を呼んでキューに積み即 true）。
		 *       ⇒ 戻り値は「録れた」ではなく「**内部 begin() が通った**」でしかない。
		 *       しかも `esp_rom_delay_us` は**ビジーウェイトで CPU を譲らない**ので
		 *       `mic_task` が走れない。⇒ **待ちは譲る形にする**。
		 *   (C) `rec[]` が `static` で 2 回の録音間にクリアされない
		 *       ⇒ 1 回目の残留を 2 回目として測る**偽 PASS の余地**があった。
		 *   (D) 内側の `begin()` の戻り値をログに出しておらず、失敗箇所が一意にならなかった。
		 *
		 *  ⇒ v2: **tone を鳴らしたまま録る**／**毎回バッファを 0 クリア**／
		 *     **待ちは `vTaskDelay` で譲る**／**内側の戻り値も全部出す**。
		 */
		{
			static int16_t	rec[256];
			int32_t			amp_quiet = 0, amp_tone = 0;
			bool			mic1, mic2, spk2, rec_ok1, rec_ok2;
			int				i;

			m5_log_now("[AUDIO] ---- PC v2: tone を鳴らしたまま録る（AEC 帰還経路）----");

			/*  (1) 無音時 ---- */
			for (i = 0; i < 256; i++) { rec[i] = 0; }	/* 毎回クリア（偽 PASS 防止） */
			mic1 = M5.Mic.begin();
			m5_log_now_u32("[AUDIO]   (1)無音 Mic.begin()=", (unsigned int)(mic1 ? 1U : 0U));
			vTaskDelay(150);	/* (2) と**同じ待ち**にする（対照条件を揃える） */
			rec_ok1 = mic1 ? M5.Mic.record(rec, 256, 16000) : false;
			m5_log_now_u32("[AUDIO]   (1)無音 record()（内部 begin の成否）=",
						   (unsigned int)(rec_ok1 ? 1U : 0U));
			vTaskDelay(60);		/* 譲る（mic_task を走らせる） */
			for (i = 0; i < 256; i++) {
				int32_t v = rec[i]; if (v < 0) { v = -v; }
				if (v > amp_quiet) { amp_quiet = v; }
			}
			M5.Mic.end();

			/*  (2) tone を鳴らしたまま録る ---- */
			for (i = 0; i < 256; i++) { rec[i] = 0; }

			/*
			 *  2026-07-26: **DMA バッファを縮めてから**両方開く。
			 *
			 *  【なぜ】実測で `[HEAP-M5] arena=0x8000 / high-water=0x7fe0 / 空き=0x10`
			 *  ＝**アリーナがほぼ満杯**。Speaker と Mic が同じ `I2S_NUM_1` を
			 *  使うだけでなく、**両方の DMA バッファを同時に置く余地が無い**。
			 *  既定は Speaker `256×8`・Mic `128×8`。
			 *  ⇒ **M5Unified の設定 API を使って**それぞれ 2 面に落とす
			 *  （submodule は書き換えない）。
			 *
			 *  これは「音質」を捨てて「同時に開けるか」を測るための設定である。
			 *  **失敗しても既定の音声機能には影響しない**（この区画だけの設定）。
			 */
			{
				auto	sc = M5.Speaker.config();
				auto	mc = M5.Mic.config();

				m5_log_now_u32("[AUDIO]   (2)既定 Speaker dma_buf_len=", (unsigned int) sc.dma_buf_len);
				m5_log_now_u32("[AUDIO]   (2)既定 Speaker dma_buf_count=", (unsigned int) sc.dma_buf_count);
				m5_log_now_u32("[AUDIO]   (2)既定 Mic dma_buf_len=", (unsigned int) mc.dma_buf_len);
				m5_log_now_u32("[AUDIO]   (2)既定 Mic dma_buf_count=", (unsigned int) mc.dma_buf_count);
				sc.dma_buf_count = 2; sc.dma_buf_len = 128;
				mc.dma_buf_count = 2; mc.dma_buf_len = 128;
				M5.Speaker.config(sc);
				M5.Mic.config(mc);
				m5_log_now("[AUDIO]   (2)DMA バッファを Speaker/Mic とも 128×2 へ縮めた");
			}
			spk2 = M5.Speaker.begin();
			m5_log_now_u32("[AUDIO]   (2)tone Speaker.begin()=", (unsigned int)(spk2 ? 1U : 0U));
			/*  2026-07-26（p50 の教訓）: **窓が早すぎた**のを直す。
			 *   ・tone を **3 秒**に伸ばす（録音の窓を確実に内側に置く）
			 *   ・`Mic.begin()` のあと **ES7210 の暖機 ≒120 tick を待つ**
			 *     （`micwarm` の実測値。待たなければ 0 が返るのは既知）
			 *   これを怠って `audiopc=FAIL_NO_RISE` を 3 run 出していた。 */
			if (spk2) { (void) M5.Speaker.tone(1000.0f, 3000); }
			mic2 = M5.Mic.begin();
			m5_log_now_u32("[AUDIO]   (2)tone Mic.begin()=", (unsigned int)(mic2 ? 1U : 0U));
			vTaskDelay(150);	/* ES7210 の暖機（micwarm の実測 ≒120 tick に余裕を足す） */
			m5_log_now_u32("[AUDIO]   (2)暖機後 まだ鳴っているか isPlaying()=",
						   (unsigned int)(M5.Speaker.isPlaying() ? 1U : 0U));
			rec_ok2 = mic2 ? M5.Mic.record(rec, 256, 16000) : false;
			m5_log_now_u32("[AUDIO]   (2)tone record()=", (unsigned int)(rec_ok2 ? 1U : 0U));
			vTaskDelay(60);		/* まだ鳴っている間に録る */
			for (i = 0; i < 256; i++) {
				int32_t v = rec[i]; if (v < 0) { v = -v; }
				if (v > amp_tone) { amp_tone = v; }
			}
			M5.Mic.end();
			M5.Speaker.end();	/* 録り終えてから止める（v1 はここが逆だった） */

			m5_log_now_u32("[AUDIO]   振幅 無音時（最大絶対値）=", (unsigned int) amp_quiet);
			m5_log_now_u32("[AUDIO]   振幅 tone時（最大絶対値）=", (unsigned int) amp_tone);

			if (!mic1 || !mic2 || !rec_ok1 || !rec_ok2) {
				m5_log_now("[AUDIO] VERDICT audiopc=INCONCLUSIVE_NO_RECORD "
						   "(録音経路が開けなかった＝試験の不成立。失敗ではない。"
						   "どこで落ちたかは上の (1)(2) の戻り値を見ること)");
			}
			else if ((amp_quiet == 0) && (amp_tone == 0)) {
				m5_log_now("[AUDIO] VERDICT audiopc=INCONCLUSIVE_ALL_ZERO "
						   "(両方 0＝マイクが何も拾っていない。試験の不成立)");
			}
			else if (amp_tone > (amp_quiet * 2)) {
				m5_log_now("[AUDIO] VERDICT audiopc=PASS_TONE_RAISES_MIC "
						   "(tone のときだけ振幅が 2 倍超＝**スピーカが実際に鳴り"
						   "マイクが拾った**。人の耳を使わずに確かめられた)");
			}
			else {
				m5_log_now("[AUDIO] VERDICT audiopc=FAIL_NO_RISE "
						   "(tone で振幅が上がらない＝音が出ていない可能性。値は上のログ)");
			}
		}

		m5_log_now(playing
				   ? "[AUDIO] VERDICT audiotone=OBSERVED_PLAYING "
					 "(tone 直後に再生中だった＝I2S がデータを流している)"
				   : "[AUDIO] VERDICT audiotone=OBSERVED_NOT_PLAYING "
					 "(tone 直後に再生中でない。鳴っていない可能性)");
		/*
		 *  段 B-1: **libc の free() と M5 アリーナの橋渡し**が効いたか。
		 *
		 *  【何を直したか】`heap_caps_*` は M5 アリーナから返すのに、IDF の
		 *  ドライバは**素の `free()`** で解放する。その `free` は **newlib のもの**
		 *  へ解決されていた（`fmp_xip.map` で実測）。
		 *  ⇒ アリーナは回収されず（`malloc 156` に対し `free 5`）、
		 *  かつ **newlib のヒープに他人のポインタが入る**（未定義動作）。
		 *  ⇒ `m5/shim/m5_libc_alloc_bridge.c` で `free` を定義し、
		 *  **番地の範囲**（`m5_heap[]` の実体）で振り分けるようにした。
		 *
		 *  判定は「アリーナ側へ回った free が**実際にあったか**」で行う。
		 *  0 なら**私の診断が間違っていた**ということである。
		 */
		{
			extern volatile uint32_t	m5_alloc_bridge_n_arena;
			extern volatile uint32_t	m5_alloc_bridge_n_libc;
			unsigned int	na = (unsigned int) m5_alloc_bridge_n_arena;
			unsigned int	nl = (unsigned int) m5_alloc_bridge_n_libc;

			{
				/*  段 S-4: **ドライバへ入る時点で**データが 0 かを見る（境界で測る）。
				 *  波形の素 `_default_tone_wav` が非ゼロ（{177,219,246,255,…}）で
				 *  あることは ELF から確認済み＝**実機を使わずに潰した仮説**。 */
				extern volatile uint32_t	m5_i2s_wr_calls;
				extern volatile uint32_t	m5_i2s_wr_bytes;
				extern volatile uint32_t	m5_i2s_wr_written;
				extern volatile uint32_t	m5_i2s_wr_nonzero;
				extern volatile uint32_t	m5_i2s_wr_err;
				unsigned int	wc = (unsigned int) m5_i2s_wr_calls;
				unsigned int	wn = (unsigned int) m5_i2s_wr_nonzero;

				m5_log_now_u32("[AUDIO]   S-4 i2s_channel_write 呼出し回数=", wc);
				m5_log_now_u32("[AUDIO]   S-4   要求バイト累計=", (unsigned int) m5_i2s_wr_bytes);
				m5_log_now_u32("[AUDIO]   S-4   実際に書けたバイト累計=",
							   (unsigned int) m5_i2s_wr_written);
				m5_log_now_u32("[AUDIO]   S-4 非ゼロだったバイト累計=", wn);
				m5_log_now_u32("[AUDIO]   S-4   非 0 の戻り値を返した回数=",
							   (unsigned int) m5_i2s_wr_err);
				if (wc == 0U) {
					m5_log_now("[AUDIO] VERDICT spkwrite=INCONCLUSIVE_NO_WRITE "
							   "(i2s_channel_write が一度も呼ばれていない＝"
							   "**spk_task が書いていない**。ドライバ以前の問題)");
				}
				else if (wn == 0U) {
					m5_log_now("[AUDIO] VERDICT spkwrite=FAIL_ALL_ZERO_PAYLOAD "
							   "(書いてはいるが**中身が全部 0**＝0 にしているのは"
							   "**M5Unified の混合〜我々のシム**の側。I2S/GDMA は無実)");
				}
				else {
					m5_log_now("[AUDIO] VERDICT spkwrite=PASS_NONZERO_PAYLOAD "
							   "(非ゼロのデータがドライバへ入っている＝"
							   "**失っているのは I2S/GDMA より下**。線が静止しているのと"
							   "合わせて、疑うのは TX の DMA 経路・スロット設定)");
				}
			}
			m5_log_now_u32("[AUDIO]   B-1 free をアリーナへ回した回数=", na);
			m5_log_now_u32("[AUDIO]   B-1 free を newlib へ回した回数=", nl);
			if ((na == 0U) && (nl == 0U)) {
				m5_log_now("[AUDIO] VERDICT allocbridge=INCONCLUSIVE_NO_FREE_AT_ALL "
						   "(free 自体が一度も呼ばれていない＝橋渡しの当否を問えない)");
			}
			else if (na == 0U) {
				m5_log_now("[AUDIO] VERDICT allocbridge=FAIL_NO_ARENA_FREE "
						   "(free は呼ばれているのにアリーナのポインタは 1 度も来ない＝"
						   "**「IDF がアリーナのポインタを libc の free へ渡している」という"
						   "私の診断が間違っていた**)");
			}
			else {
				m5_log_now("[AUDIO] VERDICT allocbridge=PASS_ARENA_FREES_ROUTED "
						   "(アリーナのポインタが実際に free へ来ていた＝"
						   "**直す前は newlib のヒープへ流れ込んでいた**。"
						   "回収されるようになった分はヒープ統計で見ること)");
			}
		}

		m5_log_now("==== [AUDIO] END ====");
	}
#endif

#if defined(M5_SD_PROBE)
	/*  microSD の第一歩（opt-in）。**カメラ・音声の全段より後**に置く——
	 *  GPIO35 を触るので、先に済ませた判定を巻き込まないため。
	 *  本セッションで「順序を変えたら唯一の GATE が落ちた」事故があったので、
	 *  **既にあるものの後ろへ足す**を守る。 */
	{
		extern void m5_sd_probe(void);
		m5_sd_probe();
		/*  段 SD-2: **LCD 描画の直後**に打つ（調停なし／あり の対比）。
		 *  p54 で「調停の出番が無かった」と分かったので、**出番を作って測る**。 */
		extern void m5_sd_probe_after_draw(void);
		m5_sd_probe_after_draw();
		/*  段 SD-3: 1 セクタ読む（CMD8→ACMD41→CMD58→CMD17）。 */
		extern void m5_sd_read_sector(void);
		m5_sd_read_sector();
	}
#endif

#if defined(M5_PSRAM)
	/*  PSRAM（opt-in）。全段の**最後**に置く——rodata を壊す可能性がある操作なので、
	 *  先に済ませた判定を巻き込まないため。 */
	{
		extern void m5_psram_probe(void);
		m5_psram_probe();
	}
#endif

#if defined(M5_SDSPI)
	{
		/*
		 *  [SDPWR] probe（2026-07-27・README §20）：microSD カード電源レールの
		 *  AXP2101 LDO 出力**電圧設定レジスタ**を **read-only** で読む。
		 *
		 *  【なぜここか】M5.begin() 完了後・SD init（m5_sd_idf_probe）の**直前**に
		 *  **1 回だけ**読む。probe が観測対象（SD 転送）のタイミングを乱さないため
		 *  （AXP は内蔵 I2C バス＝SPI2 とは別バスなので SD 転送そのものにも触れない）。
		 *
		 *  【どのレール／どのレジスタか — ソースで確定・推測せず】
		 *    CoreS3 の microSD(TF) カードスロット電源 = AXP2101 **ALDO4**。
		 *      … m5/M5Unified/src/utility/Power_Class.cpp:195
		 *        「0x95, 33 -5 // ALDO4 set to 3.3v // for TF card slot」
		 *    ALDO4 の電圧設定レジスタ = **0x95**（_set_LDO: num3 → reg = num+0x92 = 0x95）
		 *      … m5/M5Unified/src/utility/power/AXP2101_Class.cpp:42-49
		 *    電圧エンコード: reg 値 code → mV = code*100 + 500（_set_LDO は
		 *      (mV-500)/100 を書く）。3.3V=3300mV → code=(3300-500)/100=28=0x1C。
		 *    LDOS ON/OFF 制御 = **0x90** の bit(num)=bit3（ALDO4 有効ビット）
		 *      … 同 _set_LDO:51-59・Power_Class.cpp:191（0x90,0xBF）。
		 *
		 *  【read-only の根拠】M5Unified の read API
		 *    `M5.Power.Axp2101.readRegister(reg, buf, len)`（I2C_Device::readRegister＝
		 *    bool を返す・I2C 失敗を検出できる）だけを使う。writeRegister/bitOn/bitOff/
		 *    read-modify-write は**一切呼ばない**。AXP の既定値（M5.begin が設定した値）を
		 *    **読むだけ**。AXP へ独自書込みは禁止（作業指示）。
		 */
		{
			m5_log_now("[SDPWR] AXP2101 SD/TF rail = ALDO4 (reg0x95) — read-only（M5 既定値の読取のみ）");

			uint8_t v95 = 0U;
			bool ok95 = M5.Power.Axp2101.readRegister(0x95, &v95, 1U);
			m5_log_now_u32("[SDPWR]   i2c_read_ok(0x95 ALDO4 volt)=", ok95 ? 1U : 0U);
			if (ok95) {
				unsigned int code = (unsigned int)(v95 & 0x1FU);	/* ALDO 電圧 field[4:0] */
				m5_log_now_u32("[SDPWR]   reg0x95 raw=", (unsigned int)v95);
				m5_log_now_u32("[SDPWR]   ALDO4 volt code[4:0]（3.3V期待=0x1C）=", code);
				m5_log_now_u32("[SDPWR]   ALDO4 mV(=code*100+500・3300期待)=",
							   code * 100U + 500U);
			} else {
				m5_log_now("[SDPWR]   0x95 の I2C 読取に失敗（電圧設定は判定不能＝INCONCLUSIVE）");
			}

			uint8_t v90 = 0U;
			bool ok90 = M5.Power.Axp2101.readRegister(0x90, &v90, 1U);
			m5_log_now_u32("[SDPWR]   i2c_read_ok(0x90 LDOS ON/OFF)=", ok90 ? 1U : 0U);
			if (ok90) {
				m5_log_now_u32("[SDPWR]   reg0x90 raw=", (unsigned int)v90);
				m5_log_now_u32("[SDPWR]   ALDO4 enabled(bit3・1=ON期待)=",
							   (v90 & 0x08U) ? 1U : 0U);
			} else {
				m5_log_now("[SDPWR]   0x90 の I2C 読取に失敗（有効/無効は判定不能＝INCONCLUSIVE）");
			}
		}

		extern void m5_sd_idf_probe(void);
		m5_sd_idf_probe();

#if defined(M5_FATFS)
		/*
		 *  2026-07-31: FAT（読み出し専用）。**必ず m5_sd_idf_probe() の後**である。
		 *  理由: FAT 層の diskio は `m5_sd_card_get()` が返すカードを使い、これは
		 *  **sdcardinit が PASS してから**でないと NULL を返す（＝我々の層で止まる）。
		 *  同じタスク・同じ順序で呼ぶ（FF_FS_REENTRANT=0 の前提。DESIGN.md §4）。
		 */
		extern void m5_fat_probe(void);
		m5_fat_probe();

#if defined(M5_FAT_WRITE)
		/*
		 *  2026-07-31: 書き込み（AC-write.md）。**読み出しの 7 判定が先**である
		 *  （AC §3 G-1）。カードの中身を変える唯一の経路なので、
		 *  `A1_M5_FAT_WRITE=ON` のときしか存在しない。
		 */
		extern void m5_fat_write_probe(void);
		m5_fat_write_probe();

#if defined(M5_SD_LOG)
		/*
		 *  2026-07-31（AC-log.md）: **アプリから使える形**の最小の 1 本。
		 *  `m5_sd_log_*` は C の API（`m5/shim/m5_sd_log.c`）。ここは**呼ぶ側**である。
		 *  値は既に read-only で取れている `M5.Power` の 3 つだけ（AC §0）。
		 */
		{
			/*  AC-log2.md §3: 前半 12 行（5mA）／後半 13 行（50mA）  */
			const unsigned int	N1 = 12U;
			const unsigned int	N2 = 13U;
			static const char	M5_SDLOG_HDR[] =
				"seq,systim,als_ch0,als_ch1,ps,ps_sat,led_ma\n";
			unsigned int		seq = 0U;
			unsigned int		sz1 = 0U;
			unsigned int		ps_lo[16], ps_hi[16];
			unsigned int		n_lo = 0U, n_hi = 0U;
			int					rc;
			int					n_err = 0;

			m5_log_now("==== [SDLOG] センサログを CSV 追記する（AC-log.md）====");

			/*
			 *  run を冪等にする: 前の run のログが残っていると
			 *  **判定 2（勘定と f_size の一致）が正しく動いていても FAIL** になる。
			 *  消すのは FMP3LOG.CSV の 1 本だけ。
			 */
			m5_log_now_u32("[SDLOG] 前の run のログを消す（冪等化）rc=",
						   (unsigned int) m5_sd_log_reset());

			/*  ---- NC: 武装していない状態では書けないこと ---- */
			m5_fat_write_arm(0);
			rc = m5_sd_log_open(M5_SDLOG_HDR);
			if (rc == 0) {
				unsigned int	before = m5_sd_log_size();
				int				dummy[2] = { 9999, 0 };

				rc = m5_sd_log_row(dummy, 2U);
				if ((rc != 0) && (m5_sd_log_size() == before)) {
					m5_log_now("[SDLOG] VERDICT sdlog2nc=PASS_NO_WRITE_WHEN_DISARMED "
							   "(武装外では 1 行も入らず、サイズも変わらない)");
				}
				else {
					m5_log_now_u32("[SDLOG] VERDICT sdlog2nc=FAIL_WROTE_WHILE_DISARMED rc=",
								   (unsigned int) rc);
				}
			}
			else {
				m5_log_now_u32("[SDLOG] VERDICT sdlog2nc=PASS_OPEN_FAILED_WHEN_DISARMED rc=",
							   (unsigned int) rc);
			}
			/*  成功でも失敗でも必ず閉じる（2026-07-31 の欠陥を再発させない）  */
			(void) m5_sd_log_close();

			/*  ---- ここから武装（ログを書く区間だけ） ---- */
			m5_fat_write_arm(1);
			rc = m5_sd_log_open(M5_SDLOG_HDR);
			m5_log_now_u32("[SDLOG] m5_sd_log_open() =", (unsigned int) rc);
			if (rc != 0) {
				m5_log_now("[SDLOG] VERDICT sdlog2rows=FAIL_OPEN");
				m5_fat_write_arm(0);
			}
			else {
				/*
				 *  AC-log2.md §3: **1 因子**（IR LED 電流）を前半／後半で振る。
				 *  ALS の gain は 96X に固定（PS だけを振る）。
				 *  入力（led_ma）も列に記録する＝**腕をログだけで復元できる**ようにする。
				 */
				(void) m5_ltr553_als_enable(7U);		/* 96X 固定 */

				for (seq = 0U; seq < (N1 + N2); seq++) {
					unsigned int	ch0 = 0U, ch1 = 0U, st = 0U;
					unsigned int	ps = 0U, sat = 0U;
					const int		is_high = (seq >= N1) ? 1 : 0;
					const unsigned int	led_ma = is_high ? 50U : 5U;
					int				vals[7];

					if (seq == 0U) {
						(void) m5_ltr553_ps_enable(0U, 1U);		/* 5mA / 1 パルス */
						esp_rom_delay_us(400000U);
					}
					else if (seq == N1) {
						(void) m5_ltr553_ps_enable(3U, 15U);	/* 50mA / 15 パルス */
						esp_rom_delay_us(400000U);
					}

					(void) m5_ltr553_read_als(&ch0, &ch1, &st);
					(void) m5_ltr553_read_ps(&ps, &sat);

					vals[0] = static_cast<int>(seq);
					vals[1] = static_cast<int>(esp_timer_get_time() / 1000);
					vals[2] = static_cast<int>(ch0);
					vals[3] = static_cast<int>(ch1);
					vals[4] = static_cast<int>(ps);
					vals[5] = static_cast<int>(sat);
					vals[6] = static_cast<int>(led_ma);

					if (m5_sd_log_row(vals, 7U) != 0) {
						n_err++;
						break;			/* 再試行しない */
					}
					if (is_high != 0) {
						ps_hi[n_hi++] = ps;
					}
					else {
						ps_lo[n_lo++] = ps;
					}
					esp_rom_delay_us(200000U);
				}
				(void) m5_sd_log_close();
				m5_fat_write_arm(0);

				sz1 = m5_sd_log_size();
				m5_log_now_u32("[SDLOG] 行数=", m5_sd_log_rows);
				m5_log_now_u32("[SDLOG] DUT が数えたバイト数=", m5_sd_log_bytes);
				m5_log_now_u32("[SDLOG] f_size=", sz1);

				/*  ---- 判定 1 ---- */
				if ((m5_sd_log_rows == (N1 + N2)) && (sz1 == m5_sd_log_bytes) && (n_err == 0)
					&& (m5_sd_log_verify(N1 + N2) != 0)) {
					m5_log_now("[SDLOG] VERDICT sdlog2rows=PASS_COUNT_SIZE_SEQ "
							   "(行数・勘定と f_size の一致・seq の順が揃った)");
				}
				else {
					m5_log_now("[SDLOG] VERDICT sdlog2rows=FAIL");
				}

				/*  ---- 判定 3: ps が定数でないこと（これが無いと判定 2 は無意味） ---- */
				{
					unsigned int	i, mn = 0xFFFFFFFFU, mx = 0U;

					for (i = 0U; i < n_lo; i++) {
						if (ps_lo[i] < mn) { mn = ps_lo[i]; }
						if (ps_lo[i] > mx) { mx = ps_lo[i]; }
					}
					for (i = 0U; i < n_hi; i++) {
						if (ps_hi[i] < mn) { mn = ps_hi[i]; }
						if (ps_hi[i] > mx) { mx = ps_hi[i]; }
					}
					m5_log_now_u32("[SDLOG] ps の最小=", mn);
					m5_log_now_u32("[SDLOG] ps の最大=", mx);
					if (mx > mn) {
						m5_log_now("[SDLOG] VERDICT sdlog2var=PASS_NOT_CONSTANT "
								   "(ps 列は定数ではない＝**同じ値を書き続けていない**)");
					}
					else {
						m5_log_now("[SDLOG] VERDICT sdlog2var=FAIL_CONSTANT "
								   "(定数列。この場合、下の判定 2 は意味を持たない)");
					}
				}

				/*  ---- 判定 2（中心）: 後半の中央値 > 前半の中央値 ---- */
				{
					unsigned int	med_lo = m5_med_u32(ps_lo, n_lo);
					unsigned int	med_hi = m5_med_u32(ps_hi, n_hi);

					m5_log_now_u32("[SDLOG] 前半（5mA）の ps 中央値=", med_lo);
					m5_log_now_u32("[SDLOG] 後半（50mA）の ps 中央値=", med_hi);
					if (med_hi > med_lo) {
						m5_log_now("[SDLOG] VERDICT sdlog2stim=PASS_RESPONDS_TO_STIMULUS "
								   "(**我々が起こした変化（IR LED 5mA→50mA）がログに写っている**"
								   "＝記録している列は本物の測定値である)");
					}
					else {
						m5_log_now("[SDLOG] VERDICT sdlog2stim=FAIL_NO_RESPONSE "
								   "(LED を強めても中央値が上がらない。飽和・反射体無し・"
								   "配線のいずれか。**ログ機構の失敗ではない**)");
					}
				}

				/*  ---- 判定 4: led_ma 列の本数 ---- */
				m5_log_now_u32("[SDLOG] 前半の行数（12 期待）=", n_lo);
				m5_log_now_u32("[SDLOG] 後半の行数（13 期待）=", n_hi);
				if ((n_lo == N1) && (n_hi == N2)) {
					m5_log_now("[SDLOG] VERDICT sdlog2led=PASS_ARMS_RECORDED");
				}
				else {
					m5_log_now("[SDLOG] VERDICT sdlog2led=FAIL");
				}
			}

#if defined(M5_CAM_SAVE)
			/*
			 *  2026-07-31（AC-camsave.md）: **カメラのフレームを SD へ 1 枚保存する。**
			 *  ここは「カメラ段 → m5_gdma_ch0_restore() → SD 段」の**SD 段**である
			 *    ＝ フレームは静止し、GDMA ch0 は SPI2 へ返っている（AC §1）。
			 *  **変換しない**——BMP 16bpp BI_BITFIELDS(565) のヘッダを付けるだけ。
			 */
			{
				const unsigned int	blen = m5_cam_frame_bytes();
				const unsigned int	hlen = 66U;
				const unsigned int	flen = hlen + blen;
				unsigned char		hdr[66];
				unsigned int		i, wr = 0U, sz = 0U, sum_file = 0U;
				unsigned int		sum_buf;
				int					rc2;

				m5_log_now("==== [CAMSAVE] カメラのフレームを SD へ保存する（AC-camsave.md）====");

				/*
				 *  GATE G-1（2026-07-31 追加）: **カードが使える状態でなければ何も判定しない。**
				 *  実機で「カードを CoreS3 に戻し忘れた run」を **FAIL と表示してしまった**
				 *    （判定不能と失敗を混ぜた）。前提不成立は INCONCLUSIVE である。
				 */
				if (m5_sd_card_get_pub() == 0) {
					m5_log_now("[CAMSAVE] VERDICT camsave=INCONCLUSIVE_NO_CARD "
							   "(sdcardinit が PASS していない＝**カードが無いか初期化に失敗**。"
							   "この run では保存の判定を一切行わない)");
					goto camsave_done;
				}

				/*  BMP ヘッダを組む（リトルエンディアンで明示的に置く）  */
				for (i = 0U; i < hlen; i++) { hdr[i] = 0U; }
				hdr[0] = 'B'; hdr[1] = 'M';
				hdr[2]  = (unsigned char) (flen & 0xFFU);
				hdr[3]  = (unsigned char) ((flen >> 8) & 0xFFU);
				hdr[4]  = (unsigned char) ((flen >> 16) & 0xFFU);
				hdr[5]  = (unsigned char) ((flen >> 24) & 0xFFU);
				hdr[10] = (unsigned char) hlen;					/* bfOffBits = 66 */
				hdr[14] = 40U;									/* biSize = 40 */
				hdr[18] = (unsigned char) (320U & 0xFFU);		/* biWidth = 320 */
				hdr[19] = (unsigned char) (320U >> 8);
				hdr[22] = (unsigned char) ((unsigned int) (-240) & 0xFFU);	/* biHeight = -240 */
				hdr[23] = (unsigned char) (((unsigned int) (-240) >> 8) & 0xFFU);
				hdr[24] = (unsigned char) (((unsigned int) (-240) >> 16) & 0xFFU);
				hdr[25] = (unsigned char) (((unsigned int) (-240) >> 24) & 0xFFU);
				hdr[26] = 1U;									/* biPlanes = 1 */
				hdr[28] = 16U;									/* biBitCount = 16 */
				hdr[30] = 3U;									/* biCompression = BI_BITFIELDS */
				hdr[34] = (unsigned char) (blen & 0xFFU);		/* biSizeImage */
				hdr[35] = (unsigned char) ((blen >> 8) & 0xFFU);
				hdr[36] = (unsigned char) ((blen >> 16) & 0xFFU);
				hdr[37] = (unsigned char) ((blen >> 24) & 0xFFU);
				hdr[38] = 0x13U; hdr[39] = 0x0BU;				/* 2835 px/m */
				hdr[42] = 0x13U; hdr[43] = 0x0BU;
				hdr[54] = 0x00U; hdr[55] = 0xF8U;				/* R mask 0xF800 */
				hdr[58] = 0xE0U; hdr[59] = 0x07U;				/* G mask 0x07E0 */
				hdr[62] = 0x1FU;								/* B mask 0x001F */

				/*
				 *  ---- 判定 5（NC）----
				 *  2026-07-31 強化（実機で穴が出た）: 以前は「書けたバイト数が 0」だけを見ていた。
				 *  しかし `f_open(FA_CREATE_ALWAYS)` は **FatFs のキャッシュ上**でディレクトリ
				 *    エントリを作る（`disk_write` を呼ばないのでガードは発火しない）。
				 *  その dirty ウィンドウが**次の武装区間で流れ**、実機で **`CAMNC.BMP` が
				 *    0 バイトで出現した**。⇒ **「書けた数」ではなく「カードに現れないこと」を見る。**
				 *  併せて、拒否の後は **キャッシュごと捨てる**（`m5_sd_drop_cache`）。
				 */
				(void) m5_sd_unlink_armed("CAMNC.BMP");		/* 前の run の残骸を消す */
				m5_fat_write_arm(0);
				rc2 = m5_sd_blob_write2("CAMNC.BMP", hdr, hlen,
										m5_cam_frame_ptr(), 512U, &wr);
				m5_log_now_u32("[CAMSAVE] （NC）武装外の書き込み rc=", (unsigned int) rc2);
				m5_log_now_u32("[CAMSAVE] （NC）書けたバイト数（0 期待）=", wr);
				(void) m5_sd_drop_cache();					/* 持ち越さない */
				{
					const int	ex = m5_sd_file_exists("CAMNC.BMP");

					m5_log_now_u32("[CAMSAVE] （NC）カード上の CAMNC.BMP（0=無い が期待）=",
								   (unsigned int) ex);
					if ((rc2 != 0) && (wr == 0U) && (ex == 0)) {
						m5_log_now("[CAMSAVE] VERDICT camsavenc=PASS_NOTHING_ON_CARD "
								   "(武装外では 1 バイトも書けず、**カードにファイルも現れない**。"
								   "以前は前者しか見ておらず、0 バイトのファイルが残っていた)");
					}
					else {
						m5_log_now("[CAMSAVE] VERDICT camsavenc=FAIL_TRACE_LEFT_ON_CARD "
								   "(上の 3 つの数字が、どこまで漏れたかを示す)");
					}
				}

				/*  ---- 保存（武装するのはここだけ） ---- */
				sum_buf = m5_cam_frame_hash();
				m5_log_now_u32("[CAMSAVE] 書く前の frame_buf のハッシュ=", sum_buf);
				{
					const unsigned int	t0 =
						static_cast<unsigned int>(esp_timer_get_time() / 1000);
					unsigned int		t1;

					m5_fat_write_arm(1);
					/*  2026-07-31（AC-camswap.md）: **2 バイト入れ替えて書く**
					 *  frame_buf は書き換えない（入れ替えは書き込み中のチャンクで行う） */
					rc2 = m5_sd_blob_write2_x("CAM.BMP", hdr, hlen,
											  m5_cam_frame_ptr(), blen, 1, &wr);
					m5_fat_write_arm(0);
					t1 = static_cast<unsigned int>(esp_timer_get_time() / 1000);

					m5_log_now_u32("[CAMSAVE] m5_sd_blob_write2() =", (unsigned int) rc2);
					m5_log_now_u32("[CAMSAVE] 書けたバイト数（153666 期待）=", wr);
					m5_log_now_u32("[CAMSAVE] VERDICT camsaveobs=OBSERVE 所要 ms（合否に使わない）=",
								   t1 - t0);
				}

				/*  ---- 判定 2: 読み返して同じ式でハッシュを取る ---- */
				rc2 = m5_sd_blob_verify_x("CAM.BMP", hlen, blen, 0, &sum_file, &sz);
				m5_log_now_u32("[CAMSAVE] f_size（153666 期待）=", sz);
				m5_log_now_u32("[CAMSAVE] 読み返した本体のハッシュ=", sum_file);
				{
					/*  入れ替え後の期待値（書く前にメモリ上で計算しておく）  */
					const unsigned int	sum_sw =
						m5_sd_hash_mem(m5_cam_frame_ptr(), blen, 1);
					unsigned int		sum_back = 0U, sz2 = 0U;
					int					rc3;

					m5_log_now_u32("[CAMSAVE] 入れ替え後の期待ハッシュ=", sum_sw);
					if ((rc2 == 0) && (sum_file == sum_sw)) {
						m5_log_now("[CAMSAVE] VERDICT camswsum=PASS_SWAPPED_HASH_MATCH "
								   "(ファイル本体は「入れ替え後」のバイト列になっている)");
					}
					else {
						m5_log_now("[CAMSAVE] VERDICT camswsum=FAIL_SWAPPED_HASH");
					}

					/*  ---- 判定 3（中心）: 読み返して**入れ替え直す**と元へ戻るか ---- */
					rc3 = m5_sd_blob_verify_x("CAM.BMP", hlen, blen, 1, &sum_back, &sz2);
					m5_log_now_u32("[CAMSAVE] 入れ替え直したハッシュ=", sum_back);
					if ((rc3 == 0) && (sum_back == sum_buf)) {
						m5_log_now("[CAMSAVE] VERDICT camswinv=PASS_INVERSE_RESTORES_FRAME "
								   "(入れ替え直すと**元の frame_buf のハッシュに戻る**＝"
								   "施した変換は 2 バイト入れ替え**だけ**で、他に何も壊していない)");
					}
					else {
						m5_log_now("[CAMSAVE] VERDICT camswinv=FAIL_INVERSE_MISMATCH "
								   "(入れ替えたつもりで別の壊し方をしている疑い)");
					}
				}

				if (sz == flen) {
					m5_log_now("[CAMSAVE] VERDICT camsavesize=PASS_EXACT_SIZE");
				}
				else {
					m5_log_now("[CAMSAVE] VERDICT camsavesize=FAIL_SIZE");
				}
				/*  AC-camswap.md 以降、本体は「入れ替え後」なので **一致しないのが正しい**。
				 *  判定は camswsum / camswinv が担う。ここは OBSERVE に落とす。 */
				m5_log_now_u32("[CAMSAVE] （OBSERVE）入れ替え前フレームとの一致（0=不一致が正常）=",
							   (unsigned int) ((sum_file == sum_buf) ? 1U : 0U));
				/*
				 *  2026-07-31: 旧判定 `camsavesum`（入れ替え**前**のフレームとの一致）は
				 *  **削除した**。AC-camswap.md で 2 バイト入れ替えを入れた時点で
				 *    **一致しないのが正しい**ので、残しておくと**嘘の FAIL** が記録に残る
				 *    （実際に 1 run ぶん残してしまった）。
				 *  ⇒ 判定は `camswsum`（入れ替え後と一致）と `camswinv`（入れ替え直すと戻る）が担う。
				 */

				/*  ---- 判定 3: ヘッダを読み返す ---- */
				{
					unsigned int	hsum = 0U, hsz = 0U;

					/*  先頭 2 バイトだけ別に確かめる（'B','M'）  */
					rc2 = m5_sd_blob_verify("CAM.BMP", 0U, 2U, &hsum, &hsz);
					/*  'B'=0x42, 'M'=0x4D → (0*33+0x42)*33+0x4D = 0x88F  */
					if ((rc2 == 0) && (hsum == ((0x42U * 33U) + 0x4DU))) {
						m5_log_now("[CAMSAVE] VERDICT camsavehdr=PASS_BM_SIGNATURE "
								   "(先頭が 'BM'。残りのフィールドはホストで検査する)");
					}
					else {
						m5_log_now_u32("[CAMSAVE] VERDICT camsavehdr=FAIL 先頭 2 バイトのハッシュ=",
									   hsum);
					}
				}
camsave_done:
				;
			}
#endif /* M5_CAM_SAVE */

			/*  ---- 判定 7（＝AC-write.md の判定 8）: 試験ファイルの後始末 ---- */
			if (m5_fat_cleanup_write_tests() != 0) {
				m5_log_now("[SDLOG] VERDICT fatunlink=PASS_REMOVED "
						   "(FMP3WR.TXT と FMP3BIG.BIN を DUT 自身が消した。"
						   "対象は定数 2 本＝取り違えようがない)");
			}
			else {
				m5_log_now("[SDLOG] VERDICT fatunlink=FAIL_STILL_PRESENT");
			}

			/*  ---- 判定 5: 対照が無傷か（本 AC でも中心） ---- */
			if (m5_fat_controls_ok() != 0) {
				m5_log_now("[SDLOG] VERDICT sdlogsafe=PASS_CONTROLS_INTACT");
			}
			else {
				m5_log_now("[SDLOG] VERDICT sdlogsafe=FAIL_CONTROLS_DAMAGED");
			}

			/*  NC（武装解除中の open）が**意図的に 1 回失敗させる**ので、期待値は 0 ではなく 1。
			 *  2026-07-31: 最初「0 期待」と書いていたのは**ラベルの誤り**だった（値は正しかった）。 */
			m5_log_now_u32("[SDLOG] エラー回数（NC の 1 回だけが期待）=", m5_sd_log_errors);
			(void) m5_sd_log_unmount();
			m5_log_now("==== [SDLOG] END ====");
		}
#endif /* M5_SD_LOG */
#endif
#endif
	}
#endif

	m5_log_now("==== [SENS] センサ値取得 END ====");
}

/*
 *  ============================================================================
 *  P-1-1（2026-07-25）: 捕捉したフレームを LCD へ表示する
 *  ============================================================================
 *  AC は `非公開作業記録/20260725-camera-lcd-display/AC.md`。
 *
 *  【なぜここに置くか】M5 へ触れるのは `M5.begin()` 済みの本タスク文脈のみ。
 *  カメラ捕捉（`m5_cam_capture_try`）の直後に呼ぶことで、LCD_CAM が上流構成へ
 *  張り替わった状態のまま再捕捉して描ける。
 *
 *  【画素形式は実測で決める（推測で決めない）】
 *  vendored 表は `..._rgb565_be_...`（big-endian）で、M5GFX の `swap565_t` は
 *  `swapped=true`＝byte-swapped RGB565。名前の一致は**状況証拠**にすぎないので、
 *  **同一 run で `swap565_t` 版と `rgb565_t` 版を続けて描き**、どちらが自然に見えるかを
 *  人が答えられるようにする（AC §4）。
 *
 *  【「出た」ことはソフトで検証できない】
 *  `Panel_M5StackCoreS3::cs_control`（M5GFX.cpp:445-455）は CS LOW（通信中）に
 *  GPIO35 を D/C 出力へ切替える。GPIO35 は MISO 兼用なので**パネルと通信しながら
 *  読み返せない**＝`readRect` は構造的に不可能。よって判定は
 *  `camdraw=PASS_RETURNED`（転送関数が完走した）までとし、**`PASS_DISPLAYED` とは
 *  名乗らない**。画面の中身は人の目視（AC §3）で確かめる。
 */
static inline uint32_t
m5_cam_ccount(void)
{
	uint32_t v;

	__asm__ __volatile__ ("rsr.ccount %0" : "=a"(v));
	return(v);
}

/*
 *  巡数（2026-07-25: 案 A で 2→4 に増やしたが、実測で**戻した**）。
 *
 *  【なぜ戻したか】保全ログ 18 run を位置ごとに集計したら、
 *  **短い捕捉（107,520 = 168/240 行）は 18 run すべてで「位置 2」にしか出ていなかった**:
 *
 *      位置1(colorbar) 0/18 ・ 位置2(最初の scene) 6/18 = 33% ・ 位置3 0/18 ・ 位置4 0/18
 *
 *  位置 4・6・8 も「colorbar 直後の scene」なのに一度も短くならない。
 *  ⇒ 原因は colorbar→scene の切替ではなく **「`capture_try` 直後の最初の scene 捕捉」**
 *  であり、**その状態は 1 度使うと消える**。
 *
 *  したがって**巡を増やしても実効標本は run あたり 1 のままで、検出確率は上がらない。**
 *  「短くなる率 25%、8 標本なら 90% で引ける」は**交換可能性を誤って仮定していた。**
 *
 *  さらに悪い: **分母を 8 にすると判定が `ALL_FULL` 側へ機械的に押される。**
 *  8 標本中 0 が短いと「安定」に見えるが、短くなり得たのは 8 分の 1 だけ。
 *  ⇒ **巡を増やすほど間欠が報告されにくくなる**＝見かけの厳密さを上げて
 *  実際の感度を下げる。**always-pass と同じ型の欠陥**なので戻した。
 *  （22 秒/run の浪費も同時に消える。）
 */
#define CAMDRAW_ROUNDS	2U

extern "C" void
m5_cam_draw_frames(void)
{
#if defined(M5_CAM_STUB)
	/*  カメラ非搭載構成（A1_M5_WITH_CAM=OFF）はこの段を丸ごと skip する。
	 *  【なぜ】スタブの m5_cam_frame_buf() は NULL を返す（正しい仕様——ダミーの
	 *  バッファは偽の PASS を作る）が、下の描画ループは buf[0..3] を無ガードで
	 *  読む＝**LoadProhibited**（実機 2026-07-27、EXCCAUSE=0x1c、この行番号が
	 *  クラッシュ PC だった）。呼ぶだけ無意味な上に落ちるので、入口で抜ける。
	 *  黙って抜けない——「なぜ CAM 出力が無いのか」を後で読めるようログを残す。 */
	m5_log_now("[CAMDRAW] CAM stub: skip（A1_M5_WITH_CAM=OFF・カメラ非搭載構成。"
			   "この構成に [CAMDRAW] の出力が無いのは正しい）");
	return;
#endif
	const unsigned int	w = m5_cam_frame_w();
	const unsigned int	h = m5_cam_frame_h();
	unsigned int		n_ok = 0U, n_draw = 0U;
	/*  案 A: 間欠性の率を数える標本（同一条件の反復）  */
	unsigned int		n_samples = 0U, n_short = 0U, n_zero = 0U;

	m5_log_now("==== [CAMDRAW] P-1-1 カメラフレームを LCD へ ====");
	m5_log_now_u32("[CAMDRAW] フレーム寸法 w=", w);
	m5_log_now_u32("[CAMDRAW] フレーム寸法 h=", h);
	m5_log_now_u32("[CAMDRAW] LCD 幅=", (unsigned int) M5.Display.width());
	m5_log_now_u32("[CAMDRAW] LCD 高=", (unsigned int) M5.Display.height());

	/*
	 *  positive control 専用の**意味のない遅延**（機能ではない）。
	 *
	 *  2026-07-25 **このコメントは虚偽になっていたので書き直した**（実機 p34 の指摘）。
	 *  旧文は「VSYNC 待ちは 2 回目以降機能せず**あえて直していない**」と書いていたが、
	 *  **`7b655e1` で直した**（GPIO46 の立下りエッジ検出へ）。
	 *  **この記述が位相実験の前提そのもの**だったので、放置すると同じ実験が繰り返される。
	 *
	 *  【この knob が今できること／できないこと（実測）】
	 *  `spin`（VSYNC 待ちのポーリング回数）は到達位相の観測量である。19 ログ横断:
	 *    位置 1（遅延の直後）: 784 .. 277,405 ＝ **ほぼ 1 周期まるごと動く**
	 *    位置 2: 幅 45 µs ／位置 3: 1,205 µs ／位置 4: 23 µs ＝ **位相情報が消えている**
	 *  ⇒ 修正後は**毎回 VSYNC に再同期する**ので、初期位相は 1 回目で消える。
	 *  **したがってこの knob は「位置 1 の位相」しか動かさない。**
	 *  `[CAMSTREAM]` は 4 回の捕捉より**後**に走るので、そこへ位相は届かない。
	 *  **VSYNC 周期は実測 49.93 ms（20 fps）**——p12d で 200 フレーム分のチャンクが
	 *    **2.500 ms 間隔で連続到着**し 9,985 ms を要したことから。
	 *    **99.94 ms（張り直し後の「完了フレーム間隔」）と混同しないこと。**
	 *  実測(p22): 25000µs で**②の 107520 が消え 4 枚とも完全長**になった。
	 *    ただしこれは**タイミング依存の証明**止まりで、「位相 mod 周期」か
	 *    「整定時間が増えただけ」かは**区別できない**。区別には 1 周期(49925µs)。
	 *  既定（未定義）では 1 命令も増えない。
	 */
#if defined(M5_CAM_PHASE_US) && (M5_CAM_PHASE_US > 0)
	/*
	 *  2026-07-25 修正（初版の 2 つの欠陥。実機 p23 で指摘され判明）:
	 *   (1) **「遅延だけを足した」ことになっていなかった。** マーカのログ 1 行
	 *       （UTF-8 69 バイト）も同じ `#if` の中にあり、baseline には存在しない。
	 *       `m5_putc_now` は TX FIFO 満杯でブロックするので、直前の CAMDRAW バナーで
	 *       飽和した状態では **約 6 ms** 余計に止まる。⇒ 49925 µs のつもりが実際は
	 *       約 55.9 ms（1.12 周期）だった。**「ちょうど 1 周期」の建前が崩れていた。**
	 *   (2) **挿入した遅延を一度も測っていなかった。** 「1 周期入れた」は
	 *       `esp_rom_delay_us()` の校正が正しいという**未検証の仮定**に乗っていた。
	 *  ⇒ **CCOUNT で実測して出す**（同ファイルの `m5_cam_ccount()` を使う）。
	 *    ログは遅延の**後**に出し、測る対象を遅延だけに限る。
	 *    これで実験が自己検証になる（指定値と実測値がログで突き合わせられる）。
	 */
	{
		const uint32_t	t_ph0 = m5_cam_ccount();
		esp_rom_delay_us((uint32_t) (M5_CAM_PHASE_US));
		const uint32_t	t_ph1 = m5_cam_ccount();

		m5_log_now_u32("[CAMDRAW] 位相をずらす意味のない遅延 指定µs=",
					   (unsigned int) (M5_CAM_PHASE_US));
		m5_log_now_u32("[CAMDRAW] 同 実測µs（CCOUNT/160。指定と一致するか）=",
					   (unsigned int) ((t_ph1 - t_ph0) / 160U));
	}
#endif

	/*
	 *  2026-07-25 更新: **画素形式は `swap565` で確定したので対照描画をやめた。**
	 *  初版は `swap565` と `rgb565` を交互に描いて「どちらが自然か」を人に答えてもらう
	 *  足場を入れていた（AC §4）。実機 p11b の目視で **1 枚目（swap565）が自然**と
	 *  確定した（`RESULT.md` §0）ので、**誤りと分かった `rgb565` 描画は削除**する。
	 *  ⇒ 画面が正しい色と誤った色で明滅しなくなり、そのぶん 1 枚あたりの表示を長くできる。
	 *
	 *  colorbar → 実景 を 2 巡。1 枚ごとに 3 秒止める（対照を削った分を表示時間へ回す）。
	 *  `camband=BANDED_N`（RESULT-run3 §2）より、colorbar は**横帯**が期待値
	 *    ——実機 p11b の目視で「横縞（幾何学模様）」と確認済み。
	 *    実景は暗所ならほぼ一様（RESULT-run5）＝「真っ黒でも異常ではない」。
	 *  colorbar を残すのは**既知の模様による自己検査**のため（実景だけだと、
	 *    暗くて何も映らないのか経路が壊れたのかを画面から区別できない）。
	 */
	/*
	 *  2026-07-25 変更（案 A）: **巡を 2 → 4 に増やし、camdraw 自身が
	 *  「間欠性の率」の標本源になる。**
	 *
	 *  【なぜこうしたか】別に自己検査を作って 2 度失敗した（`RESULT-step4.md`）。
	 *   1 回目: 呼ぶ位置を誤り 6 捕捉すべて len=0 ＝**自己検査自身が always-pass**。
	 *   2 回目: 位置は直ったが **`NO_DIFF`**。同じ run の camdraw が 5 行後に
	 *           107,520 を出しており、**現象は起きていたのに標本に入らなかった**。
	 *  真因は 2 つとも「**camdraw の時間条件を再現していない**」こと。
	 *   camdraw は捕捉の間に 3 秒の表示を挟むが、自己検査はコスト削減のため挟まなかった。
	 *  もう 1 つ: **間欠な量を 1 標本どうしの完全一致で比べていた**。
	 *   短くなる率が 25% でも P(6 回とも完全長)≈18% なので、
	 *   **指標が完全に不安定でも「差が無い」がそこそこ出る**。
	 *
	 *  ⇒ **再現をやめ、本体そのものを標本にする。** camdraw は既に
	 *  「3 秒表示を挟んだ単発捕捉」を繰り返しており、**測りたい時間条件そのもの**である。
	 *  副産物: 別パスの 6 捕捉が消えるので**判定中立性の問題も無くなる**。
	 *
	 *  問うことも変えた: 「摂動で変わったか」ではなく
	 *  **「同じ条件の繰り返しで変わるか」**。同一条件の反復で値が変わる指標は、
	 *  摂動を持ち出すまでもなく**ゲートに使えない**。
	 */
	for (unsigned int round = 0U; round < CAMDRAW_ROUNDS; round++) {
		for (unsigned int cb = 0U; cb < 2U; cb++) {
			const bool			colorbar = (cb == 0U);
			const unsigned int	len = m5_cam_grab_for_display(colorbar);
			const uint8_t		*buf = m5_cam_frame_buf();

			/*  率を数えるための標本（0=捕捉できず / 完全長でない=短い）  */
			if (len == 0U)                  { n_zero++; }
			else if (len != (w * h * 2U))    { n_short++; }
			n_samples++;

			m5_log_now_u32("[CAMDRAW] ---- round ----", round);
			m5_log_now(colorbar ? "[CAMDRAW] now showing: colorbar"
								: "[CAMDRAW] now showing: scene");
			m5_log_now_u32("[CAMDRAW] 捕捉長（期待 153600）=", len);
			/*  VSYNC 待ちが効いているか（P4: 毎回 1／P3: spin が上限 20000000 未満）。
			 *  旧欠陥では 2 回目以降 start_vsync=0・spin=20000000 になる。 */
			m5_log_now_u32("[CAMDRAW]   開始 VSYNC を掴めた(1)=", m5_cam_last_start_vsync());
			m5_log_now_u32("[CAMDRAW]   VSYNC 待ち spin（上限 20000000）=",
						   m5_cam_last_vsync_spin());
			/*  先頭 4 バイト。0xA5 が並んだら捕捉が失敗して fill のまま＝画面は単色。
			 *  目視を頼む前にログで切り分けられるようにする（初回 run p11 の教訓）。 */
			m5_log_now_u32("[CAMDRAW]   先頭 b0(0xA5 なら未捕捉)=", (unsigned int) buf[0]);
			m5_log_now_u32("[CAMDRAW]   先頭 b1=", (unsigned int) buf[1]);
			m5_log_now_u32("[CAMDRAW]   先頭 b2=", (unsigned int) buf[2]);
			m5_log_now_u32("[CAMDRAW]   先頭 b3=", (unsigned int) buf[3]);
			if (len != (w * h * 2U)) {
				m5_log_now("[CAMDRAW] 捕捉が完全長でない。描画はするが画像は崩れ得る");
			}
			else {
				n_ok++;
			}

			/*  `swap565_t` ＝ RGB565 big-endian。vendored 表（`..._rgb565_be_...`）と
			 *  M5GFX の `swapped=true` が一致し、**実機の目視で確定した**唯一の形式。 */
			{
				const uint32_t	t0 = m5_cam_ccount();

				M5.Display.pushImage(0, 0, (int32_t) w, (int32_t) h,
									 (const lgfx::v1::swap565_t *) buf);
				const uint32_t	dt = m5_cam_ccount() - t0;

				n_draw++;
				m5_log_now("[CAMDRAW] fmt=swap565 で描画（実測で確定した形式）");
				m5_log_now_u32("[CAMDRAW]   pushImage CCOUNT 差=", (unsigned int) dt);
				/*  160MHz 前提の ms 換算（整数のみ。dt/160000）。閾値判定はしない  */
				m5_log_now_u32("[CAMDRAW]   同 ms 換算(160MHz前提)=",
							   (unsigned int)(dt / 160000U));
			}
			esp_rom_delay_us(3000000U);	/*  本 TU の作法（kernel.h 非導入・45 行目）  */
		}
	}

	/*  根拠の生値を判定と同じ場所に出す（手順 2 の要件）  */
	m5_log_now_u32("[CAMDRAW] 標本数（巡 x 2）=", n_samples);
	m5_log_now_u32("[CAMDRAW] 完全長で捕捉できた回数=", n_ok);
	m5_log_now_u32("[CAMDRAW] 短い捕捉の回数（0<これ<標本数 なら間欠）=", n_short);
	m5_log_now_u32("[CAMDRAW] 捕捉できなかった回数（len=0）=", n_zero);
	m5_log_now_u32("[CAMDRAW] pushImage 呼出し回数=", n_draw);

	/*
	 *  ============================================================
	 *  `camgate_selfcheck` — **run 内で率は推定できない**と認めた版
	 *  ============================================================
	 *  2026-07-25: 「率で測る」案（`INTERMITTENT` / `ALL_FULL_IN_SAMPLES`）は
	 *  **実測で棄却した。** 短い捕捉は 18 run すべて位置 2 のみ（6/18 = 33%）で、
	 *  **実効標本は run あたり 1**。率の分母を 8 にすると判定が `ALL_FULL` 側へ
	 *  機械的に押され、**巡を増やすほど間欠が報告されにくくなる**（詳細は
	 *  `CAMDRAW_ROUNDS` のコメント）。
	 *
	 *  ⇒ **run 内で率を主張するのをやめ、「その run で位置 2 がどうだったか」という
	 *  事実だけを出す。** 率は**保全ログを run 横断で集計して**求める
	 *  （現在の基準率 6/18 = 33%。`recalc_verdicts.py` がその集計をする）。
	 *  **1 run で分からないことを 1 run の判定名で主張しない。**
	 *
	 *  この判定は**ゲートの有効性を証明しない**。`camdraw` は既に
	 *  タイミング依存が 5 段の摂動水準で実証済みで、**OBSERVE 固定**である。
	 *  ここで出すのは「今回の run で例の位置が短かったか」という観測事実にすぎない。
	 */
	if (n_zero > 0U) {
		m5_log_now("[CAMDRAW] VERDICT camgate_selfcheck=INCONCLUSIVE_NO_CAPTURE "
				   "(len=0 の捕捉がある＝そもそも測れていない。試験の不成立。"
				   "短い捕捉はここに含めない)");
	}
	else if (n_short > 0U) {
		m5_log_now("[CAMDRAW] VERDICT camgate_selfcheck=OBSERVED_SHORT_CAPTURE "
				   "(短い捕捉が出た。位置と回数は上の生値行。"
				   "率は run 横断で集計すること＝1 run では推定できない)");
	}
	else {
		m5_log_now("[CAMDRAW] VERDICT camgate_selfcheck=NO_SHORT_THIS_RUN "
				   "(この run では短い捕捉が出なかった。"
				   "安定の証明ではない＝基準率 33% を 1 回引いて外すのは普通に起こる)");
	}
	m5_log_now("[CAMDRAW] 消費規則: camgate_selfcheck の行が無い run のゲートは全て無効");

	/*
	 *  判定の設計（2026-07-25 に自分で踏んだ罠の修正）
	 *
	 *  初版は `if (n_draw == 8U)` で `PASS_RETURNED` / `FAIL_INCOMPLETE` を分けたが、
	 *  `n_draw` は多重ループのカウンタ＝**コンパイル時定数**で、最適化により
	 *  **FAIL 分岐が ELF から消えた**（焼く前の「全分岐が ELF に実在するか」検査で検出）。
	 *  ＝**always-pass の判定**であり、判定として無価値だった。
	 *
	 *  ⇒ **実行時に実際に変わる量**で判定する: `n_ok`（4 枚のうち完全長で捕捉できた枚数）。
	 *  「pushImage が戻ったこと」は**この行が出力されること自体**が示す
	 *    （ハングすればログはここへ到達しない）。判定名で二重に主張しない。
	 */
	/*
	 *  2026-07-25（案 A・DESIGN.md §3）: **`camdraw` を OBSERVE へ降格した。**
	 *
	 *  【なぜ】この量は**コードのタイミングに依存する**ことが実証されている
	 *  （`[CAMDRAW]` の直前に意味のない 25ms の遅延を入れるだけで
	 *  `PARTIAL`→`PASS` に変わった。実機 p22/p24a/p24b）。
	 *  ⇒ **合否を名乗ってはいけない。** 名乗ると、無関係な変更が「回帰」に見える。
	 *  実際にそれが起きた（電池監視を足したら PASS→PARTIAL に落ちた）。
	 *
	 *  【なぜ値が固定なのか】ログ API は「固定文字列＋u32 1 個」なので
	 *  `FULLLEN_3OF8` のような**動的な値を組み立てられない**。
	 *  ⇒ 値は**事実の名前のみ**とし、**数は直前の生値行**（標本数・完全長回数・
	 *  短い回数・len=0 回数）に持たせる。
	 *  これは原則 6（OBSERVE は全件列挙して前 run と突き合わせる）を前提とした設計である。
	 *  **値が固定なので、この行だけ見ても何も分からない。生値行を読むこと。**
	 *
	 *  旧キー（`PASS_ALL4_FULLLEN` / `PARTIAL_FULLLEN` / `NO_FULL_FRAME`）は
	 *  **標本数が 4→8 に変わったので `ALL4` という名前が事実でなくなった**ため、
	 *  ここで置き換える（手順 5 の「新旧併記」は `recalc_verdicts.py` 側で対応させる）。
	 */
	m5_log_now("[CAMDRAW] VERDICT camdraw=OBSERVED_FULLLEN_COUNT "
			   "(OBSERVE。合否は名乗らない＝この量はコードのタイミングに依存する。"
			   "数は直前の生値行を読むこと)");
	(void) n_ok;
	m5_cam_stream_off_after_display();	/*  事後状態を capture_try と揃える  */
	m5_log_now("[CAMDRAW] 画面の中身は人の目視で確認する"
			   "（AC-D6: 横縞のカラーバーが見えるか）");
	m5_log_now("==== [CAMDRAW] END ====");
}

/*
 *  ============================================================================
 *  LTR-553ALS の読み出し（2026-07-22）
 *  ============================================================================
 *  調査は `非公開作業記録/20260722-m5-ltr553-survey/README.md`。ドライバは
 *  `m5/shim/m5_ltr553.cpp`（M5 公式実装は欠陥 7 件があるため貼らず、
 *  データシートから最小限を自前で書いた）。
 *
 *  【人の操作なしで「値が変化する」ことを確かめる】
 *  環境光センサの検証は普通「手で覆う」等の人の操作が要る（S6-b と同種）。
 *  しかし **gain を振れば、同じ光量でも出力が比例して変わる**。
 *  1X → 96X で CH0 が増えれば、
 *    (1) I2C 書込みが効いている（gain レジスタが実際に作用した）
 *    (2) 読んでいる値が定数ではなく本物のセンサ出力である
 *  の両方が**人手なしで**言える。「rc=1 が返った」だけでは (2) が言えない
 *  （直前の 2026-07-22 で、地磁気の単位を取り違えたまま rc=1 で満足しかけた反省）。
 */
void
m5_ltr553_readout(void)
{
	unsigned int	pid = 0U, mid = 0U;

	m5_log_now("---- [LTR] LTR-553ALS ----");

	/* ---- (1) チップ ID＝positive control ---- */
	{
		const bool ok = m5_ltr553_probe_id(&pid, &mid);

		m5_log_now_u32("[LTR] PART_ID(0x86)    =", pid);
		m5_log_now_u32("[LTR] MANUFAC_ID(0x87) =", mid);
		if (!ok) {
			/*  ここで止める。ID が違うのに値を読んでも意味が無い。 */
			m5_log_now("[LTR] VERDICT id=FAIL "
					   "(期待 PART_ID=0x92 / MANUFAC_ID=0x05。I2C 失敗か別チップ)");
			return;
		}
		/*  LTR-559 も PART_ID=0x92 なので 553 とは断定できない。 */
		m5_log_now("[LTR] VERDICT id=PASS_ID_LTR55x "
				   "(0x92/0x05 一致。LTR-559 も同 ID なので 553 断定は不可)");
	}

	/* ---- (2) gain スイープ＝人手なしの「値が変化する」検証 ---- */
	{
		static const unsigned int	gains[]  = { 0U, 3U, 7U };	/* 1X / 8X / 96X */
		static const unsigned int	labels[] = { 1U, 8U, 96U };
		unsigned int				ch0_at[3] = { 0U, 0U, 0U };
		bool						all_ok = true;
		int							i;

		for (i = 0; i < 3; ++i) {
			unsigned int	ch0 = 0U, ch1 = 0U, st = 0U, contr = 0U;

			if (!m5_ltr553_als_enable(gains[i])) {
				m5_log_now_u32("[LTR] als_enable 失敗 gain=", labels[i]);
				all_ok = false;
				break;
			}
			/*  初回は起動から最初の変換が終わるまで待つ。
			 *  ALS_MEAS_RATE の既定は積分 100ms・繰返し 500ms なので余裕を見る。
			 *  dly_tsk は使わない：本 TU は意図的に kernel.h を持ち込んでいない
			 *    （45 行目のコメント）。本ファイル既存の作法どおり esp_rom_delay_us
			 *    （CCOUNT ビジーウェイト）を使う。 */
			esp_rom_delay_us(600000U);

			if (!m5_ltr553_read_contr(&contr)) {
				m5_log_now("[LTR] ALS_CONTR 読み返し失敗");
				all_ok = false;
				break;
			}
			if (!m5_ltr553_read_als(&ch0, &ch1, &st)) {
				m5_log_now("[LTR] ALS データ読み出し失敗");
				all_ok = false;
				break;
			}
			ch0_at[i] = ch0;

			m5_log_now_u32("[LTR] gain(X)          =", labels[i]);
			m5_log_now_u32("[LTR]   ALS_CONTR 読返し=", contr);
			m5_log_now_u32("[LTR]   CH0(可視) raw   =", ch0);
			m5_log_now_u32("[LTR]   CH1(赤外) raw   =", ch1);
			m5_log_now_u32("[LTR]   STATUS(0x8C)    =", st);
			m5_log_now_u32("[LTR]   data_valid(0=有効の反転論理を解釈済)=",
						   m5_ltr553_status_data_valid(st) ? 1U : 0U);
			m5_log_now_u32("[LTR]   data_new        =",
						   m5_ltr553_status_data_new(st) ? 1U : 0U);
		}

		if (!all_ok) {
			m5_log_now("[LTR] VERDICT als=FAIL_IO (I2C かレジスタ操作で失敗)");
			return;
		}

		/*  判定：gain を上げたら CH0 が増えるか。
		 *  真っ暗（全 0）だと増えようが無いので、その場合は判定を分ける。 */
		if ((ch0_at[0] == 0U) && (ch0_at[2] == 0U)) {
			m5_log_now("[LTR] VERDICT als=INCONCLUSIVE_DARK "
					   "(1X も 96X も CH0=0。暗すぎて gain 比例を判定できない。"
					   "センサ故障の証拠ではない)");
		}
		else if (ch0_at[2] > ch0_at[0]) {
			m5_log_now("[LTR] VERDICT als=PASS_GAIN_RESPONDS "
					   "(96X の CH0 が 1X より大きい＝レジスタ書込みが効き、"
					   "読み値は定数ではなく本物のセンサ出力)");
		}
		else {
			m5_log_now("[LTR] VERDICT als=FAIL_NO_GAIN_RESPONSE "
					   "(gain を上げても CH0 が増えない＝書込みが効いていないか"
					   "読み値が定数)");
		}
	}

	/* ---- (3) PS の自己刺激＝**暗所でも人手なしでデータ経路を検証する** ----
	 *  PS は自前の IR LED を持つ**能動**センサなので、LED 電流とパルス数を振れば
	 *  周囲が真っ暗でも値が変わる。run 1 が INCONCLUSIVE_DARK（ALS が全 gain で 0）
	 *  に終わり「暗いのか、データ経路が死んでいるのか」を区別できなかったため、
	 *  調査 §5 の提案どおりこれを足した。 */
	{
		static const unsigned int	cur[]   = { 0U, 3U };	/* 5mA / 50mA */
		static const unsigned int	labels[] = { 5U, 50U };
		static const unsigned int	npul[]  = { 1U, 15U };
		unsigned int				ps_at[2] = { 0U, 0U };
		bool						all_ok = true;
		int							i;

		m5_log_now("[LTR] ---- PS 自己刺激（IR LED 電流とパルス数を振る）----");
		for (i = 0; i < 2; ++i) {
			unsigned int	ps = 0U, sat = 0U;

			if (!m5_ltr553_ps_enable(cur[i], npul[i])) {
				m5_log_now("[LTR] ps_enable 失敗");
				all_ok = false;
				break;
			}
			/*  PS_MEAS_RATE 既定 100ms。余裕を見て待つ。 */
			esp_rom_delay_us(400000U);

			if (!m5_ltr553_read_ps(&ps, &sat)) {
				m5_log_now("[LTR] PS データ読み出し失敗");
				all_ok = false;
				break;
			}
			ps_at[i] = ps;
			m5_log_now_u32("[LTR] PS LED 電流(mA)   =", labels[i]);
			m5_log_now_u32("[LTR]   パルス数         =", npul[i]);
			m5_log_now_u32("[LTR]   PS raw           =", ps);
			m5_log_now_u32("[LTR]   飽和フラグ       =", sat);
		}

		if (!all_ok) {
			m5_log_now("[LTR] VERDICT ps=FAIL_IO");
		}
		else if (ps_at[1] > ps_at[0]) {
			m5_log_now("[LTR] VERDICT ps=PASS_SELF_STIMULUS "
					   "(IR LED を強めたら PS が増えた＝**暗所でも人手なしで**"
					   "データ経路が本物であることを実証。ALS の 0 は暗さが原因と確定)");
		}
		else if ((ps_at[0] == 0U) && (ps_at[1] == 0U)) {
			m5_log_now("[LTR] VERDICT ps=FAIL_ALL_ZERO "
					   "(LED を振っても PS が 0 のまま＝データ経路が疑わしい。"
					   "ALS の 0 も暗さでは説明できなくなる)");
		}
		else {
			m5_log_now("[LTR] VERDICT ps=INCONCLUSIVE_NO_DELTA "
					   "(PS は非ゼロだが LED 電流に応答しない。反射体が近すぎて飽和、"
					   "または既に上限の可能性)");
		}
	}
}

#ifndef M5_QEMU_HARNESS
/*
 *  ============================================================================
 *  Unit DLight（BH1750FVI・Port A）読み出し
 *  AC は 非公開作業記録/20260722-m5-dlight-driver/AC.md（実装前に commit 済）
 *  ============================================================================
 *
 *  QEMU から外す理由は LTR-553 と同じ（QEMU に BH1750 は無く、DRAM も一杯）。
 */
void
m5_dlight_readout(void)
{
	unsigned int	addr = 0x23U;
	unsigned int	wait_ms = 0U;
	unsigned int	raw_h = 0U, raw_l = 0U;
	bool			ok;

	m5_log_now("---- [DLIGHT] Unit DLight (BH1750FVI, Port A) ----");

	/*  AC-D1: バス初期化。呼ばないと以降は silent failure になる
	 *  （beginTransaction は initialized を検査しない）。 */
	ok = m5_dlight_begin();
	m5_log_now_u32("[DLIGHT] Ex_I2C begin rc=", (unsigned int)(ok ? 1U : 0U));
	if (!ok) {
		m5_log_now("[DLIGHT] VERDICT dlight=FAIL_BUS_BEGIN");
		return;
	}

	/*  アドレスを決め打ちしない。ADDR ピンの結線次第で 0x23/0x5C のどちらもあり得る
	 *  （データシートは ADDR をフロートさせるなと明記）。両方を試して確定させる。 */
	if (m5_dlight_probe(0x23U)) {
		addr = 0x23U;
	}
	else if (m5_dlight_probe(0x5CU)) {
		addr = 0x5CU;
	}
	else {
		m5_log_now("[DLIGHT] VERDICT dlight=FAIL_NO_ACK (0x23/0x5C とも無応答)");
		return;
	}
	m5_log_now_u32("[DLIGHT] ACK addr=", addr);

	/*  AC-D5: negative control を**先に**打つ。存在しないアドレス 0x24 に
	 *  同じ手順を実行して**失敗すること**を確かめる。これが成功してしまうなら
	 *  「何を叩いても成功する」＝以降の判定はすべて無意味になる。 */
	{
		unsigned int	dummy = 0U;
		bool			nc_w = m5_dlight_power_on(0x24U);
		bool			nc_r = m5_dlight_read_raw(0x24U, &dummy);

		m5_log_now_u32("[DLIGHT] NC 0x24 write rc=", (unsigned int)(nc_w ? 1U : 0U));
		m5_log_now_u32("[DLIGHT] NC 0x24 read  rc=", (unsigned int)(nc_r ? 1U : 0U));
		m5_log_now((!nc_w && !nc_r)
				   ? "[DLIGHT] VERDICT nc=PASS_ABSENT_ADDR_FAILS (判定は有効)"
				   : "[DLIGHT] VERDICT nc=FAIL_ABSENT_ADDR_SUCCEEDS (以降の判定は無意味)");
	}

	/*  AC-D2: Power On → 連続 H 分解能 → max 待ち → 2 バイト読出し  */
	if (!m5_dlight_power_on(addr)) {
		m5_log_now("[DLIGHT] VERDICT dlight=FAIL_POWER_ON");
		return;
	}
	if (!m5_dlight_set_mode(addr, 0U, &wait_ms)) {	/* 0 = 連続 H 分解能 */
		m5_log_now("[DLIGHT] VERDICT dlight=FAIL_SET_MODE_H");
		return;
	}
	m5_log_now_u32("[DLIGHT] H 分解能 待ち(ms,typではなくmax)=", wait_ms);
	esp_rom_delay_us(wait_ms * 1000U);

	if (!m5_dlight_read_raw(addr, &raw_h)) {
		m5_log_now("[DLIGHT] VERDICT dlight=FAIL_READ_H");
		return;
	}
	m5_log_now_u32("[DLIGHT] H raw=", raw_h);
	m5_log_now_u32("[DLIGHT] H lux(整数, raw*10/12)=", m5_dlight_raw_to_lux(raw_h));

	/*  AC-D3: 返り値だけで満足しない。0x0000 と 0xFFFF は
	 *  「読めていない」の典型なので、妥当性まで判定する。 */
	if ((raw_h == 0U) || (raw_h == 0xFFFFU)) {
		m5_log_now("[DLIGHT] VERDICT val=SUSPECT_RAIL (0 か 0xFFFF＝読めていない疑い)");
	}
	else {
		m5_log_now("[DLIGHT] VERDICT val=PASS_PLAUSIBLE (中間値)");
	}

	/*
	 *  AC-D4: positive control。明るさは人手で変えられない（再現性が無い）ので、
	 *  こちら側で制御できる変数＝**分解能モード**を動かして応答を見る。
	 *
	 *  2026-07-22 修正: 当初は L 分解能(0x13) と比べ「L は H の 1/4 の raw に
	 *  なるはず」と書いたが、**これは誤りだった**。BH1750 は H・L どちらのモードでも
	 *  `lux = raw / 1.2` の**同じ式**を使い、違うのは量子化の粗さだけである。
	 *  同じ照度なら raw は**ほぼ同じ値**になる。
	 *  実測 H=174 / L=164（差 6%、`build/dlight1/s6c-run1.log`）は
	 *  **光のゆらぎでも出る大きさ**で、モード応答の証拠にならなかった
	 *  ＝**positive control として機能していなかった**。
	 *
	 *  ⇒ **H 分解能 Mode2(0x11)** を使う。分解能 0.5 lx なので同じ照度に対し
	 *  raw が **約 2 倍**になる（`lux = raw / 1.2 / 2`）。雑音と明確に区別できる。
	 *  判定は「1.5〜2.5 倍の範囲に入るか」で行う（整数演算のみ）。
	 */
	{
		unsigned int	raw_h2 = 0U;

		if (!m5_dlight_set_mode(addr, 1U, &wait_ms)) {	/* 1 = H 分解能 Mode2 */
			m5_log_now("[DLIGHT] VERDICT dlight=FAIL_SET_MODE_H2");
			return;
		}
		m5_log_now_u32("[DLIGHT] H2(0.5lx) 待ち(ms)=", wait_ms);
		esp_rom_delay_us(wait_ms * 1000U);
		if (!m5_dlight_read_raw(addr, &raw_h2)) {
			m5_log_now("[DLIGHT] VERDICT dlight=FAIL_READ_H2");
			return;
		}
		m5_log_now_u32("[DLIGHT] H2 raw=", raw_h2);

		/*  暗所では両方 0 付近になり比が取れないので、
		 *  **PASS にせず INCONCLUSIVE** とする（AC.md §4）。曖昧なまま通さない。 */
		if (raw_h < 20U) {
			m5_log_now("[DLIGHT] VERDICT mode=INCONCLUSIVE_TOO_DARK (H raw<20。明るくして再試行)");
		}
		else if ((raw_h2 * 10U >= raw_h * 15U) && (raw_h2 * 10U <= raw_h * 25U)) {
			m5_log_now("[DLIGHT] VERDICT mode=PASS_H2_IS_2X (H2 が H の 1.5〜2.5 倍＝モードに応答)");
		}
		else {
			m5_log_now("[DLIGHT] VERDICT mode=FAIL_NO_2X (比が 2 倍にならない)");
		}
	}

	/*  L 分解能も記録する（判定には使わない。上記のとおり H とほぼ同値に
	 *  なるのが正常で、positive control にはならないため）。 */
	if (!m5_dlight_set_mode(addr, 2U, &wait_ms)) {	/* 2 = 連続 L 分解能 */
		m5_log_now("[DLIGHT] VERDICT dlight=FAIL_SET_MODE_L");
		return;
	}
	m5_log_now_u32("[DLIGHT] L 分解能 待ち(ms)=", wait_ms);
	esp_rom_delay_us(wait_ms * 1000U);
	if (!m5_dlight_read_raw(addr, &raw_l)) {
		m5_log_now("[DLIGHT] VERDICT dlight=FAIL_READ_L");
		return;
	}
	m5_log_now_u32("[DLIGHT] L raw=（参考値・判定には使わない）", raw_l);

	/*  AC-D6: Power Down 後の読出し。データシートが挙動を規定していないので
	 *  **期待を決め打ちせず、観測を記録するだけ**にする。 */
	{
		unsigned int	raw_off = 0U;
		bool			rc_off;

		if (m5_dlight_power_down(addr)) {
			rc_off = m5_dlight_read_raw(addr, &raw_off);
			m5_log_now_u32("[DLIGHT] PowerDown 後 read rc=",
						   (unsigned int)(rc_off ? 1U : 0U));
			if (rc_off) {
				m5_log_now_u32("[DLIGHT] PowerDown 後 raw=", raw_off);
			}
			m5_log_now("[DLIGHT] （データシートは PowerDown 後の読出しを規定していない。観測の記録のみ）");
		}
		else {
			m5_log_now("[DLIGHT] PowerDown 書込みに失敗");
		}
	}

	m5_log_now("[DLIGHT] VERDICT dlight=PASS_READ");
}

/*
 *  ============================================================================
 *  GC0308（内蔵カメラ）SCCB 土台の確認 — AC は 非公開作業記録/20260722-m5-camera-g2/AC.md
 *  ============================================================================
 *
 *  これは「案B 完了」ではない。SCCB アクセス層が動くことの確認までである
 *  （設定 API は esp32-camera の調達方法が決まってから。理由は m5_gc0308.cpp 冒頭）。
 *  **read-only**。レジスタに 1 バイトも書かない。
 *  `Camera.begin()` は呼ばない（`In_I2C.release()` で内蔵バス全体が巻き添えになる）。
 */
void
m5_gc0308_readout(void)
{
	const unsigned int	addr = m5_gc0308_default_addr();
	unsigned int		id = 0U, r01 = 0U, id2 = 0U, nc = 0U;

	m5_log_now("---- [CAM] GC0308 SCCB 土台（read-only）----");

	/*  AC-C2 negative control を**先に**打つ。存在しないアドレス(0x22)からの
	 *  読出しが失敗することを確かめないと、以降の「読めた」に意味が無い。 */
	if (m5_gc0308_read_reg(0x22U, 0x00U, &nc)) {
		m5_log_now("[CAM] VERDICT cam_nc=FAIL_ABSENT_ADDR_SUCCEEDS (以降の判定は無意味)");
	}
	else {
		m5_log_now("[CAM] VERDICT cam_nc=PASS_ABSENT_ADDR_FAILS (判定は有効)");
	}

	if (!m5_gc0308_probe(addr)) {
		m5_log_now("[CAM] VERDICT cam=FAIL_NO_ACK (0x21 が応答しない)");
		return;
	}
	m5_log_now_u32("[CAM] ACK addr=", addr);

	/*  AC-C1: チップ ID  */
	if (!m5_gc0308_read_id(addr, &id)) {
		m5_log_now("[CAM] VERDICT cam=FAIL_READ_ID");
		return;
	}
	m5_log_now_u32("[CAM] chip_id(reg0x00)=", id);
	m5_log_now_u32("[CAM] 期待値=", m5_gc0308_expected_id());
	/*  判定キーは `cam_id`。`id` にしない——LTR-553 が既に `VERDICT id=` を
	 *  名乗っており（`[LTR] VERDICT id=PASS_ID_LTR55x`）、同じキーだと
	 *  `grep 'VERDICT id='` が**どちらか一方しか拾わない**。実際に初版で
	 *  非退行チェックが LTR の判定を見失った（`build/cam1/s6c-run1.log` で
	 *  `VERDICT id=` が 2 種類出た）。**判定キーは全体で一意にすること。** */
	m5_log_now((id == m5_gc0308_expected_id())
			   ? "[CAM] VERDICT cam_id=PASS_GC0308"
			   : "[CAM] VERDICT cam_id=FAIL_UNEXPECTED_ID");

	/*  AC-C3: **読み分けの証明**。別レジスタが異なる値を返すこと。
	 *  これが無いと AC-C1 は「常に 0x9b を返す実装」でも通ってしまう。 */
	if (m5_gc0308_read_reg(addr, 0x01U, &r01)) {
		m5_log_now_u32("[CAM] reg0x01=", r01);
		m5_log_now((r01 != id)
				   ? "[CAM] VERDICT cam_distinct=PASS_REGS_DIFFER (レジスタを読み分けている)"
				   : "[CAM] VERDICT cam_distinct=INCONCLUSIVE_SAME (同値。常に同じ値を返す疑い)");
	}
	else {
		m5_log_now("[CAM] VERDICT cam_distinct=FAIL_READ_0X01");
	}

	/*  AC-C4: 再現性（同じレジスタを 2 回読んで同値）。 */
	if (m5_gc0308_read_id(addr, &id2)) {
		m5_log_now_u32("[CAM] chip_id 再読=", id2);
		m5_log_now((id2 == id)
				   ? "[CAM] VERDICT cam_stable=PASS_REPEATABLE"
				   : "[CAM] VERDICT cam_stable=FAIL_UNSTABLE (読むたびに変わる)");
	}

	m5_log_now("[CAM] 注意: これは SCCB 土台の確認のみ。設定 API も画素取得も未実装");
}

/*
 *  ============================================================================
 *  G-3a: カメラが本当に画素を吐いているか — AC は 非公開作業記録/20260722-g3-camera/AC-G3a.md
 *  ============================================================================
 *
 *  【なぜ GDMA より先にこれをやるか】
 *  camera survey §8 B-1 が明示している: 「PCLK が出ていなければセンサが画素を
 *  吐いていない。**GDMA を 1 行も書かずにセンサ側が生きているかを分離できる**。
 *  これを採らずに GDMA を書き始めると切り分け不能になる」。
 *  G-1 で「割込みシムが悪いのか GDMA が悪いのか」を切り分けられずに 5 run 費やした
 *  （正解は接触不良だった）。同じ轍を踏まない。
 *
 *  【測り方】`GPIO_IN1_REG` を多数回サンプリングし、各ピンで **1 を読んだ回数**を数える。
 *    0 < count < N → トグルしている ／ count が 0 か N → 静止
 *  ロジアナは無いので**周波数は測れない**（PCLK は MHz 級でサンプリングより速い）。
 *  本試験の目的は「出ているか否か」であって、それはこれで判定できる。
 *
 *  【番地の根拠（推測しない）】
 *    gpio_reg.h:173  GPIO_IN1_REG = 0x60004000 + 0x40（GPIO32-53、bit n = GPIO 32+n）
 *    gpio_reg.h:165  GPIO_IN_REG  = 0x60004000 + 0x3C（GPIO0-31）
 *    io_mux_reg.h:52 FUN_IE = BIT(9)（入力バッファ有効）
 *    IO_MUX = 0x60009000 + (n+1)*4（:378,414,418 で検算済）
 *    ピン表（survey §8）: PCLK=45 / VSYNC=46 / HREF=38 / D0=39 / D7=47
 *
 *  **完全に read-only**。GPIO の設定も含め 1 ビットも書かない。
 */
/*  G-3b：書込み前後で比較するため、タグ付きで複数回呼べるようにした。
 *  戻り値: PCLK がトグルしていれば 1。 */
static unsigned int
m5_cam_signal_probe_tagged(const char *tag)
{
	volatile uint32_t *const in0   = (volatile uint32_t *)(uintptr_t)0x6000403CU;
	volatile uint32_t *const in1   = (volatile uint32_t *)(uintptr_t)0x60004040U;
	volatile uint32_t *const iomux = (volatile uint32_t *)(uintptr_t)0x60009000U;

	/*  観測対象。D0/D7 も見る（画素が出ていればデータ線もトグルする）。 */
	static const int	pins[5]  = { 45, 46, 38, 47, 39 };
	static const char *const nm[5] = { "PCLK(45)", "VSYNC(46)", "HREF(38)",
									   "D7(47)", "D0(39)" };
	const unsigned int	NSAMP = 4096U;
	unsigned int		ones[5] = { 0U, 0U, 0U, 0U, 0U };
	unsigned int		ctl_ones = 0U;		/* negative control: GPIO11 */
	unsigned int		i, k;
	unsigned int		ie_all = 1U;

	m5_log_now(tag);

	/*  AC-G3a-0: 入力バッファ（FUN_IE）が立っているか。
	 *  0 なら GPIO_IN は 0 を読むだけで、「静止」と区別がつかない。
	 *  ⇒ その場合は FAIL ではなく UNOBSERVABLE と判定する。 */
	for (i = 0U; i < 5U; ++i) {
		const uint32_t	v = iomux[pins[i] + 1];

		m5_log_now(nm[i]);
		m5_log_now_u32("[CAMSIG]   IO_MUX=", (unsigned int) v);
		m5_log_now_u32("[CAMSIG]   FUN_IE(bit9)=", (unsigned int)((v >> 9) & 1U));
		if (((v >> 9) & 1U) == 0U) {
			ie_all = 0U;
		}
	}

	/*  ---- サンプリング（read-only） ---- */
	for (k = 0U; k < NSAMP; ++k) {
		const uint32_t	s1 = *in1;
		const uint32_t	s0 = *in0;

		for (i = 0U; i < 5U; ++i) {
			if ((s1 >> (pins[i] - 32)) & 1U) {
				ones[i]++;
			}
		}
		/*  negative control: 内蔵 I2C SCL(GPIO11) はアイドル High で静止のはず。 */
		if ((s0 >> 11) & 1U) {
			ctl_ones++;
		}
	}

	m5_log_now_u32("[CAMSIG] サンプル数=", NSAMP);

	/*  AC-G3a-1: negative control を**先に**判定する。
	 *  ここがトグル判定になったら測り方が壊れており、以降は無意味。 */
	m5_log_now_u32("[CAMSIG] NC 内蔵SCL(11) の 1 回数=", ctl_ones);
	if ((ctl_ones == 0U) || (ctl_ones == NSAMP)) {
		m5_log_now("[CAMSIG] VERDICT camsig_nc=PASS_STATIC_PIN_READS_STATIC (測り方は妥当)");
	}
	else {
		m5_log_now("[CAMSIG] VERDICT camsig_nc=FAIL_STATIC_PIN_LOOKS_TOGGLING (測り方が壊れている)");
	}

	/*  ---- 各信号線 ---- */
	{
		unsigned int	ntoggle = 0U;

		for (i = 0U; i < 5U; ++i) {
			m5_log_now(nm[i]);
			m5_log_now_u32("[CAMSIG]   1 を読んだ回数=", ones[i]);
			if ((ones[i] != 0U) && (ones[i] != NSAMP)) {
				m5_log_now("[CAMSIG]   → トグルしている");
				ntoggle++;
			}
			else {
				m5_log_now_u32("[CAMSIG]   → 静止（値=）", (ones[i] == 0U) ? 0U : 1U);
			}
		}

		/*
		 *  2026-07-22 修正: 判定を「1 本でもトグルしていれば STREAMING」から
		 *  **PCLK を必須条件**に改めた。
		 *
		 *  【初版の誤り】初版は `ntoggle > 0` で STREAMING と判定した。しかし実測は
		 *    PCLK(45)=静止LOW / D0=静止HIGH / D7=静止LOW / VSYNC=静止HIGH / HREF=トグル
		 *  であり、**画素クロックが出ていない＝画素は流れていない**。にもかかわらず
		 *  `camsig=STREAMING` という過大な結論を出した（`build/g3a/s6c-run1.log`）。
		 *  判定に結論を埋め込むと、実測を追い越す。
		 *
		 *  【正しい条件】**PCLK は画素クロック**である。これが静止なら、他が何を
		 *  していても画素は運ばれない。データ線の状態も併せて見る。
		 */
		{
			const unsigned int	pclk_toggle =
				((ones[0] != 0U) && (ones[0] != NSAMP)) ? 1U : 0U;
			const unsigned int	data_toggle =
				(((ones[3] != 0U) && (ones[3] != NSAMP))
				 || ((ones[4] != 0U) && (ones[4] != NSAMP))) ? 1U : 0U;

			m5_log_now_u32("[CAMSIG] トグルしている本数（全 5 線中）=", ntoggle);
			m5_log_now_u32("[CAMSIG] PCLK トグル=", pclk_toggle);
			m5_log_now_u32("[CAMSIG] データ線トグル=", data_toggle);

			if (ie_all == 0U) {
				/*  観測不能を「出ていない」と書かない。 */
				m5_log_now("[CAMSIG] VERDICT camsig=UNOBSERVABLE_IE_OFF "
						   "(入力バッファが無効。静止かどうか判定できない)");
			}
			else if ((pclk_toggle != 0U) && (data_toggle != 0U)) {
				m5_log_now("[CAMSIG] VERDICT camsig=STREAMING "
						   "(PCLK もデータ線も動いている＝画素が流れている)");
			}
			else if (pclk_toggle != 0U) {
				m5_log_now("[CAMSIG] VERDICT camsig=CLOCK_ONLY "
						   "(PCLK は出ているがデータ線が静止＝要調査)");
			}
			else if (ntoggle != 0U) {
				/*  ここが今回の実測。PCLK が静止なので画素は流れていない。
				 *  他線が動いていることは記録するが、**それを根拠に STREAMING と
				 *  言わない**。しかもsurvey 自身が「ピン表は一次確認していない」
				 *  （camera-survey:693）と but書きしており、動いている線が本当に
				 *  HREF かどうかも確定していない。 */
				m5_log_now("[CAMSIG] VERDICT camsig=NO_PIXEL_CLOCK "
						   "(PCLK 静止＝画素は流れていない。他線の動きは根拠にしない)");
			}
			else {
				m5_log_now("[CAMSIG] VERDICT camsig=SILENT (全線静止)");
			}
			m5_log_now("[CAMSIG] ピン表は survey が一次確認していない"
					   "（camera-survey:693）。動いている線の同定は未確定");
		}
	}
	m5_log_now("[CAMSIG] PCLK は MHz 級でサンプリングより速いため周波数は測っていない");
	return(((ones[0] != 0U) && (ones[0] != NSAMP)) ? 1U : 0U);
}

void
m5_cam_signal_probe(void)
{
	(void) m5_cam_signal_probe_tagged("---- [CAMSIG] カメラ信号線の生死（read-only・G-3a）----");
}

/*
 *  ============================================================================
 *  G-3b: 2 レジスタで GC0308 をストリームさせられるか
 *  AC は 非公開作業記録/20260722-g3-camera/AC-G3b.md（実装前に commit 済）
 *  ============================================================================
 *
 *  【出典（推測ではない）】
 *  GC0308 を「ストリームする状態」にするのは 2 レジスタだけである:
 *    0x1a (ANALOG_MODE) bit0 = 0
 *    0x25 (OUTPUT_EN)        = 0x0f
 *  根拠は**独立した 2 実装の一致**:
 *    - espressif/esp-video-components `esp_cam_sensor/sensors/gc0308/gc0308.c:298-315`
 *      （`gc0308_set_stream`。Apache-2.0・per-file SPDX）。レジスタ名は同 `gc0308_regs.h`
 *      が `GC0308_REG_OUTPUT_EN = 0x25` / `GC0308_REG_ANALOG_MODE = 0x1a` と定義
 *    - 旧 espressif/esp32-camera の既定テーブルにも `{0x25, 0x0f}` がインラインで含まれる
 *  `m5_gc0308.cpp` は read-only 方針で作ったが、本試験は**出典のある値**を書くので
 *  「意味論を推測で書かない」原則には反しない。
 *
 *  【電源前提（既に確定している）】
 *  GC0308 は I2C で ACK し `chip_id=0x9b` を返す。**電源が無ければ ACK できない**。
 *  ⇒ `VDDCAM_3V3`(AXP2101 ALDO3) は入っている。回路図調査が挙げた
 *  「ALDO3 が OFF で DVP 線が浮いている」仮説は**この事実で既に否定されている**。
 *  念のため AXP2101 の LDO 制御を**読み出して**裏を取る（書かない）。
 */
void
m5_cam_stream_try(void)
{
	const unsigned int	addr = 0x21U;
	unsigned int		v = 0U;
	unsigned int		pclk_before, pclk_after, pclk_restore;

	m5_log_now("==== [CAMSTR] G-3b: 2 レジスタでストリームさせられるか ====");

	/*  AC-G3b-0: AXP2101 の LDO 制御（**read-only**）。
	 *  0x90 bit2 = ALDO3 EN、0x94 = ALDO3 電圧（33-5=28 が 3.3V）。 */
	{
		unsigned char	r90 = 0U, r94 = 0U;

		if (M5.In_I2C.readRegister(0x34, 0x90, &r90, 1U, 400000U)
			&& M5.In_I2C.readRegister(0x34, 0x94, &r94, 1U, 400000U)) {
			m5_log_now_u32("[CAMSTR] AXP2101 reg0x90（LDO EN）=", (unsigned int) r90);
			m5_log_now_u32("[CAMSTR]   ALDO3 EN(bit2)=", (unsigned int)((r90 >> 2) & 1U));
			m5_log_now_u32("[CAMSTR] AXP2101 reg0x94（ALDO3 電圧, 28=3.3V）=", (unsigned int) r94);
			m5_log_now((((r90 >> 2) & 1U) != 0U)
					   ? "[CAMSTR] VERDICT camvdd=PASS_ALDO3_ON"
					   : "[CAMSTR] VERDICT camvdd=FAIL_ALDO3_OFF (I2C ACK と矛盾。要検討)");
		}
		else {
			m5_log_now("[CAMSTR] VERDICT camvdd=FAIL_READ (AXP2101 が読めない)");
		}
	}

	/*  AC-G3b-1: 書込み前の対照。 */
	pclk_before = m5_cam_signal_probe_tagged("---- [CAMSIG] 書込み**前**（対照）----");
	m5_log_now_u32("[CAMSTR] 書込み前 PCLK トグル=", pclk_before);

	/*  AC-G3b-2: 書込みと**読み返し**（書込み経路の positive control）。
	 *  読み返せないなら以降の判定はすべて無意味になる。 */
	if (!m5_gc0308_write_reg(addr, 0x25U, 0x0FU)) {
		m5_log_now("[CAMSTR] VERDICT stream=FAIL_WRITE_0X25");
		return;
	}
	if (!m5_gc0308_read_reg(addr, 0x25U, &v)) {
		m5_log_now("[CAMSTR] VERDICT stream=FAIL_READBACK");
		return;
	}
	m5_log_now_u32("[CAMSTR] 0x25 読み返し（期待 0x0f）=", v);
	if (v != 0x0FU) {
		m5_log_now("[CAMSTR] VERDICT wr=FAIL_NOT_STORED (書けていない＝以降は無意味)");
		return;
	}
	m5_log_now("[CAMSTR] VERDICT wr=PASS_STORED");

	/*  0x1a bit0 = 0（ANALOG_MODE。read-modify-write）。 */
	if (m5_gc0308_read_reg(addr, 0x1AU, &v)) {
		m5_log_now_u32("[CAMSTR] 0x1a 変更前=", v);
		(void) m5_gc0308_write_reg(addr, 0x1AU, v & ~1U);
		if (m5_gc0308_read_reg(addr, 0x1AU, &v)) {
			m5_log_now_u32("[CAMSTR] 0x1a 変更後=", v);
		}
	}

	/*  AC-G3b-3/4: 書込み後の信号。 */
	pclk_after = m5_cam_signal_probe_tagged("---- [CAMSIG] 書込み**後** ----");
	m5_log_now_u32("[CAMSTR] 書込み後 PCLK トグル=", pclk_after);

	/*  AC-G3b-5: negative control ＝**可逆性**。0x25 を 0x00 へ戻して再び静止するか。
	 *  「書いたら動いた」だけでは、同時に起きた別の何かが原因かもしれない。
	 *  **戻して止まること**まで示して初めて因果と言える。 */
	(void) m5_gc0308_write_reg(addr, 0x25U, 0x00U);
	pclk_restore = m5_cam_signal_probe_tagged("---- [CAMSIG] 0x25=0x00 へ**戻した後** ----");
	m5_log_now_u32("[CAMSTR] 戻した後 PCLK トグル=", pclk_restore);

	if ((pclk_before == 0U) && (pclk_after != 0U) && (pclk_restore == 0U)) {
		m5_log_now("[CAMSTR] VERDICT stream=PASS_TWO_REGS_ENOUGH "
				   "(可逆性まで確認＝2 レジスタで足りる)");
	}
	else if ((pclk_before == 0U) && (pclk_after != 0U)) {
		m5_log_now("[CAMSTR] VERDICT stream=PARTIAL_NOT_REVERSIBLE "
				   "(動いたが戻らない＝因果が確定しない)");
	}
	else if (pclk_after == 0U) {
		m5_log_now("[CAMSTR] VERDICT stream=NEED_INIT_TABLE "
				   "(2 レジスタでは足りない＝レジスタ表の vendoring が要る)");
	}
	else {
		m5_log_now("[CAMSTR] VERDICT stream=UNEXPECTED");
	}
	m5_log_now("==== [CAMSTR] G-3b END ====");
}
#endif /* !M5_QEMU_HARNESS */


}	/* extern "C" */

/*
 *  ============================================================================
 *  P-1-2（2026-07-25）: 連続ストリーミング（チャンク単位）と、その対照
 *  ============================================================================
 *  AC は `非公開作業記録/20260725-camera-lcd-display/AC-p12.md`。
 *
 *  設計の根拠（AC §0 の実測値）: チャンク 1 個（7,680B＝12 ライン）の LCD 転送は
 *  約 1.71ms で、EOF 間隔 2.5ms より短い ⇒ **EOF ごとに 12 ライン送れば
 *  捕捉と表示が同じ周期で回る**（20fps 相当）。フレーム単位は捕捉 50ms ＋ 転送
 *  34.2ms が直列で約 12fps 上限。**両方を同一 run で測って比較する。**
 */
/*
 *  2026-07-25 実機 p12 を受けた変更
 *  (A) は 20 フレーム＝**1.05 秒**しか描かず、**人が滑らかさもティアリングも
 *  判定できなかった**（AC-p12 §4 の目視 AC が成立しない）。⇒ **200 フレーム
 *  ≒10.5 秒**へ増やす。
 *  (B) は 1 フレーム 2.6 秒かかっていた（VSYNC 待ちの空回り）。高速版
 *  `m5_cam_grab_fast()` を使い、対照としては **5 フレーム**で足りる。
 */
#define P12_NFRAMES_A	200U	/* (A) チャンク単位（目視できる長さ） */
#define P12_NFRAMES_B	5U		/* (B) 対照（フレーム単位） */

/*
 *  2026-07-25: ユーザー目視で「**動画のときだけ**色が不自然」と判明。
 *  静止画（`frame_buf` 経由・全画面）は自然なのに、**同じ `swap565` でチャンクを
 *  直接送ると不自然**になる。バス経路は同一（実機ログで `dma_channel=0` を両者で確認）
 *  なので、**データの位相**か**描画呼出し**のどちらかが違う。
 *  ⇒ **推測で直さず、P-1-1 と同じ手法で実機に決めさせる**:
 *    (a) 同一 run で前半 `swap565` / 後半 `rgb565` を流し、人がどちらが自然かを答える
 *    (b) 併せてチャンク先頭 4 バイトを控える（静止画側はカラーバーで `f8 0a` と実測済み。
 *        ここが `0a f8` なら**奇数バイトずれ**が確定＝描画型ではなくデータ位相の問題）
 */
static bool	p12_fmt_swap = true;	/* true=swap565 / false=rgb565 */

/*  コールバック。ここが 2.5ms 以内に戻らないと取りこぼす（AC §2 の n_late で観測）。 */
static void
p12_on_chunk(unsigned int y0, const uint8_t *p, unsigned int lines)
{
	/*  ログを出さない。1 行出すだけで 2.5ms を超え得る（計測は呼出し側で集約）。 */
	if (p12_fmt_swap) {
		M5.Display.pushImage(0, (int32_t) y0, (int32_t) m5_cam_frame_w(),
							 (int32_t) lines, (const lgfx::v1::swap565_t *) p);
	}
	else {
		M5.Display.pushImage(0, (int32_t) y0, (int32_t) m5_cam_frame_w(),
							 (int32_t) lines, (const lgfx::v1::rgb565_t *) p);
	}
}

extern "C" void
m5_cam_stream_frames(void)
{
#if defined(M5_CAM_STUB)
	/*  カメラ非搭載構成（A1_M5_WITH_CAM=OFF）はこの段も丸ごと skip する。
	 *  【なぜ】(1) 対照 (B) ループが m5_cam_frame_buf()=NULL を pushImage へ渡す。
	 *  (2) `st`（未初期化スタック）をスタブが**全欠を埋め切れず**、ゴミの us_push と
	 *  nframe=0 の組で `st.us_push / st.nframe` が**ゼロ除算例外**になり得る。
	 *  カメラが居ないのに測るものは無い——入口で抜けるのが正しい。 */
	m5_log_now("[CAMSTREAM] CAM stub: skip（A1_M5_WITH_CAM=OFF・カメラ非搭載構成。"
			   "この構成に [CAMSTREAM] の出力が無いのは正しい）");
	return;
#endif
	struct cam_stream_stat	st;		/*  A-1: カラーバー（OBSERVE）  */
	/*  A-2: 実景。**GATE `camstream_scene` の材料**なので関数スコープに置く。
	 *  `nframe=0` に初期化しておく: もし A-2 の測定が走らなければ
	 *  判定は `NO_FRAME` へ落ちる（未初期化のゴミで PASS を出さないため）。 */
	struct cam_stream_stat	st2 = {};

	m5_log_now("==== [CAMSTREAM] P-1-2 連続ストリーミング ====");
	m5_log_now_u32("[CAMSTREAM] (A) フレーム数=", P12_NFRAMES_A);
	m5_log_now_u32("[CAMSTREAM] (B) フレーム数=", P12_NFRAMES_B);
	m5_log_now_u32("[CAMSTREAM] チャンク=12 ライン・1 フレーム当たり=", 20U);

	/*
	 *  ---- (A) チャンク単位（本命）。swap565 → rgb565 の A/B ----
	 *  カラーバーで流す: 既知の模様（横帯・先頭 `f8 0a`）なので、
	 *    人も判別しやすく、先頭バイトの比較も静止画側と直接できる。
	 */
	/*
	 *  2026-07-25 変更（実機 p12c の指摘 3）: 旧版は A/B とも **カラーバー**を流して
	 *  いた。ユーザーの訴え「動画のときだけ色が不自然」は**実景**についてのものなので、
	 *  **別の問題を測っていた**恐れがある。
	 *  ⇒ (A-1) は診断用にカラーバー（既知の模様。先頭 `f8 0a` と比較できる）、
	 *    (A-2) は**実景**（ユーザーが動画として見る対象）にする。
	 *  `rgb565` の A/B は廃止した。色の原因は**画素形式ではなくリング面の位相**だと
	 *    先頭バイト（`08 61` ≠ `f8 0a`）で分かったため。形式を変えるのは対症療法。
	 */
	m5_log_now("[CAMSTREAM] ---- (A-1) カラーバー（先頭バイトで位相を検証）----");
	p12_fmt_swap = true;
	m5_cam_stream_chunks(P12_NFRAMES_A, true, p12_on_chunk, &st);
	m5_log_now_u32("[CAMSTREAM]   チャンク先頭 b0（静止画は 0xf8 だった）=",
				   (unsigned int) st.first4[0]);
	m5_log_now_u32("[CAMSTREAM]   チャンク先頭 b1（静止画は 0x0a だった）=",
				   (unsigned int) st.first4[1]);
	m5_log_now_u32("[CAMSTREAM]   チャンク先頭 b2=", (unsigned int) st.first4[2]);
	m5_log_now_u32("[CAMSTREAM]   チャンク先頭 b3=", (unsigned int) st.first4[3]);
	m5_log_now("[CAMSTREAM] ---- (A) 計測（swap565 の回）----");
	m5_log_now_u32("[CAMSTREAM]   完了フレーム数=", (unsigned int) st.nframe);
	m5_log_now_u32("[CAMSTREAM]   送ったチャンク総数=", (unsigned int) st.nchunk);
	m5_log_now_u32("[CAMSTREAM]   n_late（余裕ゼロ回数）=", (unsigned int) st.n_late);
	m5_log_now_u32("[CAMSTREAM]   n_badframe（20 チャンクでなかったフレーム）=",
				   (unsigned int) st.n_badframe);
	/*
	 *  2026-07-25 訂正（実機 p12b の指摘 3）: 下の fps は **VSYNC→VSYNC の積算**から
	 *  出しており、CAM は止まらないので **pushImage がどれだけ遅くても 50ms のまま**
	 *  ＝これは「**センサのフレーム周期**」であって「**表示のスループット**」ではない。
	 *  実際 p12b は fps=20.01 かつ n_badframe=1 で、**fps が 20 でも取りこぼす**ことが
	 *  実証された。⇒ 名前を `sensorfps` に改め、**表示の実コストは us_push で別に出す。**
	 *  「表示が追いついた」ことの証拠は fps ではなく **n_badframe** である。
	 */
	{
		const uint32_t	ms_a = st.us_total / 1000U;
		const uint32_t	fps100_a = (ms_a != 0U) ? ((st.nframe * 100000U) / ms_a) : 0U;

		m5_log_now_u32("[CAMSTREAM]   総 µs（VSYNC 間隔の積算）=", (unsigned int) st.us_total);
		m5_log_now_u32("[CAMSTREAM]   同 ms=", (unsigned int) ms_a);
		m5_log_now_u32("[CAMSTREAM]   センサ周期 fps×100（表示の速さではない）=",
					   (unsigned int) fps100_a);
		/*  これが表示側の本当の指標。 */
		m5_log_now_u32("[CAMSTREAM]   表示に費やした総 µs（us_push）=",
					   (unsigned int) st.us_push);
		if (st.nchunk != 0U) {
			m5_log_now_u32("[CAMSTREAM]   チャンク 1 個の表示 µs（平均）=",
						   (unsigned int)(st.us_push / st.nchunk));
		}
		if (st.us_push != 0U) {
			/*  1 フレーム分（20 チャンク）を送るのに要する時間から出す上限 fps×100  */
			const uint32_t	us_per_frame = (st.us_push / st.nframe);

			m5_log_now_u32("[CAMSTREAM]   表示だけで 1 フレーム µs=",
						   (unsigned int) us_per_frame);
			m5_log_now_u32("[CAMSTREAM]   表示律速の上限 fps×100=",
						   (unsigned int)((us_per_frame != 0U)
										  ? (100000000U / us_per_frame) : 0U));
		}
		/*  指摘 2 の仮説検証: 区間中の [HB] UART 出力回数と n_badframe の相関を見る。 */
		m5_log_now_u32("[CAMSTREAM]   区間中の [HB] 出力回数（n_badframe と比べる）=",
					   (unsigned int) st.hb_prints);
		/*  取りこぼしを決めるのは平均でなく**最悪値**（p12c の指摘 2）。 */
		m5_log_now_u32("[CAMSTREAM]   チャンク 1 個の表示 µs（最大）=",
					   (unsigned int) st.us_push_max);
		/*  リング面を HW から導けたか（0 でない n_swhalf は退避＝位相が疑わしい）。 */
		m5_log_now_u32("[CAMSTREAM]   HW からリング面を導けた回数=", (unsigned int) st.n_hwhalf);
		m5_log_now_u32("[CAMSTREAM]   ソフトへ退避した回数（0 が期待値）=",
					   (unsigned int) st.n_swhalf);
		/*  p12d の指摘: n_hwhalf は「配列内だった」しか証明しない。index の分布を見る。 */
		for (unsigned int k = 0U; k < 4U; k++) {
			m5_log_now_u32("[CAMSTREAM]   EOF desc index 分布 idx=", k);
			m5_log_now_u32("[CAMSTREAM]     回数（{1,3} 以外が出たら前提崩れ）=",
						   (unsigned int) st.n_idx[k]);
		}
		m5_log_now_u32("[CAMSTREAM]   VSYNC ごとの張り直し回数（上流と同じ形）=",
					   (unsigned int) st.n_rearm);
		/*  決定的な診断: 既知署名 f8 0a の offset。
		 *  0 なら整列／毎回同じなら一定ずれ／毎回違うなら tear／0xFFFF なら別領域。 */
		for (unsigned int k = 0U; k < 8U; k++) {
			m5_log_now_u32("[CAMSTREAM]   署名 f8 0a の offset（frame 番号）=", k);
			m5_log_now_u32("[CAMSTREAM]     offset（0=整列 / 65535=無し）=",
						   (unsigned int) st.sig_off[k]);
		}
	}

	/*  ---- (A-2) 実景。手順 5 で `st2` を関数スコープへ引き上げた
	 *  （`camstream_scene` の GATE 判定が関数末尾で `st2` を見るため）。 */
	{
		m5_log_now("[CAMSTREAM] ---- (A-2) 実景（ユーザーが動画として見る対象）----");
		m5_cam_stream_chunks(P12_NFRAMES_A, false, p12_on_chunk, &st2);
		m5_log_now_u32("[CAMSTREAM]   (A-2) 完了フレーム数=", (unsigned int) st2.nframe);
		m5_log_now_u32("[CAMSTREAM]   (A-2) 送ったチャンク総数=", (unsigned int) st2.nchunk);
		m5_log_now_u32("[CAMSTREAM]   (A-2) n_badframe=", (unsigned int) st2.n_badframe);
		m5_log_now_u32("[CAMSTREAM]   (A-2) n_swhalf（0 が期待値）=", (unsigned int) st2.n_swhalf);
		m5_log_now_u32("[CAMSTREAM]   (A-2) [HB] 出力回数=", (unsigned int) st2.hb_prints);
	}

	/*  ---- (B) 対照: フレーム単位（P-1-1 の経路）---- */
	{
		unsigned int	n_ok = 0U;
		uint32_t		us_b = 0U;		/*  フレーム毎の差を積算（ラップ回避）  */

		for (unsigned int i = 0U; i < P12_NFRAMES_B; i++) {
			const uint32_t	t0 = m5_cam_ccount();

			/*  高速版を使う。従来の m5_cam_grab_for_display は CAM 停止中に
			 *  VSYNC を待って約 2.5 秒空回りするので、対照として不公平だった
			 *  （p12 で 0.39fps になった主因。cam_capture_frame_ex の §1 コメント）。 */
			if (m5_cam_grab_fast(false) == (m5_cam_frame_w() * m5_cam_frame_h() * 2U)) {
				n_ok++;
			}
			M5.Display.pushImage(0, 0, (int32_t) m5_cam_frame_w(),
								 (int32_t) m5_cam_frame_h(),
								 (const lgfx::v1::swap565_t *) m5_cam_frame_buf());
			us_b += (uint32_t)((m5_cam_ccount() - t0) / 160U);
		}
		{
			const uint32_t	ms_b = us_b / 1000U;
			const uint32_t	fps100_b = (ms_b != 0U) ? ((P12_NFRAMES_B * 100000U) / ms_b) : 0U;

			m5_log_now("[CAMSTREAM] ---- (B) 対照: フレーム単位（高速版）----");
			m5_log_now_u32("[CAMSTREAM]   完全長で捕捉できた回数=", n_ok);
			m5_log_now_u32("[CAMSTREAM]   総 µs=", (unsigned int) us_b);
			m5_log_now_u32("[CAMSTREAM]   同 ms=", (unsigned int) ms_b);
			m5_log_now_u32("[CAMSTREAM]   達成 fps×100（フレーム単位）=", (unsigned int) fps100_b);
		}
	}
	m5_cam_stream_off_after_display();

	/*
	 *  ---- 判定 ----
	 *  AC-S1 は「全フレームが 20 チャンクだったか」＝データを落としていないか。
	 *  fps と n_late は**合否を名乗らない**（AC-S2/S3）。値を記録するだけ。
	 *
	 *  2026-07-25（手順 5・`DESIGN.md` §3）: **`camstream` を 2 つに分割した。**
	 *
	 *  【なぜ】旧 `camstream` は **`st`（A-1・カラーバー）だけで合否を決めていた**のに、
	 *  **人が動画として見るのは `st2`（A-2・実景）**だった＝判定キーが代表を誤っていた。
	 *  しかも実測では**振れていたのはカラーバー側**である（8 run: A-1 は 3998/1 と
	 *  4000/0 を行き来、A-2 は**全 run 4000/0**）。
	 *  ⇒ **GATE は実景側（`camstream_scene`）**、カラーバー側は **OBSERVE**。
	 *
	 *  `n_badframe` は**構造の測定**（何チャンク届いたか）なので、実景でも
	 *  被写体の中身に依存しない（原則 3）。だから実景側を GATE にできる。
	 *
	 *  **この GATE は run 内に 200 標本を持つ**（200 フレーム中の件数）＝
	 *  原則 4 が求めた「run 内の自己検査」を**追加の機構なしで既に満たしている**。
	 *  9 run 通算 **0/1800**。
	 *
	 *  旧キー `camstream` も**当面併記する**（手順 5 は「旧キーを消す前に新旧を
	 *  1 run 併記して対応を実証する」）。削除は対応が確認できてから別 commit で行う。
	 */
	/*
	 *  2026-07-25 **`camstream_scene` を GATE から OBSERVE へ降格した。**
	 *
	 *  【なぜ】GATE 昇格の根拠にした「実景側は全 run 4000/0・通算 0/1800」は
	 *  **次の run が反証した**。`A1_M5_NC_STRIDE`（stride 側だけを壊す別物の NC）を
	 *  焼いた run で、**注入が及ばない実景ストリームが自然に落ちた**
	 *  （A-2=3991・n_badframe=1。stride NC が書くのは `frame_buf`、stream が読むのは
	 *  `cam_dma_buf` で**別実体**であり、ログに stream NC のマーカも無い）。
	 *
	 *  さらに悪いことに、**私が数えたコーパスは窓を選んでいた。**
	 *  p21 以降の 8 run だけを数えていたが、**その直前の p12d も 3990/1 で落ちていた**。
	 *  全 run で数え直すと自然故障は **2/15 run ≒ 13%**。
	 *  ⇒ **13% の偽陽性を出す量は GATE に使えない。**
	 *
	 *  これは「P-1-2 の完了を 5 run 中最良の 1 run で宣言した」誤りと**同型**である
	 *  （`RESULT-p12.md` §4-b）。**主張を支える窓を選んでいた。**
	 *  ⇒ 残る GATE は `camstride_cb` **1 件だけ**である。
	 */
	m5_log_now((st2.nframe == 0U)
			   ? "[CAMSTREAM] VERDICT camstream_scene=OBSERVED_NO_FRAME "
				 "(OBSERVE。実景で 1 フレームも完了しなかった。数は上の生値行)"
			   : ((st2.n_badframe == 0U)
				  ? "[CAMSTREAM] VERDICT camstream_scene=OBSERVED_NO_BADFRAME "
					"(OBSERVE。GATE から降格した＝自然故障が 2/15 run ≒13%。数は上の生値行)"
				  : "[CAMSTREAM] VERDICT camstream_scene=OBSERVED_BADFRAME "
					"(OBSERVE。取りこぼしたフレームがある。これ単独では回帰の証拠にならない)"));

	/*  ---- OBSERVE: カラーバー側（類型 B＝タイミング依存。合否を名乗らない）----
	 *  2026-07-25 修正: 初版は `OBSERVED_CHUNK_BADFRAME` を**無条件のリテラル**で
	 *  出していた。実測で A-1 の n_badframe が run A=1 / B=0 / C=0 と違うのに
	 *  **3 run すべて同じトークン**になり、しかもその名前は
	 *  **「badframe を観測した」と読めるので run B/C では偽**だった。
	 *  ⇒ `camstatic_cb` と同じくデータ依存にする（原則 5: 名前には観測した事実だけ）。 */
	m5_log_now((st.n_badframe == 0U)
			   ? "[CAMSTREAM] VERDICT camstream_cb=OBSERVED_NO_BADFRAME "
				 "(OBSERVE。カラーバー側は取りこぼし無し。数は上の生値行)"
			   : "[CAMSTREAM] VERDICT camstream_cb=OBSERVED_BADFRAME "
				 "(OBSERVE。カラーバー側はコードのタイミングに依存するので合否を名乗らない)");

	/*  旧キー `camstream` は削除した（2026-07-25）。新旧併記を **15 本のログで機械照合**し
	 *  矛盾 0 件を確認したうえで落とした。新は `camstream_scene`（実景）と
	 *  `camstream_cb`（カラーバー）。旧キーは A-1 だけで決まっていたので、
	 *  「人が見る側」を代表していなかった。 */

	m5_log_now("[CAMSTREAM] VERDICT camfps=MEASURED "
			   "(達成 fps は上のログの値。閾値判定はしない)");
	m5_log_now((st.n_late == 0U)
			   ? "[CAMSTREAM] VERDICT camlate=ZERO (EOF 間隔に余裕があった)"
			   : "[CAMSTREAM] VERDICT camlate=NONZERO (余裕ゼロの回があった。値は上のログ)");
	m5_log_now("[CAMSTREAM] 滑らかさ・ティアリングは人の目視でしか分からない");
	m5_log_now("==== [CAMSTREAM] END ====");
}

/*
 *  ============================================================================
 *  P-2-1（2026-07-25）: 電池・充電監視（AXP2101 ADC）
 *  ============================================================================
 *  AC は `非公開作業記録/20260725-battery-monitor/AC.md`。
 *
 *  【なぜ安いか】**値は既に読めている（`m5_unified_smoke.cpp:1257-1261` がログに
 *  出している）。判定が無かっただけ**。新しい配線を叩く作業ではない。
 *
 *  【read-only である】`AXP2101_Class` の電圧取得は `readRegister14(0x34)` で
 *  **読むだけ**。ADC の有効化は M5Unified の `begin()`（`Power_Class.cpp:199`）が
 *  済ませており**我々は触らない**。⇒ 本プロジェクトの
 *  「AXP2101 への独自レジスタ書込み禁止」を守れる。
 *
 *  【positive control の設計】値を読んでログに出すだけなら**スタブや固定値でも
 *  同じ見た目になる**。「本物の ADC を読んでいる」ことを示すには**予測した方向へ
 *  変わること**が要る。⇒ 充電中なら時間が経つと電圧が上がる、を使う
 *  （実測の裏づけ: 3387→3451mV / 3993→4068mV）。
 *  ただし満充電近傍では飽和するので `level >= 95%` は**試験の不成立**として
 *  `INCONCLUSIVE_NEAR_FULL` に分ける（失敗と混同しない）。
 */
#ifndef M5_QEMU_HARNESS
static int32_t	m5_batt_mv[2]    = { -1, -1 };
static int32_t	m5_batt_level[2] = { -1, -1 };
static int32_t	m5_batt_chg[2]   = { -1, -1 };

extern "C" void
m5_batt_sample(unsigned int idx)
{
	if (idx > 1U) { return; }

	m5_batt_mv[idx]    = (int32_t) M5.Power.getBatteryVoltage();
	m5_batt_level[idx] = (int32_t) M5.Power.getBatteryLevel();
	/*  `is_charging_t` は 0=放電 / 1=充電 / 2=不明（Power_Class.hpp:82-86）。
	 *  **ブール値ではない**（過去ログに 2 が出ていた）。 */
	m5_batt_chg[idx]   = (int32_t) M5.Power.isCharging();

	m5_log_now_u32("[BATT] ---- サンプル # ----", idx);
	m5_log_now_u32("[BATT]   電圧 mV=",      (unsigned int) m5_batt_mv[idx]);
	m5_log_now_u32("[BATT]   残量 %=",       (unsigned int) m5_batt_level[idx]);
	m5_log_now_u32("[BATT]   充電状態(0=放電/1=充電/2=不明)=",
				   (unsigned int) m5_batt_chg[idx]);
}

extern "C" void
m5_batt_verdict(void)
{
	const int32_t	mv0 = m5_batt_mv[0],    mv1 = m5_batt_mv[1];
	const int32_t	lv0 = m5_batt_level[0], lv1 = m5_batt_level[1];
	const int32_t	cg0 = m5_batt_chg[0],   cg1 = m5_batt_chg[1];

	m5_log_now("==== [BATT] P-2-1 電池・充電監視 ====");
	m5_log_now_u32("[BATT] Δ電圧 mV（充電中なら正が期待値）=",
				   (unsigned int)(mv1 - mv0));
	m5_log_now_u32("[BATT] Δ残量 %=", (unsigned int)(lv1 - lv0));

	/*  ---- AC-BAT1: 値の妥当性（単セル Li-ion 3000〜4400mV・残量 0〜100）---- */
	if ((mv1 >= 3000) && (mv1 <= 4400) && (lv1 >= 0) && (lv1 <= 100)
		&& (mv0 >= 3000) && (mv0 <= 4400)) {
		m5_log_now("[BATT] VERDICT batt=PASS_PLAUSIBLE "
				   "(電圧 3000-4400mV・残量 0-100% の範囲)");
	}
	else {
		m5_log_now("[BATT] VERDICT batt=FAIL_OUT_OF_RANGE "
				   "(範囲外。値は上のログ)");
	}

	/*  ---- AC-BAT3: 充電状態は**観測事実として**記録（合否ではない）---- */
	if (cg1 == 1) {
		m5_log_now("[BATT] VERDICT battchg=CHARGING");
	}
	else if (cg1 == 0) {
		m5_log_now("[BATT] VERDICT battchg=DISCHARGING");
	}
	else {
		m5_log_now("[BATT] VERDICT battchg=UNKNOWN "
				   "(is_charging_t=2。ブール値ではない)");
	}

	/*
	 *  ---- AC-BAT2: positive control ----
	 *  「変わること」ではなく**「予測した方向へ変わること」**で判定する。
	 *  飽和域（残量 95% 以上）は**試験の不成立**であって失敗ではない。
	 */
	if ((cg0 != 1) || (cg1 != 1)) {
		m5_log_now("[BATT] VERDICT battpc=INCONCLUSIVE_NOT_CHARGING "
				   "(充電していないので上昇の予測が適用できない＝試験の不成立)");
	}
	else if (mv1 > mv0) {
		m5_log_now("[BATT] VERDICT battpc=PASS_RISES_WHILE_CHARGING "
				   "(充電中に予測どおり電圧が上がった＝本物の ADC を読んでいる)");
	}
	else if (lv1 >= 95) {
		m5_log_now("[BATT] VERDICT battpc=INCONCLUSIVE_NEAR_FULL "
				   "(満充電近傍で飽和。試験の不成立であって失敗ではない)");
	}
	else {
		m5_log_now("[BATT] VERDICT battpc=FAIL_NO_RISE "
				   "(充電中なのに上がらない＝固定値の疑い)");
	}
	m5_log_now("[BATT] TS サーミスタ・CHGLED・充電電流は未対応（B-3 を全部埋めたとは書かない）");
	m5_log_now("==== [BATT] END ====");
}
#endif /* !M5_QEMU_HARNESS */

