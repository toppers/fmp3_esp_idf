/*
 *  esp/console の仮想 SIO と sio_* 振り分け層のホスト単体テスト
 */
#include <stdio.h>
#include <string.h>
#include "host_stubs.h"
#include "console_sio.h"

static int	failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		printf("  %s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static stub_spcb_t	spcb;

/* 各テストの前にポート 2 を開き直す */
static SIOPCB *
open_console(void)
{
	memset(&spcb, 0, sizeof(spcb));
	stub_reset();
	spcb.pcb = sio_opn_por(CONSOLE_SIOPID, (EXINF) &spcb);
	return spcb.pcb;
}

static void
drain_output(void)
{
	char	buf[256];

	while (console_pop_output(buf, sizeof(buf)) > 0) {
	}
}

static void
test_snd_then_pop(void)
{
	SIOPCB	*p = open_console();
	char	buf[8];
	int		n;

	CHECK(sio_snd_chr(p, 'a'));
	CHECK(sio_snd_chr(p, 'b'));
	n = console_pop_output(buf, sizeof(buf));
	CHECK(n == 2);
	CHECK(n == 2 && buf[0] == 'a' && buf[1] == 'b');
	CHECK(console_pop_output(buf, sizeof(buf)) == 0);
}

static void
test_snd_full_returns_false(void)
{
	SIOPCB	*p = open_console();
	int		i, ok = 0;

	for (i = 0; i < CONSOLE_OUT_BUFSZ; i++) {
		if (sio_snd_chr(p, (char) ('a' + i % 26))) {
			ok++;
		}
	}
	CHECK(ok == CONSOLE_OUT_BUFSZ);
	CHECK(!sio_snd_chr(p, 'z'));
	drain_output();
}

/*
 *  満杯で false → 送信可能コールバックを許可 → 空きができると
 *  console_service() が sio_irdy_snd を呼んで続きが積まれる。1 文字も落ちない。
 */
static void
test_backpressure_no_loss(void)
{
	SIOPCB	*p = open_console();
	char	buf[256];
	int		i, pushed = 0, popped = 0, n;

	for (i = 0; i < CONSOLE_OUT_BUFSZ; i++) {
		pushed += sio_snd_chr(p, 'A') ? 1 : 0;
	}
	CHECK(!sio_snd_chr(p, 'A'));
	sio_ena_cbr(p, SIO_RDY_SND);

	n = console_pop_output(buf, 100);
	CHECK(n == 100);
	popped += n;

	spcb.snd_on_irdy = 'X';
	spcb.snd_budget = 150;		/* 空きは 100 しか無い */
	console_service();
	CHECK(spcb.irdy_snd_calls >= 1);
	CHECK(spcb.snd_ok == 100);	/* 空きの分だけ積めた */

	while ((n = console_pop_output(buf, sizeof(buf))) > 0) {
		popped += n;
		console_service();		/* 残り 50 も空きができ次第積まれる */
	}
	pushed = CONSOLE_OUT_BUFSZ + spcb.snd_ok;
	CHECK(spcb.snd_ok == 150);
	CHECK(popped == pushed);
	/* 積む物が尽きたら serial.c 役が SND を禁止し，以後は呼ばれない */
	n = spcb.irdy_snd_calls;
	console_service();
	console_service();
	CHECK(spcb.irdy_snd_calls == n);
}

static void
test_input_delivered_in_order(void)
{
	SIOPCB	*p = open_console();

	CHECK(console_push_input('1'));
	CHECK(console_push_input('a'));
	sio_ena_cbr(p, SIO_RDY_RCV);
	console_service();
	CHECK(spcb.irdy_rcv_calls == 2);
	CHECK(spcb.nrcvd == 2 && spcb.rcvd[0] == '1' && spcb.rcvd[1] == 'a');
	/* もう入力は無い */
	console_service();
	CHECK(spcb.irdy_rcv_calls == 2);
}

static void
test_input_not_delivered_when_cbr_disabled(void)
{
	SIOPCB	*p = open_console();

	CHECK(console_push_input('x'));
	console_service();
	CHECK(spcb.irdy_rcv_calls == 0);
	sio_ena_cbr(p, SIO_RDY_RCV);
	sio_dis_cbr(p, SIO_RDY_RCV);
	console_service();
	CHECK(spcb.irdy_rcv_calls == 0);
}

static void
test_input_full(void)
{
	int		i, ok = 0;

	(void) open_console();
	for (i = 0; i < CONSOLE_IN_BUFSZ; i++) {
		ok += console_push_input('k') ? 1 : 0;
	}
	CHECK(ok == CONSOLE_IN_BUFSZ);
	CHECK(!console_push_input('k'));
}

static void
test_mux_routes_by_siopid(void)
{
	SIOPCB	*chip, *con;

	(void) open_console();
	stub_reset();
	chip = sio_opn_por(1, (EXINF) 0);
	CHECK(stub_last_chip_call != NULL && strcmp(stub_last_chip_call, "opn") == 0);
	stub_reset();
	con = sio_opn_por(CONSOLE_SIOPID, (EXINF) &spcb);
	CHECK(stub_last_chip_call == NULL);
	CHECK(chip != con);
	CHECK(console_sio_is_mine(con));
	CHECK(!console_sio_is_mine(chip));
}

static void
test_mux_routes_by_pcb(void)
{
	SIOPCB	*con = open_console();
	SIOPCB	*chip = sio_opn_por(1, (EXINF) 0);
	char	buf[4];

	stub_reset();
	CHECK(sio_snd_chr(chip, 'q'));
	CHECK(stub_last_chip_call != NULL && strcmp(stub_last_chip_call, "snd") == 0);
	CHECK(console_pop_output(buf, sizeof(buf)) == 0);	/* console へは来ていない */

	stub_reset();
	CHECK(sio_snd_chr(con, 'w'));
	CHECK(stub_last_chip_call == NULL);
	CHECK(console_pop_output(buf, sizeof(buf)) == 1 && buf[0] == 'w');

	stub_reset();
	sio_ena_cbr(chip, SIO_RDY_RCV);
	CHECK(stub_last_chip_call != NULL && strcmp(stub_last_chip_call, "ena") == 0);
	stub_reset();
	sio_dis_cbr(chip, SIO_RDY_RCV);
	CHECK(stub_last_chip_call != NULL && strcmp(stub_last_chip_call, "dis") == 0);
	stub_reset();
	(void) sio_rcv_chr(chip);
	CHECK(stub_last_chip_call != NULL && strcmp(stub_last_chip_call, "rcv") == 0);
	stub_reset();
	sio_cls_por(chip);
	CHECK(stub_last_chip_call != NULL && strcmp(stub_last_chip_call, "cls") == 0);
}

int
main(void)
{
	test_snd_then_pop();
	test_snd_full_returns_false();
	test_backpressure_no_loss();
	test_input_delivered_in_order();
	test_input_not_delivered_when_cbr_disabled();
	test_input_full();
	test_mux_routes_by_siopid();
	test_mux_routes_by_pcb();
	if (failures != 0) {
		printf("  %d check(s) failed\n", failures);
		return 1;
	}
	return 0;
}
