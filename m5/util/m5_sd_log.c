/*
 *  m5_sd_log.c — センサログを microSD へ **CSV 追記**する（アプリから使える形の最小の 1 本）
 *
 *  AC = `非公開作業記録/20260731-cores3-sd-fat/AC-log.md`
 *  前提: `A1_M5_FAT_WRITE=ON`（`m5_fatfs.c` の武装制 `disk_write`）。
 *
 *  【設計の要点】
 *   - 書く先は **`/FMP3LOG.CSV` の 1 本だけ**。他のファイルには触らない。
 *   - **`FA_OPEN_APPEND`** を使う。`FA_CREATE_ALWAYS` は**使わない**
 *     （＝**既存のログを消さない**。判定 3 がその検査を兼ねる）。
 *   - **1 行ごとに `f_sync`**（電断で失うのを最後の 1 行までに留める工夫。
 *     **電断耐性を試験したわけではない**——AC §5）。
 *   - **`printf` を使わない**（本ポートの newlib 書式に依存しない・浮動小数点を通さない）。
 *     整数→ASCII は自前で書く。
 */

#include <string.h>

#include "ff.h"

extern void	m5_log_now(const char *msg);
extern void	m5_log_now_u32(const char *msg, unsigned int v);
extern void	m5_fat_write_arm(int on);

#define M5_SD_LOG_NAME		"FMP3LOG.CSV"

/*
 *  2026-07-31 変更（AC-log2.md §1）: **ヘッダ（＝列）は呼ぶ側が決める。**
 *  以前は `seq,systim,batt_mv,...` を**この層に埋めていた**ので、列を替えるたびに
 *    ログ層を触る必要があった＝ **「アプリから使える形」になっていなかった。**
 *  ⇒ `m5_sd_log_open(header)` / `m5_sd_log_row(vals, n)`。
 */

static FATFS	m5_sd_log_fs;
static FIL		m5_sd_log_fil;
static int		m5_sd_log_open_flag = 0;
static int		m5_sd_log_mounted = 0;

/*  DUT 側で数える（`f_size` と突き合わせるため。片方だけを信じない）  */
unsigned int	m5_sd_log_rows = 0U;
unsigned int	m5_sd_log_bytes = 0U;
unsigned int	m5_sd_log_errors = 0U;

/*  符号つき 10 進を書く（`printf` に依存しない）。戻り値＝書いた文字数  */
static unsigned int
m5_sd_log_put_i32(char *dst, int v)
{
	char			tmp[12];
	unsigned int	n = 0U, i = 0U;
	unsigned int	u;

	if (v < 0) {
		dst[i++] = '-';
		/*
		 *  2026-07-31 修正（統合レビュー Part B の低重大度・潜在バグ）:
		 *  旧 `-(long) v` は **`long` が 32 bit の本環境では `INT_MIN` で桁溢れ＝ UB**。
		 *  符号なしで引くと**全ての `v` について定義済み**になる
		 *  （`v < 0` なら `(unsigned) v == 2^32 + v` なので `0 - それ == |v|`）。
		 *  現行の呼び出しは `INT_MIN` を渡さないので**顕在化していない**（潜在バグ）。
		 */
		u = 0U - (unsigned int) v;
	}
	else {
		u = (unsigned int) v;
	}
	do {
		tmp[n++] = (char) ('0' + (u % 10U));
		u /= 10U;
	} while (u != 0U);
	while (n > 0U) {
		dst[i++] = tmp[--n];
	}
	return i;
}

/*
 *  ログを開く。無ければ作り、**空ならヘッダ行を 1 回だけ**書く。
 *  戻り値: 0=成功 / 非 0=FRESULT
 */
int	m5_sd_log_open(const char *header);
int
m5_sd_log_open(const char *header)
{
	FRESULT	fr;
	UINT	bw;

	if (m5_sd_log_open_flag != 0) {
		/*
		 *  2026-07-31 修正（実機 run で判定 2 を落とした欠陥）:
		 *  以前はここで **0（成功）を返していた**。⇒ **既に開いている（しかもエラー状態の）
		 *    ハンドルをそのまま使わせてしまい**、以後の `f_write` が全部 `FR_DISK_ERR` になった。
		 *  **沈黙する no-op**（本プロジェクトが禁じている型）だった。
		 *  ⇒ **明示的に失敗を返す**。呼ぶ側は `m5_sd_log_close()` してから開き直すこと。
		 */
		m5_log_now("[SDLOG] 既に open 済みの状態で open を呼ばれた"
				   "（close してから開き直すこと）");
		m5_sd_log_errors++;
		return (int) FR_LOCKED;
	}
	if (m5_sd_log_mounted == 0) {
		fr = f_mount(&m5_sd_log_fs, "", 1);
		if (fr != FR_OK) {
			m5_log_now_u32("[SDLOG] f_mount 失敗=", (unsigned int) fr);
			return (int) fr;
		}
		m5_sd_log_mounted = 1;
	}
	/*  FA_OPEN_APPEND: 無ければ作る・在れば**末尾へ**（中身は消さない）  */
	fr = f_open(&m5_sd_log_fil, M5_SD_LOG_NAME, FA_WRITE | FA_OPEN_APPEND);
	if (fr != FR_OK) {
		m5_log_now_u32("[SDLOG] f_open 失敗=", (unsigned int) fr);
		return (int) fr;
	}
	m5_sd_log_open_flag = 1;

	if ((f_size(&m5_sd_log_fil) == 0U) && (header != 0)) {
		unsigned int	hlen = 0U;

		while (header[hlen] != '\0') {
			hlen++;
		}
		fr = f_write(&m5_sd_log_fil, header, (UINT) hlen, &bw);
		if ((fr != FR_OK) || (bw != hlen)) {
			/*
			 *  2026-07-31 修正: ヘッダが書けなかったら **必ず閉じてから返す**。
			 *  以前は開いたまま非 0 を返していたので、**次の open が「既に開いている」経路へ
			 *    落ちて、壊れたハンドルを使い続けた**（実機で判定 2 を落とした）。
			 *  失敗したときこそ、状態を残さない。
			 */
			m5_sd_log_errors++;
			(void) f_close(&m5_sd_log_fil);
			m5_sd_log_open_flag = 0;
			return (int) ((fr != FR_OK) ? fr : FR_DISK_ERR);
		}
		m5_sd_log_bytes += bw;
		(void) f_sync(&m5_sd_log_fil);
	}
	return 0;
}

/*
 *  1 行足す。**列は呼ぶ側が決める**（`vals` を n 個、カンマ区切り＋改行）。
 *  戻り値: 0=成功 / 非 0=FRESULT
 *  **武装していなければ `f_write` は下位層で拒否される**（`RES_WRPRT`）
 *    ⇒ FatFs は `FR_DISK_ERR` を返す。NC 判定はこれを見る。
 */
int	m5_sd_log_row(const int *vals, unsigned int n);
int
m5_sd_log_row(const int *vals, unsigned int n)
{
	char	line[160];
	unsigned int	i, k = 0U;
	FRESULT	fr;
	UINT	bw;

	if (m5_sd_log_open_flag == 0) {
		m5_sd_log_errors++;
		return (int) FR_INVALID_OBJECT;
	}
	if ((vals == 0) || (n == 0U) || (n > 16U)) {
		m5_sd_log_errors++;
		return (int) FR_INVALID_PARAMETER;	/* 黙って切り詰めない */
	}
	for (i = 0U; i < n; i++) {
		if (k > (sizeof(line) - 16U)) {
			m5_sd_log_errors++;
			return (int) FR_INVALID_PARAMETER;	/* 溢れる前に止める */
		}
		k += m5_sd_log_put_i32(&line[k], vals[i]);
		line[k++] = (i == (n - 1U)) ? '\n' : ',';
	}

	fr = f_write(&m5_sd_log_fil, line, (UINT) k, &bw);
	if ((fr != FR_OK) || (bw != k)) {
		m5_sd_log_errors++;
		return (int) ((fr != FR_OK) ? fr : FR_DISK_ERR);
	}
	/*  1 行ごとに同期（AC-log.md §0）。これを外すと「書いたつもり」が増える  */
	fr = f_sync(&m5_sd_log_fil);
	if (fr != FR_OK) {
		m5_sd_log_errors++;
		return (int) fr;
	}
	m5_sd_log_rows++;
	m5_sd_log_bytes += bw;
	return 0;
}

int	m5_sd_log_close(void);		/* 前方宣言（reset から呼ぶ） */

/*
 *  run を冪等にする（2026-07-31 追加）: **自分のログファイルだけ**を消す。
 *
 *  【なぜ要るか】判定 2 は「DUT が数えたバイト数 ＝ `f_size`」を見る。
 *  **前の run のログが残っていると `f_size` の方が大きく**なり、**正しく動いていても FAIL** になる。
 *  ⇒ run の頭で消して、**毎回同じ初期条件から始める**。
 *  消すのは `FMP3LOG.CSV` の 1 本だけ（定数。引数で受け取らない）。
 *  「追記で切り詰めない」ことは **run の中で**（1 回目 → close → 2 回目）判定する（判定 3）。
 */
int	m5_sd_drop_cache(void);	/* 定義は下（`m5_sd_log_reset`/`m5_sd_unlink_armed` が先に使うため前方宣言 */
int	m5_sd_log_reset(void);
int
m5_sd_log_reset(void)
{
	FRESULT	fr;

	/*
	 *  2026-07-31 追加（統合レビュー Part B の低重大度・「武装前に捨てる」）:
	 *  **武装する前に、武装外でたまった dirty を捨てる。**
	 *  【なぜ】武装ガードが保証するのは「武装外で `disk_write` が通らない」までで、
	 *  **「カードのバイトが 1 つも変わらない」ではない**——武装外で拒否された操作の
	 *  dirty ウィンドウが残り、**次に武装した区間で一緒に流れる**（`m5_sd_drop_cache`
	 *  の頭のコメント。実機で `CAMNC.BMP` が 0 バイトで出現した）。
	 *  ⇒ **意図しない持ち越しを、武装の直前で断つ。**
	 *  本関数は「mount → 武装 → 1 操作 → 武装解除」で閉じているので、ここで捨てても
	 *   開いているファイルを壊さない。同じ理由で `m5_sd_unlink_armed` にも入れた。
	 *  `m5_fatfs.c` / `m5_sensors.cpp` の武装点には**入れていない**——あちらは
	 *   `f_open` 済みのファイルを抱えた区間があり、ここで unmount すると壊れる。
	 */
	(void) m5_sd_drop_cache();
	if (m5_sd_log_open_flag != 0) {
		(void) m5_sd_log_close();
	}
	if (m5_sd_log_mounted == 0) {
		fr = f_mount(&m5_sd_log_fs, "", 1);
		if (fr != FR_OK) {
			return (int) fr;
		}
		m5_sd_log_mounted = 1;
	}
	m5_fat_write_arm(1);
	fr = f_unlink(M5_SD_LOG_NAME);
	m5_fat_write_arm(0);
	m5_sd_log_rows = 0U;
	m5_sd_log_bytes = 0U;
	/*  無かった（FR_NO_FILE）のも成功として扱う——初期条件は「無い」ことだから  */
	return ((fr == FR_OK) || (fr == FR_NO_FILE)) ? 0 : (int) fr;
}

int	m5_sd_log_close(void);
int
m5_sd_log_close(void)
{
	FRESULT	fr;

	if (m5_sd_log_open_flag == 0) {
		return 0;
	}
	fr = f_close(&m5_sd_log_fil);
	m5_sd_log_open_flag = 0;
	return (int) fr;
}

/*  アンマウント（呼ぶ側が明示する。勝手に外さない）  */
int	m5_sd_log_unmount(void);
int
m5_sd_log_unmount(void)
{
	(void) m5_sd_log_close();
	if (m5_sd_log_mounted != 0) {
		(void) f_mount(0, "", 0);
		m5_sd_log_mounted = 0;
	}
	return 0;
}

/*
 *  ハッシュ（式はここ 1 箇所だけ: `s = s*33 + b`）。`swap16` なら 2 バイトを入れ替えた順で数える。
 *  AC-camswap.md 判定 2/3 で「書く前の期待値」を作るのに使う。
 */
unsigned int	m5_sd_hash_mem(const void *p, unsigned int len, int swap16);
unsigned int
m5_sd_hash_mem(const void *p, unsigned int len, int swap16)
{
	const unsigned char	*b = (const unsigned char *) p;
	unsigned int		s = 0U, i;

	if (swap16 == 0) {
		for (i = 0U; i < len; i++) {
			s = (s * 33U) + (unsigned int) b[i];
		}
	}
	else {
		for (i = 0U; (i + 1U) < len; i += 2U) {
			s = (s * 33U) + (unsigned int) b[i + 1U];
			s = (s * 33U) + (unsigned int) b[i];
		}
		if ((len & 1U) != 0U) {			/* 奇数長は最後の 1 バイトをそのまま */
			s = (s * 33U) + (unsigned int) b[len - 1U];
		}
	}
	return s;
}

/*
 *  blob（バイナリ 1 本）を書く（2026-07-31・AC-camsave.md）。
 *
 *  ヘッダと本体を **2 つに分けて受け取る**——カメラ画像は
 *  「BMP ヘッダ 66 B ＋ フレーム 153,600 B」で、**フレームを変換しない**ためにコピーを作りたくない。
 *  書き込みは `chunk` バイトずつ（一度に 150 KB を FatFs へ渡さない）。
 *  **武装は呼ぶ側の責任**（`m5_fat_write_arm`）。武装外なら `f_write` が下位層で拒否される。
 *
 *  戻り値: 0=成功 / 非 0=FRESULT。`*written` に書けたバイト数を返す。
 */
int	m5_sd_blob_write2_x(const char *name, const void *hdr, unsigned int hlen,
						const void *body, unsigned int blen, int swap16,
						unsigned int *written);
int
m5_sd_blob_write2_x(const char *name, const void *hdr, unsigned int hlen,
					const void *body, unsigned int blen, int swap16,
					unsigned int *written)
{
	static unsigned char	swapbuf[4096];	/* 入れ替え用（frame_buf は書き換えない） */
	FIL				f;
	FRESULT			fr;
	UINT			bw;
	unsigned int	done = 0U;
	const unsigned int	chunk = 4096U;

	if (written != 0) {
		*written = 0U;
	}
	if ((name == 0) || ((hdr == 0) && (hlen != 0U)) || ((body == 0) && (blen != 0U))) {
		return (int) FR_INVALID_PARAMETER;
	}
	if (m5_sd_log_mounted == 0) {
		fr = f_mount(&m5_sd_log_fs, "", 1);
		if (fr != FR_OK) {
			return (int) fr;
		}
		m5_sd_log_mounted = 1;
	}
	/*  固定名を上書きする（毎 run 1 枚。他のファイルには触らない）  */
	fr = f_open(&f, name, FA_WRITE | FA_CREATE_ALWAYS);
	if (fr != FR_OK) {
		return (int) fr;
	}
	if (hlen != 0U) {
		fr = f_write(&f, hdr, (UINT) hlen, &bw);
		if ((fr != FR_OK) || (bw != hlen)) {
			(void) f_close(&f);
			return (int) ((fr != FR_OK) ? fr : FR_DISK_ERR);
		}
		done += bw;
	}
	while (done < (hlen + blen)) {
		const unsigned int	off = done - hlen;
		unsigned int		n = blen - off;

		if (n > chunk) {
			n = chunk;
		}
		if (swap16 != 0) {
			/*  2 バイト入れ替えて**別バッファへ**（元のフレームは触らない）。
			 *  チャンク長は 4096（偶数）なので画素の境界を跨がない。 */
			const unsigned char	*src = &((const unsigned char *) body)[off];
			unsigned int		k;

			for (k = 0U; (k + 1U) < n; k += 2U) {
				swapbuf[k]      = src[k + 1U];
				swapbuf[k + 1U] = src[k];
			}
			if ((n & 1U) != 0U) {
				swapbuf[n - 1U] = src[n - 1U];
			}
			fr = f_write(&f, swapbuf, (UINT) n, &bw);
		}
		else {
			fr = f_write(&f, &((const unsigned char *) body)[off], (UINT) n, &bw);
		}
		if ((fr != FR_OK) || (bw != n)) {
			(void) f_close(&f);
			if (written != 0) {
				*written = done;
			}
			return (int) ((fr != FR_OK) ? fr : FR_DISK_ERR);	/* 再試行しない */
		}
		done += bw;
	}
	fr = f_sync(&f);
	if (fr == FR_OK) {
		fr = f_close(&f);
	}
	else {
		(void) f_close(&f);
	}
	if (written != 0) {
		*written = done;
	}
	return (int) fr;
}

/*
 *  2026-07-31 追加（実機で見つかった穴）: **FatFs のキャッシュを捨てる。**
 *
 *  【なぜ要るか】`f_open(FA_CREATE_ALWAYS)` は **FatFs のキャッシュ上**でディレクトリ
 *  エントリを作る。この時点では `disk_write` が呼ばれないので**武装ガードは発火しない**。
 *  その後 `f_write` が拒否されても、**FATFS のウィンドウは dirty のまま残り**、
 *  **次に武装した区間で一緒にカードへ流れる**（実機で `CAMNC.BMP` が 0 バイトで出現した）。
 *
 *  ⇒ **拒否された後は、マウントごと捨てて張り直す**。これで持ち越しが起きない。
 *  言い換えると: 武装ガードが保証するのは「**武装外で `disk_write` が通らない**」までで、
 *    **「カードのバイトが 1 つも変わらない」ではない**。その差をここで埋める。
 */
int	m5_sd_drop_cache(void);
int
m5_sd_drop_cache(void)
{
	if (m5_sd_log_open_flag != 0) {
		(void) m5_sd_log_close();
	}
	if (m5_sd_log_mounted != 0) {
		(void) f_mount(0, "", 0);		/* dirty ウィンドウごと捨てる */
		m5_sd_log_mounted = 0;
	}
	return 0;
}

/*
 *  ファイルが在るか（NC の裏取り用）。1=在る / 0=無い / -1=判定不能
 */
int	m5_sd_file_exists(const char *name);
int
m5_sd_file_exists(const char *name)
{
	FILINFO	fno;
	FRESULT	fr;

	if (m5_sd_log_mounted == 0) {
		if (f_mount(&m5_sd_log_fs, "", 1) != FR_OK) {
			return -1;
		}
		m5_sd_log_mounted = 1;
	}
	fr = f_stat(name, &fno);
	if (fr == FR_OK) {
		return 1;
	}
	if (fr == FR_NO_FILE) {
		return 0;
	}
	return -1;
}

/*
 *  自分が作った試験ファイルを消す（名前を受け取るが、**呼ぶ側が定数を渡す**）。
 *  武装は内部で行い、必ず解除して返る。
 */
int	m5_sd_unlink_armed(const char *name);
int
m5_sd_unlink_armed(const char *name)
{
	FRESULT	fr;

	/*  武装前に、武装外でたまった dirty を捨てる（理由は `m5_sd_log_reset` の頭）。 */
	(void) m5_sd_drop_cache();
	if (m5_sd_log_mounted == 0) {
		if (f_mount(&m5_sd_log_fs, "", 1) != FR_OK) {
			return -1;
		}
		m5_sd_log_mounted = 1;
	}
	m5_fat_write_arm(1);
	fr = f_unlink(name);
	m5_fat_write_arm(0);
	return ((fr == FR_OK) || (fr == FR_NO_FILE)) ? 0 : (int) fr;
}

/*  旧 API（入れ替えなし）。呼び出し側を壊さないための薄い wrapper  */
int	m5_sd_blob_write2(const char *name, const void *hdr, unsigned int hlen,
					  const void *body, unsigned int blen, unsigned int *written);
int
m5_sd_blob_write2(const char *name, const void *hdr, unsigned int hlen,
				  const void *body, unsigned int blen, unsigned int *written)
{
	return m5_sd_blob_write2_x(name, hdr, hlen, body, blen, 0, written);
}

/*
 *  書いた blob を**読み返して**同じ式でハッシュを取る（AC-camsave.md 判定 2）。
 *  `skip` バイト（＝ヘッダ）を飛ばして `len` バイトを対象にする。
 *  戻り値: 0=成功。`*sum` にハッシュ、`*size` にファイル全体のサイズ。
 */
int	m5_sd_blob_verify_x(const char *name, unsigned int skip, unsigned int len,
						int swap16, unsigned int *sum, unsigned int *size);
int
m5_sd_blob_verify_x(const char *name, unsigned int skip, unsigned int len,
					int swap16, unsigned int *sum, unsigned int *size)
{
	static unsigned char	buf[512];
	FIL				f;
	FRESULT			fr;
	UINT			br;
	unsigned int	s = 0U, got = 0U, i;
	unsigned char	carry = 0U;			/* swap16 でチャンク境界を跨ぐ端数 */
	unsigned int	carry_valid = 0U;

	if (sum != 0) { *sum = 0U; }
	if (size != 0) { *size = 0U; }
	fr = f_open(&f, name, FA_READ);
	if (fr != FR_OK) {
		return (int) fr;
	}
	if (size != 0) {
		*size = (unsigned int) f_size(&f);
	}
	fr = f_lseek(&f, (FSIZE_t) skip);
	if (fr != FR_OK) {
		(void) f_close(&f);
		return (int) fr;
	}
	while (got < len) {
		unsigned int	want = len - got;

		if (want > sizeof(buf)) {
			want = sizeof(buf);
		}
		fr = f_read(&f, buf, (UINT) want, &br);
		if ((fr != FR_OK) || (br == 0U)) {
			(void) f_close(&f);
			return (int) ((fr != FR_OK) ? fr : FR_DISK_ERR);
		}
		if (swap16 == 0) {
			for (i = 0U; i < br; i++) {
				s = (s * 33U) + (unsigned int) buf[i];	/* cam_frame_sum と同じ式 */
			}
		}
		else {
			/*
			 *  読み返した本体を**入れ替えて**数える（判定 3）。
			 *
			 *  2026-07-31 修正（統合レビュー Part B の低重大度・潜在バグ）:
			 *  旧実装は `(i + 1) < br` で止めるだけで、**`br` が奇数のときに最後の
			 *  1 バイトを落としていた**。`m5_sd_hash_mem()` は同じ入れ替えでも
			 *  奇数長の最終バイトを数える ⇒ **「同じハッシュ」の 2 実装が長さで食い違う**。
			 *  現行は読みが 512 B・本体長も偶数なので**顕在化しない**（潜在バグ）。
			 *  ⇒ **チャンク境界を跨ぐ 1 バイトを持ち越す**形に直し、
			 *    入力長がいくつでも `m5_sd_hash_mem()` と同じ値になるようにした。
			 */
			i = 0U;
			if (carry_valid != 0U) {			/* 前のチャンクの端数と組にする */
				if (br > 0U) {
					s = (s * 33U) + (unsigned int) buf[0];	/* 上位側＝入れ替え後の先 */
					s = (s * 33U) + (unsigned int) carry;
					carry_valid = 0U;
					i = 1U;
				}
			}
			for (; (i + 1U) < br; i += 2U) {
				s = (s * 33U) + (unsigned int) buf[i + 1U];
				s = (s * 33U) + (unsigned int) buf[i];
			}
			if (i < br) {						/* 端数を次のチャンクへ持ち越す */
				carry = buf[i];
				carry_valid = 1U;
			}
		}
		got += br;
	}
	/*  全体長が奇数なら、最後に余った 1 バイトをそのまま数える（`m5_sd_hash_mem` と同じ）  */
	if (carry_valid != 0U) {
		s = (s * 33U) + (unsigned int) carry;
	}
	(void) f_close(&f);
	if (sum != 0) { *sum = s; }
	return 0;
}

/*  旧 API（入れ替えなし）  */
int	m5_sd_blob_verify(const char *name, unsigned int skip, unsigned int len,
					  unsigned int *sum, unsigned int *size);
int
m5_sd_blob_verify(const char *name, unsigned int skip, unsigned int len,
				  unsigned int *sum, unsigned int *size)
{
	return m5_sd_blob_verify_x(name, skip, len, 0, sum, size);
}

/*  現在のファイルサイズ（DUT の勘定と突き合わせるため）  */
unsigned int	m5_sd_log_size(void);
unsigned int
m5_sd_log_size(void)
{
	FIL		f;
	FRESULT	fr;
	unsigned int	sz = 0xFFFFFFFFU;

	fr = f_open(&f, M5_SD_LOG_NAME, FA_READ);
	if (fr == FR_OK) {
		sz = (unsigned int) f_size(&f);
		(void) f_close(&f);
	}
	return sz;
}

/*
 *  読み返して judge する（AC §2 の判定 1・2・4）。
 *  **行数**・**ヘッダ**・**seq が 0..(rows-1) の順**を見る。
 *  戻り値: 1=すべて満たす / 0=満たさない
 */
int	m5_sd_log_verify(unsigned int expect_rows);
int
m5_sd_log_verify(unsigned int expect_rows)
{
	static char	all[2048];		/* 25 行 × ~30 B なので丸ごと載る（動的確保しない） */
	FIL		f;
	FRESULT	fr;
	UINT	br = 0U;
	unsigned int	i, nl = 0U, seq_expect = 0U, line_no = 0U;
	int		hdr_ok = 0, seq_ok = 1, at_line_start = 1;

	/*
	 *  **丸ごと読んでから**数える。
	 *  理由: 512 B ずつ読んで数えると、**行が読み取り境界をまたいだときに壊れる**。
	 *  「検査するコードの方が壊れている」は本プロジェクトで何度も起きた型なので、
	 *    境界を持たない実装にしておく（ファイルが 2 KiB を超えたら判定を捨てる）。
	 */
	fr = f_open(&f, M5_SD_LOG_NAME, FA_READ);
	if (fr != FR_OK) {
		m5_log_now_u32("[SDLOG] verify: f_open 失敗=", (unsigned int) fr);
		return 0;
	}
	if (f_size(&f) > (DWORD) sizeof(all)) {
		m5_log_now("[SDLOG] verify: ファイルが 2 KiB を超えた ⇒ **判定しない**"
				   "（数え間違いを黙って返さないため）");
		(void) f_close(&f);
		return 0;
	}
	fr = f_read(&f, all, (UINT) sizeof(all), &br);
	(void) f_close(&f);
	if (fr != FR_OK) {
		m5_log_now_u32("[SDLOG] verify: f_read 失敗=", (unsigned int) fr);
		return 0;
	}

	/*  ヘッダ行の先頭は "seq,"  */
	hdr_ok = ((br >= 4U) && (all[0] == 's') && (all[1] == 'e')
			  && (all[2] == 'q') && (all[3] == ',')) ? 1 : 0;

	for (i = 0U; i < br; i++) {
		if ((at_line_start != 0) && (line_no > 0U)) {
			/*  データ行の先頭は seq（10 進）。期待値と順に照合する  */
			unsigned int	v = 0U;
			unsigned int	j = i;

			while ((j < br) && (all[j] >= '0') && (all[j] <= '9')) {
				v = (v * 10U) + (unsigned int) (all[j] - '0');
				j++;
			}
			if ((j == i) || (v != seq_expect)) {
				seq_ok = 0;
			}
			seq_expect++;
		}
		at_line_start = 0;
		if (all[i] == '\n') {
			nl++;
			line_no++;
			at_line_start = 1;
		}
	}

	m5_log_now_u32("[SDLOG] verify: 行数（ヘッダ込み）=", nl);
	m5_log_now_u32("[SDLOG] verify: 期待（ヘッダ込み）=", expect_rows + 1U);
	m5_log_now_u32("[SDLOG] verify: ヘッダ ok=", (unsigned int) hdr_ok);
	m5_log_now_u32("[SDLOG] verify: seq が順 ok=", (unsigned int) seq_ok);
	m5_log_now_u32("[SDLOG] verify: 読んだバイト数=", (unsigned int) br);
	return ((nl == (expect_rows + 1U)) && (hdr_ok != 0) && (seq_ok != 0)) ? 1 : 0;
}
