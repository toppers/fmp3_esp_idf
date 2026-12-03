/*
 *  SIOコールバック(sio_irdy_snd/sio_irdy_rcv)の弱シンボルスタブ
 *
 *  chip_serial.c の sio_isr は syssvc/serial.c が提供する sio_irdy_snd/
 *  sio_irdy_rcv を参照する。serialサービスを構成しない試験ビルド
 *  （test_ovr使用・serial.cfg非INCLUDE）では sio_isr がISRとして登録
 *  されず実行もされないが、chip_serial.o に未解決参照が残りリンクできない。
 *  本ファイルで弱シンボルの空スタブを提供してリンクを通す。serial.c を
 *  リンクするビルド（sample1等）では強シンボルの実体が優先されるため無害。
 */
#include <stdint.h>

void __attribute__((weak))
sio_irdy_snd(intptr_t exinf)
{
	(void) exinf;
}

void __attribute__((weak))
sio_irdy_rcv(intptr_t exinf)
{
	(void) exinf;
}
