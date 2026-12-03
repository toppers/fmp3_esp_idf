/*
 *  Tab5 横置きキーボードの配置と Shift 状態。説明は kbd_layout.h。
 */
#include <stddef.h>
#include "kbd_layout.h"

#define KBD_MAX_KEYS	48

static const char	*const kbd_rows[KBD_ROWS] = {
	"1234567890-",
	"qwertyuiop",
	"asdfghjkl",
	"\001zxcvbnm<=>",		/* \001 = SHIFT */
};

static kbd_key_t	kbd_keys[KBD_MAX_KEYS];
static int			kbd_nkeys = -1;

static char
to_shifted(char c)
{
	return (c >= 'a' && c <= 'z') ? (char) (c - 'a' + 'A') : c;
}

static void
kbd_build(void)
{
	int		r, i, n = 0;

	for (r = 0; r < KBD_ROWS; r++) {
		const char	*s = kbd_rows[r];
		int			len = 0, x0;

		while (s[len] != '\0') {
			len++;
		}
		x0 = (KBD_W - len * KBD_KEY_W) / 2;		/* 行ごとに中央へ寄せる */
		for (i = 0; s[i] != '\0' && n < KBD_MAX_KEYS; i++) {
			kbd_key_t	*k = &kbd_keys[n++];
			k->x = x0 + i * KBD_KEY_W;
			k->y = KBD_Y0 + r * KBD_ROW_H;
			k->w = KBD_KEY_W;
			k->h = KBD_ROW_H;
			k->is_shift = (s[i] == '\001');
			k->normal = k->is_shift ? 0 : s[i];
			k->shifted = k->is_shift ? 0 : to_shifted(s[i]);
		}
	}
	kbd_nkeys = n;
}

int
kbd_key_count(void)
{
	if (kbd_nkeys < 0) {
		kbd_build();
	}
	return kbd_nkeys;
}

const kbd_key_t *
kbd_key_at(int i)
{
	if (i < 0 || i >= kbd_key_count()) {
		return NULL;
	}
	return &kbd_keys[i];
}

const kbd_key_t *
kbd_hit(int x, int y)
{
	int		i;

	for (i = 0; i < kbd_key_count(); i++) {
		const kbd_key_t	*k = &kbd_keys[i];
		if (x >= k->x + KBD_MARGIN && x < k->x + k->w - KBD_MARGIN
				&& y >= k->y + KBD_MARGIN && y < k->y + k->h - KBD_MARGIN) {
			return k;
		}
	}
	return NULL;
}

int
kbd_press(kbd_state_t *s, const kbd_key_t *k)
{
	int		c;

	if (k == NULL) {
		return 0;
	}
	if (k->is_shift) {
		s->shift = !s->shift;
		return 0;
	}
	c = (unsigned char) (s->shift ? k->shifted : k->normal);
	s->shift = false;
	return c;
}

int
kbd_on_touch(kbd_state_t *s, bool was_pressed, int x, int y)
{
	if (!was_pressed) {
		return 0;
	}
	return kbd_press(s, kbd_hit(x, y));
}
