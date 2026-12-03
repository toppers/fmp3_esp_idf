/*
 *  M5 ファクトリーデモ（TOPPERS/FMP3）— C++ 側（M5 に触れる層）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */
#include <M5Unified.h>
#include <esp_timer.h>
#include "m5_factory_demo.h"

/*
 *  ESP-IDF 割込み確保シム（`esp/shim/esp_shim_intr.c`）の診断アクセサ。
 *  2026-08-03（T-2）: 「何本目の `esp_intr_alloc()` がどの CPU 線に載ったか」を
 *  **推測せずに読む**ために使う。スロット番号ごとに線は固定である。
 *
 *  2026-08-08: esp_shim_intr.c はLX6でもリンクされる（SD-over-SPIが使う
 *  ため）。NSLOTがチップで異なる（LX6=1・S3=4）だけで、このアクセサ自体は
 *  esp_shim_intr_nslot()を読んでループするので両チップでそのまま動く。
 */
extern "C" {
	int					esp_shim_intr_nslot(void);
	int					esp_shim_intr_cpu_line_of(int idx);
	int					esp_shim_intr_slot_info(int idx, int *source,
												unsigned int *n_isr,
												unsigned int *n_call);
	extern volatile unsigned int	esp_shim_intr_n_alloc;
	extern volatile unsigned int	esp_shim_intr_n_alloc_fail;
	extern volatile unsigned int	esp_shim_intr_n_ena_fail;
	extern volatile unsigned int	esp_shim_intr_n_dis_fail;
	void				m5_log_now(const char *msg);
	void				m5_log_now_u32(const char *msg, unsigned int v);
}

/*
 *  割込みシムのスロット総覧を UART へ出す（T-2 の観測点）。
 *  source を「66 は I2S だろう」と**当てない**。全スロットを機械的に出す。
 */
static void
intr_slots_report(const char *tag)
{
	int	n = esp_shim_intr_nslot();
	int	i;

	m5_log_now(tag);
	m5_log_now_u32("[INTR]   n_alloc=", (unsigned int) esp_shim_intr_n_alloc);
	m5_log_now_u32("[INTR]   n_alloc_fail=", (unsigned int) esp_shim_intr_n_alloc_fail);
	m5_log_now_u32("[INTR]   n_ena_fail(0 でなければ cfg と線表がずれている)=",
				   (unsigned int) esp_shim_intr_n_ena_fail);
	m5_log_now_u32("[INTR]   n_dis_fail=", (unsigned int) esp_shim_intr_n_dis_fail);
	for (i = 0; i < n; i++) {
		int				src = -1;
		unsigned int	n_isr = 0U, n_call = 0U;
		int				in_use = esp_shim_intr_slot_info(i, &src, &n_isr, &n_call);

		m5_log_now_u32("[INTR]   slot=", (unsigned int) i);
		m5_log_now_u32("[INTR]     cpu_line=", (unsigned int) esp_shim_intr_cpu_line_of(i));
		m5_log_now_u32("[INTR]     in_use=", (unsigned int) in_use);
		m5_log_now_u32("[INTR]     source=", (unsigned int) src);
		m5_log_now_u32("[INTR]     n_isr=", n_isr);
		m5_log_now_u32("[INTR]     n_call=", n_call);
	}
}

/*
 *  起動ロゴ（実画像を持たないため、テキストバナー＋簡単な図形で代替する。
 *  design.md §3はアセット埋め込みを要求していない——意図的な簡略化）。
 */
static void
draw_startup_logo(void)
{
	M5.Display.fillScreen(TFT_BLACK);
	M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
	M5.Display.setTextSize(3);
	M5.Display.setCursor(20, 60);
	M5.Display.print("M5Stack");
	M5.Display.setTextSize(2);
	M5.Display.setCursor(20, 100);
	M5.Display.print("Factory Demo");
	M5.Display.setCursor(20, 130);
	M5.Display.print("(TOPPERS/FMP3)");
	/*  ロゴの飾り：M5オレンジの矩形枠（0xFD20 = RGB565の橙色相当）。 */
	M5.Display.drawRect(10, 10, M5.Display.width() - 20, M5.Display.height() - 20, 0xFD20);
}

/*
 *  バックライトフェードイン（0→255）。M5.Display.setBrightness()は
 *  実機動作実績あり（m5_cores3_eval_gfx.cpp:653のsetBrightness(127)参照）。
 */
static void
backlight_fade_in(void)
{
	int	level;

	for (level = 0; level <= 255; level += 15) {
		M5.Display.setBrightness((uint8_t) level);
		M5.delay(20);
	}
	M5.Display.setBrightness(255);
}

/*
 *  LCD塗りつぶしテスト（白/赤/緑/青、各500ms）。
 */
static void
fill_test(void)
{
	static const struct { uint16_t color; const char *name; } colors[] = {
		{ TFT_WHITE, "WHITE" },
		{ TFT_RED,   "RED"   },
		{ TFT_GREEN, "GREEN" },
		{ TFT_BLUE,  "BLUE"  },
	};
	unsigned int	i;

	for (i = 0U; i < sizeof(colors) / sizeof(colors[0]); i++) {
		M5.Display.fillScreen(colors[i].color);
		M5.delay(500);
	}
	M5.Display.fillScreen(TFT_BLACK);
}

extern "C" void	m5_log_now_u32(const char *msg, unsigned int v);
extern "C" void	m5_log_now(const char *msg);

/*
 *  描画ベンチマーク（線・矩形・円・三角形）。各処理時間をus単位でログ出力する
 *  （design.md §2の原文「各処理時間をSerial出力」に対応。本ポートはUARTログ
 *  基盤（m5_log_now_u32）をSerial出力の代わりに使う）。
 */
static void
drawing_benchmark(void)
{
	int64_t	t0, t1;
	int		i;

	M5.Display.fillScreen(TFT_BLACK);

	/*  線: 20本。 */
	t0 = esp_timer_get_time();
	for (i = 0; i < 20; i++) {
		M5.Display.drawLine(0, i * 6, M5.Display.width() - 1, M5.Display.height() - 1 - i * 6,
							 TFT_WHITE);
	}
	t1 = esp_timer_get_time();
	m5_log_now_u32("[BENCH] line draw us=", (unsigned int) (t1 - t0));

	/*  矩形: 10個。 */
	M5.Display.fillScreen(TFT_BLACK);
	t0 = esp_timer_get_time();
	for (i = 0; i < 10; i++) {
		M5.Display.drawRect(i * 10, i * 8, 100, 60, TFT_YELLOW);
	}
	t1 = esp_timer_get_time();
	m5_log_now_u32("[BENCH] rect draw us=", (unsigned int) (t1 - t0));

	/*  円: 10個。 */
	M5.Display.fillScreen(TFT_BLACK);
	t0 = esp_timer_get_time();
	for (i = 0; i < 10; i++) {
		M5.Display.drawCircle(M5.Display.width() / 2, M5.Display.height() / 2, 10 + i * 10,
							   TFT_CYAN);
	}
	t1 = esp_timer_get_time();
	m5_log_now_u32("[BENCH] circle draw us=", (unsigned int) (t1 - t0));

	/*  三角形: 10個（ランダム相当。実際は決定的な座標を使う——テスト再現性のため）。 */
	M5.Display.fillScreen(TFT_BLACK);
	t0 = esp_timer_get_time();
	for (i = 0; i < 10; i++) {
		int	x = (i * 37) % M5.Display.width();
		int	y = (i * 53) % M5.Display.height();

		M5.Display.fillTriangle(x, y, x + 30, y + 10, x + 10, y + 30, TFT_MAGENTA);
	}
	t1 = esp_timer_get_time();
	m5_log_now_u32("[BENCH] triangle draw us=", (unsigned int) (t1 - t0));

	M5.delay(1000);		/* 最後の描画を1秒見せる */
	M5.Display.fillScreen(TFT_BLACK);
}

/*
 *  画面領域の単一真実源（統合レビュー C-3・2026-08-04）
 *
 *  【なぜ集めたか】領域はこれまで各関数の `fillRect()` 引数とコメントに
 *  散らばっており、**コメントの側は正しいのに実装がそれを守っていない**という
 *  状態が実際に 2 度起きた:
 *   (1) `9a49aef`: Wi-Fi 表示が `y=175` でボタン帯（180-220）と 40px 重なった。
 *   (2) 本件 C-3: `touch_check()` が `fillRect(0,150,w,26)`＝**IMU 帯そのもの**を
 *       塗っており、`imu_check()`→`touch_check()` の順に呼ぶので
 *       **IMU 表示は必ず消えていた**（`sd_check()` のコメントが
 *       「y=150-175 は IMU」と正しく書いているのに、である）。
 *  ⇒ 座標を 1 箇所に置き、**重なりをコンパイル時に検査する**。
 *    これは「コメントを直す」対処ではない。コメントは今回も正しかった。
 *
 *  【この欠陥が UART ログで見えない理由】表示は LCD にしか出ない。
 *  ログには `[IMU] isEnabled=…` も `[TOUCH] isEnabled=…` も**両方出る**ので、
 *  ログを何 boot 採っても「IMU の行が消えている」ことは分からない。
 *  ⇒ **実機 run で確認したとは書けない種類の欠陥**である（本対処は静的検査のみ）。
 *
 *  | 帯       | y       | h  | 用途                    | 描く関数              |
 *  |----------|---------|----|-------------------------|-----------------------|
 *  | TITLE    | 8-24    | 16 | "Press BtnA/B/C" 等     | m5_factory_begin() 末尾 |
 *  | SD       | 30-66   | 36 | SD/FAT の要約 3 行(size1)| sd_check()            |
 *  | TOUCH    | 70-95   | 25 | "Touch: ready/none"      | touch_check()  移設  |
 *  | WIFI     | 100-145 | 45 | スキャン結果 3 行(size1) | wifi_scan_check()     |
 *  | IMU      | 150-175 | 25 | "IMU: …"                | imu_check()           |
 *  | BTN      | 180-202 | 22 | "Button X pressed"       | draw_button_state()   |
 *  | TOUCHBTN | 205-239 | 34 | 画面内 A/B/C ボタン      | draw_touch_buttons()  |
 *
 *  SD 帯を 65→36 に縮めたのは、実際に書いている 3 行が `y=33/45/57`（size1＝8px）で
 *    **65 で終わっている**ため（余っていた 66-95 を TOUCH へ回した）。
 *    描画内容は 1 文字も変えていない。塗り潰す範囲だけが変わる。
 *  BTN 帯を 40→22 に縮めたのは、旧 `fillRect(0,180,w,40)` が TOUCHBTN(205-239) と
 *    15px 重なっており、**物理ボタンを押すと画面内ボタンの上端が消えていた**ため
 *    （タッチ経路側は既に 22 を使っていた＝同じ帯に 2 つの値が在った）。
 *    ⇒ これは C-3 のレビュー指摘には無い、本対処の途中で下の static_assert が
 *      発火して見つかったものである。
 */
#define SCR_TITLE_Y		8
#define SCR_TITLE_H		16
#define SCR_SD_Y		30
#define SCR_SD_H		36
#define SCR_TOUCH_Y		70
#define SCR_TOUCH_H		25
#define SCR_WIFI_Y		100
#define SCR_WIFI_H		45
#define SCR_IMU_Y		150
#define SCR_IMU_H		25
#define SCR_BTN_Y		180
#define SCR_BTN_H		22
#define SCR_TOUCHBTN_Y	205
#define SCR_TOUCHBTN_H	34

/*  帯の中の文字位置（すべて帯の内側に収まることを下で検査する）。 */
#define SCR_TEXT_PAD	2		/* 帯上端から文字までの余白 */
#define SCR_FONT_H1		8		/* setTextSize(1) の字高 */
#define SCR_FONT_H2		16		/* setTextSize(2) の字高 */

/*
 *  重なりのコンパイル時検査（これが本対処の本体。#define を並べるだけでは
 *   「1 箇所に在るが間違っている」を防げない）。
 *   NC（この検査が本当に効くか）: どれか 1 帯の h を 1 増やせばビルドが落ちる。
 *     実際 BTN_H=40 のままでは最後から 2 番目が落ちる（＝発火を確認済み）。
 */
#define SCR_NO_OVERLAP(ay, ah, by)	static_assert((ay) + (ah) <= (by), \
	"画面領域が重なっている: " #ay "+" #ah " > " #by " （C-3 と同型の再発）")

SCR_NO_OVERLAP(SCR_TITLE_Y,    SCR_TITLE_H,    SCR_SD_Y);
SCR_NO_OVERLAP(SCR_SD_Y,       SCR_SD_H,       SCR_TOUCH_Y);
SCR_NO_OVERLAP(SCR_TOUCH_Y,    SCR_TOUCH_H,    SCR_WIFI_Y);
SCR_NO_OVERLAP(SCR_WIFI_Y,     SCR_WIFI_H,     SCR_IMU_Y);
SCR_NO_OVERLAP(SCR_IMU_Y,      SCR_IMU_H,      SCR_BTN_Y);
SCR_NO_OVERLAP(SCR_BTN_Y,      SCR_BTN_H,      SCR_TOUCHBTN_Y);
static_assert(SCR_TOUCHBTN_Y + SCR_TOUCHBTN_H <= 240,
			  "TOUCHBTN 帯が画面（240px）からはみ出している");

/*  各帯の文字が帯の内側に収まるか（帯を縮めたときに文字だけ残る事故を防ぐ）。 */
static_assert(SCR_TEXT_PAD + SCR_FONT_H2 <= SCR_IMU_H,     "IMU 帯に size2 が入らない");
static_assert(SCR_TEXT_PAD + SCR_FONT_H2 <= SCR_TOUCH_H,   "TOUCH 帯に size2 が入らない");
static_assert(SCR_TEXT_PAD + SCR_FONT_H2 <= SCR_BTN_H,     "BTN 帯に size2 が入らない");
/*  size1 の 3 行は +3 / +15 / +27 に置くので、最終行の下端は 27+8=35。 */
static_assert(3 + (2 * 12) + SCR_FONT_H1 <= SCR_SD_H,      "SD 帯に size1 3 行が入らない");
static_assert(3 + (2 * 12) + SCR_FONT_H1 <= SCR_WIFI_H,    "WIFI 帯に size1 3 行が入らない");

/*
 *  IMU検出＋WHO_AM_I確認（design.md §2原文の該当項目）。
 *  M5Unified の IMU_Class が begin() 時点で既に WHO_AM_I 相当の判定
 *  （MPU6886_Class::whoAmI()、m5/M5Unified/src/utility/IMU_Class.cpp:49-59）
 *  を行い、結果を imu_t へ分類済みなので、ここでは M5.Imu.getType() を
 *  読むだけでよい（新規I2C/レジスタ直叩きコードは書かない）。
 *  M5Stack Core BasicのIMUはMPU9250（design.md §2原文の記述どおり）。
 *  基準個体（MAC xx:xx:xx:xx:5c:64）は実機確認の結果IMU非搭載で
 *  imu_none（isEnabled()=false）を返す（既知・回帰ではない。素の"Basic"
 *  モデルはIMU/RTCとも非搭載。MPU9250/MPU6886はGray/FIRE系の構成。
 *  `非公開作業記録/20260710-m5-arduino-idf-mode/tasklist.md`2026-08-01付、
 *  同一MACで既出）。「IMU: not detected」表示はこの個体では正常な結果。
 */
static void
imu_check(void)
{
	bool	enabled = M5.Imu.isEnabled();
	m5::imu_t	type = M5.Imu.getType();
	bool	is_mpu9250 = (type == m5::imu_t::imu_mpu9250);

	M5.Display.fillRect(0, SCR_IMU_Y, M5.Display.width(), SCR_IMU_H, TFT_BLACK);
	M5.Display.setTextSize(2);
	M5.Display.setCursor(8, SCR_IMU_Y + 5);
	if (enabled) {
		if (is_mpu9250) {
			M5.Display.print("IMU: MPU9250 OK");
		} else {
			/*  最終レビュー Minor 3：MPU6886等の正規の別モデルでも
			 *  "unexpected"という不安を煽る表現になっていたため、
			 *  生のtype値を出す形に変える（UARTログと同じ情報を画面にも）。 */
			M5.Display.printf("IMU: type=%u", (unsigned int) type);
		}
	} else {
		M5.Display.print("IMU: not detected");
	}

	m5_log_now_u32("[IMU] isEnabled=", (unsigned int) enabled);
	m5_log_now_u32("[IMU] getType()=", (unsigned int) type);
	m5_log_now_u32("[IMU] is_mpu9250=", (unsigned int) is_mpu9250);
}

extern "C" {
#include "../../../esp/app/wifi_scan_run.h"
}

/*
 *  Wi-Fiスキャン（design.md §2原文の該当項目）。M5のAC（起動ロゴ〜IMU確認）
 *  完了後に1回だけ呼ぶ（設計 非公開作業記録/20260728-cores3-wireless/design.md
 *  §4-2と同じ理由。Wi-Fi起動中はESP_TIMER_TSKが飢餓するため、m5のACと
 *  時間的に重ねてはならない）。STA接続はしない・認証情報不要（スキャン
 *  のみで一覧表示するだけ、というFactoryTest.ino原文の挙動どおり）。
 *
 *  【段4での例外——最終レビュー I-3、2026-08-02】
 *  上の「重ねてはならない」という規則に対し、**段4の`sd_check()`は
 *    この関数の後（＝Wi-Fiを起こしたまま）走る**。これは意図的な例外である。
 *  ・`wifi_scan_run()`は`esp_wifi_stop()`/`esp_wifi_deinit()`を呼ばないので、
 *    Wi-Fiスタックは以後も上がったままである（実測・レビュー確認済み）。
 *  ・規則の根拠となった「MAIN_TASK(優先度10)が528ms連続で走れない」実測は
 *    **接続シーケンス中**の値であり、本構成は**接続しない（スキャンのみ）**
 *    ので、そのままは当てはまらない。
 *  ・ユーザー判断（2026-08-02）: `esp_wifi_stop()`を足す（未検証のコード
 *    パスが増える）よりも、**この配置のまま実機で確かめる**ことを選択した。
 *  ⇒ 実機確認では**SDのタイムアウト/停止**を重点的に見ること。
 *    もしSDが不安定なら、真っ先に疑うべきはこの同居である
 *    （段0で`sdmmc_card_init()`が割込み待ちでハングした前例がある）。
 *
 *  Task 2レビューImportant 1対応：当初y=175(45px)に置いていたが、
 *  draw_button_state()の帯と40px（表示領域の89%）重なっており、
 *  「5pxだけ重なる」という当初の想定は誤りだった（ボタンを押すと結果が
 *  ほぼ丸ごと消える）。⇒ 現在は `SCR_WIFI_Y`/`SCR_WIFI_H` の帯を使う。
 *  2026-08-04（C-3）: 座標はファイル冒頭の領域表（`SCR_*`）が正本になり、
 *    重なりは `static_assert` がコンパイル時に検査する。**この種の指摘を
 *    コメントで管理するのはやめた**（コメントは正しかったのに実装が破った、
 *    というのが C-3 そのものだったため）。
 */
static void
wifi_scan_check(void)
{
	int	count;
	int	i;
	int	shown;

	M5.Display.fillRect(0, SCR_WIFI_Y, M5.Display.width(), SCR_WIFI_H, TFT_BLACK);
	M5.Display.setTextSize(1);
	M5.Display.setCursor(4, SCR_WIFI_Y + 3);
	M5.Display.print("Wi-Fi scanning...");
	M5.Display.display();

	wifi_scan_run();

	count = wifi_scan_get_count();
	m5_log_now_u32("[WIFISCAN] count=", (unsigned int) count);

	M5.Display.fillRect(0, SCR_WIFI_Y, M5.Display.width(), SCR_WIFI_H, TFT_BLACK);
	M5.Display.setCursor(4, SCR_WIFI_Y + 3);
	if (count <= 0) {
		M5.Display.print("Wi-Fi: no AP found");
		m5_log_now("[WIFISCAN] no AP found");
	} else {
		shown = (count > 3) ? 3 : count;	/* 画面が狭いため先頭3件のみ表示 */
		for (i = 0; i < shown; i++) {
			char	ssid[WIFI_SCAN_SSID_BUFLEN];
			int		rssi = 0;

			if (wifi_scan_get_result(i, ssid, (int) sizeof(ssid), &rssi) == 0) {
				M5.Display.setCursor(4, SCR_WIFI_Y + 3 + i * 12);
				M5.Display.printf("%s (%d)", ssid, rssi);
				m5_log_now_u32("[WIFISCAN] rssi=", (unsigned int)(int32_t) rssi);
			}
		}
	}
}

extern "C" {
#if defined(M5_SDSPI)
void	m5_sd_idf_probe(void);		/* SPI2バスへSDを2台目としてマウント（既存の共有関数） */
/*  C++からsdmmc_card_t型を持ち込まずに「カードが使えるか」を問う薄い口
 *  （m5_fatfs.c:542のm5_sd_card_get_pub()、m5_sensors.cpp:36の既存呼出し例と同じ作法）。 */
void	*m5_sd_card_get_pub(void);
#if defined(M5_FATFS)
void	m5_fat_probe(void);		/* f_mount("0:")→FAT種別→ルート列挙→ファイル読出（既存の共有関数） */
#if defined(M5_FAT_WRITE)
void	m5_fat_write_probe(void);	/* 書込テスト（既存の共有関数。詳細は[FATW]のUARTログ） */
#endif
#endif
#endif
}

/*
 *  スピーカーテスト（2026-08-03 追加・T-2）。
 *
 *  【なぜ足したか】M5Stack 公式 FactoryTest.ino も音を鳴らすが、それ以上に
 *  **本 preset で `esp_intr_alloc()` の 2 本目を実際に通すため**である。
 *  統合レビュー C-1 の欠陥は「シムが線8を配線するのに cfg が線8を登録していない」
 *  ＝**スロット1（＝線8）を初めて使ったときに発症する**もので、
 *  スロット0（線4）しか使わない限り**潜在のまま**だった。
 *  `seam-s3-m5-factory` は `M5U_WITH_AUDIO=ON` なのに音声 API を 1 つも呼んでおらず
 *  （統合レビュー T-5/C-2 が「完全に死んでいる」と指摘した状態）、
 *  実測すると確保は **1 本だけ**だった（実機 boot1・
 *  `非公開作業記録/20260803-t2-s3-factory-intr/logs/hw-s3-factory-boot1-console.log`）。
 *  ⇒ 音声を 1 度だけ実際に立ち上げて 2 本目を通す。
 *
 *  【なぜ cfg を触らなくてよいか】合成構成（`M5_USE_ESP_SHIM`）では
 *  `esp_shim_task_create()` が `esp/shim/esp_shim.c` の実装になり、音声 worker は
 *  `esp_shim.cfg` の `SHIM_AUDIO_TSK1/2`（TA_FPU・専用スタック）へ割り当てられる。
 *  本 cfg は既に `esp_shim.cfg` を INCLUDE 済みなので、追加のカーネルオブジェクトは要らない
 *  （`m5_cores3_eval.cfg` の `M5_AUDIO_TSK1/2` は**非合成**構成用の別プール）。
 *
 *  【画面へ出さない理由】ファイル冒頭の領域表（`SCR_*`）のとおり、
 *  240px の縦がすべて既存の用途で埋まっている。空いていない所へ描くと
 *  `touch_check()` が IMU 表示を潰した件（統合レビュー C-3）と同じ再発になる。
 *  ⇒ **UART ログだけ**にする（判定は [SPK]/[INTR] 行で行う）。
 *
 *  【順序】`sd_check()` の**前**に置く。理由は 2 つ:
 *   (1) SD の探索は長く（未挿入だと再試行を繰り返す）、後ろに置くと採取窓に入らない
 *       ことが実測で分かっている（boot1 は 70 秒で SD の途中で切れた）。
 *   (2) 音声がスロット0（線4）を取り、SD がスロット1（**線8**）を取る。
 *       SD は割込みを実際に何度も駆動するので、**線8 が本当に届く**ことの
 *       検証としてはこちらの並びの方が強い（旧欠陥ならここで止まる）。
 */
static void
spk_check(void)
{
	intr_slots_report("[INTR] ---- spk_check の前 ----");
#if defined(M5_AUDIO)
	bool	ok = M5.Speaker.begin();

	m5_log_now_u32("[SPK] Speaker.begin()=", ok ? 1U : 0U);
	m5_log_now_u32("[SPK] Speaker.isEnabled()=", M5.Speaker.isEnabled() ? 1U : 0U);
	if (ok) {
		M5.Speaker.setVolume(16);		/* 控えめ（実機で耳を痛めない値） */
		(void) M5.Speaker.tone(880.0f, 150);
		M5.delay(400);					/* 鳴り終わるまで待つ */
		m5_log_now_u32("[SPK] isPlaying(鳴り終わっていれば0)=",
					   M5.Speaker.isPlaying() ? 1U : 0U);
	}
	/*  `end()` は呼ばない。呼ぶとスロットが解放されて「2 本同時に使えた」
	 *  という観測が消える（`esp_intr_free()` が in_use を落とす）。 */
#else
	m5_log_now("[SPK] SKIP: M5_AUDIO 未定義（M5U_WITH_AUDIO=OFF のビルド）");
#endif
	intr_slots_report("[INTR] ---- spk_check の後 ----");
}

/*
 *  SDカードテスト（design.md §2原文の項目7「TFカード（SD）テスト
 *  （ディレクトリ列挙・ファイル書込/読出）」）。
 *  新規のSD/FATロジックは書かない——段0で実機実証済みの m5_sd_idf_probe()
 *  （SPI2バス確保＋sdmmc_card_init＋生セクタ読み）と、CoreS3側で実績のある
 *  m5_fat_probe()（f_mount→FAT種別→ルート列挙→ファイル読出の7判定）・
 *  m5_fat_write_probe()（二段構えの書込テスト）をそのまま呼ぶだけである。
 *  詳細な判定結果は各関数が [SDIDF]/[FAT]/[FATW] のUARTログへ出す
 *  （m5_sensors.cpp:1583-1603の既存呼出し順序と同じ：sd_idf_probe→
 *  fat_probe→fat_write_probeの順、この順序はFAT層のdiskioが
 *  m5_sd_card_get()の確定を前提にしているため入替不可）。ここではその
 *  要約を画面へ出す。
 *
 *  成否判定: m5_sd_idf_probe()もm5_fat_probe()もvoid（計装スタイルで
 *  VERDICTログを出すのみ・戻り値で成否を返さない）。「呼んだから成功」
 *  とは書かない——カード検出の成否だけは m5_sd_card_get_pub() が非NULLか
 *  で判定できる（唯一の確定的なアクセサ）。FATのマウント成否には
 *  同様のアクセサが無いため、画面は「テストを実行した」旨に留め、
 *  実際の合否はUARTログ（[FAT]/[FATW]のVERDICT行）に委ねる
 *  （無い情報を捏造しない）。
 *
 *  カード未検出は段2のIMU「not detected」と同じ理由でエラーではなく
 *  淡々とした情報表示にする（未挿入は起こりうる正常状態）。
 *
 *  画面領域: `SCR_SD_Y`/`SCR_SD_H`（30-66）を使う。他の帯と重ならないことは
 *  ファイル冒頭の `static_assert` がコンパイル時に検査する（人が数えない）。
 *  2026-08-04（C-3）: 旧 h=65（30-95）は実際に書く 3 行（+3/+15/+27、size1＝8px、
 *  最終行の下端は +35）に対して過大だったので 36 へ縮め、余った 70-95 を
 *  TOUCH 帯へ回した。**描く内容は変えていない**。
 */
static void
sd_check(void)
{
#if defined(M5_SDSPI)
	int	card_ok;
#endif

	M5.Display.fillRect(0, SCR_SD_Y, M5.Display.width(), SCR_SD_H, TFT_BLACK);
	M5.Display.setTextSize(1);
	M5.Display.setCursor(4, SCR_SD_Y + 3);
	M5.Display.print("SD: checking...");
	M5.Display.display();

#if defined(M5_SDSPI)
	m5_sd_idf_probe();
	card_ok = (m5_sd_card_get_pub() != 0) ? 1 : 0;
	m5_log_now_u32("[SDCHECK] card_ok(m5_sd_card_get_pub()!=0)=", (unsigned int) card_ok);

	M5.Display.fillRect(0, SCR_SD_Y, M5.Display.width(), SCR_SD_H, TFT_BLACK);
	M5.Display.setCursor(4, SCR_SD_Y + 3);
	if (!card_ok) {
		/*  未挿入・未検出はエラーではなく淡々とした情報表示（IMU「not detected」と同じ方針）。 */
		M5.Display.print("SD: not detected");
		return;
	}
	M5.Display.print("SD: card detected");

#if defined(M5_FATFS)
	m5_fat_probe();
	M5.Display.setCursor(4, SCR_SD_Y + 15);
	M5.Display.print("FAT: tested (see UART)");
#if defined(M5_FAT_WRITE)
	m5_fat_write_probe();
	M5.Display.setCursor(4, SCR_SD_Y + 27);
	M5.Display.print("FAT write: tested (UART)");
#endif
#else
	M5.Display.setCursor(4, SCR_SD_Y + 15);
	M5.Display.print("FAT: not built");
#endif
#else
	M5.Display.fillRect(0, SCR_SD_Y, M5.Display.width(), SCR_SD_H, TFT_BLACK);
	M5.Display.setCursor(4, SCR_SD_Y + 3);
	M5.Display.print("SD: not built");
#endif
}

/*
 *  シムヒープの実測ログ（最終レビュー I-2、2026-08-02）。
 *
 *  【なぜ要るか】段3で入れたヒープ計測は `wifi_scan_run()` の末尾
 *  （`esp/app/wifi_scan_run.c`）にしか無く、そこは `sd_check()` の**前**に
 *  戻ってしまう。つまりTask 3が `[SHIM-HEAP]` を読んでも、それは
 *  「Wi-Fiまでのピーク」であって「SD/FATを足した後のピーク」ではない——
 *  **測ったつもりで別の質問に答えている**状態だった。
 *  SD/FAT のアプリ側コードは自前で malloc しないが、`libsdspi.a` は
 *  `heap_caps_malloc`/`heap_caps_aligned_alloc`/`malloc`/`calloc` を
 *  未定義参照として持つので、差分は実在しうる。
 *  【なぜ sd_check() の外か】`sd_check()` はカード未検出時に早期 return
 *  するので、中に置くと**未検出の run だけ測れない**（一番知りたい
 *  「SDを叩いた後」が欠ける）。呼出し元から呼べば必ず走る。
 */
#ifdef ESP_SHIM_HEAP_STATS
/*  C実装（esp/shim/esp_shim.c）なので`extern "C"`が要る。かつ C++ では
 *  リンケージ指定を関数本体の中に書けないため、ファイルスコープに置く
 *  （関数内に `extern size_t ...;` と書くと C++ 名前修飾された別シンボルを
 *  探しに行き、`undefined reference to _Z19esp_shim_heap_totalv` になる。実測）。 */
extern "C" size_t	esp_shim_heap_total(void);
extern "C" size_t	esp_shim_heap_peak_used(void);
#endif

static void
shim_heap_report_after_sd(void)
{
#ifdef ESP_SHIM_HEAP_STATS
	size_t	total = esp_shim_heap_total();
	size_t	peak  = esp_shim_heap_peak_used();

	m5_log_now_u32("[SHIM-HEAP/postSD] 総量(バイト)=", (unsigned int) total);
	if (peak == (size_t) -1) {
		m5_log_now("[SHIM-HEAP/postSD] VERDICT=INCONCLUSIVE_NEVER_ALLOCATED");
	} else {
		m5_log_now_u32("[SHIM-HEAP/postSD] ピーク使用(バイト)=", (unsigned int) peak);
		m5_log_now_u32("[SHIM-HEAP/postSD] 最小空き(バイト)=",
					   (unsigned int)(total - peak));
	}
#endif /* ESP_SHIM_HEAP_STATS */
}

/*
 *  シム所有リングの診断カウンタ（2026-08-15・BL-G-3 段2）。
 *
 *  【なぜ要るか】本段で ESP-IDF ドライバ（SPI マスタ・SD・I2S）のキューの
 *  写像先が `m5_que_*`（m5 専用の**静的**プール・枠 6 または 4）から
 *  `esp_shim_ring_*`（**Wi-Fi/BT と共有**する枠 8 のヒープ実装）へ移った。
 *  ⇒ 事前に同定した退行リスク（`非公開作業記録/20260814-ring-unification/AC.md` 追-2-3）:
 *      R1 枠 8 の共有（`n_create_fail` に出る）
 *      R3 生成失敗の告知が `m5_log_now`（同期・必ず出る）から `syslog`
 *         （合成構成では LOGTASK 経由で出ないことがある＝W-10）へ変わった
 *      R4 受信待ちの刻み（50ms スライス）が増えた
 *  R3 のせいで「失敗しても静かになった」ので、**カウンタで代替して観測する**。
 *  旧実装は失敗すると `m5_log_now` で必ず叫んだので、その観測能力を
 *  ここで取り戻している（黙る no-op を作らない）。
 *
 *  `esp_shim_ring.c` は factory 2 構成に必ずリンクされる（合成構成なので
 *  `_seam_wifi_srcs` 経由。未定義参照にはならない）。
 */
extern "C" {
extern volatile uint32_t	esp_shim_ring_n_create;
extern volatile uint32_t	esp_shim_ring_n_create_fail;
extern volatile uint32_t	esp_shim_ring_n_send_full;
extern volatile uint32_t	esp_shim_ring_n_recv_isrctx;
extern volatile uint32_t	esp_shim_ring_n_wake_deferred;
extern volatile uint32_t	esp_shim_ring_n_wake_flushed;
extern volatile uint32_t	esp_shim_ring_n_waiter_conflict;
extern volatile uint32_t	esp_shim_ring_n_recv_nowait_ctx;
}

static void
ring_counters_report(const char *tag)
{
	m5_log_now(tag);
	m5_log_now_u32("[RING] create=",
				   (unsigned int) esp_shim_ring_n_create);
	m5_log_now_u32("[RING] create_fail=",
				   (unsigned int) esp_shim_ring_n_create_fail);
	m5_log_now_u32("[RING] send_full=",
				   (unsigned int) esp_shim_ring_n_send_full);
	m5_log_now_u32("[RING] recv_isrctx=",
				   (unsigned int) esp_shim_ring_n_recv_isrctx);
	m5_log_now_u32("[RING] wake_deferred=",
				   (unsigned int) esp_shim_ring_n_wake_deferred);
	m5_log_now_u32("[RING] wake_flushed=",
				   (unsigned int) esp_shim_ring_n_wake_flushed);
	m5_log_now_u32("[RING] waiter_conflict=",
				   (unsigned int) esp_shim_ring_n_waiter_conflict);
	m5_log_now_u32("[RING] recv_nowait_ctx=",
				   (unsigned int) esp_shim_ring_n_recv_nowait_ctx);
	/*  判定は「0 であること」を言うのではなく**値を出す**に留める
	 *  （判定表の期待値を勝手に増やさない）。読み方は
	 *  `非公開作業記録/20260814-ring-unification/RESULT.md`。 */
}

/*
 *  ボタン状態表示（画面下部を塗り直してから1行印字）。
 *  実機検証（Task 5）追記：画面描画だけではUARTログから押下を確認
 *  できず、カメラも無いため検証手段が無かった。m5_log_now()で押下を
 *  UARTへも出す（既存のログ基盤をそのまま使うだけ・副作用なし）。
 */
static void
draw_button_state(const char *label, const char *log_tag)
{
	/*  旧 h=40（180-220）は TOUCHBTN(205-239) と 15px 重なっており、
	 *  物理ボタンを押すと画面内ボタンの上端が消えていた。タッチ経路
	 *  （m5_factory_loop()）は既に h=22 を使っていたので、そちらへ揃える。 */
	M5.Display.fillRect(0, SCR_BTN_Y, M5.Display.width(), SCR_BTN_H, TFT_BLACK);
	M5.Display.setTextSize(2);
	M5.Display.setCursor(8, SCR_BTN_Y + SCR_TEXT_PAD);
	M5.Display.printf("Button %s pressed", label);
	m5_log_now(log_tag);
}

/*
 *  静電タッチの検出（CoreS3 等）。
 *
 *  なぜ chip で #if 分岐しないか: M5Unified が `M5.Touch.isEnabled()` で
 *  実行時に答えてくれる。LX6（M5Stack Core Basic）は物理ボタンでタッチが無いので
 *  false になり、この関数は「無い」と記録するだけで何もしない。
 *  ⇒ **アプリ層を chip 非依存に保つ**（段1 からの設計方針。CoreS3 で 1 行も
 *    変えずに動いたのはこの方針の成果である。RESULT `非公開作業記録/20260803-factory-on-cores3/`）。
 *
 *  CoreS3 では**画面下の帯**（LCD の 240px より下の生 y）が M5Unified により
 *  BtnA/B/C へ写される（`M5Unified.cpp:2720-2765`。既定 `_touch_button_height=0` で
 *  `raw.y >= 240` が 3 分割される）。⇒ **BtnA/B/C の経路は CoreS3 でもそのまま生きる**。
 *  本関数と `m5_factory_loop()` のタッチ表示は、それとは別に**画面内のタップ**を見る。
 */
static bool	touch_available = false;

/*
 *  画面内タッチボタン（タッチ機のみ）。
 *
 *  なぜ画面内に描くか（実測に基づく判断・推測ではない）:
 *  M5Unified は CoreS3 の**画面下の帯**（生 y>=240）を BtnA/B/C へ写す
 *  （`M5Unified.cpp:2740-2760`）。写像の前提（board=CoreS3(10)・
 *  touchBtnHeight=0）は実機で満たされていることを確認したが、
 *  **人が帯を数回押しても生 y>=240 の点が 1 度も上がらなかった**
 *  （60 秒で事象 3 件・生 y 最大 102。`非公開作業記録/20260803-factory-on-cores3/`）。
 *  ⇒ 帯経由は成立しないので、**確実に動く画面内タップ**を使う。
 *  物理ボタンのある機種（LX6 の Core Basic）では本経路は描かれず、
 *    従来どおり `M5.BtnA/B/C` の物理押下のままである。
 */
/*  座標は上の領域表（SCR_TOUCHBTN_*）が正本。ここは旧名の別名にすぎない。 */
#define TOUCHBTN_TOP		SCR_TOUCHBTN_Y	/* 3 ボタンの上端 y（240 高の画面の下部） */
#define TOUCHBTN_H			SCR_TOUCHBTN_H	/* 高さ                                   */

static void
draw_touch_buttons(void)
{
	int	w = M5.Display.width() / 3;
	int	i;

	for (i = 0; i < 3; i++) {
		int	x = w * i;

		M5.Display.drawRect(x + 2, TOUCHBTN_TOP, w - 4, TOUCHBTN_H, TFT_WHITE);
		M5.Display.setTextSize(2);
		M5.Display.setCursor(x + (w / 2) - 6, TOUCHBTN_TOP + 9);
		M5.Display.print((i == 0) ? "A" : ((i == 1) ? "B" : "C"));
	}
}

/*  タップ座標が 3 ボタンのどれに当たるか（外なら -1）。 */
static int
touch_button_hit(int x, int y)
{
	int	w = M5.Display.width() / 3;

	if ((y < TOUCHBTN_TOP) || (y >= (TOUCHBTN_TOP + TOUCHBTN_H))) {
		return(-1);
	}
	if (w <= 0) { return(-1); }
	return((x / w) > 2 ? 2 : (x / w));
}

static void
touch_check(void)
{
	touch_available = M5.Touch.isEnabled();

	/*  C-3: 旧 `fillRect(0,150,w,26)` は IMU 帯（150-175）そのものを塗っており、
	 *  `imu_check()`→`touch_check()` の順に呼ぶので IMU 表示は必ず消えていた。
	 *  ⇒ 専用の TOUCH 帯（70-95。SD 帯を実使用ぶんへ縮めて空けた）へ移す。 */
	M5.Display.fillRect(0, SCR_TOUCH_Y, M5.Display.width(), SCR_TOUCH_H, TFT_BLACK);
	M5.Display.setTextSize(2);
	M5.Display.setCursor(8, SCR_TOUCH_Y + SCR_TEXT_PAD);
	if (touch_available) {
		M5.Display.print("Touch: ready");
	} else {
		M5.Display.print("Touch: none");
	}
	m5_log_now_u32("[TOUCH] isEnabled=", touch_available ? 1U : 0U);
	/*  下帯→BtnA/B/C の写像が効く条件（M5Unified.cpp:2700-2765）を記録する。
	 *  board が CoreS3(=10) でなければ写像そのものが入らない。 */
	m5_log_now_u32("[TOUCH] board(10=CoreS3)=", (unsigned int) M5.getBoard());
	m5_log_now_u32("[TOUCH] touchBtnHeight=", (unsigned int) M5.getTouchButtonHeight());
}

extern "C" {

void
m5_factory_begin(void)
{
	auto cfg = M5.config();

	M5.begin(cfg);
	M5.Display.setRotation(1);

	draw_startup_logo();
	M5.delay(1000);			/* ロゴを1秒見せる */
	backlight_fade_in();
	fill_test();
	drawing_benchmark();
	imu_check();
	wifi_scan_check();
	spk_check();		/* T-2: esp_intr_alloc() の 2 本目をここで通す（上のコメント参照） */
	sd_check();
	intr_slots_report("[INTR] ---- sd_check の後（2 本目＝線8 が実際に使われたか）----");
	touch_check();
	/*  SD/FATまで終えた時点のヒープを測る（段3の計測はwifi_scan_run()の
	 *  末尾＝ここより前で終わっており、SD分が入っていなかった。
	 *  最終レビュー I-2）。 */
	shim_heap_report_after_sd();
	/*  リングの診断カウンタ（BL-G-3 段2。SD/I2S/LCD の生成が全部済んだ後で読む）。 */
	ring_counters_report("[RING] ---- sd_check の後（生成が出そろった時点）----");

	/*  ボタン待ち状態であることを示す固定表示。 */
	M5.Display.setTextSize(2);
	M5.Display.setCursor(8, SCR_TITLE_Y);
	if (touch_available) {
		M5.Display.print("Tap A / B / C");
		draw_touch_buttons();
	} else {
		M5.Display.print("Press BtnA/B/C");
	}
}

/*
 *  ボタンA/B/Cエコーループ（main_taskから20ms周期で呼ばれる）。
 *  1回の呼出しで1回分の更新（M5.update()でチャタリング除去込みの
 *  状態機械を1ステップ進め、wasPressed()で立ち上がりエッジのみ拾う）。
 */
void
m5_factory_loop(void)
{
	M5.update();
	if (M5.BtnA.wasPressed()) {
		draw_button_state("A", "[BTN] A pressed");
	}
	if (M5.BtnB.wasPressed()) {
		draw_button_state("B", "[BTN] B pressed");
	}
	if (M5.BtnC.wasPressed()) {
		draw_button_state("C", "[BTN] C pressed");
	}
	/*
	 *  画面内のタップ（CoreS3 等）。立ち上がりだけ拾う
	 *  （`wasPressed()` は `state == touch_begin`・Touch_Class.hpp:79）。
	 *  ドラッグ中に毎周期出すと UART を埋めるので、**押した瞬間だけ**にする。
	 *  タッチが無い機種では `getCount()` が 0 のままなので何も起きない。
	 */
	if (touch_available) {
		size_t	n = M5.Touch.getCount();

		/*
		 *  2026-08-03 追加（切り分け用・有界）: **生の点**をそのまま出す。
		 *  下帯（LCD の 240px より下）を押したのに BtnA/B/C が出ない、という
		 *  実測を受けたもの。M5Unified は `getTouchPointRaw(i).y >= 240` で
		 *  下帯と判定する（`M5Unified.cpp:2740-2760`）ので、
		 *    生 y が 240 未満のまま  → **帯に届いていない**（座標が丸められている等）
		 *    生 y が 240 以上なのに BtnA/B/C が出ない → **写像側の問題**
		 *  と切り分けられる。`wasPressed()` は表示座標側の状態機械なので、
		 *  帯のタッチで立たない可能性がある ⇒ **それに依存せず出す**。
		 *  出力は先頭 40 点までに制限する（ドラッグで UART を埋めないため）。
		 */
		static unsigned int	n_raw_logged = 0;

		if ((n > 0) && (n_raw_logged < 40U)) {
			const auto &raw = M5.Touch.getTouchPointRaw(0);

			n_raw_logged++;
			m5_log_now_u32("[TOUCHRAW] count=", (unsigned int) n);
			m5_log_now_u32("[TOUCHRAW]   raw x=", (unsigned int)(int) raw.x);
			m5_log_now_u32("[TOUCHRAW]   raw y(>=240 なら下帯)=", (unsigned int)(int) raw.y);
		}

		for (size_t i = 0; i < n; i++) {
			const auto &det = M5.Touch.getDetail(i);

			if (det.wasPressed()) {
				int	hit = touch_button_hit((int) det.x, (int) det.y);

				/*  ボタン帯だけを塗り直す。3 ボタン（TOUCHBTN 帯）は消さない。 */
				M5.Display.fillRect(0, SCR_BTN_Y, M5.Display.width(), SCR_BTN_H, TFT_BLACK);
				M5.Display.setTextSize(2);
				M5.Display.setCursor(8, SCR_BTN_Y + SCR_TEXT_PAD);
				if (hit >= 0) {
					const char	*lb = (hit == 0) ? "A" : ((hit == 1) ? "B" : "C");

					M5.Display.printf("Button %s pressed", lb);
					m5_log_now((hit == 0) ? "[BTN] A pressed (touch)"
							   : ((hit == 1) ? "[BTN] B pressed (touch)"
											 : "[BTN] C pressed (touch)"));
				} else {
					M5.Display.printf("Tap (%d,%d)", (int) det.x, (int) det.y);
					m5_log_now_u32("[TOUCH] tap x=", (unsigned int)(int) det.x);
					m5_log_now_u32("[TOUCH]     y=", (unsigned int)(int) det.y);
				}
			}
		}
	}
}

}	/* extern "C" */
