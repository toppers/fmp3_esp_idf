/*
 *  05_wifi_client — Wi-Fi STA 接続と TCP クライアント（T5・A-4）
 *
 *  ビルド（m5+wifi 合成のみ。依存ライブラリの事前生成が要る）:
 *
 *    cmake --preset seam-s3-m5-wifi -B build/ard-ex05 \
 *      -DA1_ARDUINO_T1=ON -DA1_ARDUINO_T5=ON \
 *      -DA1_ARDUINO_SKETCH=ON \
 *      -DA1_ARDUINO_SKETCH_FILE=$PWD/arduino/examples/05_wifi_client.cpp \
 *      -DA1_ALLOW_NONGOLDEN=ON
 *    # 実 AP へ繋ぐときだけ -DA1_LIVE_CREDS=ON を足す（既定はダミー creds）
 *
 *  ホスト名は使えない（DNS 無効）——IP 直指定のみ。
 *  資格情報はコードに書かず、ビルド時注入（供給元の -DA1_LIVE_CREDS=ON）から
 *  取得するのが供給元の作法（ard_wifi_default_ssid/_pass）。
 *  自動再接続は既定 ON（A-4）。loop() で status() を回すと再接続が進む。
 */
#include "Arduino.h"
#include "WiFi.h"
#include "WiFiClient.h"

extern "C" const char *ard_wifi_default_ssid(void);
extern "C" const char *ard_wifi_default_pass(void);

void
setup(void)
{
	Serial.begin(115200);
	Serial.println("[SKETCH] 05_wifi_client: STA 接続 -> TCP 送信");

	WiFi.begin(ard_wifi_default_ssid(), ard_wifi_default_pass());
	if (WiFi.waitForConnectResult(25000UL) != WL_CONNECTED) {
		Serial.println("[SKETCH] connect failed");
		return;
	}
	Serial.print("[SKETCH] connected. localIP oct0 =");
	Serial.println(WiFi.localIP()[0]);

	{
		WiFiClient	client;

		if (client.connect(IPAddress(192, 168, 1, 48), 5001)) {	/* 例: LAN 内サーバ */
			client.print("hello over TCP\n");
			while (client.available() == 0) {
				delay(10);
			}
			Serial.print("[SKETCH] reply bytes =");
			Serial.println(client.available());
			client.stop();
		}
		else {
			Serial.println("[SKETCH] TCP connect failed");
		}
	}
}

void
loop(void)
{
	/*  status() を回すと A-4 の自動再接続ポンプが進む（Arduino の慣用）  */
	Serial.print("[SKETCH] WiFi.status() =");
	Serial.println((int) WiFi.status());
	delay(5000);
}
