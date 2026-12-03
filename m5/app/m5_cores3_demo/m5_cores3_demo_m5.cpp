/*
 *  M5Stack CoreS3 デモ（TOPPERS/FMP3）— C++ 側（M5 に触れる層）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  本ファイルは **UI_TASK からのみ**呼ばれる（`m5_cores3_demo.c` の設計メモ参照）。
 *    M5 シム層は「C++ に触れるのは単一タスク」という規約の上で排他を省略しているので、
 *    ここへ他タスクから入ってはならない。
 *
 *  `kernel.h` は include しない（C++ へカーネルヘッダを持ち込まない。
 *    本ポートの既存 M5 コードと同じ作法）。タスク間のやり取りは C 側が行う。
 *
 *  2026-08-01：カメラ／SD／オーディオ／RTC／IOエキスパンダ／光センサを追加。
 *  いずれも「動くことを見せる」薄いラッパーであり、判定式・negative control は
 *  置かない（それは m5_cores3_eval の役目）。カメラ初期化・
 *  SDバスマウント等の下回りは m5/app/m5_cores3_eval・m5/drivers 配下の既存関数を
 *  そのまま呼ぶ（多少ログが出るが、初期化ロジック自体を再実装しない）。
 */

#include <cstring>
#include <M5Unified.h>
#if defined(M5_FATFS)
#include "ff.h"		/* FatFs（f_open/f_write/f_close）。__cplusplus で自動的に extern "C" */
#endif

#include "m5_cores3_demo.h"

/*
 *  m5/app/m5_cores3_eval・m5/drivers 側が提供する C 関数。
 *  `bool_t`（kernel.h側の真偽値型）ではなく C++ の `bool` で宣言する
 *  （m5_sensors.cpp:128 と同じ作法。本ファイルは kernel.h を include しないため）。
 */
extern "C" {
void	m5_cam_capture_try(void);
unsigned int	m5_cam_grab_for_display(bool colorbar_on);
const uint8_t	*m5_cam_frame_buf(void);
unsigned int	m5_cam_frame_w(void);
unsigned int	m5_cam_frame_h(void);
void	m5_cam_stream_off_after_display(void);

#if defined(M5_SDSPI)
/*
 *  カメラと SD は GDMA ch0 を取り合う（m5/drivers/m5_gdma_guard.h 参照）。
 *  カメラ段が終わったら SD 段の前に必ず戻す（評価アプリの m5_sensors.cpp と
 *  同じ「カメラ段 → restore → SD 段」の順序）。
 */
void	m5_gdma_ch0_restore(void);
#endif

#if defined(M5_SDSPI)
void	m5_sd_idf_probe(void);		/* microSD を SPI2 の2台目デバイスとしてマウント */
#endif
#if defined(M5_FATFS)
void	m5_fat_probe(void);			/* FatFs を f_mount する（"0:"） */
#endif

bool	m5_aw9523_read_all(uint8_t r[6]);

bool	m5_ltr553_probe_id(unsigned int *part_id, unsigned int *manufac_id);
bool	m5_ltr553_als_enable(unsigned int gain_code);
bool	m5_ltr553_read_als(unsigned int *ch0, unsigned int *ch1, unsigned int *status);
bool	m5_ltr553_status_data_valid(unsigned int status);

bool	m5_dlight_begin(void);
bool	m5_dlight_probe(unsigned int addr);
bool	m5_dlight_read_raw(unsigned int addr, unsigned int *raw);
unsigned int	m5_dlight_raw_to_lux(unsigned int raw);

bool	m5_env3_begin(void);
bool	m5_env3_probe(void);
bool	m5_env3_measure(unsigned int *wait_ms);
bool	m5_env3_read_raw(unsigned int *raw_temp, unsigned int *raw_hum);
int		m5_env3_raw_to_temp_x10(unsigned int raw);
unsigned int	m5_env3_raw_to_hum_x10(unsigned int raw);
}	/* extern "C" */

extern "C" {

void
m5_demo_begin(void)
{
	auto cfg = M5.config();

	M5.begin(cfg);

	M5.Display.setRotation(1);
	M5.Display.fillScreen(TFT_BLACK);
	M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
	M5.Display.setTextSize(2);
	M5.Display.setCursor(8, 8);
	M5.Display.print("CoreS3 / TOPPERS FMP3");
}

/*
 *  加速度を mg 単位の整数で返す。1=成功。
 *  float を整数へ落としてから C 側へ渡す（C 側に浮動小数点を持ち込まない）。
 */
int
m5_demo_read_accel(sample_t *out)
{
	float	ax = 0.0f, ay = 0.0f, az = 0.0f;

	if (out == nullptr) {
		return 0;
	}
	if (!M5.Imu.isEnabled()) {
		return 0;
	}
	if (!M5.Imu.getAccel(&ax, &ay, &az)) {
		return 0;
	}
	out->ax_mg = static_cast<int>(ax * 1000.0f);
	out->ay_mg = static_cast<int>(ay * 1000.0f);
	out->az_mg = static_cast<int>(az * 1000.0f);
	return 1;
}

/*
 *  タッチされているか。1=タッチ中。
 *  M5.update() はここで呼ぶ（タッチ状態の取り込みに要る）。
 */
int
m5_demo_touched(void)
{
	M5.update();
	return (M5.Touch.getCount() > 0) ? 1 : 0;
}

/*
 *  結果を画面に出す。
 */
void
m5_demo_draw(const result_t *r, unsigned int touches)
{
	if (r == nullptr) {
		return;
	}
	M5.Display.setCursor(8, 48);
	M5.Display.printf("accel |a| = %5d mg  ", r->mag_mg);
	M5.Display.setCursor(8, 80);
	M5.Display.printf("touches   = %5u    ", touches);
}

/*
 *  RTC（BM8563）の日時を読む。1=成功。
 */
int
m5_demo_read_rtc(rtc_t *out)
{
	m5::rtc_date_t	date;
	m5::rtc_time_t	time;

	if (out == nullptr) {
		return 0;
	}
	if (!M5.Rtc.getDateTime(&date, &time)) {
		return 0;
	}
	out->year   = date.year;
	out->month  = date.month;
	out->day    = date.date;
	out->hour   = time.hours;
	out->minute = time.minutes;
	out->second = time.seconds;
	return 1;
}

/*
 *  IOエキスパンダ（AW9523、CoreS3内蔵）の6レジスタを読む。1=成功。
 */
int
m5_demo_read_expander(expander_t *out)
{
	uint8_t	r[6];

	if (out == nullptr) {
		return 0;
	}
	if (!m5_aw9523_read_all(r)) {
		return 0;
	}
	for (int i = 0; i < 6; i++) {
		out->reg[i] = (unsigned int) r[i];
	}
	return 1;
}

/*
 *  光センサ。LTR-553ALS（内蔵）は初回のみ有効化し、以降は読み出しだけ行う。
 *  DLight（外部 Port A ユニット）は付いていなくても正常なので、無ければ
 *  dlight_present=0 のまま返す（呼出し側はエラー扱いしない）。
 */
static bool	ltr_ready;
static bool	dlight_ready;
static bool	dlight_tried;
static unsigned int	dlight_addr;
static bool	env3_ready;
static bool	env3_tried;

void
m5_demo_read_light(light_t *out)
{
	if (out == nullptr) {
		return;
	}
	out->ltr_present = 0;
	out->ltr_als_ch0 = out->ltr_als_ch1 = 0U;
	out->dlight_present = 0;
	out->dlight_lux = 0U;
	out->env3_present = 0;
	out->env3_temp_x10 = 0;
	out->env3_hum_x10 = 0U;

	if (!ltr_ready) {
		unsigned int	pid = 0U, mid = 0U;

		if (m5_ltr553_probe_id(&pid, &mid) && m5_ltr553_als_enable(7U)) {
			ltr_ready = true;
		}
	}
	if (ltr_ready) {
		unsigned int	ch0 = 0U, ch1 = 0U, st = 0U;

		if (m5_ltr553_read_als(&ch0, &ch1, &st) && m5_ltr553_status_data_valid(st)) {
			out->ltr_present = 1;
			out->ltr_als_ch0 = ch0;
			out->ltr_als_ch1 = ch1;
		}
	}

	/*  DLight は探索を1回だけ試す（無ければ以降は問い合わせない＝バス往復を無駄にしない）。 */
	if (!dlight_tried) {
		dlight_tried = true;
		if (m5_dlight_begin()) {
			if (m5_dlight_probe(0x23U)) {
				dlight_addr = 0x23U;
				dlight_ready = true;
			}
			else if (m5_dlight_probe(0x5CU)) {
				dlight_addr = 0x5CU;
				dlight_ready = true;
			}
		}
	}
	if (dlight_ready) {
		unsigned int	raw = 0U;

		if (m5_dlight_read_raw(dlight_addr, &raw)) {
			out->dlight_present = 1;
			out->dlight_lux = m5_dlight_raw_to_lux(raw);
		}
	}

	/*  ENV III(SHT30) も同じ Port A バスを共有する。探索は1回だけ試す。 */
	if (!env3_tried) {
		env3_tried = true;
		if (m5_env3_begin() && m5_env3_probe()) {
			env3_ready = true;
		}
	}
	if (env3_ready) {
		unsigned int	wait_ms = 0U;

		/*  single-shot測定: measure→(バス往復程度の)待ち→read。
		 *  待ち時間(最大20ms)は本ハンドラの周期(500ms)に対して無視できる。 */
		if (m5_env3_measure(&wait_ms)) {
			unsigned int	raw_t = 0U, raw_h = 0U;

			M5.delay(wait_ms);
			if (m5_env3_read_raw(&raw_t, &raw_h)) {
				out->env3_present = 1;
				out->env3_temp_x10 = m5_env3_raw_to_temp_x10(raw_t);
				out->env3_hum_x10 = m5_env3_raw_to_hum_x10(raw_h);
			}
		}
	}
}

/*
 *  画面下側にダッシュボード（RTC/IOエキスパンダ/光センサ）を出す。
 */
void
m5_demo_draw_dashboard(const rtc_t *rtc, const expander_t *ex, const light_t *lt)
{
	M5.Display.setCursor(8, 112);
	if (rtc != nullptr) {
		M5.Display.printf("RTC  %04d-%02d-%02d %02d:%02d:%02d  ",
						   rtc->year, rtc->month, rtc->day,
						   rtc->hour, rtc->minute, rtc->second);
	}
	M5.Display.setCursor(8, 144);
	if (ex != nullptr) {
		M5.Display.printf("IOEXP %02x %02x %02x %02x %02x %02x  ",
						   ex->reg[0], ex->reg[1], ex->reg[2],
						   ex->reg[3], ex->reg[4], ex->reg[5]);
	}
	M5.Display.setCursor(8, 176);
	if (lt != nullptr) {
		if (lt->ltr_present) {
			M5.Display.printf("LTR553 als=%5u,%5u  ", lt->ltr_als_ch0, lt->ltr_als_ch1);
		}
		else {
			M5.Display.print("LTR553 (no data)      ");
		}
	}
	M5.Display.setCursor(8, 200);
	if (lt != nullptr) {
		if (lt->dlight_present) {
			M5.Display.printf("DLight %5u lux        ", lt->dlight_lux);
		}
		else {
			M5.Display.print("DLight (not attached) ");
		}
	}
	M5.Display.setCursor(8, 224);
	if (lt != nullptr) {
		if (lt->env3_present) {
			int				t_int = lt->env3_temp_x10 / 10;
			int				t_frac = lt->env3_temp_x10 % 10;
			unsigned int	h_int = lt->env3_hum_x10 / 10U;
			unsigned int	h_frac = lt->env3_hum_x10 % 10U;

			if (t_frac < 0) {
				t_frac = -t_frac;
			}
			M5.Display.printf("ENV3 %3d.%1uC  %3u.%1u%%RH  ",
							   t_int, (unsigned int) t_frac, h_int, h_frac);
		}
		else {
			M5.Display.print("ENV3 (not attached)   ");
		}
	}
}

/*
 *  カメラ：初回に一度だけ初期化する。呼出し元（C側）が起動時に1回だけ呼ぶこと。
 */
static bool	cam_ready;

void
m5_demo_cam_init(void)
{
	if (!cam_ready) {
		m5_cam_capture_try();		/* 初期化（既存の共有関数。ログは出るが機能は init のみ使う） */
		cam_ready = true;
	}
}

/*
 *  1フレーム捕捉して画面いっぱいに描画する。1=成功（完全長で捕捉できた）。
 *  呼んだ直後は画面がカメラ映像で埋まる（ダッシュボードは次の周期更新で復帰する）。
 */
int
m5_demo_cam_grab_and_show(void)
{
	unsigned int	len, w, h;

	if (!cam_ready) {
		return 0;
	}
	len = m5_cam_grab_for_display(false);
	w = m5_cam_frame_w();
	h = m5_cam_frame_h();
	if (len != (w * h * 2U)) {
		m5_cam_stream_off_after_display();
#if defined(M5_SDSPI)
		m5_gdma_ch0_restore();		/* カメラ段終了。SD段の前に GDMA ch0 を返す */
#endif
		return 0;
	}
	M5.Display.pushImage(0, 0, (int32_t) w, (int32_t) h,
						  (const lgfx::v1::swap565_t *) m5_cam_frame_buf());
	m5_cam_stream_off_after_display();
#if defined(M5_SDSPI)
	m5_gdma_ch0_restore();			/* カメラ段終了。SD段の前に GDMA ch0 を返す */
#endif
	return 1;
}

/*
 *  SD：初回に一度だけマウントする（SPI2の2台目デバイス。FatFsは
 *  -DA1_M5_FATFS=ON のときだけ追加で試みる）。1=成功。
 *  -DA1_M5_SDSPI=ON が無いビルドではこの機能自体を丸ごと無効化する
 *  （黙って失敗するのではなく、常に 0 を返す）。
 */
static bool	sd_ready;

int
m5_demo_sd_init(void)
{
#if defined(M5_SDSPI)
	if (!sd_ready) {
		m5_sd_idf_probe();		/* SPI2バスへSDを2台目として追加（既存の共有関数） */
#if defined(M5_FATFS)
		m5_fat_probe();			/* f_mount("0:")（既存の共有関数） */
		/*  マウントできたかは実際に開いてみて判断する（ここでは楽観的に進める）。 */
#endif
		sd_ready = true;
	}
	return sd_ready ? 1 : 0;
#else
	return 0;
#endif
}

#if defined(M5_FATFS)
/*
 *  SDへ1行追記する。1=成功。ファイルは"0:/demo_log.txt"固定。
 */
int
m5_demo_sd_append_line(const char *line)
{
	FIL		fp;
	FRESULT	fr;
	UINT	written = 0U;

	if (!sd_ready || line == nullptr) {
		return 0;
	}
	fr = f_open(&fp, "0:/demo_log.txt", FA_WRITE | FA_OPEN_APPEND);
	if (fr != FR_OK) {
		return 0;
	}
	(void) f_write(&fp, line, (UINT) strlen(line), &written);
	(void) f_write(&fp, "\r\n", 2U, &written);
	(void) f_close(&fp);
	return 1;
}
#else
int
m5_demo_sd_append_line(const char *line)
{
	(void) line;
	return 0;
}
#endif	/* M5_FATFS */

/*
 *  短いビープ音を1回鳴らす（オーディオの動作確認）。
 *  `-DM5U_WITH_AUDIO=ON` が無いビルドは Speaker_Class.cpp 自体がリンクに
 *  存在しない（CMakeLists.txt が `_m5uni_cpp` から除外する）ので、
 *  ここも no-op にする（黙って何もしないが、ログにも出さない——
 *  「鳴らない」ことは呼出し側のUIに現れないため、無音は無害な既定値）。
 */
#if defined(M5_AUDIO)
void
m5_demo_audio_tone(void)
{
	M5.Speaker.setVolume(24);		/* 控えめな音量（実機で耳を痛めない値） */
	M5.Speaker.tone(880.0f, 150);
}
#else
void
m5_demo_audio_tone(void)
{
}
#endif	/* M5_AUDIO */

}	/* extern "C" */
