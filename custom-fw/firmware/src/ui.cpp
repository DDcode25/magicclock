#include "fw_version.h"
#include "ui.h"
#include <TFT_eSPI.h>
#include <time.h>
#include "alerts.h"
#include "apps.h"
#include "board.h"
#include "bitcoin.h"
#include "clock.h"
#include "fonts.h"
#include "net.h"
#include "outage.h"
#include "pictures.h"
#include "store.h"
#include "weather.h"

namespace ui {

static TFT_eSPI tft;
static TaskHandle_t uiTask = nullptr;  // set when the UI loop runs; draws only happen there
static portMUX_TYPE msgLock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool msgPending = false, msgShown = false;
static volatile int progPending = -1;  // progress() from another task, drawn by the UI loop
static char msgTitle[48], msgText[64];

static int current = 0;
static bool dirty = true;
// Measured on the device: idle ~101, finger 79..93 (a touch lowers the reading by only 10-20%).
static const int TOUCH_PRESS_PCT = 92, TOUCH_RELEASE_PCT = 95;
static int touchThreshold = 93, touchBase = 0;
static float touchBaseF = 0;
static uint32_t shownSince = 0;  // when the current app came up, or the last touch (auto rotation)
static uint32_t touchReadyAt = 0;  // ignore the sensor right after calibration
static volatile int touchRaw = 0;
static uint32_t taps = 0, doubleTaps = 0, tripleTaps = 0, longPresses = 0;

static const uint32_t TOUCH_SAMPLE_MS = 20;
static const uint32_t LONG_PRESS_MS = 800;
static const uint32_t DOUBLE_TAP_MS = 350;  // max pause between taps of a double / triple tap
// Shorter presses are noise: a 2026-12-06 phantom tap switched to the alert map with nobody around.
static const uint32_t MIN_PRESS_MS = 80;

// Last presses for /touch.json "presses" (time, length, lowest reading, ignored or not).
struct Press {
  time_t at;
  uint16_t ms;
  uint8_t low;
  bool ignored;
};
static const int PRESS_LOG = 8;
static Press presses[PRESS_LOG];
static int pressCount = 0, pressHead = 0;
static uint32_t ignoredPresses = 0;

// Backlight is active-low: duty 255 = off, 0 = full brightness.
static void setBacklight(int pct) {
  int level = pct <= 0 ? 0 : map(pct, 1, 100, 4, 255);
  ledcWrite(BL_CHANNEL, 255 - level);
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

static void calibrateTouch() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_ORANGE, TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  drawBlock({{"Не торкайтеся кнопки зверху!", TFT_ORANGE}});
  delay(300);
  uint32_t sum = 0;
  for (int i = 0; i < 16; i++) {
    sum += touchRead(PIN_TOUCH);
    delay(20);
  }
  int base = sum / 16;
  if (base < 30) base = 100;  // someone was touching during boot; use the typical idle value
  touchBase = base;
  touchBaseF = base;
  touchThreshold = base * TOUCH_PRESS_PCT / 100;
  touchReadyAt = millis() + 1000;
  Serial.printf("Touch: base %d, threshold %d\n", base, touchThreshold);
}

static String keyOf(int i) { return String(APP_ITEMS[i].key); }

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
  ledcSetup(BL_CHANNEL, 5000, 8);
  ledcAttachPin(PIN_BACKLIGHT, BL_CHANNEL);
  setBacklight(0);  // keep dark while the panel initializes, like stock
  tft.init();
  tft.fillScreen(TFT_BLACK);
  setBacklight(settings.brightness);
  calibrateTouch();
  current = firstEnabled(settings.bootApp >= 0 ? settings.bootApp : APP_ORDER[0], 1);
  dirty = true;
}

// After boot the network and IP stay up for a few seconds, as on the SD PRO; a tap ends it early.
static uint32_t ipUntil = 0;
static void drawSettings();
void showIp() {
  drawSettings();
  msgShown = true;
  ipUntil = millis() + 8000;
}

void applySettings() {
  msgShown = false;
  // Settings opened by a triple tap stay on screen even when the app is disabled.
  if (!settings.appEnabled[current] && current != APP_SETTINGS) why = W_DISABLED, current = firstEnabled(current, 1);
  setBacklight(effectiveBrightness());
  dirty = true;
}

void next(int dir, bool touch) {
  msgShown = false;
  why = touch ? W_TOUCH : W_WEB;
  int step = dir >= 0 ? 1 : -1;
  current = firstEnabled(APP_ORDER[(orderPos(current) + step + APP_COUNT) % APP_COUNT], step);
  dirty = true;
}

// Long press. Pictures: next file. Other apps get an inner mode in later stages.
void enter() {
  if (current == APP_PICTURE) return pictures::next(tft);
  if (current == APP_BITCOIN) return bitcoin::next(tft);
  if (current == APP_OUTAGE) return outagescreen::toggleDay(tft);
  dirty = true;
}

bool open(const String &name) {
  for (int i = 0; i < APP_COUNT; i++) {
    if (name.equalsIgnoreCase(APP_ITEMS[i].name) || name.equalsIgnoreCase(APP_ITEMS[i].key)) {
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
  return String("{\"app\":\"") + APP_ITEMS[current].key + "\",\"message\":" + (msgShown ? 1 : 0) + "}";
}

// Newest first: {"at":"06.12 10:22:44","ms":..,"low":..,"ignored":0|1}.
static String pressesJson() {
  String j = F("[");
  for (int k = 0; k < pressCount; k++) {
    const Press &p = presses[(pressHead - 1 - k + 2 * PRESS_LOG) % PRESS_LOG];
    char t[24] = "-";
    if (p.at) {
      struct tm tm;
      localtime_r(&p.at, &tm);
      strftime(t, sizeof t, "%d.%m %H:%M:%S", &tm);
    }
    if (k) j += ',';
    j += F("{\"at\":\"");
    j += t;
    j += F("\",\"ms\":");
    j += p.ms;
    j += F(",\"low\":");
    j += p.low;
    j += F(",\"ignored\":");
    j += p.ignored ? 1 : 0;
    j += '}';
  }
  return j + ']';
}

String touchJson() {
  return String("{\"raw\":") + touchRaw + ",\"base\":" + touchBase + ",\"threshold\":" + touchThreshold +
         ",\"taps\":" + taps + ",\"double\":" + doubleTaps + ",\"triple\":" + tripleTaps +
         ",\"long\":" + longPresses + ",\"ignored\":" + ignoredPresses + ",\"presses\":" + pressesJson() + "}";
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

void message(const String &title, const String &text) {
  if (!uiTask) return drawMessage(title.c_str(), text.c_str());  // boot, before the UI loop
  portENTER_CRITICAL(&msgLock);
  strlcpy(msgTitle, title.c_str(), sizeof msgTitle);
  strlcpy(msgText, text.c_str(), sizeof msgText);
  msgPending = true;
  progPending = -1;
  portEXIT_CRITICAL(&msgLock);
}

void progress(int pct) {
  if (!uiTask) return drawProgress(pct);  // boot
  progPending = pct;
}

// Device info, like the stock Settings screen: firmware, Wi-Fi mode, SSID, IP.
static void drawSettings() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  useFont(tft, FONT_LARGE);
  tft.setTextColor(TFT_ORANGE, TFT_BLACK);
  tft.drawString("UA Smart Box", 120, 40);
  useFont(tft, FONT_SMALL);
  const char *labels[] = {"Версія", "Wi-Fi", "Мережа", "IP"};
  String values[] = {FW_VERSION, net::connected() ? "клієнт" : net::apActive() ? "точка доступу" : "немає",
                     net::connected() ? net::ssid() : net::apActive() ? net::apSsid() : String("-"), net::ip()};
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
  return current != APP_BITCOIN && current != APP_ALERTS && current != APP_PICTURE && current != APP_SETTINGS && current != APP_CLOCK &&
         current != APP_WEATHER && current != APP_OUTAGE;
}

static void drawApp() {
  static int shown = -1;
  if (shown == APP_PICTURE && current != APP_PICTURE) pictures::hide();
  if (shown == APP_BITCOIN && current != APP_BITCOIN) bitcoin::hide();
  if (shown == APP_ALERTS && current != APP_ALERTS) alerts::hide();
  shown = current;
  shownSince = millis();
  if (current == APP_BITCOIN) return bitcoin::draw(tft);
  if (current == APP_ALERTS) return alerts::draw(tft);
  if (current == APP_PICTURE) return pictures::show(tft);
  if (current == APP_SETTINGS) return drawSettings();
  if (current == APP_CLOCK) return clockapp::draw(tft);
  if (current == APP_WEATHER) return weather::draw(tft);
  if (current == APP_OUTAGE) return outagescreen::draw(tft);
  tft.fillScreen(TFT_BLACK);
  tft.fillRect(0, 0, 240, 36, 0x18E3);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_ORANGE, 0x18E3);
  useFont(tft, FONT_LARGE);
  tft.drawString(APP_ITEMS[current].label, 120, 19);
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  useFont(tft, FONT_SMALL);
  tft.drawString("незабаром", 120, 160);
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
  String status = net::connected() ? net::ip() : (net::apActive() ? String("Точка доступу ") + net::ip() : String("немає мережі"));
  tft.fillRect(0, 210, 240, 22, TFT_BLACK);
  tft.setTextPadding(0);
  useFont(tft, FONT_SMALL);
  tft.drawString(status, 120, 220);
}

// Stock controls: tap = next app, double tap = previous app, long press = enter().
// Triple tap = Settings, even when that app is disabled (to find the IP address).
// Taps are counted until a pause longer than DOUBLE_TAP_MS, then acted on.
static void openSettings() {
  msgShown = false;
  why = W_TOUCH;
  current = APP_SETTINGS;
  dirty = true;
}

static void handleTouch() {
  static uint32_t lastSample = 0, pressStart = 0, tapAt = 0;
  static bool pressed = false, longFired = false;
  static int tapCount = 0;
  if (tapCount && !pressed && millis() - tapAt > DOUBLE_TAP_MS) {
    int n = tapCount;
    tapCount = 0;
    if (n == 1) taps++, next(1, true);
    else if (n == 2) doubleTaps++, next(-1, true);
    else tripleTaps++, openSettings();
  }
  if (millis() - lastSample < TOUCH_SAMPLE_MS || millis() < touchReadyAt) return;
  lastSample = millis();
  // Median of the last 3 readings (a single-sample spike is dropped; the average let one through as
  // a ~60 ms press); press below 92 % of idle, release above 95 % (hysteresis).
  static uint16_t hist[3] = {0, 0, 0};
  static uint8_t hi = 0;
  static int pressLow = 255;
  hist[hi++ % 3] = touchRead(PIN_TOUCH);
  touchRaw = hist[2] ? max(min(hist[0], hist[1]), min(max(hist[0], hist[1]), hist[2])) : hist[(hi - 1) % 3];
  if (pressed && touchRaw < pressLow) pressLow = touchRaw;
  bool down = pressed ? touchRaw < touchBase * TOUCH_RELEASE_PCT / 100 : touchRaw < touchThreshold;
  if (!pressed && !down) {  // idle: let the baseline follow slow drift
    touchBaseF += (touchRaw - touchBaseF) / 64;
    touchBase = (int)(touchBaseF + 0.5f);
    touchThreshold = touchBase * TOUCH_PRESS_PCT / 100;
  }
  if (down && !pressed) {
    pressed = true;
    longFired = false;
    pressStart = millis();
    pressLow = touchRaw;
  } else if (down && pressed && !longFired && millis() - pressStart > LONG_PRESS_MS) {
    longFired = true;
    tapCount = 0;
    longPresses++;
    enter();
  } else if (!down && pressed) {
    pressed = false;
    uint32_t ms = millis() - pressStart;
    Press &p = presses[pressHead];
    p.at = net::timeValid() ? time(nullptr) : 0;
    p.ms = ms > 65535 ? 65535 : ms;
    p.low = pressLow;
    p.ignored = !longFired && ms < MIN_PRESS_MS;
    pressHead = (pressHead + 1) % PRESS_LOG;
    if (pressCount < PRESS_LOG) pressCount++;
    if (p.ignored) ignoredPresses++;
    if (longFired || p.ignored) return;
    tapCount++;
    tapAt = millis();
  }
}

void loop() {
  uiTask = xTaskGetCurrentTaskHandle();
  if (msgPending) {
    char title[sizeof msgTitle], text[sizeof msgText];
    portENTER_CRITICAL(&msgLock);
    memcpy(title, msgTitle, sizeof title);
    memcpy(text, msgText, sizeof text);
    msgPending = false;
    portEXIT_CRITICAL(&msgLock);
    drawMessage(title, text);
    msgShown = true;
    ipUntil = 0;
  }
  if (ipUntil) {  // boot info: touch still works
    handleTouch();
    if (msgShown && (int32_t)(millis() - ipUntil) < 0) return;
    ipUntil = 0;
    msgShown = false;
    shownSince = millis();
    dirty = true;
  }
  int p = progPending;
  if (msgShown && p >= 0 && p != progShown) drawProgress(p);
  if (msgShown) return;  // keep the notice up (e.g. during OTA)
  uint32_t touches = taps + doubleTaps + tripleTaps + longPresses;
  handleTouch();
  if (taps + doubleTaps + tripleTaps + longPresses != touches) shownSince = millis();  // touched: stay a while

  // Auto rotation (setting, same as the SD PRO): the enabled apps take turns, each for its own time
  // (not while the alert map is up because of an alert).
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
  if (current == APP_PICTURE) pictures::loop(tft);
  if (millis() - lastSecond >= 1000) {
    lastSecond = millis();
    if (isPlaceholder()) drawStatus();
    else if (current == APP_ALERTS) alerts::tick(tft);
    else if (current == APP_CLOCK) clockapp::tick(tft);
    else if (current == APP_WEATHER) weather::tick(tft);
    else if (current == APP_BITCOIN) bitcoin::tick(tft);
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
