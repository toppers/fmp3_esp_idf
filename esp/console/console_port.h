/*
 *  esp/console の土台となる型・定数の取り込み口
 *
 *  実機では FMP3 の <kernel.h> と target_serial.h（→ chip_serial.h）から
 *  ID / EXINF / bool_t / SIOPCB / SIO_RDY_SND / sio_irdy_* を得る。
 *  ホスト単体テスト（-DCONSOLE_HOST_TEST）では test/host_stubs.h が同じものを与える。
 */
#ifndef CONSOLE_PORT_H
#define CONSOLE_PORT_H

#ifdef CONSOLE_HOST_TEST
#include "host_stubs.h"
#else
#include <kernel.h>
#include "target_serial.h"
#endif

#endif /* CONSOLE_PORT_H */
