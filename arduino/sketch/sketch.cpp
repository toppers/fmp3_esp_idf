/*
 *  既定スケッチ — スケッチランナー（A-8）の動作を外部配線なしで判定できる形
 *
 *  正本: 非公開作業記録/20260814-arduino-sketch-runner/AC.md §4。
 *
 *  これは**利用者が差し替える前提**のファイルである。自分のスケッチを走らせる
 *  には `-DA1_ARDUINO_SKETCH_FILE=<自分の .cpp の絶対パス>` を渡す
 *  （本ファイルは無改変のまま残る）。
 *
 *  中身:
 *    setup() — Serial バナー / GPIO の読み返し（HIGH と LOW の両方）/
 *              内蔵 I2C バスの掃引（既知アドレスの ACK と空きアドレスの NACK）
 *    loop()  — GPIO を反転して読み返し、millis() とともに 1 行出して 500ms 待つ
 *
 *  ピンは T2/T4 probe と同じ選定（開放前提。根拠は
 *  非公開作業記録/20260813-arduino-t2/AC.md と 非公開作業記録/20260813-arduino-lx6/AC.md）:
 *    S3  (CoreS3)     GPIO=G8（Grove Port B）/ I2C=内蔵バス既定（SDA=G12・SCL=G11）
 *    LX6 (Core Basic) GPIO=G16（Grove Port C p1）/ I2C=G21/G22（内蔵＝Port A）
 */
#include "Arduino.h"
#include "Wire.h"

#include <sdkconfig.h>			/* CONFIG_IDF_TARGET_*（チップ判別） */

#if defined(CONFIG_IDF_TARGET_ESP32)
#define SK_GPIO			16
#define SK_GPIO_LBL		"G16"
#define SK_I2C_SDA		21
#define SK_I2C_SCL		22
#else
#define SK_GPIO			8
#define SK_GPIO_LBL		"G8"
#define SK_I2C_SDA		(-1)	/* -1 = ポート既定（CoreS3 内蔵バス G12/G11） */
#define SK_I2C_SCL		(-1)
#endif

/*  掃引の negative control に使う「地図に無い」アドレス（T4 probe と同じ）  */
#define SK_I2C_EMPTY	0x2AU

static int	sk_level;

void
setup(void)
{
	int		hi, lo;
	int		found = 0;
	uint8_t	a;

	Serial.begin(115200);
	Serial.println("[SKETCH] 既定スケッチ: GPIO 読み返し + I2C 掃引 (" SK_GPIO_LBL ")");

	/*  ---- GPIO: HIGH と LOW の**両方**を読み返す（片方だけでは定数実装を殺せない） ----  */
	pinMode(SK_GPIO, OUTPUT);
	digitalWrite(SK_GPIO, HIGH);
	hi = digitalRead(SK_GPIO);
	digitalWrite(SK_GPIO, LOW);
	lo = digitalRead(SK_GPIO);
	Serial.print("[SKETCH] GPIO 読み返し HIGH (期待1) =");
	Serial.println(hi);
	Serial.print("[SKETCH] GPIO 読み返し LOW  (期待0) =");
	Serial.println(lo);

	/*  ---- I2C: 内蔵バスを掃引（既知アドレスの ACK と空きアドレスの NACK） ----  */
	if (!Wire1.begin(SK_I2C_SDA, SK_I2C_SCL)) {
		Serial.println("[SKETCH] I2C begin FAIL");
	}
	Wire1.setClock(400000U);
	for (a = 0x08U; a < 0x78U; a++) {
		Wire1.beginTransmission(a);
		if (Wire1.endTransmission() == 0U) {
			found++;
			Serial.print("[SKETCH] I2C ACK 0x");
			Serial.println((int) a, HEX);
		}
	}
	Serial.print("[SKETCH] I2C ACK 合計 =");
	Serial.println(found);
	Wire1.beginTransmission((uint8_t) SK_I2C_EMPTY);
	Serial.print("[SKETCH] I2C 空きアドレス 0x2A の endTransmission (期待2) =");
	Serial.println((int) Wire1.endTransmission());

	sk_level = 0;
}

void
loop(void)
{
	sk_level = (sk_level == 0) ? 1 : 0;
	digitalWrite(SK_GPIO, (uint8_t) sk_level);
	Serial.print("[SKETCH] t=");
	Serial.print(millis());
	Serial.print("ms " SK_GPIO_LBL "=");
	Serial.println(digitalRead(SK_GPIO));
	delay(500);
}
