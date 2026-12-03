/*
 *  esp/demo_tab5 のキーボード配置・Shift 状態のホスト単体テスト
 */
#include <stdio.h>
#include <string.h>
#include "kbd_layout.h"

static int	failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		printf("  %s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static const kbd_key_t *
find_key(char normal)
{
	int		i;

	for (i = 0; i < kbd_key_count(); i++) {
		const kbd_key_t	*k = kbd_key_at(i);
		if (!k->is_shift && k->normal == normal) {
			return k;
		}
	}
	return NULL;
}

static const kbd_key_t *
find_shift(void)
{
	int		i;

	for (i = 0; i < kbd_key_count(); i++) {
		if (kbd_key_at(i)->is_shift) {
			return kbd_key_at(i);
		}
	}
	return NULL;
}

static void
center(const kbd_key_t *k, int *x, int *y)
{
	*x = k->x + k->w / 2;
	*y = k->y + k->h / 2;
}

static void
test_hit_q(void)
{
	const kbd_key_t	*q = find_key('q');
	int				x, y;

	CHECK(q != NULL);
	if (q == NULL) return;
	center(q, &x, &y);
	CHECK(kbd_hit(x, y) == q);
	CHECK(q->y >= KBD_Y0 && q->y + q->h <= KBD_Y0 + KBD_H);
}

static void
test_hit_gap(void)
{
	const kbd_key_t	*q = find_key('q'), *w = find_key('w');

	CHECK(q != NULL && w != NULL);
	if (q == NULL || w == NULL) return;
	CHECK(q->x + q->w == w->x);					/* 隣り合っている */
	CHECK(kbd_hit(w->x, q->y + q->h / 2) == NULL);	/* 境界上は隙間 */
	CHECK(kbd_hit(q->x + 2, q->y + q->h / 2) == NULL);	/* 縁から 4px 以内 */
}

static void
test_hit_outside(void)
{
	CHECK(kbd_hit(640, 100) == NULL);	/* 出力欄 */
	CHECK(kbd_hit(-1, KBD_Y0 + 10) == NULL);
	CHECK(kbd_hit(640, KBD_Y0 + KBD_H + 5) == NULL);
}

static void
test_shift_one_shot(void)
{
	kbd_state_t	s = { false };

	CHECK(kbd_press(&s, find_shift()) == 0);
	CHECK(s.shift);
	CHECK(kbd_press(&s, find_key('q')) == 'Q');
	CHECK(!s.shift);
	CHECK(kbd_press(&s, find_key('q')) == 'q');
}

static void
test_shift_digits_unchanged(void)
{
	kbd_state_t	s = { false };

	(void) kbd_press(&s, find_shift());
	CHECK(kbd_press(&s, find_key('1')) == '1');
	(void) kbd_press(&s, find_shift());
	CHECK(kbd_press(&s, find_key('<')) == '<');
}

static void
test_all_sample1_commands_reachable(void)
{
	char	want[128];
	int		n = 0, i, c;

	for (c = 'a'; c <= 'z'; c++) want[n++] = (char) c;
	for (c = 'A'; c <= 'Z'; c++) want[n++] = (char) c;
	for (c = '0'; c <= '9'; c++) want[n++] = (char) c;
	want[n++] = '-'; want[n++] = '<'; want[n++] = '='; want[n++] = '>';
	CHECK(n == 66);
	for (i = 0; i < n; i++) {
		int		found = 0, k;
		for (k = 0; k < kbd_key_count(); k++) {
			const kbd_key_t	*key = kbd_key_at(k);
			if (!key->is_shift && (key->normal == want[i] || key->shifted == want[i])) {
				found = 1;
			}
		}
		if (!found) {
			printf("  unreachable: '%c'\n", want[i]);
		}
		CHECK(found);
	}
}

static void
test_kbd_one_char_per_press(void)
{
	kbd_state_t		s = { false };
	const kbd_key_t	*a = find_key('a');
	int				x, y, i, chars = 0;

	CHECK(a != NULL);
	if (a == NULL) return;
	center(a, &x, &y);
	CHECK(kbd_on_touch(&s, true, x, y) == 'a');
	for (i = 0; i < 100; i++) {
		chars += (kbd_on_touch(&s, false, x + (i % 300), y) != 0) ? 1 : 0;
	}
	CHECK(chars == 0);
}

/* 各行は左右の余白が等しい（差は 1px 以内）＝中央寄せ */
static void
test_rows_centered(void)
{
	int		i, row_y = -1, left = 0, right = 0;

	for (i = 0; i <= kbd_key_count(); i++) {
		const kbd_key_t	*k = (i < kbd_key_count()) ? kbd_key_at(i) : NULL;
		if (k == NULL || k->y != row_y) {
			if (row_y >= 0) {
				int	d = left - right;
				if (d < -1 || d > 1) {
					printf("  row y=%d: left=%d right=%d\n", row_y, left, right);
				}
				CHECK(d >= -1 && d <= 1);
			}
			if (k == NULL) {
				break;
			}
			row_y = k->y;
			left = k->x;
		}
		right = KBD_W - (k->x + k->w);
	}
}

int
main(void)
{
	test_rows_centered();
	test_hit_q();
	test_hit_gap();
	test_hit_outside();
	test_shift_one_shot();
	test_shift_digits_unchanged();
	test_all_sample1_commands_reachable();
	test_kbd_one_char_per_press();
	if (failures != 0) {
		printf("  %d check(s) failed\n", failures);
		return 1;
	}
	return 0;
}
