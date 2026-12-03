/*
 *  seam-P4: 起動経路のトレース（診断専用・既定 OFF）
 *
 *  段4（2026-08-14）。`-DA1_P4_SEAM_TRACE=ON` のときだけリンクされる。
 *
 *  【なぜ必要だったか】
 *  seam の最初の実機投入で「bootloader は `Loaded app from partition at offset 0x10000`
 *  まで出すのに、FMP3 は 1 文字も出さない」状態になった。**沈黙は情報が無い**ので、
 *  どこまで進んでいるかを機械的に切り分ける梯子が要る。
 *
 *  【なぜ --wrap なのか】
 *  fmp3_core（submodule）と svn 由来の target 層は**無改変**が約束である。
 *  そこで、リンカの `--wrap=<sym>` で呼出しを横取りし、印字してから
 *  `__real_<sym>` を呼ぶ。ソースは 1 バイトも変えない。
 *  （本 repo は esp/shim でも同じ手を使っている。）
 *
 *  【出力】
 *  内蔵 USB-Serial/JTAG の FIFO へ 1 文字ずつ直接書く（chip_serial.c:165-168 と同じ手順）。
 *  カーネル・syslog・シリアルドライバを一切通らないので、それらが動く前でも出る。
 *
 *    h : hardware_init_hook 到達（start.S の最初の呼出し）
 *    w : software_init_hook 到達（BSS/data 初期化の後）
 *    m : target_mprc_initialize 到達（マスタプロセッサ固有の初期化）
 *    k : sta_ker 到達（カーネル起動）
 *    t : target_initialize 到達（ターゲット依存の初期化）
 *    s : sio_initialize 到達（SIO ドライバ初期化）
 *    L : target_fput_log の**最初の 1 回**だけ（低レベル出力が使われ始めた印）
 */
#include <stdint.h>

#define USJ_EP1                 ((volatile uint32_t *) 0x500D2000UL)
#define USJ_EP1_CONF            ((volatile uint32_t *) 0x500D2004UL)
#define USJ_WR_DONE             (1UL << 0)
#define USJ_SERIAL_IN_DATA_FREE (1UL << 1)

static void
seam_p4_trace_putc(char c)
{
	uint32_t guard = 0x00100000UL;   /* 永久ループにしない */

	while (((*USJ_EP1_CONF) & USJ_SERIAL_IN_DATA_FREE) == 0UL) {
		if (--guard == 0UL) {
			return;
		}
	}
	*USJ_EP1      = (uint32_t)(uint8_t) c;
	*USJ_EP1_CONF = USJ_WR_DONE;
}

#define SEAM_P4_TRACE_WRAP0(sym, mark)                       \
	extern void __real_##sym(void);                          \
	void __wrap_##sym(void);                                 \
	void __wrap_##sym(void)                                  \
	{                                                        \
		seam_p4_trace_putc(mark);                            \
		__real_##sym();                                      \
	}

/*
 *  注（実測）: hardware_init_hook / software_init_hook は **--wrap が効かない**。
 *  start.S 自身が同名の weak シンボル（空フック）を定義しており、start.S.obj 内の
 *  参照は「未定義参照」ではないので、リンカの --wrap は介入しない
 *  （ld のマニュアルどおりの挙動。実測でも __wrap_hardware_init_hook は
 *   最終 ELF に現れず、real の方が呼ばれていた）。
 *  ⇒ この 2 つは印字されないのが正常。ここに残してあるのは記録のため。
 */
SEAM_P4_TRACE_WRAP0(hardware_init_hook,             'h')
SEAM_P4_TRACE_WRAP0(software_init_hook,             'w')
SEAM_P4_TRACE_WRAP0(_kernel_target_mprc_initialize, 'm')
SEAM_P4_TRACE_WRAP0(sta_ker,                        'k')

/*
 *  target_initialize は **引数を取る**（PCB *p_my_pcb）。
 *  引数無しで宣言すると a0 を壊したまま real を呼ぶことになるので、
 *  必ず素通しにする。
 */
extern void __real__kernel_target_initialize(void *p_my_pcb);
void __wrap__kernel_target_initialize(void *p_my_pcb);
void
__wrap__kernel_target_initialize(void *p_my_pcb)
{
	seam_p4_trace_putc('t');
	__real__kernel_target_initialize(p_my_pcb);
	seam_p4_trace_putc('T');
}

/*
 *  バリア同期（sta_ker が phase 1〜6 で呼ぶ）。入口 `B<n>` / 出口 `b<n>`。
 *  「どの phase で止まっているか」を 1 文字で切り分けるための梯子。
 */
extern void __real__kernel_barrier_sync(unsigned int phase);
void __wrap__kernel_barrier_sync(unsigned int phase);
void
__wrap__kernel_barrier_sync(unsigned int phase)
{
	seam_p4_trace_putc('B');
	seam_p4_trace_putc((char)('0' + (phase % 10U)));
	__real__kernel_barrier_sync(phase);
	seam_p4_trace_putc('b');
	seam_p4_trace_putc((char)('0' + (phase % 10U)));
}

extern void __real_sio_initialize(intptr_t exinf);
void __wrap_sio_initialize(intptr_t exinf);
void
__wrap_sio_initialize(intptr_t exinf)
{
	seam_p4_trace_putc('s');
	__real_sio_initialize(exinf);
}

extern void __real_target_fput_log(char c);
void __wrap_target_fput_log(char c);
void
__wrap_target_fput_log(char c)
{
	static int first = 0;

	if (first == 0) {
		first = 1;
		seam_p4_trace_putc('L');
	}
	__real_target_fput_log(c);
}
