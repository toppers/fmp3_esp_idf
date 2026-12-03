/*
 *  TOPPERS/FMP3 ESP32-P4 移植 — 最小 I2C マスタ（GPIO ビットバン）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

#ifndef P4DISP_I2C_H
#define P4DISP_I2C_H

#include <stdint.h>
#include <stdbool.h>

/*  初期化（SDA/SCL の pin 番号。オープンドレイン＝出力は Low 駆動のみ）  */
void	p4disp_i2c_init(int sda_gpio, int scl_gpio);

/*  1 バイト書込み（レジスタ番地＋値）。true=ACK まで完了  */
bool	p4disp_i2c_write_reg(uint8_t addr7, uint8_t reg, uint8_t val);
/*  1 バイト読出し（レジスタ番地を書いてから読む）。true=成功  */
bool	p4disp_i2c_read_reg(uint8_t addr7, uint8_t reg, uint8_t *out);
/*  16bit 読出し（INA226 等。MSB first）  */
bool	p4disp_i2c_read_reg16(uint8_t addr7, uint8_t reg, uint16_t *out);
/*  アドレスの存在確認（START＋アドレス＋STOP。データは送らない）  */
bool	p4disp_i2c_probe(uint8_t addr7);

/*  診断カウンタ  */
extern volatile uint32_t	p4disp_i2c_n_nack;
extern volatile uint32_t	p4disp_i2c_n_write;
extern volatile uint32_t	p4disp_i2c_n_read;

/*
 *  ============================================================================
 *  【重要】ここから下は **ファイル末尾に足すこと**（2026-08-18・段T6 の実測）
 *  ============================================================================
 *  ESP32-P4 の `app_xip.bin` は esptool `elf2image` が **ELF 全体の sha256** を
 *  `esp_app_desc_t.app_elf_sha256` へ書き込む（段P4G `非公開作業記録/20260818-p4-golden-expansion/
 *  RESULT.md §1-2`）。ELF には DWARF が入っており、**このヘッダの途中に行を挿すと
 *  以降の宣言の `DW_AT_decl_line` が全部ずれる** ⇒ 機械語が 1 バイトも変わっていなくても
 *  golden の sha256 が動く。
 *
 *  実際に踏んだ（段T6・2026-08-18）: 下の宣言をファイルの**途中**（`p4disp_i2c_probe`
 *  の直後）に置いたところ、`seam-p4-tab5-gfx` と `seam-p4-hosted-wifi` の 2 構成が
 *  DIFF になった（`logs/29-matrix-ABORTED-headerdrift.txt`）。**末尾へ移して解消**。
 *  ⇒ **このヘッダへ何かを足すときは末尾に足す。** 途中に足すなら P4 の 2 構成の
 *  golden を更新する覚悟（と帰属の実証）が要る。
 */
#ifdef P4TOUCH_TAB5
/*
 *  汎用の「書いてから読む」（段T6・2026-08-18 新設）。
 *
 *  なぜ要るか: Sitronix ST712x（Tab5 のタッチ）は**レジスタアドレスが 16bit** で、
 *  `S | addr+W | RegH | RegL | Sr | addr+R | data… | P` という形を要求する
 *  （ST7123 Interface Protocol A V01.11 §5.3.2）。上の 3 関数はいずれも
 *  レジスタアドレスを 1 バイトしか送れないので届かない。
 *
 *  なぜ `#ifdef` で囲うか: この関数を無条件に足すと、タッチを建てない構成
 *  （golden 15 構成のうち P4 の 2 本を含む）のバイト列が動きうる。
 *  **プリプロセッサの段階で存在しない**ようにして、「リンカが消してくれるはず」
 *  という当てにならない議論を避ける（判定基準 AC §5-1）。
 *
 *  `wlen=0` なら書かずに読むだけ（レジスタポインタ据え置きの連続読み）。
 *  `rlen=0` なら書くだけ。true = 全バイトが ACK された。
 */
bool	p4disp_i2c_write_read(uint8_t addr7, const uint8_t *wbuf, uint32_t wlen,
							  uint8_t *rbuf, uint32_t rlen);
#endif /* P4TOUCH_TAB5 */

#endif /* P4DISP_I2C_H */
