/*
 *  Tab5 縦置き（720x1280）の下部 480px に置く QWERTY キーボードの配置と Shift 状態
 *  （2026-11-16 ユーザー判断で横置きから変更。端末の文字を大きくするため）
 *
 *  描画はしない（描くのは表示タスク）。座標は画面座標（横置き・回転後）。
 *  4 行・各行高さ 120。キー幅は KBD_W/11=65。各行は中央に寄せる
 *  （2026-11-17 ユーザー要望。キー数の少ない行は左右に余白ができる）。SHIFT は 4 行目の先頭。
 *  Shift は 1 回押すと次の 1 キーだけ効く（英字は大文字。数字・記号は不変）。
 */
#ifndef KBD_LAYOUT_H
#define KBD_LAYOUT_H

#include <stdbool.h>

#define KBD_Y0		800		/* キーボード領域の上端 */
#define KBD_W		720
#define KBD_H		480
#define KBD_ROWS	4
#define KBD_ROW_H	(KBD_H / KBD_ROWS)
#define KBD_KEY_W	(KBD_W / 11)
#define KBD_MARGIN	4		/* キーの内側の縁。ここに触れても押したことにしない */

typedef struct {
	int		x, y, w, h;
	char	normal;
	char	shifted;
	bool	is_shift;
} kbd_key_t;

typedef struct {
	bool	shift;
} kbd_state_t;

extern int				kbd_key_count(void);
extern const kbd_key_t	*kbd_key_at(int i);
extern const kbd_key_t	*kbd_hit(int x, int y);
extern int				kbd_press(kbd_state_t *s, const kbd_key_t *k);
extern int				kbd_on_touch(kbd_state_t *s, bool was_pressed, int x, int y);

#endif /* KBD_LAYOUT_H */
