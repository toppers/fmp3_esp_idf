/*
 *  m5_fatfs.c — FatFs（読み出し専用）を CoreS3 の microSD に載せる
 *
 *  設計の正本: `非公開作業記録/20260731-cores3-sd-fat/DESIGN.md`
 *  前提: `m5_sd_idf_probe()` が先に走り、`sdcardinit` と `sdidfread` が PASS していること
 *    （`非公開作業記録/20260731-cores3-sd-recheck/RESULT.md` で実機確認済み）。
 *
 *  【この TU が持つもの】
 *    (1) FatFs の下回り（diskio）**3 本**。`disk_write` は**定義しない**
 *        （`FF_FS_READONLY=1` では ff.c が参照しない ⇒ 将来 write が混ざれば
 *          **リンクエラー**で気づく。沈黙する no-op を置かない）。
 *    (2) `VolToPart[]`（MBR の第 1 パーティションを**明示**する）。
 *    (3) `m5_fat_probe()` ＝ AC（DESIGN.md §6-2）の 7 判定を採る計装。
 *
 *  【言わないこと】書き込みができるとは言わない（リンクしていない）。
 *  他のカード・他の FS 種別で動くとは言わない（1 枚しか試していない）。
 *  `fopen` が使えるとは言わない（VFS は無い）。
 */

#include <string.h>

#include "ff.h"
#include "diskio.h"
#include "sdmmc_cmd.h"

extern void	m5_log_now(const char *msg);
extern void	m5_log_now_u32(const char *msg, unsigned int v);

/*  `m5_sdcard_idf.c` のアクセサ。未確定なら NULL を返す。 */
extern sdmmc_card_t	*m5_sd_card_get(void);

/*
 *  MBR の**第 1 パーティション**を明示する（DESIGN.md §2）。
 *  `{0, 0}` は「自動探索」だが、それだと**セクタ 0 から FS が始まる場合と区別できない**。
 *  カードは MBR 付き（DUT で `sdmbr=OBSERVED_55AA_PRESENT`、ホストで `sda1`）。
 */
PARTITION VolToPart[FF_VOLUMES] = {
	{0, 1}		/* 物理ドライブ 0 ・ パーティション 1 */
};

/* ------------------------------------------------------------------ diskio */

/*
 *  `disk_initialize` はカードを**触らない**。
 *  【なぜか】初期化は `m5_sd_idf_probe()` が既に済ませており、ここで `sdmmc_card_init` を
 *  もう一度撃つと、**成功した状態を自分で壊しかねない**（M5GFX の autodetect と同居しているバス）。
 *  ⇒ ここは「使える状態か」を**報告するだけ**にする。
 */
DSTATUS
disk_status(BYTE pdrv)
{
	if (pdrv != 0U) {
		return STA_NOINIT;	/* 1 ボリュームしか無い。黙って 0 番として扱わない */
	}
	return (m5_sd_card_get() != 0) ? (DSTATUS) 0 : STA_NOINIT;
}

DSTATUS
disk_initialize(BYTE pdrv)
{
	return disk_status(pdrv);
}

DRESULT
disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
	sdmmc_card_t	*card = m5_sd_card_get();
	esp_err_t		rc;

	if (pdrv != 0U) {
		return RES_PARERR;
	}
	if (card == 0) {
		return RES_NOTRDY;
	}
	if (count == 0U) {
		return RES_PARERR;
	}
	rc = sdmmc_read_sectors(card, buff, (size_t) sector, (size_t) count);
	return (rc == ESP_OK) ? RES_OK : RES_ERROR;
}

#if defined(M5_FAT_WRITE)
/*
 *  ============================================================================
 *  書き込み（`A1_M5_FAT_WRITE=ON` のときだけ存在する）
 *
 *  AC = `非公開作業記録/20260731-cores3-sd-fat/AC-write.md`。
 *
 *  **二段構え**にしてある:
 *    (1) `FF_FS_READONLY=0`（FatFs 側の API が生える）
 *    (2) **`disk_write` は既定で拒否**（`RES_WRPRT`）。`m5_fat_write_arm(1)` で
 *        **明示的に武装した間だけ**通す。
 *  ⇒ 将来 別経路が誤って `f_write` を呼んでも、**武装していなければカードは変わらない。**
 *  拒否は**数える**（`m5_fat_wrprt_count`）。黙って弾かない。
 *  ============================================================================
 */
static int	m5_fat_write_armed = 0;
volatile unsigned int	m5_fat_wrprt_count = 0U;

void	m5_fat_write_arm(int on);
void
m5_fat_write_arm(int on)
{
	m5_fat_write_armed = (on != 0) ? 1 : 0;
}

DRESULT
disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
	sdmmc_card_t	*card = m5_sd_card_get();
	esp_err_t		rc;

	if (pdrv != 0U) {
		return RES_PARERR;
	}
	if (m5_fat_write_armed == 0) {
		/*  武装していない＝**カードを変えない**。数えて返す（沈黙しない）  */
		m5_fat_wrprt_count++;
		return RES_WRPRT;
	}
	if (card == 0) {
		return RES_NOTRDY;
	}
	if (count == 0U) {
		return RES_PARERR;
	}
	rc = sdmmc_write_sectors(card, buff, (size_t) sector, (size_t) count);
	return (rc == ESP_OK) ? RES_OK : RES_ERROR;
}
#endif /* M5_FAT_WRITE */

DRESULT
disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
	sdmmc_card_t	*card = m5_sd_card_get();

	if (pdrv != 0U) {
		return RES_PARERR;
	}
	if (card == 0) {
		return RES_NOTRDY;
	}
	switch (cmd) {
	case CTRL_SYNC:
		return RES_OK;			/* 読み出し専用なので同期すべき書き込みが無い */
	case GET_SECTOR_COUNT:
		*(LBA_t *) buff = (LBA_t) card->csd.capacity;
		return RES_OK;
	case GET_SECTOR_SIZE:
		/*  512 以外はここで弾く（`FF_MIN_SS/FF_MAX_SS` を 512 に固定しているため）  */
		if (card->csd.sector_size != 512) {
			return RES_ERROR;
		}
		*(WORD *) buff = (WORD) card->csd.sector_size;
		return RES_OK;
	case GET_BLOCK_SIZE:
		*(DWORD *) buff = 1U;		/* 消去ブロック単位は使わない（読み出し専用） */
		return RES_OK;
	default:
		return RES_PARERR;
	}
}

/* --------------------------------------------------------------- AC の計装 */

/*  期待バイト列（`make-testfiles.py` が生成したものと**同一**であること）  */
static const char	m5_fat_hello_exp[] = "FMP3 CoreS3 microSD read test 2026-07-31\n";
#define M5_FAT_HELLO_LEN	41U		/* sizeof-1。数字でも書いて食い違いを検出する */

static const char	m5_fat_nested_exp[] = "nested file under SUB\n";
#define M5_FAT_NESTED_LEN	22U

#define M5_FAT_PATTERN_LEN	65536U
#define M5_FAT_PATTERN_SECTS	128U

static FATFS	m5_fatfs_obj;			/* 動的確保しない */
static FIL		m5_fatfs_file;
static BYTE		m5_fat_buf[512] __attribute__((aligned(4)));

/*  DESIGN.md §4: FatFs を触るのは 1 タスクだけ。黙って通さず、数える。  */
static int	m5_fat_inside = 0;
volatile unsigned int	m5_fat_reentry_count = 0U;

/*
 *  PATTERN.BIN の 1 セクタが期待どおりか。
 *  先頭 14 バイトが "SECT=%08d\n"、残りは (s*131 + i*7 + 3) & 0xFF。
 *  **セクタ番号 s に依存する**ので、1 セクタずれた読み・詰まった読みが必ず落ちる。
 */
static int
m5_fat_pattern_sector_ok(const BYTE *p, unsigned int s)
{
	char		head[16];
	unsigned int	i;
	unsigned int	hl;

	/*  "SECT=%08d\n" を自前で組む（printf 系に依存しない）  */
	head[0] = 'S'; head[1] = 'E'; head[2] = 'C'; head[3] = 'T'; head[4] = '=';
	for (i = 0U; i < 8U; i++) {
		unsigned int	div = 1U;
		unsigned int	k;

		for (k = 0U; k < (7U - i); k++) {
			div *= 10U;
		}
		head[5U + i] = (char) ('0' + ((s / div) % 10U));
	}
	head[13] = '\n';
	hl = 14U;

	for (i = 0U; i < hl; i++) {
		if ((char) p[i] != head[i]) {
			return 0;
		}
	}
	for (i = hl; i < 512U; i++) {
		BYTE	want = (BYTE) (((s * 131U) + ((i - hl) * 7U) + 3U) & 0xFFU);

		if (p[i] != want) {
			return 0;
		}
	}
	return 1;
}

void	m5_fat_probe(void);
void
m5_fat_probe(void)
{
	FRESULT	fr;
	UINT	br;
	int		ok;

	if (m5_fat_inside != 0) {
		/*  単一タスク制約が破れている。黙って return しない（数える＋言う）  */
		m5_fat_reentry_count++;
		m5_log_now("[FAT] 再入を検出した（FF_FS_REENTRANT=0 なのに 2 つ目が入った）。"
				   "この run の FAT 判定は信用しないこと");
		return;
	}
	m5_fat_inside = 1;

	m5_log_now("==== [FAT] FatFs（読み出し専用）で microSD を読む ====");
	m5_log_now("[FAT] 書き込み API はリンクしていない（FF_FS_READONLY=1）"
			   "＝この経路でカードの中身は変わらない");

	if (m5_sd_card_get() == 0) {
		m5_log_now("[FAT] VERDICT fatmount=INCONCLUSIVE_NO_CARD "
				   "(sdcardinit が PASS していない。FatFs の戻り値ではなく我々の層で止めた)");
		m5_fat_inside = 0;
		return;
	}

	/* ---- 判定 1: f_mount ---- */
	fr = f_mount(&m5_fatfs_obj, "", 1 /* 即マウント（遅延させない＝ここで失敗が分かる） */);
	m5_log_now_u32("[FAT] f_mount() の戻り値（0=FR_OK）=", (unsigned int) fr);
	if (fr != FR_OK) {
		m5_log_now("[FAT] VERDICT fatmount=FAIL "
				   "(FR_NO_FILESYSTEM=13 なら**パーティションの取り違え**を疑う"
				   "（VolToPart[0]={0,1}）。FR_NOT_READY=3 なら diskio 側)");
		m5_fat_inside = 0;
		return;
	}
	m5_log_now_u32("[FAT] FAT 種別（3=FAT32・2=FAT16・1=FAT12）=",
				   (unsigned int) m5_fatfs_obj.fs_type);
	m5_log_now_u32("[FAT]   クラスタ長（セクタ数）=", (unsigned int) m5_fatfs_obj.csize);
	m5_log_now_u32("[FAT]   総クラスタ数=", (unsigned int) m5_fatfs_obj.n_fatent - 2U);
	if (m5_fatfs_obj.fs_type == FS_FAT32) {
		m5_log_now("[FAT] VERDICT fatmount=PASS_FAT32 "
				   "(マウントできて種別も期待どおり。これは「ファイルが読める」ではない)");
	}
	else {
		m5_log_now("[FAT] VERDICT fatmount=PASS_OTHER_FSTYPE "
				   "(マウントはできたが FAT32 ではない。カードを確かめること)");
	}

	/* ---- 判定 2: HELLO.TXT（1 セクタ内で完結する小さいファイル） ---- */
	fr = f_open(&m5_fatfs_file, "HELLO.TXT", FA_READ);
	if (fr != FR_OK) {
		m5_log_now_u32("[FAT] VERDICT fathello=FAIL_OPEN 戻り値=", (unsigned int) fr);
	}
	else {
		DWORD	sz = f_size(&m5_fatfs_file);

		m5_log_now_u32("[FAT] HELLO.TXT のサイズ（41 期待）=", (unsigned int) sz);
		memset(m5_fat_buf, 0, sizeof(m5_fat_buf));
		fr = f_read(&m5_fatfs_file, m5_fat_buf, sizeof(m5_fat_buf), &br);
		m5_log_now_u32("[FAT]   f_read の戻り値=", (unsigned int) fr);
		m5_log_now_u32("[FAT]   読めたバイト数=", (unsigned int) br);
		ok = (fr == FR_OK) && (sz == M5_FAT_HELLO_LEN) && (br == M5_FAT_HELLO_LEN)
			 && (memcmp(m5_fat_buf, m5_fat_hello_exp, M5_FAT_HELLO_LEN) == 0);
		if (ok) {
			m5_log_now("[FAT] VERDICT fathello=PASS_EXACT_MATCH "
					   "(サイズも中身も期待と一致。中身が既知のファイルなので"
					   "「読めたつもり」にならない)");
		}
		else {
			m5_log_now("[FAT] VERDICT fathello=FAIL_CONTENT_MISMATCH "
					   "(サイズか中身が違う。上の 3 つの数字を見ること)");
		}
		(void) f_close(&m5_fatfs_file);

		/* ---- 判定 7（NC）: 比較器そのものの positive control ---- */
		{
			BYTE	tampered[8];

			memcpy(tampered, m5_fat_buf, sizeof(tampered));
			tampered[0] = (BYTE) (tampered[0] ^ 0x01U);	/* 1 バイトだけ変える */
			if (memcmp(tampered, m5_fat_hello_exp, sizeof(tampered)) != 0) {
				m5_log_now("[FAT] VERDICT fatcmpnc=PASS_DETECTS_DIFF "
						   "(1 バイト変えたら不一致になった＝**比較器は差を検出できる**。"
						   "これが無いと上の PASS は always-pass と区別できない)");
			}
			else {
				m5_log_now("[FAT] VERDICT fatcmpnc=FAIL_COMPARATOR_BLIND "
						   "(比較器が差を見落とした＝**上の判定はすべて無効**)");
			}
		}
	}

	/* ---- 判定 3: PATTERN.BIN（複数セクタ・クラスタ跨ぎ・番地依存） ---- */
	fr = f_open(&m5_fatfs_file, "PATTERN.BIN", FA_READ);
	if (fr != FR_OK) {
		m5_log_now_u32("[FAT] VERDICT fatpattern=FAIL_OPEN 戻り値=", (unsigned int) fr);
	}
	else {
		DWORD			sz = f_size(&m5_fatfs_file);
		unsigned int	s;
		unsigned int	bad = 0U;
		unsigned int	first_bad = 0xFFFFFFFFU;
		unsigned int	total = 0U;

		m5_log_now_u32("[FAT] PATTERN.BIN のサイズ（65536 期待）=", (unsigned int) sz);
		for (s = 0U; s < M5_FAT_PATTERN_SECTS; s++) {
			fr = f_read(&m5_fatfs_file, m5_fat_buf, 512U, &br);
			if ((fr != FR_OK) || (br != 512U)) {
				m5_log_now_u32("[FAT]   途中で読めなくなった セクタ=", s);
				break;
			}
			total += br;
			if (m5_fat_pattern_sector_ok(m5_fat_buf, s) == 0) {
				bad++;
				if (first_bad == 0xFFFFFFFFU) {
					first_bad = s;
					/*  最初に壊れたセクタの「自分が何番だと言っているか」を出す
					 *  ＝ **1 セクタずれ**なら期待 s に対して s±1 が読める  */
					m5_log_now_u32("[FAT]   最初に食い違ったセクタ番号（期待）=", s);
					m5_log_now_u32("[FAT]   そこに書かれていた SECT の 1 桁目（'0'=0x30）=",
								   (unsigned int) m5_fat_buf[12]);
				}
			}
		}
		m5_log_now_u32("[FAT] 読めた合計バイト数（65536 期待）=", total);
		m5_log_now_u32("[FAT] 食い違ったセクタ数（0 期待）=", bad);
		if ((sz == M5_FAT_PATTERN_LEN) && (total == M5_FAT_PATTERN_LEN) && (bad == 0U)) {
			m5_log_now("[FAT] VERDICT fatpattern=PASS_ADDRESSED_128_SECTORS "
					   "(128 セクタすべてが**自分の番号どおり**だった＝"
					   "クラスタ鎖をたどれており、**番地を無視した読みではない**。"
					   "2026-07-26 の事故（詰まった読み）を直接否定する判定)");
		}
		else {
			m5_log_now("[FAT] VERDICT fatpattern=FAIL_ADDRESSING "
					   "(サイズか内容か順序が違う。上の 3 つの数字を見ること)");
		}
		(void) f_close(&m5_fatfs_file);
	}

	/* ---- 判定 4: SUB/NESTED.TXT（サブディレクトリ） ---- */
	fr = f_open(&m5_fatfs_file, "SUB/NESTED.TXT", FA_READ);
	if (fr != FR_OK) {
		m5_log_now_u32("[FAT] VERDICT fatsub=FAIL_OPEN 戻り値=", (unsigned int) fr);
	}
	else {
		memset(m5_fat_buf, 0, sizeof(m5_fat_buf));
		fr = f_read(&m5_fatfs_file, m5_fat_buf, sizeof(m5_fat_buf), &br);
		ok = (fr == FR_OK) && (br == M5_FAT_NESTED_LEN)
			 && (memcmp(m5_fat_buf, m5_fat_nested_exp, M5_FAT_NESTED_LEN) == 0);
		m5_log_now_u32("[FAT] SUB/NESTED.TXT で読めたバイト数（22 期待）=", (unsigned int) br);
		m5_log_now(ok ? "[FAT] VERDICT fatsub=PASS_EXACT_MATCH "
					    "(サブディレクトリをたどれて中身も一致)"
					  : "[FAT] VERDICT fatsub=FAIL_CONTENT_MISMATCH");
		(void) f_close(&m5_fatfs_file);
	}

	/* ---- 判定 5: ルートの列挙 ---- */
	{
		/*  型名は `DIR` ではなく **`FF_DIR`**（ESP-IDF 版 FatFs は POSIX の `DIR` と
		 *  ぶつからないよう改名している。上流そのままの名前だと思い込まない）  */
		FF_DIR	dir;
		FILINFO	fno;
		int		f_hello = 0, f_pattern = 0, f_foo = 0, f_nihao = 0, f_sub = 0;
		unsigned int	n = 0U;

		fr = f_opendir(&dir, "");
		if (fr != FR_OK) {
			m5_log_now_u32("[FAT] VERDICT fatdir=FAIL_OPENDIR 戻り値=", (unsigned int) fr);
		}
		else {
			for (;;) {
				fr = f_readdir(&dir, &fno);
				if ((fr != FR_OK) || (fno.fname[0] == 0)) {
					break;
				}
				n++;
				if (strcmp(fno.fname, "HELLO.TXT") == 0)   { f_hello = 1; }
				if (strcmp(fno.fname, "PATTERN.BIN") == 0) { f_pattern = 1; }
				if (strcmp(fno.fname, "FOO.TXT") == 0)     { f_foo = 1; }
				if (strcmp(fno.fname, "NIHAO.TXT") == 0)   { f_nihao = 1; }
				if (strcmp(fno.fname, "SUB") == 0)         { f_sub = 1; }
			}
			(void) f_closedir(&dir);
			m5_log_now_u32("[FAT] ルートの項目数=", n);
			m5_log_now_u32("[FAT]   HELLO/PATTERN/SUB のビット（0x07 期待）=",
						   (unsigned int) ((f_hello << 0) | (f_pattern << 1) | (f_sub << 2)));
			/*
			 *  2026-07-31 修正（別カードで判定が落ちた欠陥）:
			 *  以前は `FOO.TXT`/`NIHAO.TXT` も **PASS の条件に含めていた**。
			 *  しかしこの 2 つは **16 GB カードに元から入っていたユーザのファイル**であって、
			 *    **我々が置いたものではない** ⇒ 別のカードでは当然存在せず、
			 *    **コードが正しくても FAIL する**（実際 8 GB で落ちた）。
			 *  ⇒ **判定は「我々が置いた 3 つ」だけ**にし、他人のファイルは **OBSERVE** に落とす。
			 */
			m5_log_now_u32("[FAT]   （OBSERVE）FOO/NIHAO のビット＝カード固有＝判定に使わない=",
						   (unsigned int) ((f_foo << 0) | (f_nihao << 1)));
			if (f_hello && f_pattern && f_sub) {
				m5_log_now("[FAT] VERDICT fatdir=PASS_OURS_PRESENT "
						   "(**我々が置いた 3 つ**が列挙に現れた。"
						   "カード固有のファイルは判定に含めない)");
			}
			else {
				m5_log_now("[FAT] VERDICT fatdir=FAIL_MISSING_ENTRY "
						   "(上のビットで**どれが見えなかったか**が分かる)");
			}
		}
	}

	/* ---- 判定 6（NC）: 存在しないファイル ---- */
	fr = f_open(&m5_fatfs_file, "NOSUCH.TXT", FA_READ);
	if (fr == FR_NO_FILE) {
		m5_log_now("[FAT] VERDICT fatnc=PASS_NO_FILE "
				   "(存在しないファイルは FR_NO_FILE で落ちた＝"
				   "**開けたことに意味がある**（何でも開けるわけではない）)");
	}
	else {
		m5_log_now_u32("[FAT] VERDICT fatnc=FAIL_UNEXPECTED 戻り値=", (unsigned int) fr);
		if (fr == FR_OK) {
			m5_log_now("[FAT]   存在しないはずのファイルが開けた＝"
					   "**上の PASS はすべて信用できない**");
			(void) f_close(&m5_fatfs_file);
		}
	}

	(void) f_mount(0, "", 0);	/* アンマウント（読み出し専用なので書き戻しは無い） */
	m5_log_now("==== [FAT] END ====");
	m5_fat_inside = 0;
}

#if defined(M5_FAT_WRITE)
/*
 *  ============================================================================
 *  書き込みの AC（`非公開作業記録/20260731-cores3-sd-fat/AC-write.md` の判定 1〜8）
 *
 *  触ってよいのは **`/FMP3WR.TXT` と `/FMP3BIG.BIN` の 2 つだけ**。
 *  対照（`HELLO.TXT`・`PATTERN.BIN`・`SUB/NESTED.TXT`）は**読むだけ**で、
 *    **書き込み後に壊れていないことを判定 5 で確かめる**（本 AC の中心）。
 *  ============================================================================
 */
#define M5_FAT_WR_NAME		"FMP3WR.TXT"
#define M5_FAT_BIG_NAME		"FMP3BIG.BIN"
#define M5_FAT_BIG_SECTS	192U			/* 96 KiB ＝ 32 KiB クラスタ × 3 */
#define M5_FAT_BIG_LEN		(M5_FAT_BIG_SECTS * 512U)

/*  `m5_fat_pattern_sector_ok()` と**同じ式**で 1 セクタ作る（生成と検査を別々に書かない）  */
static void
m5_fat_pattern_sector_make(BYTE *p, unsigned int s)
{
	unsigned int	i;

	p[0] = 'S'; p[1] = 'E'; p[2] = 'C'; p[3] = 'T'; p[4] = '=';
	for (i = 0U; i < 8U; i++) {
		unsigned int	div = 1U;
		unsigned int	k;

		for (k = 0U; k < (7U - i); k++) {
			div *= 10U;
		}
		p[5U + i] = (BYTE) ('0' + ((s / div) % 10U));
	}
	p[13] = '\n';
	for (i = 14U; i < 512U; i++) {
		p[i] = (BYTE) (((s * 131U) + ((i - 14U) * 7U) + 3U) & 0xFFU);
	}
}

/*  対照ファイルが無事か（判定 5）。1 = 無事  */
static int
m5_fat_controls_intact(void)
{
	FRESULT	fr;
	UINT	br;
	unsigned int	s;
	int		ok = 1;

	fr = f_open(&m5_fatfs_file, "HELLO.TXT", FA_READ);
	if (fr != FR_OK) { return 0; }
	memset(m5_fat_buf, 0, sizeof(m5_fat_buf));
	fr = f_read(&m5_fatfs_file, m5_fat_buf, sizeof(m5_fat_buf), &br);
	if ((fr != FR_OK) || (br != M5_FAT_HELLO_LEN)
		|| (memcmp(m5_fat_buf, m5_fat_hello_exp, M5_FAT_HELLO_LEN) != 0)) {
		ok = 0;
	}
	(void) f_close(&m5_fatfs_file);

	fr = f_open(&m5_fatfs_file, "PATTERN.BIN", FA_READ);
	if (fr != FR_OK) { return 0; }
	for (s = 0U; s < M5_FAT_PATTERN_SECTS; s++) {
		fr = f_read(&m5_fatfs_file, m5_fat_buf, 512U, &br);
		if ((fr != FR_OK) || (br != 512U) || (m5_fat_pattern_sector_ok(m5_fat_buf, s) == 0)) {
			ok = 0;
			break;
		}
	}
	(void) f_close(&m5_fatfs_file);

	fr = f_open(&m5_fatfs_file, "SUB/NESTED.TXT", FA_READ);
	if (fr != FR_OK) { return 0; }
	memset(m5_fat_buf, 0, sizeof(m5_fat_buf));
	fr = f_read(&m5_fatfs_file, m5_fat_buf, sizeof(m5_fat_buf), &br);
	if ((fr != FR_OK) || (br != M5_FAT_NESTED_LEN)
		|| (memcmp(m5_fat_buf, m5_fat_nested_exp, M5_FAT_NESTED_LEN) != 0)) {
		ok = 0;
	}
	(void) f_close(&m5_fatfs_file);
	return ok;
}

/*
 *  対照が無傷かを**外から**問えるようにする（`m5_sd_log.c` / ログ run が使う）。
 *  マウント済みであることが前提（呼ぶ側が保証する）。
 */
/*  C++ から型を持ち込まずに「カードが使えるか」を問うための薄い口  */
void	*m5_sd_card_get_pub(void);
void *
m5_sd_card_get_pub(void)
{
	return (void *) m5_sd_card_get();
}

int	m5_fat_controls_ok(void);
int
m5_fat_controls_ok(void)
{
	return m5_fat_controls_intact();
}

/*
 *  AC-write.md の**判定 8**（後始末）: 自分が作った 2 ファイルだけを消す。
 *  消す対象は**定数 2 本**（引数で受け取らない＝取り違えようがない）。
 *  戻り値: 1=両方消えた（`f_stat` が `FR_NO_FILE`）/ 0=消えていない
 */
int	m5_fat_cleanup_write_tests(void);
int
m5_fat_cleanup_write_tests(void)
{
	FILINFO	fno;
	int		ok = 1;

	m5_fat_write_arm(1);
	(void) f_unlink(M5_FAT_WR_NAME);
	(void) f_unlink(M5_FAT_BIG_NAME);
	m5_fat_write_arm(0);

	if (f_stat(M5_FAT_WR_NAME, &fno) != FR_NO_FILE) {
		ok = 0;
	}
	if (f_stat(M5_FAT_BIG_NAME, &fno) != FR_NO_FILE) {
		ok = 0;
	}
	return ok;
}

void	m5_fat_write_probe(void);
void
m5_fat_write_probe(void)
{
	FRESULT	fr;
	UINT	bw, br;
	DWORD	fre_clust_before = 0U, fre_clust_after = 0U;
	FATFS	*fsp;
	unsigned int	s;
	int		ok;

	if (m5_fat_inside != 0) {
		m5_fat_reentry_count++;
		m5_log_now("[FATW] 再入を検出した。この run の判定は信用しない");
		return;
	}
	m5_fat_inside = 1;

	m5_log_now("==== [FATW] microSD へ**書き込む**（AC-write.md）====");
	m5_log_now("[FATW] 触るのは FMP3WR.TXT と FMP3BIG.BIN の 2 つだけ。"
			   "対照（HELLO/PATTERN/SUB）は読むだけで、後で壊れていないことを確かめる");

	if (m5_sd_card_get() == 0) {
		m5_log_now("[FATW] VERDICT fatwrsmall=INCONCLUSIVE_NO_CARD");
		m5_fat_inside = 0;
		return;
	}
	fr = f_mount(&m5_fatfs_obj, "", 1);
	if (fr != FR_OK) {
		m5_log_now_u32("[FATW] VERDICT fatwrsmall=INCONCLUSIVE_NO_MOUNT 戻り値=", (unsigned int) fr);
		m5_fat_inside = 0;
		return;
	}

	/* ---- G-4: 空きがあることを先に見る（満杯のカードで試さない） ---- */
	fr = f_getfree("", &fre_clust_before, &fsp);
	m5_log_now_u32("[FATW] 空きクラスタ（書く前）=", (unsigned int) fre_clust_before);
	m5_log_now_u32("[FATW]   クラスタ長（セクタ）=", (unsigned int) m5_fatfs_obj.csize);
	if ((fr != FR_OK) || ((fre_clust_before * m5_fatfs_obj.csize) < (2U * 1024U))) {
		m5_log_now("[FATW] 中止: 空きが 1 MiB 未満（AC §3 G-4）。**何も書いていない**");
		(void) f_mount(0, "", 0);
		m5_fat_inside = 0;
		return;
	}

	/* ---- 判定 7（NC2）: 武装前に disk_write が拒否すること ---- */
	{
		DRESULT	dr;
		unsigned int	before = m5_fat_wrprt_count;

		/*  対象セクタは**容量の外**にしてある。万一ガードが壊れていても
		 *  「データを壊す」のではなく「下位層がエラーを返す」で済むようにするため。 */
		memset(m5_fat_buf, 0xA5, sizeof(m5_fat_buf));
		dr = disk_write(0, m5_fat_buf, (LBA_t) (m5_sd_card_get()->csd.capacity + 1U), 1U);
		if ((dr == RES_WRPRT) && (m5_fat_wrprt_count == (before + 1U))) {
			m5_log_now("[FATW] VERDICT fatwrnc2=PASS_WRPRT_WHEN_DISARMED "
					   "(武装していない disk_write は拒否され、回数も増えた＝"
					   "**別経路が誤って書いてもカードは変わらない**)");
		}
		else {
			m5_log_now_u32("[FATW] VERDICT fatwrnc2=FAIL_GUARD_BROKEN 戻り値=", (unsigned int) dr);
			m5_log_now("[FATW] ガードが効いていない ⇒ **以後の書き込みを行わない**（AC §6）");
			(void) f_mount(0, "", 0);
			m5_fat_inside = 0;
			return;
		}
	}

	m5_fat_write_arm(1);		/* ここから武装 */
	m5_log_now("[FATW] disk_write を武装した（ここからカードが変わり得る）");

	/* ---- 判定 1: 小さいファイル ---- */
	(void) f_unlink(M5_FAT_WR_NAME);		/* 自分が作った名前だけ消す（冪等にする） */
	fr = f_open(&m5_fatfs_file, M5_FAT_WR_NAME, FA_WRITE | FA_CREATE_ALWAYS);
	if (fr != FR_OK) {
		m5_log_now_u32("[FATW] VERDICT fatwrsmall=FAIL_OPEN 戻り値=", (unsigned int) fr);
	}
	else {
		fr = f_write(&m5_fatfs_file, m5_fat_hello_exp, M5_FAT_HELLO_LEN, &bw);
		m5_log_now_u32("[FATW] f_write の戻り値=", (unsigned int) fr);
		m5_log_now_u32("[FATW]   書けたバイト数（41 期待）=", (unsigned int) bw);
		(void) f_close(&m5_fatfs_file);

		memset(m5_fat_buf, 0, sizeof(m5_fat_buf));
		fr = f_open(&m5_fatfs_file, M5_FAT_WR_NAME, FA_READ);
		ok = 0;
		if (fr == FR_OK) {
			DWORD	sz = f_size(&m5_fatfs_file);

			fr = f_read(&m5_fatfs_file, m5_fat_buf, sizeof(m5_fat_buf), &br);
			ok = (fr == FR_OK) && (sz == M5_FAT_HELLO_LEN) && (br == M5_FAT_HELLO_LEN)
				 && (memcmp(m5_fat_buf, m5_fat_hello_exp, M5_FAT_HELLO_LEN) == 0);
			m5_log_now_u32("[FATW]   開き直したサイズ（41 期待）=", (unsigned int) sz);
			(void) f_close(&m5_fatfs_file);
		}
		m5_log_now(ok ? "[FATW] VERDICT fatwrsmall=PASS_WRITE_READBACK "
						"(書いて閉じて開き直して一致。ただし**再マウント後**は判定 3 で見る)"
					  : "[FATW] VERDICT fatwrsmall=FAIL_MISMATCH");

		/* ---- 判定 6（NC1）: 読み専用で開いたファイルへの書き込み ---- */
		fr = f_open(&m5_fatfs_file, M5_FAT_WR_NAME, FA_READ);
		if (fr == FR_OK) {
			fr = f_write(&m5_fatfs_file, m5_fat_hello_exp, 4U, &bw);
			if (fr == FR_DENIED) {
				m5_log_now("[FATW] VERDICT fatwrnc1=PASS_DENIED "
						   "(FA_READ で開いたファイルへは書けない＝**何でも書けるわけではない**)");
			}
			else {
				m5_log_now_u32("[FATW] VERDICT fatwrnc1=FAIL_UNEXPECTED 戻り値=", (unsigned int) fr);
			}
			(void) f_close(&m5_fatfs_file);
		}
	}

	/* ---- 判定 2: クラスタ鎖が伸びる大きさ（96 KiB） ---- */
	(void) f_unlink(M5_FAT_BIG_NAME);
	fr = f_open(&m5_fatfs_file, M5_FAT_BIG_NAME, FA_WRITE | FA_CREATE_ALWAYS);
	if (fr != FR_OK) {
		m5_log_now_u32("[FATW] VERDICT fatwrbig=FAIL_OPEN 戻り値=", (unsigned int) fr);
	}
	else {
		unsigned int	written = 0U;

		for (s = 0U; s < M5_FAT_BIG_SECTS; s++) {
			m5_fat_pattern_sector_make(m5_fat_buf, s);
			fr = f_write(&m5_fatfs_file, m5_fat_buf, 512U, &bw);
			if ((fr != FR_OK) || (bw != 512U)) {
				m5_log_now_u32("[FATW]   書けなくなったセクタ=", s);
				break;			/* AC §6-4: 再試行しない */
			}
			written += bw;
		}
		(void) f_close(&m5_fatfs_file);
		m5_log_now_u32("[FATW] 書けた合計バイト数（98304 期待）=", written);

		/*  読み返して**番地依存**を確かめる（自分が書いた順に並んでいるか）  */
		fr = f_open(&m5_fatfs_file, M5_FAT_BIG_NAME, FA_READ);
		if (fr != FR_OK) {
			m5_log_now_u32("[FATW] VERDICT fatwrbig=FAIL_REOPEN 戻り値=", (unsigned int) fr);
		}
		else {
			unsigned int	bad = 0U;
			DWORD			sz = f_size(&m5_fatfs_file);

			for (s = 0U; s < M5_FAT_BIG_SECTS; s++) {
				fr = f_read(&m5_fatfs_file, m5_fat_buf, 512U, &br);
				if ((fr != FR_OK) || (br != 512U)) {
					bad++;
					break;
				}
				if (m5_fat_pattern_sector_ok(m5_fat_buf, s) == 0) {
					bad++;
					if (bad == 1U) {
						m5_log_now_u32("[FATW]   最初に食い違ったセクタ=", s);
					}
				}
			}
			m5_log_now_u32("[FATW] 読み返したサイズ（98304 期待）=", (unsigned int) sz);
			m5_log_now_u32("[FATW] 食い違ったセクタ数（0 期待）=", bad);
			(void) f_close(&m5_fatfs_file);
			if ((written == M5_FAT_BIG_LEN) && (sz == M5_FAT_BIG_LEN) && (bad == 0U)) {
				/*  2026-07-31: 文言から「32 KiB クラスタ 3 個分」を外した——
				 *  **クラスタ長はカードで変わる**（16 GB=32 KiB / 8 GB=4 KiB を実測）。 */
				m5_log_now("[FATW] VERDICT fatwrbig=PASS_192_SECTORS_ADDRESSED "
						   "(96 KiB を書いて**セクタ番号どおりに読み返せた**＝"
						   "クラスタ鎖を伸ばせている。何クラスタ分かはカードによる)");
			}
			else {
				m5_log_now("[FATW] VERDICT fatwrbig=FAIL");
			}
		}
	}

	/* ---- 判定 4: 空きが減ったか ---- */
	fr = f_getfree("", &fre_clust_after, &fsp);
	m5_log_now_u32("[FATW] 空きクラスタ（書いた後）=", (unsigned int) fre_clust_after);
	if ((fr == FR_OK) && (fre_clust_after < fre_clust_before)) {
		m5_log_now_u32("[FATW] VERDICT fatwrfree=PASS_DECREASED 減った数=",
					   (unsigned int) (fre_clust_before - fre_clust_after));
	}
	else {
		m5_log_now("[FATW] VERDICT fatwrfree=FAIL_NOT_DECREASED "
				   "(空きが減っていない＝FAT が更新されていない疑い)");
	}

	m5_fat_write_arm(0);		/* 武装解除（以後はカードを変えない） */
	m5_log_now("[FATW] 武装を解除した");

	/* ---- 判定 3: アンマウント → 再マウントしても残っているか ---- */
	(void) f_mount(0, "", 0);
	fr = f_mount(&m5_fatfs_obj, "", 1);
	if (fr != FR_OK) {
		m5_log_now_u32("[FATW] VERDICT fatwrremount=FAIL_REMOUNT 戻り値=", (unsigned int) fr);
	}
	else {
		memset(m5_fat_buf, 0, sizeof(m5_fat_buf));
		fr = f_open(&m5_fatfs_file, M5_FAT_WR_NAME, FA_READ);
		ok = 0;
		if (fr == FR_OK) {
			fr = f_read(&m5_fatfs_file, m5_fat_buf, sizeof(m5_fat_buf), &br);
			ok = (fr == FR_OK) && (br == M5_FAT_HELLO_LEN)
				 && (memcmp(m5_fat_buf, m5_fat_hello_exp, M5_FAT_HELLO_LEN) == 0);
			(void) f_close(&m5_fatfs_file);
		}
		m5_log_now(ok ? "[FATW] VERDICT fatwrremount=PASS_PERSISTED "
						"(再マウント後も同じ内容＝**FAT とディレクトリが本当に更新されている**。"
						"キャッシュ越しに自分の書いた値を見ていたのではない)"
					  : "[FATW] VERDICT fatwrremount=FAIL_NOT_PERSISTED");
	}

	/* ---- 判定 5（本 AC の中心）: 対照が壊れていないか ---- */
	if (m5_fat_controls_intact() != 0) {
		m5_log_now("[FATW] VERDICT fatwrsafe=PASS_CONTROLS_INTACT "
				   "(HELLO.TXT・PATTERN.BIN・SUB/NESTED.TXT は 1 バイトも変わっていない)");
	}
	else {
		m5_log_now("[FATW] VERDICT fatwrsafe=FAIL_CONTROLS_DAMAGED "
				   "(対照が壊れた。AC §6-2 により**以後の書き込みを行わない**)");
	}

	/* ---- 判定 8: 後始末（ホスト側の独立検証を先にやるので既定では消さない） ---- */
#if defined(M5_FAT_KEEP)
	m5_log_now("[FATW] VERDICT fatunlink=SKIPPED_BY_KEEP "
			   "(M5_FAT_KEEP=ON。ホスト（Linux vfat）で独立に検証するため残す。AC §5)");
#else
	{
		FILINFO	fno;

		(void) f_mount(0, "", 0);
		(void) f_mount(&m5_fatfs_obj, "", 1);
		m5_fat_write_arm(1);
		(void) f_unlink(M5_FAT_WR_NAME);
		(void) f_unlink(M5_FAT_BIG_NAME);
		m5_fat_write_arm(0);
		fr = f_stat(M5_FAT_WR_NAME, &fno);
		if (fr == FR_NO_FILE) {
			m5_log_now("[FATW] VERDICT fatunlink=PASS_REMOVED");
		}
		else {
			m5_log_now_u32("[FATW] VERDICT fatunlink=FAIL 戻り値=", (unsigned int) fr);
		}
	}
#endif

	m5_log_now_u32("[FATW] 武装外で拒否した回数（1 以上が期待＝NC が撃たれた証拠）=",
				   m5_fat_wrprt_count);
	(void) f_mount(0, "", 0);
	m5_log_now("==== [FATW] END ====");
	m5_fat_inside = 0;
}
#endif /* M5_FAT_WRITE */
