/*
 *  仮想コンソール SIO（シリアルポート 2）の実体。説明は console_sio.h。
 */
#include "console_sio.h"
#include "console_ring.h"

typedef struct {
	EXINF			exinf;		/* serial.c の SPCB（sio_irdy_* の引数） */
	volatile bool	opened;
	volatile bool	snd_cbr;	/* 送信可能コールバックの許可 */
	volatile bool	rcv_cbr;	/* 受信通知コールバックの許可 */
} console_pcb_t;

static console_pcb_t	console_pcb;
static char				out_buf[CONSOLE_OUT_BUFSZ + 1];
static char				in_buf[CONSOLE_IN_BUFSZ + 1];
static console_ring_t	out_ring;
static console_ring_t	in_ring;

bool
console_sio_is_mine(const SIOPCB *p_siopcb)
{
	return (const void *) p_siopcb == (const void *) &console_pcb;
}

/*
 *  ポートのオープン。リングは開くたびに空にする。
 */
SIOPCB *
console_sio_opn_por(ID siopid, EXINF exinf)
{
	(void) siopid;
	console_ring_init(&out_ring, out_buf, sizeof(out_buf));
	console_ring_init(&in_ring, in_buf, sizeof(in_buf));
	console_pcb.exinf = exinf;
	console_pcb.snd_cbr = false;
	console_pcb.rcv_cbr = false;
	console_pcb.opened = true;
	return (SIOPCB *) (void *) &console_pcb;
}

void
console_sio_cls_por(SIOPCB *p_siopcb)
{
	(void) p_siopcb;
	console_pcb.opened = false;
	console_pcb.snd_cbr = false;
	console_pcb.rcv_cbr = false;
}

bool_t
console_sio_snd_chr(SIOPCB *p_siopcb, char c)
{
	(void) p_siopcb;
	return console_ring_put(&out_ring, c);
}

int_t
console_sio_rcv_chr(SIOPCB *p_siopcb)
{
	char	c;

	(void) p_siopcb;
	if (console_ring_get(&in_ring, &c)) {
		return (int_t) (unsigned char) c;
	}
	return -1;
}

void
console_sio_ena_cbr(SIOPCB *p_siopcb, uint_t cbrtn)
{
	(void) p_siopcb;
	if ((cbrtn & SIO_RDY_SND) != 0U) {
		console_pcb.snd_cbr = true;
	}
	if ((cbrtn & SIO_RDY_RCV) != 0U) {
		console_pcb.rcv_cbr = true;
	}
}

void
console_sio_dis_cbr(SIOPCB *p_siopcb, uint_t cbrtn)
{
	(void) p_siopcb;
	if ((cbrtn & SIO_RDY_SND) != 0U) {
		console_pcb.snd_cbr = false;
	}
	if ((cbrtn & SIO_RDY_RCV) != 0U) {
		console_pcb.rcv_cbr = false;
	}
}

bool
console_push_input(char c)
{
	return console_ring_put(&in_ring, c);
}

int
console_pop_output(char *buf, int max)
{
	int		n = 0;

	while (n < max && console_ring_get(&out_ring, &buf[n])) {
		n++;
	}
	return n;
}

/*
 *  serial.c への通知（ボード層のタスク文脈から周期的に呼ぶ）
 *
 *  回数に上限を付けるのは，serial.c がフロー制御で送信を止めているとき等に
 *  sio_irdy_snd が「積まず，コールバックも禁止しない」ことがあり，
 *  その場合に無限に回らないようにするため。
 */
void
console_service(void)
{
	unsigned int	limit;

	if (!console_pcb.opened) {
		return;
	}
	limit = CONSOLE_IN_BUFSZ;
	while (limit-- > 0U && console_pcb.rcv_cbr
								&& console_ring_count(&in_ring) > 0U) {
		sio_irdy_rcv(console_pcb.exinf);
	}
	limit = console_ring_space(&out_ring) + 1U;
	while (limit-- > 0U && console_pcb.snd_cbr
								&& console_ring_space(&out_ring) > 0U) {
		sio_irdy_snd(console_pcb.exinf);
	}
}
