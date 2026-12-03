/*
 *  m5_ffconf.h — FatFs の設定（本プロジェクト用）
 *
 *  これは **force-include（`-include`）で読ませる**ヘッダである。普通に include しない。
 *
 *  【なぜ force-include なのか】
 *    `ff.h` は `#include "ffconf.h"` を**引用符**で書くので、コンパイラは
 *    **`ff.h` の在るディレクトリ**（= `esp-idf/components/fatfs/src/`）を最初に探す。
 *    ⇒ **`-I` では IDF 版 `ffconf.h` を上書きできない。**
 *    しかも IDF 版は
 *      - `FF_FS_READONLY 0`（書き込み API が生える）
 *      - `FF_FS_REENTRANT 1`（FreeRTOS の `ff_mutex_*` を要求する。本ポートに FreeRTOS は無い）
 *      - 25 箇所の `CONFIG_FATFS_*`（Kconfig 依存）
 *    である。
 *    ⇒ 本ヘッダを**先に**読ませ、**同じ include guard `_FFCONF_DEFINED` を定義**することで
 *      **IDF 版 `ffconf.h` の中身を丸ごと空にする**。
 *
 *  【版ずれの検出器】
 *    `ff.h:31` は `#if FF_DEFINED != FFCONF_DEF` で版を照合する。
 *    ⇒ **submodule の FatFs が上がったら、ここがコンパイルエラーになる**（黙って壊れない）。
 *    現物: `esp-idf/components/fatfs/src/ff.h` の `FF_DEFINED 80286`（R0.15）。
 *
 *  設計の正本: `非公開作業記録/20260731-cores3-sd-fat/DESIGN.md` §2
 */

#ifndef _FFCONF_DEFINED
#define _FFCONF_DEFINED	80286	/* IDF 版 ffconf.h と同じ guard 名（＝あちらを空にする） */

#define FFCONF_DEF	80286	/* ff.h の FF_DEFINED と一致していること */

/*---------------------------------------------------------------------------/
/  Function Configurations
/---------------------------------------------------------------------------*/

/*  既定は**読み出し専用**。書き込み API（f_write/f_mkdir/f_unlink/f_mkfs…）は
 *  **そもそも生成されない** ⇒ それを呼ぶコードは**リンクできない**（沈黙しない）。
 *
 *  **`A1_M5_FAT_WRITE=ON`（→ `M5_FAT_WRITE`）のときだけ 0 にする**
 *  （AC = `非公開作業記録/20260731-cores3-sd-fat/AC-write.md`）。
 *  それでも**書けるのは `disk_write` が武装している間だけ**である
 *  （`m5_fat_write_arm()`。FatFs 側を開けても、下回りが既定で拒否する二段構え）。 */
#if defined(M5_FAT_WRITE)
#define FF_FS_READONLY	0
#else
#define FF_FS_READONLY	1
#endif
#define FF_FS_MINIMIZE	0	/* f_stat/f_opendir/f_readdir を残す（AC の判定 4/5 で要る） */
#define FF_USE_FIND		0
#define FF_USE_MKFS		0	/* フォーマットは**しない**（書き込みを開けても mkfs は開けない） */
#define FF_USE_FASTSEEK	0
#define FF_USE_EXPAND	0
#define FF_USE_CHMOD	0
#define FF_USE_LABEL	0
#define FF_USE_FORWARD	0
#define FF_USE_STRFUNC	0	/* f_gets/f_printf は使わない */
#define FF_PRINT_LLI	0
#define FF_PRINT_FLOAT	0
#define FF_STRF_ENCODE	0

/*---------------------------------------------------------------------------/
/  Namespace and Locale Configurations
/---------------------------------------------------------------------------*/

#define FF_CODE_PAGE	437	/* LFN 0 なので実質使わないが、定義は要る */

/*  LFN（長いファイル名）は使わない＝ **8.3・大文字のみ**。
 *  試験ファイルを HELLO.TXT / PATTERN.BIN / SUB/NESTED.TXT と 8.3 で作ってあるのはこのため。
 *  `hello.txt` のような名前は**実装が正しくても開けない**。 */
#define FF_USE_LFN		0
#define FF_MAX_LFN		255
#define FF_LFN_UNICODE	0
#define FF_LFN_BUF		255
#define FF_SFN_BUF		12
#define FF_FS_RPATH		0	/* 相対パス無し＝f_chdir/f_getcwd を持たない */

/*---------------------------------------------------------------------------/
/  Drive/Volume Configurations
/---------------------------------------------------------------------------*/

#define FF_VOLUMES		1	/* カードは 1 枚 */
#define FF_STR_VOLUME_ID	0
#define FF_VOLUME_STRS		"SD"

/*  MBR 付きのカードなので**パーティションを明示する**。
 *  実測: `sdmbr=OBSERVED_55AA_PRESENT`（DUT 側）／ホスト側で `sda1`（FAT32）。
 *  ⇒ **「FS はセクタ 0 から始まる」と決めつけない。**
 *  `m5_fatfs.c` の `VolToPart[0] = {0, 1}`（物理ドライブ 0・**第 1 パーティション**）。 */
#define FF_MULTI_PARTITION	1

/*  実測 `csd.sector_size = 512`（`非公開作業記録/20260731-cores3-sd-recheck/RESULT.md`）。
 *  固定にしておくと、512 以外のカードは `disk_ioctl` の GET_SECTOR_SIZE で弾ける。 */
#define FF_MIN_SS		512
#define FF_MAX_SS		512
#define FF_LBA64		0
#define FF_MIN_GPT		0x10000000
#define FF_USE_TRIM		0

/*---------------------------------------------------------------------------/
/  System Configurations
/---------------------------------------------------------------------------*/

#define FF_FS_TINY		0	/* ファイルごとに窓を持つ（標準動作） */
#define FF_FS_EXFAT		0	/* カードは FAT32（ホストで実測）。exFAT は要らない */
#define FF_FS_NORTC		1	/* RTC を使わない（READONLY なので get_fattime も要らない） */
#define FF_NORTC_MON	1
#define FF_NORTC_MDAY	1
#define FF_NORTC_YEAR	2026
#define FF_FS_NOFSINFO	0
#define FF_FS_LOCK		0	/* 多重 open の管理はしない（単一タスク・読み出し専用） */

/*  `FF_FS_REENTRANT 0` ＝ **FatFs は自分で排他しない**。
 *  ⇒ **触ってよいのは 1 タスクだけ**という制約を、呼ぶ側（`m5_fat_probe`）が
 *    入口の検査で守る（DESIGN.md §4）。2 タスクから使うなら 1 にして
 *    `ff_mutex_*` を FMP3 のセマフォで実装すること。 */
#define FF_FS_REENTRANT	0
#define FF_FS_TIMEOUT	1000

#endif /* _FFCONF_DEFINED */
