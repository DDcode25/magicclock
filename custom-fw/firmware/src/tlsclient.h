#pragma once
#include <WiFiClientSecure.h>
#include <lwip/netdb.h>

// Thread-safe name lookup. WiFi.hostByName() (Arduino-ESP32 2.0.x, used by every client connect)
// calls lwIP's dns_gethostbyname() straight from the calling task, but this lwIP has no core
// locking: the tcpip thread retransmits DNS queries from its timer at the same time, and the
// shared DNS table got corrupted (LoadProhibited in udp_sendto <- dns_tmr, task tiT, during a
// bitcoin fetch). getaddrinfo() runs the lookup inside the tcpip thread.
inline bool resolveHost(const char *host, IPAddress &ip) {
  if (ip.fromString(host)) return true;
  struct addrinfo hints = {}, *res = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host, nullptr, &hints, &res) != 0 || !res) return false;
  ip = IPAddress(((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr);
  freeaddrinfo(res);
  return true;
}

// Plain HTTP client that resolves with resolveHost().
class PlainClient : public WiFiClient {
 public:
  int connect(const char *host, uint16_t port, int32_t timeout) override {
    IPAddress ip;
    return resolveHost(host, ip) ? WiFiClient::connect(ip, port, timeout) : 0;
  }
};

// WiFiClientSecure with a fix for Arduino-ESP32 2.0.x: stop() ends with a memset of the SSL context,
// which leaves socket = 0 instead of -1, so the next stop() (HTTPClient's destructor, then the
// client's own) calls close(0). File descriptor 0 is usually a LittleFS file another task has open
// (web server, GIF player): it gets closed under that task, and LittleFS asserts (panic).
// Keeping socket at -1 after every stop makes the extra calls harmless.
class TlsClient : public WiFiClientSecure {
 public:
  // "помилка HTTP <code>"; for a failed connection (code < 0) also the TLS error and the largest free
  // heap block (a TLS handshake needs two ~17 KB buffers).
  String httpError(int code) {
    String e = "помилка HTTP " + String(code);
    if (code < 0) {
      char buf[8];
      e += " tls " + String(lastError(buf, sizeof buf)) + " mem " + String(ESP.getMaxAllocHeap() / 1024) + "K";
    }
    return e;
  }
  // HTTPClient connects by name: resolve with resolveHost(), keep the name for SNI.
  int connect(const char *host, uint16_t port, int32_t timeout) override {
    IPAddress ip;
    if (!resolveHost(host, ip)) return 0;
    _timeout = timeout;
    return WiFiClientSecure::connect(ip, port, host, nullptr, nullptr, nullptr);
  }
  TlsClient() { setInsecure(); }  // public, read-only data; no CA bundle on the device
  ~TlsClient() { stop(); }        // leaves -1 for the base destructor's stop()
  void stop() override {
    WiFiClientSecure::stop();
    sslclient->socket = -1;
  }
};
