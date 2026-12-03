/*
 *  ホスト単体テスト用の最小定義（esp/console のテスト専用）
 *
 *  実機では <kernel.h> と target_serial.h（→ chip_serial.h）が与える型・定数を、
 *  ホストの gcc で建てられるように最小限だけ置く。値は P4 の chip_serial.h と同じ。
 */
#ifndef HOST_STUBS_H
#define HOST_STUBS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdint.h>

typedef int			ID;
typedef intptr_t	EXINF;
typedef bool		bool_t;
typedef int			int_t;
typedef unsigned int uint_t;

#define SIO_RDY_SND  1U
#define SIO_RDY_RCV  2U

typedef struct sio_port_control_block SIOPCB;

/* serial.c が持つコールバック（テストではスタブ） */
extern void	sio_irdy_snd(EXINF exinf);
extern void	sio_irdy_rcv(EXINF exinf);

/* 振り分け層の入口（serial.c が呼ぶ名前） */
extern SIOPCB	*sio_opn_por(ID siopid, EXINF exinf);
extern void		sio_cls_por(SIOPCB *p_siopcb);
extern bool_t	sio_snd_chr(SIOPCB *p_siopcb, char c);
extern int_t	sio_rcv_chr(SIOPCB *p_siopcb);
extern void		sio_ena_cbr(SIOPCB *p_siopcb, uint_t cbrtn);
extern void		sio_dis_cbr(SIOPCB *p_siopcb, uint_t cbrtn);

/* スタブの観測口 */
typedef struct {
	SIOPCB	*pcb;			/* opn_por が返したもの */
	int		irdy_snd_calls;
	int		irdy_rcv_calls;
	char	rcvd[256];		/* irdy_rcv の中で sio_rcv_chr が返した文字 */
	int		nrcvd;
	char	snd_on_irdy;	/* irdy_snd で積む文字（0 なら積まない） */
	int		snd_budget;		/* irdy_snd で積む残り数。尽きたら dis_cbr(SND) */
	int		snd_ok;			/* irdy_snd で積めた数 */
} stub_spcb_t;

extern const char	*stub_last_chip_call;	/* 最後に呼ばれた chip_sio_* の名前 */
extern void			stub_reset(void);

#endif /* HOST_STUBS_H */
