/*
 *  端末モデルの実体。説明は term_model.h。
 *
 *  文字の扱い: '\n' で改行，'\r' は捨てる（syslog は "\r\n" を出すことがある），
 *  '\t' は空白 1 つ，その他の非印字文字（0x20 未満と 0x7f 以上）は '?'。
 *  折り返しは「行末に達したら，次の印字文字を書く直前に改行する」方式
 *  （ちょうど cols 文字の行のあとに '\n' が来ても空行を作らない）。
 */
#include <string.h>
#include "term_model.h"

static uint32_t
all_rows(const term_t *t)
{
	return (t->rows >= 32) ? 0xFFFFFFFFu : ((1u << t->rows) - 1u);
}

void
term_init(term_t *t, char *cells, int cols, int rows)
{
	t->cols = cols;
	t->rows = (rows > TERM_MAX_ROWS) ? TERM_MAX_ROWS : rows;
	t->cells = cells;
	memset(cells, ' ', (size_t) (cols * t->rows));
	t->cx = 0;
	t->cy = 0;
	t->scrolled = false;
	t->dirty = all_rows(t);
}

static void
newline(term_t *t)
{
	t->cx = 0;
	if (t->cy + 1 < t->rows) {
		t->cy++;
		return;
	}
	memmove(t->cells, t->cells + t->cols, (size_t) (t->cols * (t->rows - 1)));
	memset(t->cells + t->cols * (t->rows - 1), ' ', (size_t) t->cols);
	t->scrolled = true;
	t->dirty = all_rows(t);
}

void
term_putc(term_t *t, char c)
{
	unsigned char	u = (unsigned char) c;

	if (c == '\n') {
		newline(t);
		return;
	}
	if (c == '\r') {
		return;
	}
	if (c == '\t') {
		u = ' ';
	}
	else if (u < 0x20U || u >= 0x7fU) {
		u = '?';
	}
	if (t->cx >= t->cols) {
		newline(t);
	}
	t->cells[t->cy * t->cols + t->cx] = (char) u;
	t->cx++;
	t->dirty |= (1u << t->cy);
}

bool
term_take_dirty(term_t *t, uint32_t *rows_mask, bool *scrolled)
{
	if (t->dirty == 0u) {
		return false;
	}
	*rows_mask = t->dirty;
	*scrolled = t->scrolled;
	t->dirty = 0u;
	t->scrolled = false;
	return true;
}

const char *
term_row(const term_t *t, int row)
{
	return t->cells + row * t->cols;
}
