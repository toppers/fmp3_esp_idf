/*
 *  esp/demo_cardputer の TCA8418 ドライバのホスト単体テスト（I2C は偽物）
 *  主眼: 動作中に TCA8418 だけがリセットされた（設定が 0 に戻った）ことを
 *  tca8418_check() が見つけて設定し直すこと，I2C の失敗を報告すること。
 */
#include <stdio.h>
#include <string.h>
#include "tca8418.h"
#include "cardputer_m5.h"

static int	failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		printf("  %s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

/* 偽の TCA8418（レジスタ 256 個）と I2C */
static uint8_t	regs[256];
static bool		i2c_ok = true;

bool cp_m5_i2c_read(uint8_t addr, uint8_t reg, uint8_t *buf, int n)
{
	(void) addr;
	if (!i2c_ok) return false;
	for (int i = 0; i < n; i++) buf[i] = (reg == 0x04U) ? 0U : regs[reg];
	return true;
}
bool cp_m5_i2c_write(uint8_t addr, uint8_t reg, uint8_t val)
{
	(void) addr;
	if (!i2c_ok) return false;
	regs[reg] = val;
	return true;
}

static void
test_check_ok_after_init(void)
{
	memset(regs, 0, sizeof(regs)); i2c_ok = true;
	CHECK(tca8418_init());
	CHECK(tca8418_check() == TCA8418_CHECK_OK);
}

static void
test_check_reinits_after_chip_reset(void)
{
	memset(regs, 0, sizeof(regs)); i2c_ok = true;
	CHECK(tca8418_init());
	memset(regs, 0, sizeof(regs));		/* TCA8418 だけがリセットされた */
	CHECK(tca8418_check() == TCA8418_CHECK_REINIT);
	CHECK(regs[0x01] == 0x01U && regs[0x1D] == 0xFFU && regs[0x1E] == 0xFFU && regs[0x1F] == 0x03U);
	CHECK(tca8418_check() == TCA8418_CHECK_OK);
}

static void
test_check_reports_i2c_failure(void)
{
	memset(regs, 0, sizeof(regs)); i2c_ok = true;
	CHECK(tca8418_init());
	i2c_ok = false;
	CHECK(tca8418_check() == TCA8418_CHECK_FAIL);
}

int
main(void)
{
	test_check_ok_after_init();
	test_check_reinits_after_chip_reset();
	test_check_reports_i2c_failure();
	if (failures != 0) {
		printf("  %d check(s) failed\n", failures);
		return 1;
	}
	return 0;
}
