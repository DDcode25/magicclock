#include "net.h"
#include <WiFi.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <time.h>
#include "board.h"
#include "diag.h"
#include "store.h"

namespace net {

static const uint32_t CONNECT_TIMEOUT_MS = 20000;
static const uint32_t LINK_LOST_AP_MS = 120000;  // open the AP after this long without STA
static const uint32_t RETRY_MS = 60000;          // offline: look for a known network this often
static const int KNOWN_MAX = 5;
static const char *KNOWN_FILE = "/.sys/wifis.json";  // {"list":[{"a":ssid,"p":pass},...]}, newest first

static DNSServer dns;
static bool ap = false;
static String staSsid;
static uint32_t lastConnectedMs = 0, lastRetryMs = 0;
static SemaphoreHandle_t radio = xSemaphoreCreateMutex();  // scans (web task) vs. reconnects (loop)

struct Known {
  String ssid, pass;
};

static int loadKnown(Known *out) {
  JsonDocument doc = store::load(KNOWN_FILE);
  int n = 0;
  for (JsonObject o : doc["list"].as<JsonArray>()) {
    if (n == KNOWN_MAX) break;
    String a = o["a"] | "";
    if (a.length()) out[n].ssid = a, out[n].pass = o["p"] | "", n++;
  }
  return n;
}

// Puts ssid first (most recent), drops its old entry and anything past KNOWN_MAX.
static bool remember(const String &ssid, const String &pass) {
  Known k[KNOWN_MAX];
  int n = loadKnown(k);
  JsonDocument doc;
  JsonArray list = doc["list"].to<JsonArray>();
  JsonObject first = list.add<JsonObject>();
  first["a"] = ssid, first["p"] = pass;
  for (int i = 0; i < n && list.size() < KNOWN_MAX; i++) {
    if (k[i].ssid == ssid) continue;
    JsonObject o = list.add<JsonObject>();
    o["a"] = k[i].ssid, o["p"] = k[i].pass;
  }
  return store::save(KNOWN_FILE, doc);
}

// AP_SSID plus the last 4 hex digits of the station MAC: several devices without Wi-Fi can be told apart.
String apSsid() {
  String m = WiFi.macAddress();
  m.replace(":", "");
  return String(AP_SSID) + '-' + m.substring(m.length() - 4);
}

static void startAp() {
  if (ap) return;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apSsid().c_str());
  dns.start(53, "*", WiFi.softAPIP());
  ap = true;
  Serial.printf("WiFi: AP %s at %s\n", apSsid().c_str(), WiFi.softAPIP().toString().c_str());
}

static void stopAp() {
  if (!ap) return;
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  ap = false;
}

// Blocking scan. A STA that keeps retrying a missing network makes scans fail, so the retries are
// stopped first (the next reconnect starts them again).
static int scan() {
  if (WiFi.status() != WL_CONNECTED) WiFi.disconnect(false, false);
  int n = WiFi.scanNetworks(false, false);
  if (n < 0) {
    delay(300);
    n = WiFi.scanNetworks(false, false);
  }
  return n;
}

// Scans and starts connecting to the strongest known network in range. Holds the radio lock.
static bool connectKnown() {
  Known k[KNOWN_MAX];
  int n = loadKnown(k);
  if (!n) return false;
  int found = scan(), best = -1, bestRssi = -1000;
  for (int i = 0; i < found; i++)
    for (int j = 0; j < n; j++)
      if (WiFi.SSID(i) == k[j].ssid && WiFi.RSSI(i) > bestRssi) best = j, bestRssi = WiFi.RSSI(i);
  WiFi.scanDelete();
  if (best < 0) {
    Serial.println("WiFi: no known network in range");
    return false;
  }
  staSsid = k[best].ssid;
  Serial.printf("WiFi: connecting to %s (%d dBm)\n", staSsid.c_str(), bestRssi);
  WiFi.begin(k[best].ssid.c_str(), k[best].pass.c_str());
  return true;
}

void begin(void (*waiting)(int pct)) {
  WiFi.persistent(false);  // credentials live in /.sys, not NVS
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(HOSTNAME);
  WiFi.setAutoReconnect(true);

  // The stock config.json holds the network saved last; older firmware knew only that one.
  String a = store::getStr("/.sys/config.json", "a", "");
  Known k[KNOWN_MAX];
  int n = loadKnown(k);
  if (a.length() && (!n || k[0].ssid != a)) remember(a, store::getStr("/.sys/config.json", "p", ""));
  staSsid = a;

  bool ok = false;
  xSemaphoreTake(radio, portMAX_DELAY);
  if (connectKnown()) {
    uint32_t t0 = millis();
    while (millis() - t0 < CONNECT_TIMEOUT_MS && WiFi.status() != WL_CONNECTED) {
      delay(200);
      if (waiting) waiting((millis() - t0) * 100 / CONNECT_TIMEOUT_MS);
    }
    ok = WiFi.status() == WL_CONNECTED;
  }
  xSemaphoreGive(radio);
  lastRetryMs = millis();
  if (ok) {
    lastConnectedMs = millis();
    Serial.printf("WiFi: %s\n", WiFi.localIP().toString().c_str());
  } else {
    startAp();
  }
  MDNS.begin(HOSTNAME);
  MDNS.addService("http", "tcp", 80);
  applyTime();
}

void loop() {
  if (ap) dns.processNextRequest();
  if (WiFi.status() == WL_CONNECTED) {
    lastConnectedMs = millis();
  } else {
    if (!ap && millis() - lastConnectedMs > LINK_LOST_AP_MS) startAp();
    // Moved to another place, or the router is back: look for any known network. Not while someone
    // is on the setup AP (a scan and a new STA channel would drop them).
    if (millis() - lastConnectedMs > 30000 && millis() - lastRetryMs > RETRY_MS &&
        (!ap || WiFi.softAPgetStationNum() == 0) && xSemaphoreTake(radio, 0)) {
      connectKnown();
      xSemaphoreGive(radio);
      lastRetryMs = millis();
    }
  }
  // Once the STA link is back and the AP has no clients, close it again.
  static uint32_t lastCheck = 0;
  if (ap && WiFi.status() == WL_CONNECTED && millis() - lastCheck > 60000) {
    lastCheck = millis();
    if (WiFi.softAPgetStationNum() == 0) stopAp();
  }
}

bool connected() { return WiFi.status() == WL_CONNECTED; }
bool apActive() { return ap; }
String ip() { return connected() ? WiFi.localIP().toString() : (ap ? WiFi.softAPIP().toString() : String("-")); }
String ssid() { return staSsid; }

void applyTime() {
  // Auto: Europe/Kyiv with DST (EET/EEST). Manual: fixed offset; POSIX TZ sign is inverted.
  char tz[40] = "EET-2EEST,M3.5.0/3,M10.5.0/4";
  int off = settings.tzOffsetMin;
  if (settings.tzManual)
    snprintf(tz, sizeof tz, "UTC%c%d:%02d", off >= 0 ? '-' : '+', abs(off) / 60, abs(off) % 60);
  configTzTime(tz, settings.ntpServer.c_str(), "pool.ntp.org", "time.windows.com");
}

bool timeValid() { return time(nullptr) > 1700000000; }

static SemaphoreHandle_t fetchMutex = xSemaphoreCreateMutex();
// TLS reserve. A handshake needs ~40 KB in few large blocks (two 16.7 KB record buffers, bignums);
// minutes after boot small long-lived allocations have split the heap so that no such block is left
// (MBEDTLS_ERR_SSL_ALLOC_FAILED / MPI_ALLOC_FAILED). One block is taken at boot, while the heap is
// whole, and given back only for the duration of a fetch: the TLS buffers then land in it.
static const size_t TLS_RESERVE = 44 * 1024;
static void *reserve = nullptr;

// After the first fetch the largest free block is often a bit smaller than TLS_RESERVE: then the
// reserve holds the largest block there is (down to 32 KB), so that block at least stays whole.
static size_t reserved = 0;

void reserveTls() {
  if (reserve) return;
  size_t want = min(TLS_RESERVE, heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) & ~(size_t)15);
  if (want < 32 * 1024) return;
  reserve = heap_caps_malloc(want, MALLOC_CAP_8BIT);
  reserved = reserve ? want : 0;
}

static uint32_t heapAtLock = 0;
void fetchLock() {
  xSemaphoreTake(fetchMutex, portMAX_DELAY);
  free(reserve);
  reserve = nullptr;
  heapAtLock = ESP.getFreeHeap();
}
void fetchUnlock() {
  diag::fetchDone(heapAtLock);  // a fetch that keeps >8 KB is logged (TLS buffers are ~17 KB)
  diag::crumb(diag::FETCH, "idle");
  reserveTls();  // may fail on a fragmented heap; retried after the next fetch
  xSemaphoreGive(fetchMutex);
}

size_t tlsReserved() { return reserve ? reserved : 0; }

String scanJson() {
  xSemaphoreTake(radio, portMAX_DELAY);
  int n = scan();
  String j = "{\"aps\":[";
  for (int i = 0; i < n; i++) {
    int q = constrain(2 * (WiFi.RSSI(i) + 100), 0, 100);
    String s = WiFi.SSID(i);
    s.replace("\\", "\\\\");
    s.replace("\"", "\\\"");
    if (i) j += ",";
    j += "{\"ss\":\"" + s + "\",\"r\":" + q + ",\"e\":" + (WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? 0 : 1) + "}";
  }
  WiFi.scanDelete();
  xSemaphoreGive(radio);
  lastRetryMs = millis();  // the STA retries stopped for the scan: reconnect after RETRY_MS
  return j + "]}";
}

bool saveWifi(const String &s, const String &p) {
  JsonDocument doc;
  doc["a"] = s;
  doc["p"] = p;
  return store::save("/.sys/config.json", doc) && remember(s, p);
}

String knownJson() {
  Known k[KNOWN_MAX];
  int n = loadKnown(k);
  JsonDocument doc;
  JsonArray list = doc["list"].to<JsonArray>();
  for (int i = 0; i < n; i++) list.add(k[i].ssid);
  doc["current"] = WiFi.status() == WL_CONNECTED ? WiFi.SSID() : String("");
  String out;
  serializeJson(doc, out);
  return out;
}

bool forgetWifi(const String &ssid) {
  Known k[KNOWN_MAX];
  int n = loadKnown(k);
  JsonDocument doc;
  JsonArray list = doc["list"].to<JsonArray>();
  for (int i = 0; i < n; i++) {
    if (k[i].ssid == ssid) continue;
    JsonObject o = list.add<JsonObject>();
    o["a"] = k[i].ssid, o["p"] = k[i].pass;
  }
  return store::save(KNOWN_FILE, doc);
}

}  // namespace net
