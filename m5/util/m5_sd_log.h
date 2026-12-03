/*
 *  m5_sd_log.h — SD への CSV 追記ログ（アプリから呼ぶための宣言）
 *
 *  AC = `非公開作業記録/20260731-cores3-sd-fat/AC-log.md`
 *  実体は `m5/shim/m5_sd_log.c`（C）。C++ 側（`m5_sensors.cpp`）から呼ぶため
 *    リンケージ指定を持つ。
 */

#ifndef M5_SD_LOG_H
#define M5_SD_LOG_H

#ifdef __cplusplus
extern "C" {
#endif

int				m5_sd_log_open(const char *header);	/* ヘッダ（列）は呼ぶ側が決める */
int				m5_sd_log_row(const int *vals, unsigned int n);
int				m5_sd_log_reset(void);		/* 自分のログだけ消す（run を冪等にする） */
int				m5_sd_log_close(void);
int				m5_sd_log_unmount(void);
unsigned int	m5_sd_log_size(void);
int				m5_sd_log_verify(unsigned int expect_rows);

/*  blob（バイナリ 1 本）: ヘッダ＋本体を 1 ファイルへ。武装は呼ぶ側の責任  */
int				m5_sd_blob_write2(const char *name, const void *hdr, unsigned int hlen,
								  const void *body, unsigned int blen, unsigned int *written);
int				m5_sd_blob_verify(const char *name, unsigned int skip, unsigned int len,
								  unsigned int *sum, unsigned int *size);
/*  swap16=1 で RGB565 の 2 バイトを入れ替える（AC-camswap.md）  */
int				m5_sd_blob_write2_x(const char *name, const void *hdr, unsigned int hlen,
									const void *body, unsigned int blen, int swap16,
									unsigned int *written);
int				m5_sd_blob_verify_x(const char *name, unsigned int skip, unsigned int len,
									int swap16, unsigned int *sum, unsigned int *size);
unsigned int	m5_sd_hash_mem(const void *p, unsigned int len, int swap16);
/*  拒否された後にキャッシュごと捨てる（dirty ウィンドウを次の武装区間へ持ち越さない）  */
int				m5_sd_drop_cache(void);
int				m5_sd_file_exists(const char *name);	/* 1=在る/0=無い/-1=不能 */
int				m5_sd_unlink_armed(const char *name);

extern unsigned int	m5_sd_log_rows;		/* DUT が数えた行数（f_size と突き合わせる） */
extern unsigned int	m5_sd_log_bytes;
extern unsigned int	m5_sd_log_errors;

/*  `m5_fatfs.c` 側（書き込みの武装と後始末）  */
void	m5_fat_write_arm(int on);
int		m5_fat_cleanup_write_tests(void);	/* AC-write.md の判定 8。1=消えた */
int		m5_fat_controls_ok(void);			/* 対照 3 ファイルが無傷なら 1 */

#ifdef __cplusplus
}
#endif

#endif /* M5_SD_LOG_H */
