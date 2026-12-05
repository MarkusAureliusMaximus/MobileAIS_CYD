// Touchscreen UI core: header, bottom menu, DASH, MORE, LIVE, SET pages.
// Menu map is in README.md.
#include "ui.h"
#include "forwarder.h"
#include "config.h"
#include "ui_common.h"
#include "stats.h"
#include "sdlog.h"
#include "wifi_mgr.h"
#include "web.h"
#include "survey.h"
#include <Preferences.h>

LGFX_CYD lcd;
static Page page = PAGE_DASH;
static bool needFrame = true;
static uint32_t lastDraw = 0, lastTouchMs = 0, toastUntil = 0, popupUntil = 0;
static char toastMsg[40] = "";
static char popup[4][48];
static bool wasTouched = false;

static const int kNavN = 6;
static const char* kNav[kNavN] = {"DASH", "RUN", "SHIPS", "LOGS", "MORE", "MARK"};
static const Page kNavPage[kNavN] = {PAGE_DASH, PAGE_RUN, PAGE_SHIPS, PAGE_LOGS, PAGE_MORE, PAGE_COUNT};

static Page navGroup(Page p) {
  switch (p) {
    case PAGE_TYPES: return PAGE_RUN;
    case PAGE_VESSEL: return PAGE_SHIPS;
    case PAGE_LOGSUM: case PAGE_RAW: return PAGE_LOGS;
    case PAGE_LIVE: case PAGE_WIFI: case PAGE_SET: case PAGE_PET: case PAGE_MAP: case PAGE_SPOTS:
    case PAGE_SPOT: case PAGE_GAMES: case PAGE_STYLE: case PAGE_BADGES: case PAGE_DIARY: return PAGE_MORE;
    default: return p;
  }
}

void uiGo(Page p) {
  if (page == PAGE_PET && p != PAGE_PET) petPageLeave();
  if (page == PAGE_MAP && p != PAGE_MAP) mapPageLeave();
  if (page == PAGE_GAMES && p != PAGE_GAMES) gamesPageLeave();
  page = p;
  needFrame = true;
}
Page uiPage() { return page; }

// ---------------- helpers ----------------
void fmtBytes(char* out, size_t n, uint64_t b) {
  if (b >= 1024ULL * 1024ULL * 1024ULL) snprintf(out, n, "%.1f GB", b / 1073741824.0);
  else if (b >= 1024ULL * 1024ULL) snprintf(out, n, "%.2f MB", b / 1048576.0);
  else snprintf(out, n, "%lu KB", (unsigned long)(b / 1024));
}

void fmtAge(char* out, size_t n, uint32_t ms) {
  uint32_t s = ms / 1000;
  if (s < 60) snprintf(out, n, "%lus", (unsigned long)s);
  else if (s < 3600) snprintf(out, n, "%lum", (unsigned long)(s / 60));
  else snprintf(out, n, "%luh", (unsigned long)(s / 3600));
}

void fmtHms(char* out, size_t n, uint32_t s) {
  snprintf(out, n, "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)((s / 60) % 60),
           (unsigned long)(s % 60));
}

void text(int x, int y, const char* s, uint16_t fg, uint16_t bg, int size, int padW) {
  lcd.setTextSize(size);
  lcd.setTextColor(fg, bg);
  if (padW > 0) lcd.fillRect(x, y, padW, 8 * size, bg);
  lcd.setCursor(x, y);
  lcd.print(s);
}

void labelValue(int x, int y, const char* label, const char* value, uint16_t vcol, int padW) {
  text(x, y, label, C_DIM, C_BG, 1);
  int lx = x + (int)strlen(label) * 6 + 6;
  text(lx, y, value, vcol, C_BG, 1, padW > 0 ? padW - (lx - x) : 0);
}

static void pill(int x, int y, int w, const char* s, uint16_t col) {
  lcd.fillRoundRect(x, y, w, 16, 4, col);
  lcd.setTextSize(1);
  lcd.setTextColor(C_BG, col);
  lcd.setTextDatum(middle_center);
  lcd.drawString(s, x + w / 2, y + 8);
  lcd.setTextDatum(top_left);
}

void drawBars(int x, int y, int bars, uint16_t on, uint16_t off) {
  for (int i = 0; i < 4; i++) {
    int h = 4 + i * 3;
    lcd.fillRect(x + i * 4, y + 13 - h, 3, h, i < bars ? on : off);
  }
}

void drawLock(int x, int y, uint16_t col) {
  lcd.drawRoundRect(x + 2, y, 6, 8, 2, col);
  lcd.fillRect(x, y + 5, 10, 7, col);
}

void button(const Btn& b, const char* s, uint16_t bg, float size) {
  lcd.fillRoundRect(b.x, b.y, b.w, b.h, 6, bg);
  lcd.setTextSize(size);
  lcd.setTextColor(C_TEXT, bg);
  lcd.setTextDatum(middle_center);
  lcd.drawString(s, b.x + b.w / 2, b.y + b.h / 2);
  lcd.setTextDatum(top_left);
}

bool hit(const Btn& b, int x, int y) {
  return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}

// ---------------- frame ----------------
static void drawNav() {
  int w = 320 / kNavN;
  Page g = navGroup(page);
  for (int i = 0; i < kNavN; i++) {
    bool active = kNavPage[i] == g;
    bool mark = kNavPage[i] == PAGE_COUNT;
    uint16_t bg = mark ? 0x8000 : (active ? C_ACC : C_PANEL);
    uint16_t fg = active ? C_BG : C_TEXT;
    lcd.fillRoundRect(i * w + 2, NAV_Y + 2, w - 4, NAV_H - 4, 6, bg);
    lcd.setTextSize(1.5f);
    lcd.setTextColor(fg, bg);
    lcd.setTextDatum(middle_center);
    lcd.drawString(kNav[i], i * w + w / 2, NAV_Y + NAV_H / 2);
    lcd.setTextDatum(top_left);
  }
}

static void drawHeader() {
  char t[16];
  formatNow(t, sizeof(t), false);
  text(2, 4, "MOBILE AIS", C_ACC, C_BG, 2);
  text(127, 7, t, clockValid() ? C_TEXT : C_DIM, C_BG, 1, 50);
  uint16_t wc = wifiStaConnected() ? C_OK : (wifiApOn() ? C_WARN : 0x2104);
  drawBars(178, 4, wifiStaConnected() ? rssiBars(wifiRssi()) : (wifiApOn() ? 4 : 0), wc, 0x2104);
  bool fresh = gpsFixValid && millis() - gpsFixMs < 10000;
  pill(196, 3, 54, fresh ? "GPS OK" : "NO GPS", fresh ? C_OK : C_DIM);
  uint16_t sdc = !sdState.ok ? C_BAD : (sdState.writeErrors ? C_WARN : C_OK);
  pill(254, 3, 62, sdState.ok ? "SD LOG" : "NO SD", sdc);
}

// ---------------- DASH ----------------
static void tile(int x, int y, const char* label, const char* value, uint16_t col) {
  lcd.fillRoundRect(x, y, 76, 46, 6, C_PANEL);
  text(x + 6, y + 4, label, C_DIM, C_PANEL);
  size_t n = strlen(value);
  // 5 chars fit at size 2; longer counts (a full day passes 1,000,000) shrink to fit
  float sz = n <= 5 ? 2.0f : (n <= 7 ? 1.4f : 1.0f);
  lcd.setTextSize(sz);
  lcd.setTextColor(col, C_PANEL);
  lcd.setCursor(x + 5, y + (n <= 5 ? 20 : 24));
  lcd.print(value);
  lcd.setTextSize(1);
}

static void drawDash() {
  char v[32];
  snprintf(v, sizeof(v), "%lu", (unsigned long)stats.run.vdm);
  tile(2, HDR_H + 4, "AIS MSGS", v, C_TEXT);
  snprintf(v, sizeof(v), "%lu", (unsigned long)statsMsgsPerMin());
  tile(82, HDR_H + 4, "MSG / MIN", v, C_ACC);
  snprintf(v, sizeof(v), "%lu", (unsigned long)stats.run.unique);
  tile(162, HDR_H + 4, "VESSELS", v, C_OK);
  if (stats.run.ownValid && stats.run.maxRangeNm > 0) snprintf(v, sizeof(v), "%.1f", stats.run.maxRangeNm);
  else snprintf(v, sizeof(v), "--");
  tile(242, HDR_H + 4, "MAX NM", v, C_WARN);

  int y = HDR_H + 56;
  char age[10];
  if (stats.lastMmsi) {
    fmtAge(age, sizeof(age), millis() - stats.lastMmsiMs);
    snprintf(v, sizeof(v), "%09lu  %s ago", (unsigned long)stats.lastMmsi, age);
  } else {
    snprintf(v, sizeof(v), "waiting for data");
  }
  text(4, y, "LAST", C_DIM, C_BG);
  text(34, y, v, C_TEXT, C_BG, 1, 150);
  {   // v0.7: remote AIS server status, under LAST
    char sv[44];
    fwdShortText(sv, sizeof(sv));
    FwdState fs = fwdStatus().state;
    text(4, y + 11, sv, fs == FWD_UP ? C_OK : (fs == FWD_OFF || fs == FWD_NO_WIFI ? C_DIM : C_WARN), C_BG, 1, 182);
  }

  uint32_t a = stats.run.chanA, b = stats.run.chanB, tot = a + b;
  int barW = 120;
  int wa = tot ? (int)((uint64_t)a * barW / tot) : 0;
  lcd.fillRect(190, y, barW, 8, C_PANEL);
  lcd.fillRect(190, y, wa, 8, C_A);
  lcd.fillRect(190 + wa, y, tot ? barW - wa : 0, 8, C_B);
  snprintf(v, sizeof(v), "A %lu", (unsigned long)a);
  text(190, y + 11, v, C_A, C_BG, 1, 60);
  snprintf(v, sizeof(v), "B %lu", (unsigned long)b);
  text(255, y + 11, v, C_B, C_BG, 1, 60);

  y += 26;
  char sz[16], fr[16], line[52];
  fmtBytes(sz, sizeof(sz), sdState.fileBytes);
  if (sdState.freeKnown) fmtBytes(fr, sizeof(fr), sdState.freeBytes);
  else snprintf(fr, sizeof(fr), "?");
  text(4, y, sdState.file[0] ? sdState.file : "(no file)", sdState.ok ? C_TEXT : C_BAD, C_BG, 1, 120);
  snprintf(line, sizeof(line), "%s  free %s  bad %lu", sz, fr, (unsigned long)stats.run.bad);
  text(130, y, line, C_DIM, C_BG, 1, 186);

  y += 12;
  if (gpsFixValid) snprintf(line, sizeof(line), "%.5f, %.5f  sats %d", gpsLat, gpsLon, gpsSats);
  else snprintf(line, sizeof(line), "no GPS fix from radio");
  text(4, y, line, gpsFixValid ? C_TEXT : C_DIM, C_BG, 1, 190);
  if (clockSource == 1 && clockRolloverWeeks) text(196, y, "GPS date corrected", C_WARN, C_BG, 1, 120);
  else if (clockSource == 2) text(196, y, "clock: AIS base stn", C_WARN, C_BG, 1, 120);
  else text(196, y, "", C_BG, C_BG, 1, 120);

  int cx = 4, cy = y + 14, cw = 312, ch = NAV_Y - cy - 4;
  lcd.fillRect(cx, cy, cw, ch, C_BG);
  lcd.drawFastHLine(cx, cy + ch - 1, cw, C_DIM);
  uint16_t mx = 1;
  for (int i = 0; i < kHistoryMin; i++) mx = max(mx, statsMinAt(i));
  int bw = cw / kHistoryMin;
  for (int i = 0; i < kHistoryMin; i++) {
    uint16_t val = statsMinAt(kHistoryMin - 1 - i);
    int h = (int)((uint32_t)val * (ch - 12) / mx);
    lcd.fillRect(cx + i * bw + 1, cy + ch - 1 - h, bw - 2, h, i == kHistoryMin - 1 ? C_ACC : 0x03EF);
  }
  snprintf(line, sizeof(line), "msgs/min, last 30 min (peak %u)", mx);
  text(cx, cy, line, C_DIM, C_BG);
  char hint[24];
  if (dashSpotHint(hint, sizeof(hint))) text(214, cy, hint, 0xFC9F, C_BG, 1, 102);
}

static bool dashTouch(int x, int y) {
  (void)x;
  if (y >= HDR_H + 80 && y < HDR_H + 122) { uiGo(PAGE_MAP); return true; }  // GPS line / spot hint
  return false;
}

// ---------------- MORE ----------------
static const Btn B_M_LIVE = {6, 26, 100, 38}, B_M_WIFI = {110, 26, 100, 38}, B_M_PET = {214, 26, 100, 38},
                 B_M_MAP = {6, 68, 100, 38}, B_M_SPOTS = {110, 68, 100, 38}, B_M_SET = {214, 68, 100, 38},
                 B_M_NEWS = {6, 110, 150, 38}, B_M_GPX = {164, 110, 150, 38};

static void gpxButton() {
  char b[24];
  if (!survey.gpxOn) snprintf(b, sizeof(b), "GPX: OFF");
  else snprintf(b, sizeof(b), "GPX: ON %lu pt", (unsigned long)survey.gpxPoints);
  button(B_M_GPX, b, survey.gpxOn ? 0x0400 : C_PANEL, 1.5f);
}

static void drawMore(bool full) {
  if (full) {
    button(B_M_LIVE, "LIVE NMEA", C_BTN, 1.5f);
    button(B_M_WIFI, "WI-FI", C_BTN);
    button(B_M_PET, "PET", 0xA254);
    button(B_M_MAP, "MAP", 0x0313);
    button(B_M_SPOTS, "SPOTS", 0x0313);
    button(B_M_SET, "SETTINGS", C_BTN, 1.5f);
    button(B_M_NEWS, "NEW SESSION", 0x4208, 1.5f);
  }
  static uint32_t lastGpx = 0;
  if (full || millis() - lastGpx > 5000) { lastGpx = millis(); gpxButton(); }
  char l[60];
  if (wifiStaConnected()) snprintf(l, sizeof(l), "Web: http://%s  or mobileais.local", wifiStaIp().toString().c_str());
  else if (wifiApOn()) snprintf(l, sizeof(l), "Web: join %s, open 192.168.4.1", wifiApSsid());
  else snprintf(l, sizeof(l), "Web page: turn Wi-Fi on (WI-FI)");
  text(6, 154, l, C_TEXT, C_BG, 1, 310);
  snprintf(l, sizeof(l), "Web login: %s   NMEA TCP :%d  clients %d", webPasswordOn() ? "ON (admin)" : "off",
           TCP_PORT, wifiTcpClients());
  text(6, 166, l, C_DIM, C_BG, 1, 310);
  char up[16];
  fmtHms(up, sizeof(up), millis() / 1000);
  snprintf(l, sizeof(l), "%s  up %s  heap %luK (min %luK)", FW_VERSION, up, (unsigned long)(ESP.getFreeHeap() / 1024),
           (unsigned long)(ESP.getMinFreeHeap() / 1024));
  text(6, 178, l, C_DIM, C_BG, 1, 310);
  const char* clk = clockSource == 2 ? "clock: AIS stations" : (clockSource == 1 ? "clock: GPS" : "clock: not set");
  if (clockSource == 1 && clockRolloverWeeks)
    snprintf(l, sizeof(l), "AIS in: IO%d %lu baud  GPS date corrected +%uw", AIS_RX_PIN, (unsigned long)settings.baud,
             clockRolloverWeeks);
  else
    snprintf(l, sizeof(l), "AIS in: IO%d %lu baud  %s", AIS_RX_PIN, (unsigned long)settings.baud, clk);
  text(6, 190, l, (clockSource == 1 && clockRolloverWeeks) || clockSource == 2 ? C_WARN : C_DIM, C_BG, 1, 310);
}

static bool moreTouch(int x, int y) {
  if (hit(B_M_LIVE, x, y)) { uiGo(PAGE_LIVE); return true; }
  if (hit(B_M_WIFI, x, y)) { uiGo(PAGE_WIFI); return true; }
  if (hit(B_M_PET, x, y)) { uiGo(PAGE_PET); return true; }
  if (hit(B_M_SET, x, y)) { uiGo(PAGE_SET); return true; }
  if (hit(B_M_MAP, x, y)) { uiGo(PAGE_MAP); return true; }
  if (hit(B_M_SPOTS, x, y)) { uiGo(PAGE_SPOTS); return true; }
  if (hit(B_M_GPX, x, y)) { surveySetGpx(!survey.gpxOn); gpxButton(); uiToast(survey.gpxOn ? "GPX track ON" : "GPX track OFF"); return true; }
  if (hit(B_M_NEWS, x, y)) {
    // needs a second tap within 3 s, so a stray touch can't restart the run
    static uint32_t armedMs = 0;
    if (armedMs && millis() - armedMs < 3000) {
      armedMs = 0;
      appNewSession();
      button(B_M_NEWS, "NEW SESSION", 0x4208, 1.5f);
    } else {
      armedMs = millis();
      button(B_M_NEWS, "TAP AGAIN", C_WARN, 1.5f);
    }
    return true;
  }
  return false;
}

// ---------------- LIVE ----------------
static void drawLive() {
  int y = HDR_H + 4;
  text(4, y, "LIVE NMEA (newest at bottom)", C_DIM, C_BG);
  y += 12;
  for (int i = 0; i < kRecentLines; i++) {
    int idx = (stats.recentHead + i) % kRecentLines;
    const char* s = stats.recent[idx];
    uint16_t col = s[0] == '!' ? C_TEXT : C_WARN;
    text(4, y + i * 14, s, col, C_BG, 1, 312);
  }
}

// ---------------- SET ----------------
static const Btn B_BAUD = {170, 28, 140, 28}, B_BEEP = {170, 60, 140, 28},
                 B_DIM = {170, 92, 66, 28}, B_BRI = {244, 92, 66, 28},
                 B_WEBPW = {170, 124, 140, 28}, B_CAL = {4, 160, 150, 28}, B_BACK = {162, 160, 150, 28};

static void onWebPw(const char* pw) {
  webSetPassword(pw);
  uiToast(pw[0] ? "Web login ON" : "Web login off");
}

static void drawSet() {
  char v[48];
  text(4, 36, "Radio baud", C_TEXT, C_BG, 2);
  snprintf(v, sizeof(v), "%lu", (unsigned long)settings.baud);
  button(B_BAUD, v, C_PANEL);
  text(4, 68, "New-ship beep", C_TEXT, C_BG, 2);
  button(B_BEEP, settings.beep ? "ON" : "OFF", settings.beep ? 0x0400 : C_PANEL);
  text(4, 100, "Brightness", C_TEXT, C_BG, 2);
  button(B_DIM, "-", C_PANEL);
  button(B_BRI, "+", C_PANEL);
  text(4, 132, "Web login", C_TEXT, C_BG, 2);
  button(B_WEBPW, webPasswordOn() ? "ON - change" : "OFF - set", webPasswordOn() ? 0x0400 : C_PANEL, 1.5f);
  button(B_CAL, "CAL TOUCH", C_BTN);
  button(B_BACK, "< MORE", C_BTN);
  char tot[16];
  fmtBytes(tot, sizeof(tot), sdState.totalBytes);
  snprintf(v, sizeof(v), "SD %s  card %s  write errors %lu", sdState.ok ? "ok" : "--",
           sdState.freeKnown ? tot : "?", (unsigned long)sdState.writeErrors);
  text(4, 194, v, C_DIM, C_BG, 1, 312);
}

// ---------------- backlight (IO21) ----------------
static bool blPwm = false;
static void backlightSet(uint8_t b) {
  if (b < 10) b = 10;  // never fully dark by accident
#ifndef MOBILEAIS_HOST_MOCK
  if (blPwm) ledcWrite(TFT_BL, b);
  else digitalWrite(TFT_BL, HIGH);
#else
  lcd.setBrightness(b);
#endif
}
static void backlightBegin(uint8_t b) {
#ifndef MOBILEAIS_HOST_MOCK
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);           // full on first, whatever happens next
  blPwm = ledcAttach(TFT_BL, 12000, 8);  // core 3.x API: pin, freq, resolution
  Serial.printf("Backlight IO%d: %s\n", TFT_BL, blPwm ? "PWM dimming" : "LEDC failed, plain ON");
  if (!blPwm) { pinMode(TFT_BL, OUTPUT); digitalWrite(TFT_BL, HIGH); }
#endif
  backlightSet(b);
}

// Bump when a saved calibration must be thrown away (v0.4.1: the first one was
// done blind on a dark screen).
static const uint8_t kCalVersion = 2;

static void calibrate() {
#ifndef MOBILEAIS_HOST_MOCK
  Serial.println("Touch calibration: waiting for taps on the arrow tips");
#endif
  lcd.fillScreen(C_BG);
  lcd.setTextColor(C_TEXT, C_BG);
  lcd.setTextSize(2);
  lcd.setTextDatum(middle_center);
  lcd.drawString("Touch the arrow tips", 160, 120);
  lcd.setTextDatum(top_left);
  uint16_t cal[8];
  lcd.calibrateTouch(cal, C_TEXT, C_BG, 24);
  Preferences p;
  p.begin("mobileais", false);
  p.putBytes("cal", cal, sizeof(cal));
  p.putUChar("calv", kCalVersion);
  p.end();
#ifndef MOBILEAIS_HOST_MOCK
  Serial.println("Touch calibration saved");
#endif
  needFrame = true;
}

static bool setTouch(int x, int y) {
  if (hit(B_BAUD, x, y)) {
    int k = 0;
    for (int i = 0; i < kBaudChoiceCount; i++) if (kBaudChoices[i] == settings.baud) k = i;
    appSetBaud(kBaudChoices[(k + 1) % kBaudChoiceCount]);
  } else if (hit(B_BEEP, x, y)) {
    settings.beep = !settings.beep;
    appSaveSettings();
  } else if (hit(B_DIM, x, y) || hit(B_BRI, x, y)) {
    int b = settings.brightness + (hit(B_BRI, x, y) ? 40 : -40);
    settings.brightness = (uint8_t)constrain(b, 10, 255);
    backlightSet(settings.brightness);
    appSaveSettings();
  } else if (hit(B_WEBPW, x, y)) {
    kbOpen("Web password (empty = login off, user admin)", 32, false, "SAVE", onWebPw);
  } else if (hit(B_CAL, x, y)) {
    calibrate();
  } else if (hit(B_BACK, x, y)) {
    uiGo(PAGE_MORE);
  } else {
    return false;
  }
  return true;
}

// ---------------- toast / begin ----------------
void uiToast(const char* msg) {
  strncpy(toastMsg, msg, sizeof(toastMsg) - 1);
  toastUntil = millis() + 1800;
}

void uiPopup(const char* t, const char* a, const char* b, const char* c) {
  snprintf(popup[0], sizeof(popup[0]), "%s", t ? t : "");
  snprintf(popup[1], sizeof(popup[1]), "%s", a ? a : "");
  snprintf(popup[2], sizeof(popup[2]), "%s", b ? b : "");
  snprintf(popup[3], sizeof(popup[3]), "%s", c ? c : "");
  popupUntil = millis() + 4500;
  toastUntil = 0;
}

void uiBegin(bool forceCalibrate) {
  backlightBegin(settings.brightness);
  bool ok = lcd.init();
  lcd.setRotation(1);  // landscape, USB on the left
  lcd.fillScreen(C_BG);
#ifndef MOBILEAIS_HOST_MOCK
  Serial.printf("Display %s init %s, %d x %d\n", CYD_PANEL_ST7789 ? "ST7789 (inverted)" : "ILI9341", ok ? "ok" : "FAILED",
                (int)lcd.width(), (int)lcd.height());
#endif
  (void)ok;
  Preferences p;
  p.begin("mobileais", true);
  uint16_t cal[8];
  bool have = p.getBytes("cal", cal, sizeof(cal)) == sizeof(cal) && p.getUChar("calv", 0) == kCalVersion;
  p.end();
  if (have && !forceCalibrate) lcd.setTouchCalibrate(cal);
  else calibrate();
  needFrame = true;
}

// ---------------- touch dispatch ----------------
static void handleTouch() {
  int32_t x, y;
  bool touched = lcd.getTouch(&x, &y);
  if (!touched) { wasTouched = false; return; }
  if (wasTouched || millis() - lastTouchMs < 200) return;  // press edge only
  wasTouched = true;
  lastTouchMs = millis();
  if (popupUntil && y < NAV_Y) { popupUntil = 0; needFrame = true; return; }  // tap closes the MARK summary
  if (kbActive()) {
    kbTouch(x, y);
    if (!kbActive()) needFrame = true;
    return;
  }
  if (y >= NAV_Y) {
    int i = constrain((int)(x / (320 / kNavN)), 0, kNavN - 1);
    if (kNavPage[i] == PAGE_COUNT) { appMark(); return; }
    uiGo(kNavPage[i]);
    return;
  }
  bool redraw = false;
  switch (page) {
    case PAGE_RUN: redraw = runPageTouch(x, y); break;
    case PAGE_TYPES: redraw = typesPageTouch(x, y); break;
    case PAGE_SHIPS: redraw = shipsPageTouch(x, y); break;
    case PAGE_VESSEL: redraw = vesselPageTouch(x, y); break;
    case PAGE_LOGS: redraw = logsPageTouch(x, y); break;
    case PAGE_LOGSUM: redraw = logsumPageTouch(x, y); break;
    case PAGE_RAW: redraw = rawPageTouch(x, y); break;
    case PAGE_MORE: redraw = moreTouch(x, y); break;
    case PAGE_WIFI: redraw = wifiPageTouch(x, y); break;
    case PAGE_SET: redraw = setTouch(x, y); break;
    case PAGE_PET: redraw = petPageTouch(x, y); break;
    case PAGE_DASH: redraw = dashTouch(x, y); break;
    case PAGE_MAP: redraw = mapPageTouch(x, y); break;
    case PAGE_SPOTS: redraw = spotsPageTouch(x, y); break;
    case PAGE_SPOT: redraw = spotPageTouch(x, y); break;
    case PAGE_GAMES: redraw = gamesPageTouch(x, y); break;
    case PAGE_STYLE: redraw = stylePageTouch(x, y); break;
    case PAGE_BADGES: redraw = badgesPageTouch(x, y); break;
    case PAGE_DIARY: redraw = diaryPageTouch(x, y); break;
    default: break;
  }
  if (kbActive()) { kbDraw(); return; }
  if (redraw) needFrame = true;
}

void uiService() {
  handleTouch();
  if (kbActive()) return;  // keyboard redraws itself on each key
  uint32_t now = millis();
  uint32_t period = (page == PAGE_GAMES && gamesFastRefresh()) ? 50 : 250;
  if (!needFrame && now - lastDraw < period) return;
  lastDraw = now;
  bool full = needFrame;
  if (needFrame) {
    lcd.fillScreen(C_BG);
    drawNav();
    needFrame = false;
  }
  drawHeader();
  static bool popupDrawn = false;
  if (popupUntil && now < popupUntil) {   // MARK summary: drawn once, the page waits underneath
    if (!popupDrawn || full) {
      popupDrawn = true;
      lcd.fillRoundRect(14, 50, 292, 104, 8, 0x8000);
      lcd.drawRoundRect(14, 50, 292, 104, 8, C_TEXT);
      text(26, 60, popup[0], C_TEXT, 0x8000, 2);
      for (int i = 1; i < 4; i++) text(26, 70 + i * 18, popup[i], i == 3 ? C_WARN : C_TEXT, 0x8000, 1);
      text(26, 140, "tap to close", 0xC618, 0x8000, 1);
    }
    return;
  } else if (popupUntil) {
    popupUntil = 0;
    popupDrawn = false;
    needFrame = true;
    return;
  }
  popupDrawn = false;
  switch (page) {
    case PAGE_DASH: drawDash(); break;
    case PAGE_RUN: runPageDraw(full); break;
    case PAGE_TYPES: typesPageDraw(full); break;
    case PAGE_SHIPS: shipsPageDraw(full); break;
    case PAGE_VESSEL: vesselPageDraw(full); break;
    case PAGE_LOGS: logsPageDraw(full); break;
    case PAGE_LOGSUM: logsumPageDraw(full); break;
    case PAGE_RAW: rawPageDraw(full); break;
    case PAGE_MORE: drawMore(full); break;
    case PAGE_LIVE: drawLive(); break;
    case PAGE_WIFI: wifiPageDraw(full); break;
    case PAGE_SET: if (full) drawSet(); break;
    case PAGE_PET: petPageDraw(full); break;
    case PAGE_MAP: mapPageDraw(full); break;
    case PAGE_SPOTS: spotsPageDraw(full); break;
    case PAGE_SPOT: spotPageDraw(full); break;
    case PAGE_GAMES: gamesPageDraw(full); break;
    case PAGE_STYLE: stylePageDraw(full); break;
    case PAGE_BADGES: badgesPageDraw(full); break;
    case PAGE_DIARY: diaryPageDraw(full); break;
    default: break;
  }
  if (toastUntil && now < toastUntil) {
    lcd.fillRoundRect(40, 90, 240, 40, 8, C_ACC);
    lcd.setTextSize(2);
    lcd.setTextColor(C_BG, C_ACC);
    lcd.setTextDatum(middle_center);
    lcd.drawString(toastMsg, 160, 110);
    lcd.setTextDatum(top_left);
  } else if (toastUntil) {
    toastUntil = 0;
    needFrame = true;  // clear the toast
  }
}
