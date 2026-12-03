/*
 *  Arduino T1.5（A-5）— Serial RX の胴体
 *
 *  正本: 非公開作業記録/20260814-arduino-t15-serial-rx/AC.md。
 *
 *  【読み口の選定（AC.md §1 の要旨。根拠はそちら）】
 *  コンソール（logtask）が既に受信口を所有している——`logtask_main()` が
 *  `serial_opn_por(1)` を呼び、`serial_opn_por()` は無条件に
 *  `sio_ena_cbr(SIO_RDY_RCV)` を張る（fmp3_core/syssvc/serial.c:215）。
 *  その結果、受信パケットは**割込み文脈の `sio_isr` が FIFO から吸い出して**
 *  serial.c の受信バッファへ積む。⇒ **USJ/UART の FIFO をタスクから直読み
 *  すると、割込み側と 1 つの FIFO を奪い合う**（バイトが非決定的に分配される）。
 *  一方、その受信バッファは**本ビルドで誰も読んでいない**（`serial_rea_dat`
 *  の呼出しは 0 件。`logtask_terminate()` の `serial_get_chr` は**送信**
 *  バッファを掃く処理）。
 *  ⇒ **ドライバの下流バッファを読む**（本ファイル）。取り合いが構造的に無く、
 *  golden 側ソースを 1 行も触らず、S3（USJ）でも LX6（UART0）でも同じ
 *  コードで済む（チップ分岐が 1 つも要らない）。
 *
 *  【意味論の差（利用者向け・AC.md §1）】
 *  - 受信ポートは**コンソールと同じ portid=1**。
 *  - `serial_opn_por()` が `IOCTL_ECHO` を既定で立てるため、`read()` で
 *    取り出した文字は**コンソールへエコーバックされる**（Arduino 純正には
 *    無い挙動）。共有資源であるコンソールの ioctl をファサードが黙って
 *    書き換えることはしない。
 *  - **タスク文脈のみ**（`serial_*` は `sns_dpn()` で E_CTX）。
 *  - ポート未オープン（logtask 起動前）は available()=0 / read()=-1。
 *
 *  **C の TU にする**（.cpp ではない）。kernel.h を m5 の C++ 側へ持ち込まない
 *  規約のため（arduino_time.c と同じ理由）。
 */
#include <kernel.h>
#include "syssvc/serial.h"

/*  コンソールと同じポート（LOGTASK_PORTID の既定値。logtask.c:58）  */
#define ARD_SERIAL_PORTID	1

/*
 *  受信バッファに溜まっているバイト数。
 *  ポートが開いていない・エラー状態なら 0（fail-closed。「読めるふり」をしない）。
 */
int
ard_serial_available(void)
{
	T_SERIAL_RPOR	rpor;

	rpor.reacnt = 0U;
	rpor.wricnt = 0U;
	if (serial_ref_por(ARD_SERIAL_PORTID, &rpor) != E_OK) {
		return 0;
	}
	return (int) rpor.reacnt;
}

/*
 *  1 バイト取り出す。無ければ -1（Arduino 純正の read() と同じ）。
 *
 *  **必ず reacnt を先に見てから読む**。`serial_rea_dat()` は先頭で
 *  `wai_sem(rcv_semid)` するので、バッファが空のまま呼ぶと**ブロックする**
 *  （Arduino の read() はブロックしない）。
 */
int
ard_serial_read(void)
{
	char	c = '\0';
	ER_UINT	rercd;

	if (ard_serial_available() <= 0) {
		return -1;
	}
	rercd = serial_rea_dat(ARD_SERIAL_PORTID, &c, 1U);
	if (rercd != 1) {
		return -1;
	}
	return (int) (unsigned char) c;
}

/*
 *  今バッファに在るだけ読む（最大 len）。戻り値=実際に読めたバイト数。
 *  **ブロックしない**（Arduino 純正の readBytes はタイムアウト付きだが、
 *  本ポートは非ブロック版として宣言する。AC.md §3）。
 */
int
ard_serial_read_bytes(unsigned char *buf, int len)
{
	int	n = 0;
	int	c;

	if (buf == NULL || len <= 0) {
		return 0;
	}
	while (n < len) {
		c = ard_serial_read();
		if (c < 0) {
			break;
		}
		buf[n++] = (unsigned char) c;
	}
	return n;
}

/*
 *  ポートが開いているか（probe が「前提が成立してから測る」ために使う）。
 */
int
ard_serial_port_opened(void)
{
	T_SERIAL_RPOR	rpor;

	rpor.reacnt = 0U;
	rpor.wricnt = 0U;
	return (serial_ref_por(ARD_SERIAL_PORTID, &rpor) == E_OK) ? 1 : 0;
}
