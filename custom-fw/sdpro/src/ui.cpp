#include "fw_version.h"
#include "ui.h"
#include <TFT_eSPI.h>
#include <time.h>
#include "alerts.h"
#include "apps.h"
#include "board.h"
#include "clock.h"
#include "fonts.h"
#include "net.h"
#include "outage.h"
#include "store.h"
#include "weather.h"

namespace ui {

static TFT_eSPI tft;
static bool msgShown = false;

static int current = 0;
static bool dirty = true;
static uint32_t shownSince = 0;  // when the current app came up (auto rotation)

// Backlight is active-low: duty 255 = off, 0 = full brightness.
static void setBacklight(int pct) {
  int level = pct <= 0 ? 0 : map(pct, 1, 100, 4, 255);
  analogWrite(PIN_BACKLIGHT, 255 - level);
}

static int effectiveBrightness() {
  if (!settings.nightEnabled || !net::timeValid()) return settings.brightness;
  struct tm t;
  time_t now = time(nullptr);
  localtime_r(&now, &t);
  int h = t.tm_hour, a = settings.nightFrom, b = settings.nightTo;
  bool night = a <= b ? (h >= a && h < b) : (h >= a || h < b);
  return night ? settings.nightBrightness : settings.brightness;
}

// System messages (boot, restart, update): large bold text, word-wrapped to the screen width and
// centred as one block. Each part starts on a new line in its own colour.
struct Part {
  const char *text;
  uint16_t color;
};

static void drawBlock(std::initializer_list<Part> parts) {
  static const int LINE_H = 36, MAX_LINES = 6;
  String lines[MAX_LINES];
  uint16_t colors[MAX_LINES];
  int n = 0;
  useFont(tft, FONT_HUGE);
  for (const Part &p : parts) {
    String rest = p.text, line;
    while (rest.length() && n < MAX_LINES) {
      int sp = rest.indexOf(' ');
      String word = sp < 0 ? rest : rest.substring(0, sp);
      rest = sp < 0 ? String() : rest.substring(sp + 1);
      String tryLine = line.length() ? line + " " + word : word;
      if (line.length() && tft.textWidth(tryLine) > 232) {
        lines[n] = line, colors[n++] = p.color;
        line = word;
      } else {
        line = tryLine;
      }
    }
    if (line.length() && n < MAX_LINES) lines[n] = line, colors[n++] = p.color;
  }
  tft.setTextDatum(MC_DATUM);
  int y = 120 - (n - 1) * LINE_H / 2;
  for (int i = 0; i < n; i++, y += LINE_H) {
    useFont(tft, FONT_HUGE);  // a single word wider than the screen: next smaller font
    if (tft.textWidth(lines[i]) > 236) useFont(tft, FONT_LARGE);
    if (tft.textWidth(lines[i]) > 236) useFont(tft, FONT_SMALL);
    tft.setTextColor(colors[i], TFT_BLACK);
    tft.drawString(lines[i], 120, y);
  }
}

static String keyOf(int i) { return String(appKey(i)); }

// Screen switch log (/sys.json "switches"): why each app came up, newest first, since boot. Where
// `current` changes, `why` is set first; the UI loop logs the switch (no locking with the web task).
enum Why : uint8_t { W_BOOT, W_TOUCH, W_WEB, W_AUTO, W_ALERT, W_CHANGE, W_BACK, W_DISABLED };
static volatile uint8_t why = W_BOOT;
struct Switch {
  time_t at;    // 0: clock not set yet, see up
  uint32_t up;  // seconds since boot
  int8_t from, to;
  uint8_t why;
};
static const int SWITCH_LOG = 12;
static Switch switches[SWITCH_LOG];
static int switchCount = 0, switchHead = 0, logged = -1;

static const __FlashStringHelper *whyName(uint8_t w) {
  switch (w) {
    case W_BOOT: return F("boot");
    case W_TOUCH: return F("touch");
    case W_WEB: return F("web");
    case W_AUTO: return F("auto rotation");
    case W_ALERT: return F("home alert");
    case W_CHANGE: return F("alerts changed");
    case W_BACK: return F("back after alert");
    default: return F("app disabled");
  }
}

static void logSwitch() {
  int now = current;
  if (now == logged) return;
  Switch &s = switches[switchHead];
  s.at = net::timeValid() ? time(nullptr) : 0;
  s.up = millis() / 1000;
  s.from = logged, s.to = now, s.why = why;
  switchHead = (switchHead + 1) % SWITCH_LOG;
  if (switchCount < SWITCH_LOG) switchCount++;
  logged = now;
}

String switchesJson() {
  String j = F("[");
  for (int k = 0; k < switchCount; k++) {
    const Switch &s = switches[(switchHead - 1 - k + 2 * SWITCH_LOG) % SWITCH_LOG];
    char t[24];
    if (s.at) {
      struct tm tm;
      localtime_r(&s.at, &tm);
      strftime(t, sizeof t, "%d.%m %H:%M:%S", &tm);
    } else {
      snprintf(t, sizeof t, "+%lus", (unsigned long)s.up);
    }
    if (k) j += ',';
    j += F("{\"at\":\"");
    j += t;
    j += F("\",\"from\":\"");
    j += s.from < 0 ? String('-') : keyOf(s.from);
    j += F("\",\"to\":\"");
    j += keyOf(s.to);
    j += F("\",\"why\":\"");
    j += whyName(s.why);
    j += F("\"}");
  }
  return j + ']';
}

// Position of app index k in APP_ORDER.
static int orderPos(int k) {
  for (int i = 0; i < APP_COUNT; i++)
    if (APP_ORDER[i] == k) return i;
  return 0;
}

// First enabled app at or after app `from` going `dir` (+1 / -1) through APP_ORDER, wrapping.
static int firstEnabled(int from, int dir) {
  int p = orderPos(from);
  for (int i = 0; i < APP_COUNT; i++) {
    int k = APP_ORDER[((p + dir * i) % APP_COUNT + APP_COUNT) % APP_COUNT];
    if (settings.appEnabled[k]) return k;
  }
  return APP_ORDER[0];
}

void begin() {
  analogWriteRange(255);
  analogWriteFreq(5000);
  pinMode(PIN_BACKLIGHT, OUTPUT);
  setBacklight(0);  // keep dark while the panel initializes
  tft.init();
  tft.fillScreen(TFT_BLACK);
  setBacklight(settings.brightness);
  current = firstEnabled(settings.bootApp >= 0 ? settings.bootApp : APP_ORDER[0], 1);
  dirty = true;
}

// No touch to find the address: after boot the network and IP stay up for a few seconds.
static uint32_t ipUntil = 0;
static void drawSettings();
void showIp() {
  drawSettings();
  msgShown = true;
  ipUntil = millis() + 8000;
}

void applySettings() {
  msgShown = false;
  if (!settings.appEnabled[current]) why = W_DISABLED, current = firstEnabled(current, 1);
  setBacklight(effectiveBrightness());
  dirty = true;
}

void next(int dir) {
  msgShown = false;
  why = W_WEB;
  int step = dir >= 0 ? 1 : -1;
  current = firstEnabled(APP_ORDER[(orderPos(current) + step + APP_COUNT) % APP_COUNT], step);
  dirty = true;
}

// /set?enter (long press on the SmallTV): outage today <-> tomorrow.
void enter() {
  if (current == APP_OUTAGE) return outagescreen::toggleDay(tft);
  dirty = true;
}

bool open(const String &name) {
  for (int i = 0; i < APP_COUNT; i++) {
    if (name.equalsIgnoreCase(appName(i)) || name.equalsIgnoreCase(appKey(i))) {
      if (!settings.appEnabled[i]) return false;
      msgShown = false;
      why = W_WEB;
      current = i;
      dirty = true;
      return true;
    }
  }
  return false;
}

String stateJson() {
  return String(F("{\"app\":\"")) + appKey(current) + F("\",\"message\":") + (msgShown ? 1 : 0) + '}';
}

// Progress bar under a message (boot, OTA): frame once, then only the newly filled part.
static int progShown = -1;
static void drawProgress(int pct) {
  static const int X = 30, Y = 192, W = 180, H = 12;
  pct = constrain(pct, 0, 100);
  if (progShown < 0 || pct < progShown) {
    tft.drawRect(X, Y, W, H, TFT_DARKGREY);
    tft.fillRect(X + 2, Y + 2, W - 4, H - 4, TFT_BLACK);
    progShown = 0;
  }
  int from = (W - 4) * progShown / 100, to = (W - 4) * pct / 100;
  if (to > from) tft.fillRect(X + 2 + from, Y + 2, to - from, H - 4, TFT_ORANGE);
  progShown = pct;
}

static void drawMessage(const char *title, const char *text) {
  tft.fillScreen(TFT_BLACK);
  progShown = -1;
  drawBlock({{title, TFT_ORANGE}, {text, TFT_WHITE}});
}

// Single-threaded: drawn right away, also from web handlers; stays up until the next app change.
void message(const String &title, const String &text) {
  drawMessage(title.c_str(), text.c_str());
  msgShown = true;
  ipUntil = 0;
}

void progress(int pct) {
  if (msgShown && pct != progShown) drawProgress(pct);
}

// Device info, like the stock Settings screen: firmware, Wi-Fi mode, SSID, IP.
static void drawSettings() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  useFont(tft, FONT_LARGE);
  tft.setTextColor(TFT_ORANGE, TFT_BLACK);
  tft.drawString(F("UA Smart Box"), 120, 40);
  useFont(tft, FONT_SMALL);
  const __FlashStringHelper *labels[] = {F("Версія"), F("Wi-Fi"), F("Мережа"), F("IP")};
  String values[] = {F(FW_VERSION), net::connected() ? F("клієнт") : net::apActive() ? F("точка доступу") : F("немає"),
                     net::connected() ? net::ssid() : net::apActive() ? net::apSsid() : String('-'), net::ip()};
  for (int i = 0; i < 4; i++) {
    tft.setTextDatum(MR_DATUM);
    tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
    tft.drawString(labels[i], 92, 90 + i * 30);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString(values[i], 102, 90 + i * 30);
  }
}

// Placeholder screen until each app is implemented: name, clock, network.
static bool isPlaceholder() {
  return current != APP_ALERTS && current != APP_SETTINGS && current != APP_CLOCK && current != APP_WEATHER &&
         current != APP_OUTAGE;
}

static void drawApp() {
  static int shown = -1;
  if (shown == APP_ALERTS && current != APP_ALERTS) alerts::hide();
  shown = current;
  shownSince = millis();
  if (current == APP_ALERTS) return alerts::draw(tft);
  if (current == APP_SETTINGS) return drawSettings();
  if (current == APP_CLOCK) return clockapp::draw(tft);
  if (current == APP_WEATHER) return weather::draw(tft);
  if (current == APP_OUTAGE) return outagescreen::draw(tft);
  tft.fillScreen(TFT_BLACK);
  tft.fillRect(0, 0, 240, 36, 0x18E3);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_ORANGE, 0x18E3);
  useFont(tft, FONT_LARGE);
  tft.drawString(appLabel(current), 120, 19);
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  useFont(tft, FONT_SMALL);
  tft.drawString(F("незабаром"), 120, 160);
}

static void drawStatus() {
  char buf[16] = "--:--:--";
  if (net::timeValid()) {
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    strftime(buf, sizeof buf, "%H:%M:%S", &t);
  }
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextPadding(230);
  useFont(tft, FONT_BUILTIN);
  tft.drawString(buf, 120, 105, 7);
  tft.setTextColor(net::connected() ? TFT_GREEN : TFT_YELLOW, TFT_BLACK);
  String status = net::connected() ? net::ip() : (net::apActive() ? String(F("Точка доступу ")) + net::ip() : String(F("немає мережі")));
  tft.fillRect(0, 210, 240, 22, TFT_BLACK);
  tft.setTextPadding(0);
  useFont(tft, FONT_SMALL);
  tft.drawString(status, 120, 220);
}

void loop() {
  if (ipUntil && (int32_t)(millis() - ipUntil) >= 0) {  // boot info shown long enough
    ipUntil = 0;
    msgShown = false;
    dirty = true;
  }
  if (msgShown) return;  // keep the notice up (e.g. during OTA)

  // Auto rotation (setting): the enabled apps take turns, each for its own time (not while the alert
  // map is up because of an alert).
  static int autoReturnApp = -1;
  int sec = settings.appSec[current];
  if (settings.autoNext && sec > 0 && autoReturnApp < 0 && !alerts::blinkingNow() && millis() - shownSince > (uint32_t)sec * 1000) {
    int nextApp = firstEnabled(APP_ORDER[(orderPos(current) + 1) % APP_COUNT], 1);
    if (nextApp != current) why = W_AUTO, current = nextApp, dirty = true;
    else shownSince = millis();
  }

  // A new alert in the home region (it blinks first), or with the "auto" setting any change in the
  // alerts, brings the alert map up for ALERT_MAP_MS; then the previous app is back (unless the user
  // switched apps meanwhile).
  static const uint32_t ALERT_MAP_MS = 5000;
  static uint32_t autoUntil = 0;
  bool homeAlert = alerts::homeAlertStarted(), changed = alerts::alertsChanged();
  if (autoReturnApp >= 0 && current != APP_ALERTS) autoReturnApp = -1;  // switched by touch / web
  if (settings.appEnabled[APP_ALERTS] && (homeAlert || changed)) {
    if (current != APP_ALERTS) why = homeAlert ? W_ALERT : W_CHANGE, autoReturnApp = current, current = APP_ALERTS, dirty = true;
    autoUntil = millis() + ALERT_MAP_MS;
  }
  if (alerts::blinkingNow()) autoUntil = millis() + ALERT_MAP_MS;  // counted from the end of the signal
  if (autoReturnApp >= 0 && (int32_t)(millis() - autoUntil) >= 0) {
    why = W_BACK;
    current = settings.appEnabled[autoReturnApp] ? autoReturnApp : current;
    autoReturnApp = -1;
    dirty = true;
  }

  logSwitch();
  static uint32_t lastSecond = 0;
  if (dirty) {
    dirty = false;
    drawApp();
    lastSecond = 0;
  }
  if (current == APP_ALERTS) alerts::loop(tft);
  if (millis() - lastSecond >= 1000) {
    lastSecond = millis();
    if (isPlaceholder()) drawStatus();
    else if (current == APP_ALERTS) alerts::tick(tft);
    else if (current == APP_CLOCK) clockapp::tick(tft);
    else if (current == APP_WEATHER) weather::tick(tft);
    else if (current == APP_OUTAGE) outagescreen::tick(tft);
    static int lastBrightness = -1;
    int b = effectiveBrightness();
    if (b != lastBrightness) {
      lastBrightness = b;
      setBacklight(b);
    }
  }
}

}  // namespace ui
