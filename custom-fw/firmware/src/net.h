#pragma once
#include <Arduino.h>

namespace net {

// Remembers the last 5 networks (/.sys/wifis.json, newest first; the stock /.sys/config.json
// {"a":ssid,"p":pass} holds the last saved one) and connects to the strongest of them in range.
// If none is reachable (or the link stays down), opens the AP "UASmartBox-XXXX" (last 4 hex digits of the MAC) at 192.168.4.1 with a
// captive DNS so the device can always be reached for setup and OTA; while offline it looks for a
// known network every minute (not while a client is on the AP).
void begin(void (*waiting)(int pct) = nullptr);  // waiting: Wi-Fi connect progress
void loop();

bool connected();
String apSsid();  // name of the setup AP: UASmartBox-XXXX
bool apActive();
String ip();     // STA IP, or AP IP when only the AP is up
String ssid();

void applyTime();      // (re)configure NTP and timezone from settings

// Background fetches (alerts over TLS, weather) take this so they never run at the same time:
// two at once run short of RAM next to the map sprite and the GIF decoder.
void fetchLock();
void fetchUnlock();
// Takes the TLS reserve (see net.cpp); call first thing at boot, before the tasks start.
void reserveTls();
size_t tlsReserved();  // bytes held for the next fetch (0: none)
bool timeValid();

String scanJson();     // {"aps":[{"ss":..,"r":quality%,"e":0|1}]} for /wifi.json
bool saveWifi(const String &ssid, const String &pass);  // also remembers it
String knownJson();    // {"list":[ssid,...],"current":ssid} for /wifiknown.json (no passwords)
bool forgetWifi(const String &ssid);

}  // namespace net
