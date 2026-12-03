/*
 *  m5_gdma_guard.c — GDMA ch0 の一時退避/復元
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  2026-08-01: `m5_gdma_m2m.c`（GDMA M2M ブリングアップ診断。評価アプリ専用）から
 *  分離した。理由は、この2関数だけが**評価アプリの外から**呼ばれるため
 *  ——`m5_cam_capture.c`（`m5/drivers/`。デモアプリからも呼ばれる共有カメラ
 *  ドライバ）の `m5_cam_capture_try()` が `m5_gdma_ch0_snapshot()` を呼ぶ
 *  （M5_SDSPI 構成でカメラが GDMA ch0 を借りる前に、SD/LCD が設定した値を
 *  保存するため）。ドライバ層（m5/drivers/）が評価アプリ専用ディレクトリの
 *  シンボルへ依存するのは層違反なので、この2関数をドライバ層側へ出した。
 *  M2M 診断側（`m5_gdma_m2m_bringup()`）は本ヘッダ経由でこれらを呼ぶ
 *  （中身は 1 バイトも変えていない。コピー移動のみ）。
 *
 *  ============================================================================
 *  2026-07-27 §38: **本診断が GDMA ch0 を横取りしたまま返していた**事故の修正
 *  ============================================================================
 *  【確定した事実（親が実機レジスタ diff ＋ソースで確定。README §36-結果）】
 *  spi_master は `SPI_DMA_CH_AUTO` で **ch0** を SPI2（＝LCD と microSD の共有バス）に
 *  取る。ところが本ファイルの M2M 診断は `M2M_CH 0` を**決め打ち**しており、
 *    - ch0 の `IN_CONF0.MEM_TRANS_EN`(bit4) を **1 のまま**返す
 *      （MEM_TRANS_EN=1 の RX は**メモリ間転送**になり、SPI2(MISO) から取らない
 *        ＝SD の応答が**永久に届かない**）
 *    - カメラ診断（`m5_cam_capture.c` の `CAM_CH 0`）は同じ ch0 の
 *      `IN_PERI_SEL` を **5(LCD_CAM)** へ生書きして返す
 *  実測（`__real_sdspi_host_start_command` 直前の ch0 dump）:
 *      full-LCD(CAM ON)  IN_PERI_SEL=5    IN_CONF0=0x1c → SD 失敗（応答 0x00）
 *      full-LCD(CAM OFF) IN_PERI_SEL=0    IN_CONF0=0x1c → SD 失敗（RX が書かれない）
 *      NOLCD             IN_PERI_SEL=0    IN_CONF0=0x0c → **SD 成功**
 *
 *  【なぜ「元の値へ戻す」なのか（決め打ちの復元値を書かない理由）】
 *  正しい値を**私が知っている必要が無い**。診断が触る前に ch0 が持っていた値
 *  （＝LGFX の `spi_bus_initialize`→`gdma_connect`／`gdma_config_transfer` が
 *   設定した値）を**そのまま撮って、そのまま書き戻す**。
 *  「SPI2 用の正しい設定はこれのはず」と定数を書くと、burst/alignment/check_owner の
 *  ような**私が知らない項目**を静かに壊す。推測を焼き付けない。
 *
 *  【なぜ ch を避けるのではなく戻すのか】
 *  M2M は pair 制約（`GDMA_LL_AHB_M2M_CAPABLE_PAIR_MASK 0x1F`＝pair 0〜4）を持つが、
 *  空き ch を選ぶには **gdma ドライバの割当表**（誰が何を持っているか）を見る必要があり、
 *  生レジスタ層の本診断からは見えない。「空いているはず」と決め打ちすると
 *  **今と同じ種類のバグ**（別の ch の横取り）を作る。⇒ 使うのは今までどおり ch0、
 *  ただし**借りたら返す**。
 *
 *  【カメラ側を関数ごとに save/restore にしなかった理由】
 *  カメラは `m5_cam_capture_try()` が張った ch0 設定を後段の `..._grab_for_display()` /
 *  `..._stream_frames()` が**引き継いで**使う。関数ごとに戻すと**カメラ自身が壊れる**。
 *  ⇒ 復元は「カメラ段が全部終わった後」に 1 度（呼び出し順で保証。評価アプリでは
 *  `m5_sensors.cpp`、デモアプリでは `m5_demo_cam_grab_and_show()` の末尾）。
 *
 *  【この修正が入る構成】`M5_SDSPI`（＝ch0 を他人＝SD が使う構成）のときだけ。
 *
 *  【レジスタ番地の出典（一次情報）】
 *    reg_base.h              DR_REG_GDMA_BASE = 0x6003F000
 *    gdma_reg.h  チャネル間隔 = 0xC0（IN_CONF0_CH0=+0x00 / CH1=+0xC0。:15,:1047）
 *    IN_CONF1 +0x04（gdma_reg.h:49）  IN_INT_ENA +0x10（:210）  IN_INT_CLR +0x14（:272）
 *    IN_LINK  +0x20 INLINK_STOP=BIT(21)（:434,456）  IN_PERI_SEL +0x48（:558）
 *    OUT_CONF0 +0x60（:600）  OUT_CONF1 +0x64（:605） OUT_INT_ENA +0x70（:730）
 *    OUT_INT_CLR +0x74（:780）  OUT_LINK +0x80 OUTLINK_STOP=BIT(20)（:924,946）
 *    OUT_PERI_SEL +0xA8（:1042）
 */

#include <kernel.h>
#include <sil.h>

#include <stdint.h>

#include "m5_gdma_guard.h"

#if defined(M5_SDSPI)

extern void	m5_log_now(const char *msg);
extern void	m5_log_now_u32(const char *msg, unsigned int v);

/*  ---- レジスタ（m5_gdma_m2m.c 冒頭の一次情報と同じ） ---- */
#define GDMA_BASE				0x6003F000U
#define GDMA_CH_STRIDE			0xC0U
#define GDMA_R(ch, off)			((uint32_t *)(uintptr_t)(GDMA_BASE + (ch) * GDMA_CH_STRIDE + (off)))

#define OFF_IN_CONF0			0x00U
#define OFF_IN_CONF1			0x04U
#define OFF_IN_INT_ENA			0x10U
#define OFF_IN_LINK				0x20U
#define OFF_IN_PERI_SEL			0x48U
#define OFF_OUT_CONF0			0x60U
#define OFF_OUT_CONF1			0x64U
#define OFF_OUT_INT_ENA			0x70U
#define OFF_OUT_LINK			0x80U
#define OFF_OUT_PERI_SEL		0xA8U
#define OFF_IN_INT_CLR			0x14U
#define OFF_OUT_INT_CLR			0x74U

#define BIT_IN_RST				(1U << 0)
#define BIT_OUT_RST				(1U << 0)
#define BIT_INLINK_STOP			(1U << 21)
#define BIT_OUTLINK_STOP		(1U << 20)

#define M2M_CH					0U			/* pair 0（M2M 可能。カメラ/SD/LCD が共有する ch） */

#define GDMA_SAVE_N				8U

/*  退避する語（設定レジスタのみ。状態レジスタは復元しても意味が無い）。 */
static const uint32_t	gdma_save_off[GDMA_SAVE_N] = {
	OFF_IN_CONF0, OFF_IN_CONF1, OFF_IN_INT_ENA, OFF_IN_PERI_SEL,
	OFF_OUT_CONF0, OFF_OUT_CONF1, OFF_OUT_INT_ENA, OFF_OUT_PERI_SEL
};
static uint32_t			gdma_ch0_saved[GDMA_SAVE_N];
static int				gdma_ch0_have;		/* 0=未取得（restore は何もしない） */

/*
 *  **診断/カメラが ch0 を触る前**の値を 1 度だけ撮る。2 度目以降は無視する
 *  （2 度目は既に触った後の値なので、撮り直すと「汚れを保存」してしまう）。
 */
void
m5_gdma_ch0_snapshot(void)
{
	unsigned int	i;

	if (gdma_ch0_have != 0) {
		return;
	}
	for (i = 0U; i < GDMA_SAVE_N; i++) {
		gdma_ch0_saved[i] = sil_rew_mem(GDMA_R(M2M_CH, gdma_save_off[i]));
	}
	gdma_ch0_have = 1;
	m5_log_now_u32("[GDMAFIX] 退避 ch0 IN_CONF0（bit4=MEM_TRANS_EN）=",
				   (unsigned int) gdma_ch0_saved[0]);
	m5_log_now_u32("[GDMAFIX] 退避 ch0 IN_PERI_SEL（0=SPI2/5=LCD_CAM）=",
				   (unsigned int) gdma_ch0_saved[3]);
	m5_log_now_u32("[GDMAFIX] 退避 ch0 OUT_PERI_SEL=",
				   (unsigned int) gdma_ch0_saved[7]);
}

/*
 *  借りた ch0 を返す。**黙って返さない**——戻す前後の値を必ず出す
 *  （実機ログだけで「効いたか」を反証できるようにするため。AC-J1/J4）。
 */
void
m5_gdma_ch0_restore(void)
{
	unsigned int	i;
	uint32_t		conf0_before, peri_before;

	if (gdma_ch0_have == 0) {
		/*  撮っていないのに戻すと**知らない値**を書くことになる。何もしない。 */
		m5_log_now("[GDMAFIX] 退避が無いので復元しない（診断が ch0 を触っていない）");
		return;
	}
	conf0_before = sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_CONF0));
	peri_before  = sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_PERI_SEL));

	/*  (1) 割込みを閉じる（診断が開けたまま返さないように）  */
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_ENA), 0U);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_INT_ENA), 0U);

	/*  (2) 走りかけのリンクを止める（診断の古い desc を掴んだままにしない）  */
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_LINK),
				sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_LINK)) | BIT_INLINK_STOP);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_LINK),
				sil_rew_mem(GDMA_R(M2M_CH, OFF_OUT_LINK)) | BIT_OUTLINK_STOP);

	/*  (3) FIFO と状態機械をリセット（RST を 1→0 でパルス）  */
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_CONF0),
				sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_CONF0)) | BIT_IN_RST);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_CONF0),
				sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_CONF0)) & ~BIT_IN_RST);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_CONF0),
				sil_rew_mem(GDMA_R(M2M_CH, OFF_OUT_CONF0)) | BIT_OUT_RST);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_CONF0),
				sil_rew_mem(GDMA_R(M2M_CH, OFF_OUT_CONF0)) & ~BIT_OUT_RST);

	/*  (4) 退避した設定をそのまま書き戻す（RST ビットは立てない）  */
	for (i = 0U; i < GDMA_SAVE_N; i++) {
		uint32_t	v = gdma_ch0_saved[i];

		if (gdma_save_off[i] == OFF_IN_CONF0) {
			v &= ~BIT_IN_RST;
		}
		else if (gdma_save_off[i] == OFF_OUT_CONF0) {
			v &= ~BIT_OUT_RST;
		}
		else {
			/*  そのまま  */
		}
		sil_wrw_mem(GDMA_R(M2M_CH, gdma_save_off[i]), v);
	}

	/*  (5) 診断が残した要因をクリア（レベル割込みの取りこぼしを他人へ渡さない）  */
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_IN_INT_CLR), 0xFFFFFFFFU);
	sil_wrw_mem(GDMA_R(M2M_CH, OFF_OUT_INT_CLR), 0xFFFFFFFFU);

	m5_log_now_u32("[GDMAFIX] 復元前 ch0 IN_CONF0=", (unsigned int) conf0_before);
	m5_log_now_u32("[GDMAFIX] 復元前 ch0 IN_PERI_SEL=", (unsigned int) peri_before);
	m5_log_now_u32("[GDMAFIX] 復元後 ch0 IN_CONF0（bit4=0 期待）=",
				   (unsigned int) sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_CONF0)));
	m5_log_now_u32("[GDMAFIX] 復元後 ch0 IN_PERI_SEL（0=SPI2 期待）=",
				   (unsigned int) sil_rew_mem(GDMA_R(M2M_CH, OFF_IN_PERI_SEL)));
	m5_log_now_u32("[GDMAFIX] 復元後 ch0 OUT_PERI_SEL=",
				   (unsigned int) sil_rew_mem(GDMA_R(M2M_CH, OFF_OUT_PERI_SEL)));
}

#endif /* M5_SDSPI */
