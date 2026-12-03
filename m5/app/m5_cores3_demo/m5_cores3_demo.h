/*
 *  M5Stack CoreS3 デモ（TOPPERS/FMP3）— 宣言
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */
#ifndef M5_CORES3_DEMO_H
#define M5_CORES3_DEMO_H

/*  優先度（数値が小さいほど高優先）。 */
#define UI_PRIORITY		10		/* M5 を所有するタスク */
#define CALC_PRIORITY	11		/* 計算タスク（M5 に触らない） */

#define STACK_SIZE		8192

/*  センサ 1 サンプル（UI → 計算タスク）。 */
typedef struct {
	int		ax_mg;
	int		ay_mg;
	int		az_mg;
} sample_t;

/*  計算結果（計算タスク → UI）。 */
typedef struct {
	int		mag_mg;			/* 合成加速度の大きさ */
	int		n;				/* 何サンプルから求めたか */
} result_t;

/*
 *  各周辺機能の読み出し結果。判定は持たない（動いたかどうかは呼出し側が
 *  戻り値/フラグで見るだけ）——m5_cores3_eval のような VERDICT は demo には置かない。
 */
typedef struct {
	int		year, month, day;
	int		hour, minute, second;
} rtc_t;

typedef struct {
	unsigned int	reg[6];		/* m5_aw9523_read_all() の生値（IOエキスパンダ6レジスタ） */
} expander_t;

typedef struct {
	int				ltr_present;	/* LTR-553ALS（内蔵、光/近接） */
	unsigned int	ltr_als_ch0, ltr_als_ch1;
	unsigned int	ltr_ps;
	int				dlight_present;	/* Unit DLight（外部 Port A、無くても正常） */
	unsigned int	dlight_lux;
	int				env3_present;	/* Unit ENV III（SHT30温湿度、外部 Port A、無くても正常） */
	int				env3_temp_x10;	/* 温度[℃]×10（符号あり） */
	unsigned int	env3_hum_x10;	/* 湿度[%]×10 */
} light_t;

/*  イベントフラグのビット。 */
#define FLG_TICK		0x01U	/* 周期ハンドラから：画面更新の時刻 */
#define FLG_TOUCH		0x02U	/* UI タスク自身から：タッチがあった */

/*
 *  タスク／ハンドラの宣言は **C 側と cfg からしか見えないようにする**。
 *  C++ 側（m5_cores3_demo_m5.cpp）は本ヘッダを sample_t/result_t のために
 *  include するが、**kernel.h を持ち込まない方針**（本ポートの M5 コード共通の作法）
 *  なので EXINF が見えない。__cplusplus で切り分ける。
 */
#if !defined(TOPPERS_MACRO_ONLY) && !defined(__cplusplus)
extern void ui_task(EXINF exinf);
extern void calc_task(EXINF exinf);
extern void tick_handler(EXINF exinf);

/*
 *  G-1：ESP-IDF 割込み確保シムの ISR（esp/shim/esp_shim_intr.c）。
 *  cfg の CRE_ISR(ISR_ESPINTR0..3) が参照するので、生成された kernel_cfg.c から
 *  見えるようにここで宣言する。exinf にスロット番号(0..3)が入る。
 */
extern void esp_shim_intr_isr(EXINF exinf);
#endif

#endif /* M5_CORES3_SAMPLE_H */
