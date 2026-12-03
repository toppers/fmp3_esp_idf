/*
 *  単一生産者・単一消費者の文字リング（esp/console 内部用）
 *
 *  生産者と消費者が別のコアに居てもよいように，「中身を書いてから添字を
 *  進める」順序を release/acquire のフェンスで保証する（2026-11-16 に
 *  2 コア対応で追加。Tab5 デモでは serial.c とログタスクが CLS_SERIAL＝PRC1，
 *  表示タスクも PRC1 なので実際には同じコアだが，前提に頼らない）。
 *  容量は size（2 のべき乗でなくてよい）。1 要素を空けて満杯と空を区別する。
 */
#ifndef CONSOLE_RING_H
#define CONSOLE_RING_H

#include <stdbool.h>

typedef struct {
	char				*buf;
	unsigned int		size;		/* buf の要素数（容量 + 1） */
	volatile unsigned int	head;	/* 次に書く位置（生産者だけが進める） */
	volatile unsigned int	tail;	/* 次に読む位置（消費者だけが進める） */
} console_ring_t;

static inline void
console_ring_init(console_ring_t *r, char *buf, unsigned int size)
{
	r->buf = buf;
	r->size = size;
	r->head = 0U;
	r->tail = 0U;
}

static inline unsigned int
console_ring_count(const console_ring_t *r)
{
	unsigned int	h = r->head, t = r->tail;

	return (h >= t) ? (h - t) : (r->size - t + h);
}

static inline unsigned int
console_ring_space(const console_ring_t *r)
{
	return r->size - 1U - console_ring_count(r);
}

static inline bool
console_ring_put(console_ring_t *r, char c)
{
	unsigned int	h = r->head;
	unsigned int	next = (h + 1U == r->size) ? 0U : h + 1U;

	if (next == r->tail) {
		return false;
	}
	r->buf[h] = c;
	__atomic_thread_fence(__ATOMIC_RELEASE);
	r->head = next;
	return true;
}

static inline bool
console_ring_get(console_ring_t *r, char *c)
{
	unsigned int	t = r->tail;

	if (t == r->head) {
		return false;
	}
	__atomic_thread_fence(__ATOMIC_ACQUIRE);
	*c = r->buf[t];
	__atomic_thread_fence(__ATOMIC_RELEASE);
	r->tail = (t + 1U == r->size) ? 0U : t + 1U;
	return true;
}

#endif /* CONSOLE_RING_H */
