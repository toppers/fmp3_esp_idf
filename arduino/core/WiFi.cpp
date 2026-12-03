/*
 *  Arduino T5 — WiFiClass の顔（C 胴体 ard_wifi_* への薄い写像）
 *
 *  正本: 非公開作業記録/20260813-arduino-t5/AC.md §2。esp のヘッダは include
 *  しない（2 層構成の境界）。kernel.h も include しない（C++ TU 規約）。
 */
#include "WiFi.h"

extern "C" {
	int ard_wifi_begin(const char *ssid, const char *pass);
	int ard_wifi_status(void);
	int ard_wifi_wait_connected(int timeout_ms);
	uint32_t ard_wifi_local_ip(void);
	void ard_wifi_disconnect(void);
	void ard_wifi_set_auto_reconnect(int on);
	int ard_wifi_get_auto_reconnect(void);
	int ard_wifi_scan(void);
	const char *ard_wifi_scan_ssid(int i);
	int ard_wifi_scan_rssi(int i);
}

wl_status_t
WiFiClass::begin(const char *ssid, const char *pass)
{
	return (wl_status_t) ard_wifi_begin(ssid, pass);
}

wl_status_t
WiFiClass::status(void)
{
	return (wl_status_t) ard_wifi_status();
}

wl_status_t
WiFiClass::waitForConnectResult(unsigned long timeout_ms)
{
	return (wl_status_t) ard_wifi_wait_connected((int) timeout_ms);
}

IPAddress
WiFiClass::localIP(void)
{
	return IPAddress(ard_wifi_local_ip());
}

void
WiFiClass::disconnect(void)
{
	ard_wifi_disconnect();
}

void
WiFiClass::setAutoReconnect(bool on)
{
	ard_wifi_set_auto_reconnect(on ? 1 : 0);
}

bool
WiFiClass::getAutoReconnect(void)
{
	return ard_wifi_get_auto_reconnect() != 0;
}

int16_t
WiFiClass::scanNetworks(void)
{
	return (int16_t) ard_wifi_scan();
}

const char *
WiFiClass::SSID(int i)
{
	return ard_wifi_scan_ssid(i);
}

int32_t
WiFiClass::RSSI(int i)
{
	return (int32_t) ard_wifi_scan_rssi(i);
}

WiFiClass WiFi;
