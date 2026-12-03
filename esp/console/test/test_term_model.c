/*
 *  esp/console の端末モデルのホスト単体テスト
 */
#include <stdio.h>
#include <string.h>
#include "term_model.h"

static int	failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		printf("  %s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static char		cells[32 * 200];
static term_t	t;

static void
puts_t(const char *s)
{
	while (*s != '\0') {
		term_putc(&t, *s++);
	}
}

/* 行 row の先頭 n 文字が s で，残りが空白か */
static int
row_is(int row, const char *s)
{
	const char	*r = term_row(&t, row);
	int			n = (int) strlen(s), i;

	if (memcmp(r, s, (size_t) n) != 0) {
		return 0;
	}
	for (i = n; i < t.cols; i++) {
		if (r[i] != ' ') {
			return 0;
		}
	}
	return 1;
}

static void
test_putc_basic(void)
{
	term_init(&t, cells, 10, 4);
	puts_t("ab");
	CHECK(row_is(0, "ab"));
	CHECK(row_is(1, ""));
}

static void
test_newline(void)
{
	term_init(&t, cells, 10, 4);
	puts_t("a\nb");
	CHECK(row_is(0, "a"));
	CHECK(row_is(1, "b"));
}

static void
test_cr_ignored(void)
{
	term_init(&t, cells, 10, 4);
	puts_t("a\r\nb");
	CHECK(row_is(0, "a"));
	CHECK(row_is(1, "b"));
}

static void
test_long_line_wraps(void)
{
	int		i;

	term_init(&t, cells, 10, 4);
	for (i = 0; i < 25; i++) {
		term_putc(&t, 'x');
	}
	CHECK(row_is(0, "xxxxxxxxxx"));
	CHECK(row_is(1, "xxxxxxxxxx"));
	CHECK(row_is(2, "xxxxx"));
}

static void
test_scroll(void)
{
	uint32_t	mask;
	bool		scrolled;

	term_init(&t, cells, 10, 3);
	(void) term_take_dirty(&t, &mask, &scrolled);
	puts_t("1\n2\n3\n4");
	CHECK(row_is(0, "2"));
	CHECK(row_is(1, "3"));
	CHECK(row_is(2, "4"));
	CHECK(term_take_dirty(&t, &mask, &scrolled));
	CHECK(scrolled);
}

static void
test_ctrl_chars(void)
{
	term_init(&t, cells, 10, 4);
	term_putc(&t, '\t');
	term_putc(&t, 'a');
	term_putc(&t, (char) 0x01);
	term_putc(&t, (char) 0x7f);
	CHECK(row_is(0, " a??"));
}

static void
test_dirty_tracking(void)
{
	uint32_t	mask;
	bool		scrolled;

	term_init(&t, cells, 10, 4);
	CHECK(term_take_dirty(&t, &mask, &scrolled));	/* init で全行が汚れている */
	CHECK(mask == 0xFu);
	puts_t("\n");
	(void) term_take_dirty(&t, &mask, &scrolled);
	term_putc(&t, 'a');
	CHECK(term_take_dirty(&t, &mask, &scrolled));
	CHECK(mask == (1u << 1));
	CHECK(!scrolled);
	CHECK(!term_take_dirty(&t, &mask, &scrolled));
}

int
main(void)
{
	test_putc_basic();
	test_newline();
	test_cr_ignored();
	test_long_line_wraps();
	test_scroll();
	test_ctrl_chars();
	test_dirty_tracking();
	if (failures != 0) {
		printf("  %d check(s) failed\n", failures);
		return 1;
	}
	return 0;
}
