/*
 *  ホスト単体テスト用スタブ: serial.c のコールバックと chip 側 SIO
 */
#include <string.h>
#include "host_stubs.h"

const char	*stub_last_chip_call;

static int	chip_pcb_dummy;

void
stub_reset(void)
{
	stub_last_chip_call = NULL;
}

/*
 *  serial.c の sio_irdy_snd/rcv の振る舞いを最小限まねる
 *  （rcv は sio_rcv_chr で 1 文字取り出す。snd は 1 文字積み，積むものが
 *   無くなったら送信可能コールバックを禁止する）。
 */
void
sio_irdy_rcv(EXINF exinf)
{
	stub_spcb_t	*s = (stub_spcb_t *) exinf;

	s->irdy_rcv_calls++;
	s->rcvd[s->nrcvd++] = (char) sio_rcv_chr(s->pcb);
}

void
sio_irdy_snd(EXINF exinf)
{
	stub_spcb_t	*s = (stub_spcb_t *) exinf;

	s->irdy_snd_calls++;
	if (s->snd_budget > 0) {
		if (sio_snd_chr(s->pcb, s->snd_on_irdy)) {
			s->snd_budget--;
			s->snd_ok++;
		}
	}
	else {
		sio_dis_cbr(s->pcb, SIO_RDY_SND);
	}
}

/* chip 側（実機では chip_serial.c を名前付け替えしたもの） */
SIOPCB *
chip_sio_opn_por(ID siopid, EXINF exinf)
{
	(void) siopid; (void) exinf;
	stub_last_chip_call = "opn";
	return (SIOPCB *) &chip_pcb_dummy;
}
void	chip_sio_cls_por(SIOPCB *p) { (void) p; stub_last_chip_call = "cls"; }
bool_t	chip_sio_snd_chr(SIOPCB *p, char c) { (void) p; (void) c; stub_last_chip_call = "snd"; return true; }
int_t	chip_sio_rcv_chr(SIOPCB *p) { (void) p; stub_last_chip_call = "rcv"; return -1; }
void	chip_sio_ena_cbr(SIOPCB *p, uint_t c) { (void) p; (void) c; stub_last_chip_call = "ena"; }
void	chip_sio_dis_cbr(SIOPCB *p, uint_t c) { (void) p; (void) c; stub_last_chip_call = "dis"; }
