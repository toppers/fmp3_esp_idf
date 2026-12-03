/*
 *  Arduino T5 ファサード — WiFiClient（TCP クライアント）
 *
 *  正本: 非公開作業記録/20260813-arduino-t5/AC.md §2。
 *  顔は Arduino 純正、胴体は lwIP ソケット（arduino/core/arduino_net.c の
 *  extern "C" ard_net_*）。本ヘッダは lwip/esp のヘッダを一切 include しない
 *  ——2 層構成の境界（AC.md §1。hal_stub の stdlib.h が libstdc++ と衝突する
 *  ため、esp 側 include を M5GFX の C++ TU へ流せない）。
 *
 *  射程: connect/connected/write/print/available/read/stop のみ。
 *    ホスト名は解決しない（LWIP_DNS=0。connect(const char *) は
 *    **ドット区切り IPv4 文字列**のみ受ける）。WiFiServer/WiFiUDP は無い。
 */
#ifndef ARDUINO_T5_WIFICLIENT_H
#define ARDUINO_T5_WIFICLIENT_H

#include <stdint.h>
#include <stddef.h>

#include "WiFi.h"			/* IPAddress */

#ifndef __cplusplus
#error "WiFiClient.h は C++ 専用"
#endif

class WiFiClient {
public:
	WiFiClient(void) : _fd(-1), _eof(false) {}
	~WiFiClient(void) { stop(); }

	/*  接続（ブロッキング）。戻り値 1=成功 / 0=失敗（Arduino 純正と同値）  */
	int connect(IPAddress ip, uint16_t port);
	/*  ドット区切り IPv4 のみ（DNS 無し。不正な綴りは 0）  */
	int connect(const char *dotted, uint16_t port);

	/*  fd 有効かつ EOF 未到達  */
	uint8_t connected(void);

	size_t write(const uint8_t *buf, size_t len);
	size_t write(uint8_t c) { return write(&c, 1U); }
	size_t print(const char *s);

	/*  受信可能バイト数（FIONREAD 相当）  */
	int available(void);
	/*  1 バイト読む。無ければ -1  */
	int read(void);
	/*  戻り値: 読めたバイト数 / 0=今は無い / -1=切断・エラー  */
	int read(uint8_t *buf, size_t len);

	/*
	 *  want バイト溜まるまで待つ（最大 timeout_ms）。戻り値=その時点の available。
	 *  Arduino 純正には無いが、probe を「delay を撒いて祈る」形にしないための口。
	 *  待ちは C 胴体（dly_tsk）側で行う。
	 */
	int waitAvailable(int want, int timeout_ms);

	void stop(void);

	int fd(void) const { return _fd; }

private:
	int		_fd;
	bool	_eof;
};

#endif /* ARDUINO_T5_WIFICLIENT_H */
