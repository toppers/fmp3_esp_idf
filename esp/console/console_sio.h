/*
 *  仮想コンソール SIO（シリアルポート 2）
 *
 *  serial.c から見ると普通の SIO ポートだが，実体はハードウェアを持たない。
 *  送信された文字は出力リングへ積まれ，ボード層（画面を描くタスク）が
 *  console_pop_output() で取り出す。ボード層がキー入力を
 *  console_push_input() で押し込むと，serial.c の受信バッファへ届く。
 *  割込みを持たないので，serial.c への通知（sio_irdy_snd/rcv）はボード層の
 *  タスクが周期的に呼ぶ console_service() の中から行う。
 *
 *  チップ非依存（Tab5・Cardputer で共用する）。
 */
#ifndef CONSOLE_SIO_H
#define CONSOLE_SIO_H

#include <stdbool.h>
#include "console_port.h"

#define CONSOLE_SIOPID		2		/* 仮想ポートの番号 */
#define CONSOLE_OUT_BUFSZ	4096	/* 出力リングの容量（文字） */
#define CONSOLE_IN_BUFSZ	64		/* 入力リングの容量（文字） */

/* serial.c 側（sio_mux.c から呼ばれる） */
extern SIOPCB	*console_sio_opn_por(ID siopid, EXINF exinf);
extern void		console_sio_cls_por(SIOPCB *p_siopcb);
extern bool_t	console_sio_snd_chr(SIOPCB *p_siopcb, char c);
extern int_t	console_sio_rcv_chr(SIOPCB *p_siopcb);
extern void		console_sio_ena_cbr(SIOPCB *p_siopcb, uint_t cbrtn);
extern void		console_sio_dis_cbr(SIOPCB *p_siopcb, uint_t cbrtn);
extern bool		console_sio_is_mine(const SIOPCB *p_siopcb);

/* ボード層側 */
extern bool		console_push_input(char c);		/* 満杯なら false */
extern int		console_pop_output(char *buf, int max);	/* 取り出した数 */
extern void		console_service(void);

#endif /* CONSOLE_SIO_H */
