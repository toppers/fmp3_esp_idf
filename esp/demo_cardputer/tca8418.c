/*
 *  TCA8418 の最小ドライバ。説明は tca8418.h。
 */
#include "tca8418.h"
#include "cardputer_m5.h"

#define REG_CFG			0x01U	/* bit0 KE_IEN */
#define REG_INT_STAT	0x02U	/* bit0 K_INT（1 を書いて消す） */
#define REG_KEY_LCK_EC	0x03U	/* bit3:0 FIFO 内のイベント数 */
#define REG_KEY_EVENT_A	0x04U	/* FIFO の先頭（読むと進む） */
#define REG_KP_GPIO1	0x1DU	/* ROW0-7 をキー走査に */
#define REG_KP_GPIO2	0x1EU	/* COL0-7 をキー走査に */
#define REG_KP_GPIO3	0x1FU	/* COL8-9 をキー走査に */

bool
tca8418_init(void)
{
	uint8_t	ev[10];

	if (!cp_m5_i2c_write(TCA8418_ADDR, REG_KP_GPIO1, 0xFFU)
			|| !cp_m5_i2c_write(TCA8418_ADDR, REG_KP_GPIO2, 0xFFU)
			|| !cp_m5_i2c_write(TCA8418_ADDR, REG_KP_GPIO3, 0x03U)
			|| !cp_m5_i2c_write(TCA8418_ADDR, REG_CFG, 0x01U)) {
		return false;
	}
	while (tca8418_read_events(ev, 10) > 0) {
		/* 起動前に溜まったイベントを捨てる */
	}
	return true;
}

int
tca8418_read_events(uint8_t *ev, int max)
{
	uint8_t	n = 0U;
	int		i, got = 0;

	if (!cp_m5_i2c_read(TCA8418_ADDR, REG_KEY_LCK_EC, &n, 1)) {
		return -1;
	}
	n &= 0x0FU;
	for (i = 0; i < (int) n && got < max; i++) {
		if (!cp_m5_i2c_read(TCA8418_ADDR, REG_KEY_EVENT_A, &ev[got], 1)) {
			return -1;
		}
		if (ev[got] != 0U) {
			got++;
		}
	}
	(void) cp_m5_i2c_write(TCA8418_ADDR, REG_INT_STAT, 0x1FU);
	return got;
}

int
tca8418_check(void)
{
	uint8_t	cfg = 0U, gpio1 = 0U;

	if (!cp_m5_i2c_read(TCA8418_ADDR, REG_CFG, &cfg, 1)
			|| !cp_m5_i2c_read(TCA8418_ADDR, REG_KP_GPIO1, &gpio1, 1)) {
		return TCA8418_CHECK_FAIL;
	}
	if (cfg == 0x01U && gpio1 == 0xFFU) {
		return TCA8418_CHECK_OK;
	}
	return tca8418_init() ? TCA8418_CHECK_REINIT : TCA8418_CHECK_FAIL;
}
