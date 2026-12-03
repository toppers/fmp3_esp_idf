/*
 *  Arduino T5 ファサード — WiFi（STA）
 *
 *  方針（非公開作業記録/20260805-arduino-p4-scope/DECISION.md §1）:
 *    「API の顔は Arduino 純正、実装の胴体は既存資産」。
 *    胴体は esp/wifi + esp/shim（STA 接続・scan・TCP は実機実証済み）で、
 *    C 側 arduino_wifi.c（_seam_wifi_srcs）が包む。本ヘッダと WiFi.cpp は
 *    esp のヘッダを一切 include しない（2 層構成の境界。正本
 *    非公開作業記録/20260813-arduino-t5/AC.md §1）。
 *
 *  射程: STA の begin/status/localIP/scanNetworks/SSID/RSSI/disconnect と
 *    **自動再接続ポリシー**（setAutoReconnect/getAutoReconnect。2026-08-14 の
 *    A-4 で追加。正本 非公開作業記録/20260814-arduino-a4-reconnect/AC.md）。
 *    ホスト名解決は無い（LWIP_DNS=0——IP 直指定のみ）。AP モード・イベント
 *    API は無い（AC.md「出さないもの」）。
 *  対象構成: m5+wifi 合成（seam-s3-m5-wifi）のみ。
 */
#ifndef ARDUINO_T5_WIFI_H
#define ARDUINO_T5_WIFI_H

#include <stdint.h>
#include <stddef.h>

#ifndef __cplusplus
#error "WiFi.h は C++ 専用（WiFiClass を提供する）"
#endif

/*  Arduino 純正と同値の接続状態  */
typedef enum {
	WL_IDLE_STATUS     = 0,
	WL_NO_SSID_AVAIL   = 1,
	WL_SCAN_COMPLETED  = 2,
	WL_CONNECTED       = 3,
	WL_CONNECT_FAILED  = 4,
	WL_CONNECTION_LOST = 5,
	WL_DISCONNECTED    = 6
} wl_status_t;

/*  最小 IPAddress（4 オクテット。raw はネットワークバイトオーダの u32）  */
class IPAddress {
public:
	IPAddress(void) : _raw(0U) {}
	IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
		: _raw(((uint32_t) d << 24) | ((uint32_t) c << 16) |
			   ((uint32_t) b << 8) | (uint32_t) a) {}
	explicit IPAddress(uint32_t raw_nbo) : _raw(raw_nbo) {}
	uint8_t operator[](int i) const { return (uint8_t) (_raw >> (8 * i)); }
	uint32_t raw(void) const { return _raw; }
	bool operator==(const IPAddress &o) const { return _raw == o._raw; }
	explicit operator bool(void) const { return _raw != 0U; }
private:
	uint32_t	_raw;	/* network byte order（lwip s_addr と同じ持ち方） */
};

class WiFiClass {
public:
	/*  戻り値=呼出し直後の status()（接続完了は waitForConnectResult で待つ）  */
	wl_status_t begin(const char *ssid, const char *pass);
	wl_status_t status(void);
	/*  status が確定（CONNECTED か DISCONNECTED）するまで待つ。内部 dly_tsk  */
	wl_status_t waitForConnectResult(unsigned long timeout_ms = 25000UL);
	IPAddress localIP(void);
	/*  **ユーザーによる意図的切断**。以後 begin() を呼ぶまで自動再接続しない  */
	void disconnect(void);

	/*  A-4: 自動再接続ポリシー（既定 ON。arduino-esp32 と同じ意味論）。
	 *  回線喪失（AP 側の切断・電波断）では再接続するが、上の disconnect() を
	 *  呼んだ後は再接続しない。再試行は最小 1 秒間隔・回数上限なし。  */
	void setAutoReconnect(bool on);
	bool getAutoReconnect(void);

	/*  ブロッキング scan。戻り値=件数（失敗は -1）  */
	int16_t scanNetworks(void);
	const char *SSID(int i);
	int32_t RSSI(int i);
};

extern WiFiClass WiFi;

#endif /* ARDUINO_T5_WIFI_H */
