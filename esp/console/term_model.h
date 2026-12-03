/*
 *  端末モデル: 桁 x 行の文字グリッド（描画はしない。チップ非依存）
 *
 *  sample1 の出力（syslog の行）を受けて，折り返し・スクロールを済ませた
 *  文字の並びを持つ。描画側は term_take_dirty() で「描き直すべき行」を受け取り，
 *  term_row() の内容を描く。行数は 32 以下（dirty をビットで持つため）。
 */
#ifndef TERM_MODEL_H
#define TERM_MODEL_H

#include <stdbool.h>
#include <stdint.h>

#define TERM_MAX_ROWS	32

typedef struct {
	int			cols, rows;
	char		*cells;		/* cols * rows 文字。NUL 終端しない */
	uint32_t	dirty;		/* 行ごとの描き直し要求 */
	int			cx, cy;		/* 次に書く位置（cx==cols は「次の文字で折り返す」） */
	bool		scrolled;	/* 前回の取り出し以降にスクロールしたか */
} term_t;

extern void		term_init(term_t *t, char *cells, int cols, int rows);
extern void		term_putc(term_t *t, char c);
extern bool		term_take_dirty(term_t *t, uint32_t *rows_mask, bool *scrolled);
extern const char	*term_row(const term_t *t, int row);

#endif /* TERM_MODEL_H */
