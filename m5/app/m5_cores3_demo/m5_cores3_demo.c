/*
 *  M5Stack CoreS3 デモ（TOPPERS/FMP3）— C 側（カーネルオブジェクトを使う層）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  ============================================================================
 *  何を示すデモか
 *  ============================================================================
 *
 *  M5Stack CoreS3 を TOPPERS/FMP3 上で使う**最小の例**。
 *  診断・AC 判定・negative control は入れない（それは
 *  `m5/app/m5_cores3_eval/` の役目。あちらは評価専用の診断アプリである）。
 *
 *  【構成】FMP3 の同期オブジェクトを使った 2 タスク構成：
 *
 *      周期ハンドラ(500ms) --iset_flg--> [FLG_UI: FLG_TICK]
 *                                            |
 *                                            v  wai_flg(TICK|TOUCH, TWF_ORW)
 *      +---------------------------------------------------+
 *      | UI_TASK (TA_FPU, pri 10)  M5 に触れる唯一のタスク |
 *      |   M5.begin() / IMU 読み / タッチ読み / LCD 描画     |
 *      |   押し始めを見つけたら自分で set_flg(FLG_TOUCH)     |
 *      |   ＝周期を待たずにもう 1 回だけ更新する             |
 *      +---------------------------------------------------+
 *            ^                                     |
 *            +--- set_flg(FLG_TOUCH) ---------------+
 *            |  snd_dtq(DTQ_SAMPLE)        ^  rcv_dtq(DTQ_RESULT)
 *            v                             |
 *      +---------------------------------------------------+
 *      | CALC_TASK (pri 11)  M5 に触れない                |
 *      |   受け取った加速度から合成の大きさを計算して返す    |
 *      +---------------------------------------------------+
 *
 *  【なぜ M5 アクセスを 1 タスクに閉じるのか — 様式ではなく制約】
 *  本ポートの M5 シム層（SPI/I2C/heap/stub_trace 等）は
 *  「**C++ オブジェクトに触れるのは単一タスクだけ**」という規約の上で
 *  **排他を省略している**（`非公開作業記録/20260722-m5-audio-survey/README.md` P-2 が実測）。
 *  複数タスクから M5 を触ると、省略されている排他が一斉に問題になる。
 *  ⇒ M5 は UI_TASK が独占し、**他タスクとはデータキューでやり取りする**。
 *  これは FMP3 の同期オブジェクトを使う理由としても自然である
 *  （共有メモリ＋ロックではなく、メッセージ受け渡しで所有権を明確にする）。
 *
 *  【使っている FMP3 オブジェクト】
 *    タスク 2（UI_TASK / CALC_TASK）
 *    データキュー 2（DTQ_SAMPLE: UI→CALC、DTQ_RESULT: CALC→UI）
 *    イベントフラグ 1（FLG_UI: 周期とタッチを 1 回の wai_flg で待つ。
 *                     FLG_TICK は周期ハンドラが iset_flg、FLG_TOUCH は
 *                     UI_TASK 自身が set_flg する。i の有無の使い分けの例）
 *    周期ハンドラ 1（CYC_TICK: 500ms。i 付きサービスコールのみ）
 */

#include <kernel.h>
#include <t_syslog.h>
#include <t_stdlib.h>
#include <stdio.h>		/* sprintf（SD 追記行の組み立て） */
#include "syssvc/serial.h"
#include "syssvc/syslog.h"
#include "kernel_cfg.h"
#include "m5_cores3_demo.h"

/*  C++ 側（m5_cores3_demo_m5.cpp）が提供する。 */
extern void	m5_demo_begin(void);
extern int	m5_demo_read_accel(sample_t *out);	/* 1=成功 */
extern int	m5_demo_touched(void);				/* 1=タッチ中 */
extern void	m5_demo_draw(const result_t *r, unsigned int touches);

/*  2026-08-01 追加分。判定は持たない薄いラッパー（ヘッダのコメント参照）。 */
extern int	m5_demo_read_rtc(rtc_t *out);				/* 1=成功 */
extern int	m5_demo_read_expander(expander_t *out);	/* 1=成功 */
extern void	m5_demo_read_light(light_t *out);			/* 常に out を埋める（未検出は present=0） */
extern void	m5_demo_draw_dashboard(const rtc_t *rtc, const expander_t *ex, const light_t *lt);
extern void	m5_demo_cam_init(void);
extern int	m5_demo_cam_grab_and_show(void);			/* 1=成功 */
extern int	m5_demo_sd_init(void);						/* 1=成功 */
extern int	m5_demo_sd_append_line(const char *line);	/* 1=成功 */
extern void	m5_demo_audio_tone(void);

#if defined(M5_SDSPI)
/*
 *  最終レビュー Important 1（2026-08-02）対応。
 *  `m5_spi_trace.c`（`M5_SDSPI` 限定）が提供する、SPI 呼び出し回数の
 *  累計を出す関数。既存の呼び出しは `m5_sd_idf_probe()` 末尾
 *  （`[SDIDF] END` 直後）の**1回だけ**で、SD init 完了時点の値しか
 *  分からない。ループ側でも定期的に呼び、`lgfx spi::writeBytes` の
 *  カウントが**その後も増え続けているか**を見えるようにする
 *  （SD init 後に LCD への描画traffic が本当に続いているかは、
 *  既存の実機ログには一度も記録されていなかった。詳細は
 *  `.superpowers/sdd/plan-stage0-sd-spike/final-review-fix-report.md`
 *  Important 1）。
 */
extern void	m5_spi_trace_report(void);
#endif

/*  cxx_runtime.cpp（m5/compat）が提供。C++ グローバルコンストラクタを走らせる。 */
extern void	esp_run_init_array(void);

#if defined(TOPPERS_LX6_PROCEED_TO_KERNEL)
/*  m5_rom_libc_esp32.c（Phase H M3C）。ROM newlibのsyscall_table_ptr初期化。
 *  M5.begin()等でROM malloc/free経由のnewlib呼出しが起きる前に要る
 *  （Ex_I2C初回アクセスでのクラッシュを実機で確認・修正。詳細は同ファイル）。 */
extern void	m5_rom_libc_esp32_init(void);
#endif

/*
 *  周期ハンドラ（500ms）。
 *  非タスク文脈なので **i 付きサービスコール**しか呼べない。
 */
void
tick_handler(EXINF exinf)
{
	(void) exinf;
	(void) iset_flg(FLG_UI, FLG_TICK);
}

/*
 *  計算タスク。M5 には一切触れない。
 *  データキューでサンプルを受け取り、合成加速度の大きさを返すだけ。
 */
void
calc_task(EXINF exinf)
{
	static result_t	result;		/*  静的：ポインタを渡すので寿命が要る */
	intptr_t		p;
	ER				ercd;

	(void) exinf;

	for (;;) {
		ercd = rcv_dtq(DTQ_SAMPLE, &p);
		if (ercd != E_OK) {
			syslog(LOG_ERROR, "calc: rcv_dtq failed %d", (int) ercd);
			continue;
		}
		{
			const sample_t *s = (const sample_t *) p;
			/*  合成加速度の大きさ（整数のまま平方根を近似せず、二乗和から求める）。 */
			double sum = (double) s->ax_mg * s->ax_mg
					   + (double) s->ay_mg * s->ay_mg
					   + (double) s->az_mg * s->az_mg;
			double m = sum;
			double x = (m > 0.0) ? m : 1.0;
			int i;
			/*  ニュートン法で平方根（libm を引かずに済ませる）。 */
			for (i = 0; i < 20; i++) {
				x = 0.5 * (x + m / x);
			}
			result.mag_mg = (int) x;
			result.n = 1;
		}
		ercd = snd_dtq(DTQ_RESULT, (intptr_t) &result);
		if (ercd != E_OK) {
			syslog(LOG_ERROR, "calc: snd_dtq failed %d", (int) ercd);
		}
	}
}

/*
 *  UI タスク。M5 に触れる唯一のタスク。
 */
void
ui_task(EXINF exinf)
{
	static sample_t		sample;		/*  静的：ポインタを渡すので寿命が要る */
	static rtc_t		rtc;
	static expander_t	expander;
	static light_t		light;
	unsigned int		touches = 0U;
	unsigned int		captures = 0U;	/*  カメラ+SD+オーディオを実行した回数 */
	int					touching = 0;	/*  前回の押下状態（押し始めの検出用） */
	int					sd_ok;
	FLGPTN				ptn;
	ER					ercd;

	(void) exinf;

	syslog(LOG_NOTICE, "M5Stack CoreS3 demo (TOPPERS/FMP3)");

	/*  C++ グローバルコンストラクタを走らせてから M5 を触る。 */
	esp_run_init_array();

#if defined(TOPPERS_LX6_PROCEED_TO_KERNEL)
	m5_rom_libc_esp32_init();
#endif

	m5_demo_begin();
	m5_demo_cam_init();
	sd_ok = m5_demo_sd_init();

	for (;;) {
		/*
		 *  周期（FLG_TICK）とタッチ（FLG_TOUCH）を **1 回の wai_flg** で待つ。
		 *  TWF_ORW＝いずれかが立てば起きる。CRE_FLG の TA_CLR により
		 *  待ち解除時にフラグは自動クリアされる（待ったビットだけでなく
		 *  **フラグ全体**が消える。両方同時に立っていれば 1 回でまとめて消費する）。
		 *  どちらで起きたかは ptn で分かるが、本デモはどちらでも同じ
		 *  「1 回分の更新」を行うので分岐しない。
		 */
		ercd = wai_flg(FLG_UI, FLG_TICK | FLG_TOUCH, TWF_ORW, &ptn);
		if (ercd != E_OK) {
			syslog(LOG_ERROR, "ui: wai_flg failed %d", (int) ercd);
			continue;
		}

		/*
		 *  タッチを見る（M5 アクセス）。
		 *  押し始め（離→押の変化）を 1 回として数える。押されている間ずっと
		 *  数え上げると「タッチ回数」ではなく「押されていた周期の数」になる。
		 */
		{
			int	now = m5_demo_touched();

			if (now && !touching) {
				touches++;
				/*
				 *  FLG_TOUCH を立てるのは **UI_TASK 自身**である。
				 *  M5 に触れてよいのは UI_TASK だけ（冒頭の設計メモ）なので、
				 *  タッチを知り得るのも UI_TASK しかいない。本ポートには
				 *  タッチ IC の割込みを受けるシムが無く、ポーリングで検出する
				 *  （割込みが使えるようになれば、この set_flg が割込みハンドラ
				 *  側の iset_flg に置き換わるだけで、待ち側は変わらない）。
				 *  ⇒ ここで立てると次の wai_flg が即座に返り、500ms の周期を
				 *    待たずにもう一度画面を更新できる。
				 *  立てるのは押し始めの 1 回だけ。押している間ずっと立てると
				 *    wai_flg が待たなくなり、UI_TASK が空転する。
				 *  タスク文脈なので i の付かない set_flg を使う
				 *    （周期ハンドラ側は iset_flg）。この使い分けが FMP3 の基本。
				 */
				(void) set_flg(FLG_UI, FLG_TOUCH);

				/*
				 *  押し始めをトリガに、カメラ＋SD＋オーディオをまとめて実演する。
				 *  この3つは毎周期(500ms)だと煩わしい/摩耗する（音が鳴り続ける、
				 *  SDへ書き続ける）ので、明示的な操作（タッチ）に結び付ける。
				 *  カメラ描画は画面全体を上書きするので、ダッシュボードは
				 *  次の周期更新で復帰する。
				 */
				if (m5_demo_cam_grab_and_show()) {
					captures++;
				}
				if (sd_ok) {
					char	line[64];

					(void) sprintf(line, "capture #%u ax=%d ay=%d az=%d",
								   captures, sample.ax_mg, sample.ay_mg, sample.az_mg);
					(void) m5_demo_sd_append_line(line);
				}
				m5_demo_audio_tone();
			}
			touching = now;
		}

		/*  周辺機能のダッシュボードを更新する（M5 アクセス。判定は持たない）。 */
		{
			int	rtc_ok = m5_demo_read_rtc(&rtc);
			int	ex_ok  = m5_demo_read_expander(&expander);

			m5_demo_read_light(&light);
			m5_demo_draw_dashboard(rtc_ok ? &rtc : NULL, ex_ok ? &expander : NULL, &light);
		}

		/*  加速度を読み（M5 アクセス）、計算タスクへ渡す。 */
		if (m5_demo_read_accel(&sample)) {
			ercd = snd_dtq(DTQ_SAMPLE, (intptr_t) &sample);
			if (ercd == E_OK) {
				intptr_t q;

				/*  結果を待って受け取る。 */
				ercd = rcv_dtq(DTQ_RESULT, &q);
				if (ercd == E_OK) {
					m5_demo_draw((const result_t *) q, touches);
				}
			}
		}

#if defined(M5_SDSPI)
		/*
		 *  最終レビュー Important 1（2026-08-02）: SD init 完了後も LCD への
		 *  描画traffic が続いていることを実機ログで確認できるようにするための
		 *  定期計測。cheap（ログ出力のみ・副作用なし）で、SD が絡む構成だけに
		 *  限定される（`M5_SDSPI` 未定義の既定ビルドには 1 バイトも影響しない）
		 *  ため、恒久的に残す判断とした（詳細は
		 *  `.superpowers/sdd/plan-stage0-sd-spike/final-review-fix-report.md`
		 *  Important 1）。周期は約10ループ（tick 500ms 基準で概ね5秒。
		 *  タッチによる追加更新が挟まればもっと短くなり得るが、それは
		 *  「描画が起きた回数」で数えているだけなので問題にならない）。
		 */
		{
			static unsigned int	loop_count = 0U;

			loop_count++;
			if ((loop_count % 10U) == 0U) {
				m5_spi_trace_report();
			}
		}
#endif
	}
}
