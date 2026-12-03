/*
 *  Cardputer ADV のキー表（TCA8418 のキー番号 → 文字）と Shift
 *
 *  キー番号は実機で全キーを押して採った（2026-11-17、
 *  非公開作業記録/20261117-cardputer-sample1-demo/logs/t5-keyprobe.log）。
 *  Shift は押している間だけ効く（物理キーボード）。長押しで文字を繰り返さない
 *  （押下イベント 1 回につき 1 文字）。表に無いキー（Fn・Ctrl 等）は無視する。
 */
#ifndef CARDPUTER_KEYMAP_H
#define CARDPUTER_KEYMAP_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	uint8_t	code;		/* TCA8418 のキー番号（1..80） */
	char	normal;
	char	shifted;
	bool	is_shift;
} cp_key_t;

typedef struct {
	bool	shift;		/* Shift を押している間 true */
} cp_kstate_t;

extern const cp_key_t	*cp_keymap_find(uint8_t code);
/* イベント 1 件（ビット7: 1=押下）を処理し，入力する文字を返す（無ければ 0） */
extern int				cp_key_event(cp_kstate_t *s, uint8_t ev);

#endif /* CARDPUTER_KEYMAP_H */
