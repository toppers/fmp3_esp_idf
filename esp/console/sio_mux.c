/*
 *  SIO の振り分け層
 *
 *  serial.c は sio_opn_por() 等を 1 組しか呼べない。本デモではポート 1 を
 *  チップの SIO（USB-Serial/JTAG），ポート 2 を仮想コンソール（console_sio.c）
 *  に割り当てるため，チップ側の関数をコンパイル時に chip_sio_* へ名前を
 *  付け替え（chip_serial.c のソースは無改変。CMake が定義で付け替える），
 *  ここで siopid / SIOPCB を見て振り分ける。
 *
 *  SIOPCB で判別するのは，低レベル出力（target_fput_log）が serial.c を
 *  経由せずに sio_snd_chr(ポート 1 の SIOPCB, c) を直接呼ぶため。
 */
#include "console_sio.h"

extern SIOPCB	*chip_sio_opn_por(ID siopid, EXINF exinf);
extern void		chip_sio_cls_por(SIOPCB *p_siopcb);
extern bool_t	chip_sio_snd_chr(SIOPCB *p_siopcb, char c);
extern int_t	chip_sio_rcv_chr(SIOPCB *p_siopcb);
extern void		chip_sio_ena_cbr(SIOPCB *p_siopcb, uint_t cbrtn);
extern void		chip_sio_dis_cbr(SIOPCB *p_siopcb, uint_t cbrtn);

SIOPCB *
sio_opn_por(ID siopid, EXINF exinf)
{
	if (siopid == CONSOLE_SIOPID) {
		return console_sio_opn_por(siopid, exinf);
	}
	return chip_sio_opn_por(siopid, exinf);
}

void
sio_cls_por(SIOPCB *p_siopcb)
{
	if (console_sio_is_mine(p_siopcb)) {
		console_sio_cls_por(p_siopcb);
	}
	else {
		chip_sio_cls_por(p_siopcb);
	}
}

bool_t
sio_snd_chr(SIOPCB *p_siopcb, char c)
{
	if (console_sio_is_mine(p_siopcb)) {
		return console_sio_snd_chr(p_siopcb, c);
	}
	return chip_sio_snd_chr(p_siopcb, c);
}

int_t
sio_rcv_chr(SIOPCB *p_siopcb)
{
	if (console_sio_is_mine(p_siopcb)) {
		return console_sio_rcv_chr(p_siopcb);
	}
	return chip_sio_rcv_chr(p_siopcb);
}

void
sio_ena_cbr(SIOPCB *p_siopcb, uint_t cbrtn)
{
	if (console_sio_is_mine(p_siopcb)) {
		console_sio_ena_cbr(p_siopcb, cbrtn);
	}
	else {
		chip_sio_ena_cbr(p_siopcb, cbrtn);
	}
}

void
sio_dis_cbr(SIOPCB *p_siopcb, uint_t cbrtn)
{
	if (console_sio_is_mine(p_siopcb)) {
		console_sio_dis_cbr(p_siopcb, cbrtn);
	}
	else {
		chip_sio_dis_cbr(p_siopcb, cbrtn);
	}
}
