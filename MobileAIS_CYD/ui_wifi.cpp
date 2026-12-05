// WIFI page (scan list, saved networks) and the on-screen keyboard.
#include "ui_common.h"
#include "wifi_mgr.h"

// ---------------- WIFI page ----------------
static bool showSaved = false;
static int scroll = 0;
static uint32_t drawnVersion = 0, lastFull = 0;
static int forgetArm = -1;
static uint32_t forgetArmMs = 0;

static const Btn B_ONOFF = {2, 24, 76, 28}, B_SCAN = {82, 24, 76, 28}, B_VIEW = {162, 24, 76, 28},
                 B_EXTRA = {242, 24, 76, 28}, B_UP = {276, 84, 42, 56}, B_DN = {276, 146, 42, 56};
static const int LIST_Y = 84, ROW_H = 30, ROWS = 4, ROW_W = 270;

// network chosen for the password keyboard
static char pendingSsid[33] = "";

static void onPassword(const char* pass) {
  wifiConnect(pendingSsid, pass);
  uiToast("Connecting...");
}

static void askPassword(const char* ssid) {
  strncpy(pendingSsid, ssid, 32);
  pendingSsid[32] = 0;
  char title[56];
  snprintf(title, sizeof(title), "Password for %.30s", pendingSsid);
  kbOpen(title, 63, false, "JOIN", onPassword);
}

static void onHiddenSsid(const char* ssid) {
  if (!ssid[0]) return;
  askPassword(ssid);  // leave the password empty for an open network
}

static int listCount() { return showSaved ? wifiSavedCount() : wifiScanCount(); }

void wifiPageDraw(bool full) {
  uint32_t now = millis();
  bool changed = wifiVersion() != drawnVersion;
  if (forgetArm >= 0 && now - forgetArmMs > 3000) { forgetArm = -1; changed = true; }
  bool statusOnly = !full && !changed;
  if (statusOnly && now - lastFull < 2000) return;
  drawnVersion = wifiVersion();
  lastFull = now;

  bool on = wifiEnabled();
  if (!statusOnly) {
  button(B_ONOFF, on ? "WIFI ON" : "WIFI OFF", on ? 0x0400 : C_PANEL, 1.5f);
  button(B_SCAN, wifiScanning() ? "..." : "SCAN", C_BTN, 1.5f);
  button(B_VIEW, showSaved ? "NEARBY" : "SAVED", C_BTN, 1.5f);
  button(B_EXTRA, showSaved ? "NEW AP PW" : "OTHER", C_BTN, 1.5f);
  }

  // status lines
  char l1[64], l2[64], url[40];
  // v0.7.3: the address to type, in big text (STA IP once DHCP is done, else the AP's)
  bool haveUrl = wifiWebUrl(url, sizeof(url));
  if (wifiStaConnected())
    snprintf(l2, sizeof(l2), "%.20s  %d dBm  (or mobileais.local)", wifiStaSsid(), wifiRssi());
  else if (wifiApOn())
    snprintf(l2, sizeof(l2), "join AP %s  pw %s", wifiApSsid(), wifiApPass());
  else
    snprintf(l2, sizeof(l2), on ? "not connected" : "Wi-Fi is off (saves power, no RF near the radio)");
  if (haveUrl) {
    if (!statusOnly) lcd.fillRect(0, 54, 320, 30, C_BG);
    text(4, 55, url, wifiStaConnected() ? C_OK : C_WARN, C_BG, 2, 314);
    text(4, 73, l2, C_TEXT, C_BG, 1, 268);
  } else {
    snprintf(l1, sizeof(l1), "%s", wifiStatusText());
    if (!statusOnly) lcd.fillRect(0, 54, 320, 30, C_BG);
    text(4, 57, l1, C_TEXT, C_BG, 1, 314);
    text(4, 69, l2, C_DIM, C_BG, 1, 314);
  }
  if (statusOnly) return;  // RSSI/IP refresh only; list redraws on change (no flicker)

  // list
  int n = listCount();
  if (scroll > max(0, n - ROWS)) scroll = max(0, n - ROWS);
  lcd.fillRect(0, LIST_Y - 2, ROW_W + 4, ROWS * ROW_H + 2, C_BG);
  for (int r = 0; r < ROWS; r++) {
    int i = scroll + r;
    int y = LIST_Y + r * ROW_H;
    if (i >= n) {
      if (r == 0) text(8, y + 8, showSaved ? "No saved networks yet" : (on ? "Tap SCAN" : "Turn Wi-Fi on, then SCAN"), C_DIM, C_BG, 1);
      continue;
    }
    lcd.fillRoundRect(2, y, ROW_W, ROW_H - 3, 5, C_PANEL);
    if (showSaved) {
      const char* s = wifiSavedSsid(i);
      bool cur = wifiStaConnected() && strcmp(s, wifiStaSsid()) == 0;
      char nm[20];
      snprintf(nm, sizeof(nm), "%.15s", s);
      text(8, y + 7, nm, cur ? C_OK : C_TEXT, C_PANEL, 2);
      Btn join = {ROW_W - 112, y + 2, 52, ROW_H - 7}, forget = {ROW_W - 56, y + 2, 54, ROW_H - 7};
      button(join, "JOIN", C_BTN, 1.5f);
      button(forget, forgetArm == i ? "SURE?" : "FORGET", forgetArm == i ? C_BAD : 0x6000, 1.5f);
    } else {
      const ScanNet& sn = wifiScanAt(i);
      if (sn.secure) drawLock(8, y + 7, C_DIM);
      char nm[20];
      snprintf(nm, sizeof(nm), "%.15s", sn.ssid);
      bool saved = wifiIsSaved(sn.ssid);
      bool cur = wifiStaConnected() && strcmp(sn.ssid, wifiStaSsid()) == 0;
      text(24, y + 7, nm, cur ? C_OK : C_TEXT, C_PANEL, 2);
      if (saved) text(ROW_W - 44, y + 10, "*", C_ACC, C_PANEL, 1);
      drawBars(ROW_W - 26, y + 6, rssiBars(sn.rssi), C_OK, 0x3186);
    }
  }
  // scroll buttons
  bool canUp = scroll > 0, canDn = scroll + ROWS < n;
  button(B_UP, "^", canUp ? C_BTN : C_PANEL);
  button(B_DN, "v", canDn ? C_BTN : C_PANEL);
}

bool wifiPageTouch(int x, int y) {
  if (hit(B_ONOFF, x, y)) { wifiSetEnabled(!wifiEnabled()); return true; }
  if (hit(B_SCAN, x, y)) { wifiStartScan(); showSaved = false; scroll = 0; return true; }
  if (hit(B_VIEW, x, y)) { showSaved = !showSaved; scroll = 0; forgetArm = -1; return true; }
  if (hit(B_EXTRA, x, y)) {
    if (showSaved) { wifiNewApPass(); uiToast("New AP password"); }
    else kbOpen("Network name (SSID)", 32, true, "NEXT", onHiddenSsid);  // hidden network
    return true;
  }
  int n = listCount();
  if (hit(B_UP, x, y)) { scroll = max(0, scroll - ROWS); return true; }
  if (hit(B_DN, x, y)) { if (scroll + ROWS < n) scroll += ROWS; return true; }
  if (x < ROW_W + 2 && y >= LIST_Y && y < LIST_Y + ROWS * ROW_H) {
    int i = scroll + (y - LIST_Y) / ROW_H;
    if (i >= n) return false;
    if (showSaved) {
      const char* s = wifiSavedSsid(i);
      if (x >= ROW_W - 56) {  // FORGET, needs a second tap within 3 s
        if (forgetArm == i && millis() - forgetArmMs < 3000) {
          char m[40];
          snprintf(m, sizeof(m), "Forgot %.24s", s);
          wifiForget(s);
          forgetArm = -1;
          uiToast(m);
        } else {
          forgetArm = i;
          forgetArmMs = millis();
        }
      } else if (x >= ROW_W - 112) {
        wifiConnect(s, nullptr);
        uiToast("Connecting...");
      }
      return true;
    }
    const ScanNet& sn = wifiScanAt(i);
    if (wifiIsSaved(sn.ssid) || !sn.secure) {
      wifiConnect(sn.ssid, sn.secure ? nullptr : "");
      uiToast("Connecting...");
    } else {
      askPassword(sn.ssid);
    }
    return true;
  }
  return false;
}

// ---------------- on-screen keyboard (generic) ----------------
// 4 rows x 10 keys (32 x 34 px) + a bottom row of function keys.
static bool kbOn = false;
static char kbTitle[56] = "";
static char kbOk[8] = "OK";
static char kbBuf[65] = "";
static int kbLen = 0, kbMax = 63;
static bool kbShow = false, kbShift = false, kbSym = false;
static KbDone kbDone = nullptr;

static const char* kRowsLower[4] = {"1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm._@"};
static const char* kRowsUpper[4] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL-", "ZXCVBNM._@"};
static const char* kRowsSym[4] = {"!@#$%^&*()", "`~-_=+[]{}", "\\|;:'\",<>/", "?.        "};
static const int KB_Y = 62, KEY_W = 32, KEY_H = 34;
static const Btn K_SHIFT = {0, 202, 48, 36}, K_SYM = {50, 202, 48, 36}, K_SPACE = {100, 202, 76, 36},
                 K_DEL = {178, 202, 46, 36}, K_CANCEL = {226, 202, 40, 36}, K_OK = {268, 202, 52, 36},
                 K_SHOW = {256, 22, 62, 32};

void kbOpen(const char* title, int maxLen, bool showText, const char* okLabel, KbDone done) {
  kbOn = true;
  strncpy(kbTitle, title, sizeof(kbTitle) - 1);
  kbTitle[sizeof(kbTitle) - 1] = 0;
  strncpy(kbOk, okLabel, sizeof(kbOk) - 1);
  kbOk[sizeof(kbOk) - 1] = 0;
  memset(kbBuf, 0, sizeof(kbBuf));
  kbLen = 0;
  kbMax = maxLen > 64 ? 64 : maxLen;
  kbShow = showText;
  kbShift = kbSym = false;
  kbDone = done;
}

bool kbActive() { return kbOn; }

static const char** kbRows() { return kbSym ? kRowsSym : (kbShift ? kRowsUpper : kRowsLower); }

void kbDraw() {
  lcd.fillScreen(C_BG);
  text(4, 6, kbTitle, C_ACC, C_BG, 1);
  lcd.fillRoundRect(2, 22, 250, 32, 5, C_PANEL);
  char shown[66];
  if (kbShow) snprintf(shown, sizeof(shown), "%s", kbBuf);
  else { int k = 0; for (; k < kbLen && k < 64; k++) shown[k] = '*'; shown[k] = 0; }
  const char* tail = shown;
  int maxChars = 19;  // size-2 text in 240 px: show the end of long entries
  if ((int)strlen(shown) > maxChars) tail = shown + strlen(shown) - maxChars;
  text(8, 31, tail, C_TEXT, C_PANEL, 2);
  int cx = 8 + (int)strlen(tail) * 12;
  lcd.fillRect(cx, 30, 2, 18, C_ACC);  // cursor
  button(K_SHOW, kbShow ? "HIDE" : "SHOW", C_BTN, 1.5f);
  const char** rows = kbRows();
  for (int r = 0; r < 4; r++)
    for (int c = 0; c < 10; c++) {
      char ch = rows[r][c];
      if (ch == ' ') continue;
      Btn k = {c * KEY_W + 1, KB_Y + r * KEY_H + 1, KEY_W - 2, KEY_H - 2};
      char s[2] = {ch, 0};
      button(k, s, C_PANEL);
    }
  button(K_SHIFT, kbShift ? "ABC" : "abc", kbShift ? C_ACC : C_BTN, 1.5f);
  button(K_SYM, kbSym ? "ABC" : "#+=", kbSym ? C_ACC : C_BTN, 1.5f);
  button(K_SPACE, "space", C_BTN, 1.5f);
  button(K_DEL, "DEL", 0x6000, 1.5f);
  button(K_CANCEL, "X", 0x4208, 2);
  button(K_OK, kbOk, 0x0400, 1.5f);
}

static void kbAdd(char ch) {
  if (kbLen >= kbMax) return;
  kbBuf[kbLen++] = ch;
  kbBuf[kbLen] = 0;
}

void kbTouch(int x, int y) {
  if (hit(K_SHOW, x, y)) kbShow = !kbShow;
  else if (hit(K_SHIFT, x, y)) { kbShift = !kbShift; kbSym = false; }
  else if (hit(K_SYM, x, y)) kbSym = !kbSym;
  else if (hit(K_SPACE, x, y)) kbAdd(' ');
  else if (hit(K_DEL, x, y)) { if (kbLen) kbBuf[--kbLen] = 0; }
  else if (hit(K_CANCEL, x, y)) {
    memset(kbBuf, 0, sizeof(kbBuf));
    kbLen = 0;
    kbOn = false;
    return;
  } else if (hit(K_OK, x, y)) {
    char out[65];
    memcpy(out, kbBuf, sizeof(out));
    memset(kbBuf, 0, sizeof(kbBuf));  // don't keep secrets around
    kbLen = 0;
    kbOn = false;
    KbDone cb = kbDone;
    if (cb) cb(out);                  // may open the keyboard again (SSID -> password)
    memset(out, 0, sizeof(out));
    if (kbOn) kbDraw();
    return;
  } else if (y >= KB_Y && y < KB_Y + 4 * KEY_H) {
    int r = (y - KB_Y) / KEY_H, c = x / KEY_W;
    if (c >= 0 && c < 10) {
      char ch = kbRows()[r][c];
      if (ch != ' ') {
        kbAdd(ch);
        if (kbShift && !kbSym) kbShift = false;  // one-shot shift, like a phone
      }
    }
  } else {
    return;
  }
  kbDraw();
}
