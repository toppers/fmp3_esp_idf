/*
 *  TCA8418（I2C キーパッド走査 IC）の最小ドライバ — Cardputer ADV のキーボード
 *
 *  I2C は cardputer_m5（M5.In_I2C、PRC1 の表示タスクからだけ呼ぶ）。
 *  イベントは FIFO（最大 10 件）。1 件 = ビット7: 1=押下 0=離し、下位 7 ビット: キー番号。
 *  レジスタ番号は TI のデータシート（SCPS215）の値。
 */
#ifndef TCA8418_H
#define TCA8418_H

#include <stdbool.h>
#include <stdint.h>

#define TCA8418_ADDR		0x34		/* 実機の I2C 走査で確認（2026-11-17） */
#define TCA8418_EV_PRESS	0x80U
#define TCA8418_EV_CODE(e)	((uint8_t) ((e) & 0x7FU))

extern bool	tca8418_init(void);
extern int	tca8418_read_events(uint8_t *ev, int max);	/* 読めた件数。I2C 失敗は -1 */

/*
 *  動作中の健康診断（約 1 秒ごとに呼ぶ）。電源の揺れ等で TCA8418 だけがリセット
 *  されるとキー走査の設定が 0 に戻り，キーが永久に効かなくなる（ESP 側は動き続け
 *  RWDT にも餌が与えられるので自力で戻れない）。設定を読み返し，消えていれば
 *  設定し直す。2026-11-17 の全体レビュー指摘 I-1。
 */
#define TCA8418_CHECK_OK		0		/* 設定は生きている */
#define TCA8418_CHECK_REINIT	1		/* 消えていたので設定し直した */
#define TCA8418_CHECK_FAIL		(-1)	/* I2C が通らない */
extern int	tca8418_check(void);

#endif /* TCA8418_H */
