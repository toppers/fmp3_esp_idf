/*
 *  esp/demo_cardputer のキー表（TCA8418 のキー番号→文字）と Shift のホスト単体テスト
 *  キー番号は実機のキー調べ（非公開作業記録/20261117-cardputer-sample1-demo/logs/t5-keyprobe.log）から。
 */
#include <stdio.h>
#include <string.h>
#include "cardputer_keymap.h"

static int	failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		printf("  %s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define P(code)	((uint8_t) (0x80U | (code)))	/* 押下イベント */
#define R(code)	((uint8_t) (code))				/* 離しイベント */
#define K_SHIFT	7

/* イベント列を流して得た文字列 */
static void
run(const uint8_t *ev, int n, char *out)
{
	cp_kstate_t	s = { false };
	int			i, k = 0, c;

	for (i = 0; i < n; i++) {
		c = cp_key_event(&s, ev[i]);
		if (c != 0) {
			out[k++] = (char) c;
		}
	}
	out[k] = '\0';
}

static void
test_known_codes(void)
{
	static const struct { uint8_t code; char c; } t[] = {
		{5,'1'},{11,'2'},{61,'='},{55,'-'},{6,'q'},{42,'i'},{52,'p'},
		{13,'a'},{53,'l'},{18,'z'},{48,'m'},{54,','},{58,'.'},
	};
	unsigned int	i;

	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		const cp_key_t	*k = cp_keymap_find(t[i].code);
		CHECK(k != NULL && k->normal == t[i].c);
	}
	CHECK(cp_keymap_find(K_SHIFT) != NULL && cp_keymap_find(K_SHIFT)->is_shift);
}

static void
test_shift_held_only(void)
{
	const uint8_t	ev[] = { P(K_SHIFT), P(6), R(6), R(K_SHIFT), P(6), R(6) };
	char			out[16];

	run(ev, (int) sizeof(ev), out);
	CHECK(strcmp(out, "Qq") == 0);
}

static void
test_events_in_order(void)
{
	/* 2 つのキーを重ねて押す: 1 押下 → a 押下 → 1 離し → a 離し */
	const uint8_t	ev[] = { P(5), P(13), R(5), R(13), P(25), R(25) };
	char			out[16];

	run(ev, (int) sizeof(ev), out);
	CHECK(strcmp(out, "1a5") == 0);
}

static void
test_unmapped_keys_ignored(void)
{
	const uint8_t	ev[] = { P(1), R(1), P(80), R(80), P(6), R(6) };
	char			out[16];

	run(ev, (int) sizeof(ev), out);
	CHECK(strcmp(out, "q") == 0);
}

static void
test_release_ignored(void)
{
	const uint8_t	ev[] = { R(6), R(13) };
	char			out[16];

	run(ev, (int) sizeof(ev), out);
	CHECK(out[0] == '\0');
}

static void
test_all_sample1_commands_reachable(void)
{
	char	want[80];
	int		n = 0, i, c, code, found;

	for (c = 'a'; c <= 'z'; c++) want[n++] = (char) c;
	for (c = 'A'; c <= 'Z'; c++) want[n++] = (char) c;
	for (c = '0'; c <= '9'; c++) want[n++] = (char) c;
	want[n++] = '-'; want[n++] = '<'; want[n++] = '='; want[n++] = '>';
	CHECK(n == 66);
	for (i = 0; i < n; i++) {
		found = 0;
		for (code = 1; code < 128; code++) {
			const cp_key_t	*k = cp_keymap_find((uint8_t) code);
			if (k != NULL && !k->is_shift && (k->normal == want[i] || k->shifted == want[i])) {
				found = 1;
			}
		}
		if (!found) {
			printf("  unreachable: '%c'\n", want[i]);
		}
		CHECK(found);
	}
}

int
main(void)
{
	test_known_codes();
	test_shift_held_only();
	test_events_in_order();
	test_unmapped_keys_ignored();
	test_release_ignored();
	test_all_sample1_commands_reachable();
	if (failures != 0) {
		printf("  %d check(s) failed\n", failures);
		return 1;
	}
	return 0;
}
