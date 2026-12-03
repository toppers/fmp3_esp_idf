/*
 *  Cardputer ADV のキー表。説明は cardputer_keymap.h。
 *
 *  'o' の 46 だけは採取で記録されず（押し損ねか取りこぼし）、並びの規則
 *  （+4/+6 の交互）から推定した。実機の全キー確認で確かめる。
 */
#include <stddef.h>
#include "cardputer_keymap.h"

static const cp_key_t	cp_keys[] = {
	{  5, '1', '!', false }, { 11, '2', '@', false }, { 15, '3', '#', false },
	{ 21, '4', '$', false }, { 25, '5', '%', false }, { 31, '6', '^', false },
	{ 35, '7', '&', false }, { 41, '8', '*', false }, { 45, '9', '(', false },
	{ 51, '0', ')', false }, { 55, '-', '_', false }, { 61, '=', '+', false },
	{  6, 'q', 'Q', false }, { 12, 'w', 'W', false }, { 16, 'e', 'E', false },
	{ 22, 'r', 'R', false }, { 26, 't', 'T', false }, { 32, 'y', 'Y', false },
	{ 36, 'u', 'U', false }, { 42, 'i', 'I', false }, { 46, 'o', 'O', false },
	{ 52, 'p', 'P', false },
	{ 13, 'a', 'A', false }, { 17, 's', 'S', false }, { 23, 'd', 'D', false },
	{ 27, 'f', 'F', false }, { 33, 'g', 'G', false }, { 37, 'h', 'H', false },
	{ 43, 'j', 'J', false }, { 47, 'k', 'K', false }, { 53, 'l', 'L', false },
	{ 18, 'z', 'Z', false }, { 24, 'x', 'X', false }, { 28, 'c', 'C', false },
	{ 34, 'v', 'V', false }, { 38, 'b', 'B', false }, { 44, 'n', 'N', false },
	{ 48, 'm', 'M', false }, { 54, ',', '<', false }, { 58, '.', '>', false },
	{  7,  0,   0,  true  },		/* Shift */
};

const cp_key_t *
cp_keymap_find(uint8_t code)
{
	size_t	i;

	for (i = 0; i < sizeof(cp_keys) / sizeof(cp_keys[0]); i++) {
		if (cp_keys[i].code == code) {
			return &cp_keys[i];
		}
	}
	return NULL;
}

int
cp_key_event(cp_kstate_t *s, uint8_t ev)
{
	bool			press = (ev & 0x80U) != 0U;
	const cp_key_t	*k = cp_keymap_find((uint8_t) (ev & 0x7FU));

	if (k == NULL) {
		return 0;
	}
	if (k->is_shift) {
		s->shift = press;
		return 0;
	}
	if (!press) {
		return 0;
	}
	return (unsigned char) (s->shift ? k->shifted : k->normal);
}
