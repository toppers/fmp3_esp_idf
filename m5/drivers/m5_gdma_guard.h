/*
 *  m5_gdma_guard.h — GDMA ch0 の一時退避/復元（宣言）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */
#ifndef M5_GDMA_GUARD_H
#define M5_GDMA_GUARD_H

#if defined(M5_SDSPI)
/*
 *  ch0 は SPI2(SD/LCD) の持ち物。ch0 を一時的に借りる側（カメラ・GDMA
 *  M2M 診断）は、触る前に `m5_gdma_ch0_snapshot()` で元の値を撮り、
 *  使い終わったら `m5_gdma_ch0_restore()` で書き戻す。
 *  詳細・実測根拠は m5_gdma_guard.c 冒頭コメント（§38）参照。
 */
extern void	m5_gdma_ch0_snapshot(void);
extern void	m5_gdma_ch0_restore(void);
#endif /* M5_SDSPI */

#endif /* M5_GDMA_GUARD_H */
