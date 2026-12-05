// RUN / TYPES (current run), SHIPS / VESSEL (vessels this run),
// LOGS / LOGSUM / RAW (past runs on the SD card).
#include "ui_common.h"
#include "config.h"
#include "stats.h"
#include "sdlog.h"
#include "logs.h"
#include <time.h>

static const int ROW = 13, TOP = 27;
static uint32_t lastSlow = 0;
static bool slowDue(bool full, uint32_t ms) {
  if (full || millis() - lastSlow >= ms) { lastSlow = millis(); return true; }
  return false;
}

static void startText(char* out, size_t n) {
  if (!stats.runStartEpoch) { snprintf(out, n, "clock not set yet"); return; }
  time_t t = (time_t)stats.runStartEpoch;
  struct tm ti;
  localtime_r(&t, &ti);
  snprintf(out, n, "%02d/%02d %02d:%02d PT", ti.tm_mon + 1, ti.tm_mday, ti.tm_hour, ti.tm_min);
}

static const char* ownSrcText(const RunSummary& s) {
  return !s.ownValid ? "none" : (s.ownSrc == 1 ? "radio GPS" : "own-ship VDO");
}

// summary rows shared by RUN and LOGSUM. y advances by ROW per row.
static int summaryRows(int y, const RunSummary& s, bool live) {
  char v[64], a[16];
  double badPct = (s.valid + s.bad) ? 100.0 * s.bad / (s.valid + s.bad) : 0;
  snprintf(v, sizeof(v), "%lu ok / %lu bad (%.2f%%)", (unsigned long)s.valid, (unsigned long)s.bad, badPct);
  labelValue(4, y, "Sentences", v, s.bad ? C_WARN : C_TEXT, 312); y += ROW;
  snprintf(v, sizeof(v), "%lu sentences, %lu messages", (unsigned long)s.vdm, (unsigned long)s.msgs);
  labelValue(4, y, "AIS", v, C_TEXT, 312); y += ROW;
  if (live) {
    uint32_t peak = stats.peakPerMinLive;
    if (statsMinAt(0) > peak) peak = statsMinAt(0);
    snprintf(v, sizeof(v), "now %lu  avg %.0f  peak %lu", (unsigned long)statsMsgsPerMin(), statsAvgPerMin(),
             (unsigned long)peak);
  } else {
    snprintf(v, sizeof(v), "avg %.0f  peak %lu", summaryAvgPerMin(s), (unsigned long)summaryPeak(s));
  }
  labelValue(4, y, "Msgs/min", v, C_ACC, 312); y += ROW;
  uint32_t tot = s.chanA + s.chanB;
  snprintf(v, sizeof(v), "%lu / %lu (%.0f%% A)", (unsigned long)s.chanA, (unsigned long)s.chanB,
           tot ? 100.0 * s.chanA / tot : 0.0);
  labelValue(4, y, "Ch A / B", v, C_TEXT, 196);
  int bw = 110, wa = tot ? (int)((uint64_t)s.chanA * bw / tot) : 0;
  lcd.fillRect(204, y, bw, 8, C_PANEL);
  lcd.fillRect(204, y, wa, 8, C_A);
  if (tot) lcd.fillRect(204 + wa, y, bw - wa, 8, C_B);
  y += ROW;
  if (s.ownValid) snprintf(v, sizeof(v), "%s %.4f,%.4f", ownSrcText(s), s.ownLat, s.ownLon);
  else snprintf(v, sizeof(v), "none (no GGA/RMC fix) - no range");
  labelValue(4, y, "Own pos", v, s.ownValid ? C_TEXT : C_DIM, 312); y += ROW;
  if (s.maxRangeMmsi) snprintf(v, sizeof(v), "%.1f NM  MMSI %09lu", s.maxRangeNm, (unsigned long)s.maxRangeMmsi);
  else snprintf(v, sizeof(v), "--");
  labelValue(4, y, "Max range", v, C_WARN, 312); y += ROW;
  if (s.lastRangeMmsi) snprintf(v, sizeof(v), "%.1f NM  MMSI %09lu", s.lastRangeNm, (unsigned long)s.lastRangeMmsi);
  else snprintf(v, sizeof(v), "--");
  labelValue(4, y, "Last range", v, C_TEXT, 312); y += ROW;
  snprintf(v, sizeof(v), "%lu over 200 NM, %lu unconfirmed", (unsigned long)s.rangeRejected,
           (unsigned long)s.rangeUnconfirmed);
  labelValue(4, y, "Ignored", v, C_DIM, 312); y += ROW;
  fmtHms(a, sizeof(a), s.activeSec);
  snprintf(v, sizeof(v), "%lu  sessions %lu  logged %s", (unsigned long)s.marks, (unsigned long)s.sessions, a);
  labelValue(4, y, "Marks", v, C_TEXT, 312); y += ROW;
  return y;
}

// ================= RUN =================
static const Btn B_TYPES = {236, 24, 80, 22}, B_RUNBACK = {236, 24, 80, 22};

void runPageDraw(bool full) {
  if (!slowDue(full, 1000)) return;
  if (full) button(B_TYPES, "TYPES >", C_BTN, 1.5f);
  char v[64], a[16], b[16];
  startText(a, sizeof(a));
  fmtHms(b, sizeof(b), millis() / 1000);
  snprintf(v, sizeof(v), "%s  run %s", a, b);
  labelValue(4, TOP, "Started", v, C_TEXT, 228);
  snprintf(v, sizeof(v), "%lu unique MMSI", (unsigned long)stats.run.unique);
  labelValue(4, TOP + ROW, "Vessels", v, C_OK, 228);
  int y = summaryRows(TOP + 2 * ROW, stats.run, true);
  char sz[16], fr[16], tot[16];
  fmtBytes(sz, sizeof(sz), sdState.fileBytes);
  fmtBytes(fr, sizeof(fr), sdState.freeBytes);
  fmtBytes(tot, sizeof(tot), sdState.totalBytes);
  snprintf(v, sizeof(v), "%s %s", sdState.file[0] ? sdState.file : "-", sz);
  labelValue(4, y, "File", v, sdState.ok ? C_TEXT : C_BAD, 312); y += ROW;
  if (sdState.ok && sdState.freeKnown) snprintf(v, sizeof(v), "%s free of %s", fr, tot);
  else snprintf(v, sizeof(v), sdState.ok ? "checking..." : "NO CARD - not logging");
  labelValue(4, y, "SD card", v, sdState.ok ? C_TEXT : C_BAD, 312);
}

bool runPageTouch(int x, int y) {
  if (hit(B_TYPES, x, y)) { uiGo(PAGE_TYPES); return true; }
  return false;
}

// ================= TYPES =================
static void typeList(const RunSummary& s, int y0, int maxRows) {
  int order[kTypeN], n = 0;
  for (int t = 0; t < kTypeN; t++) if (s.types[t]) order[n++] = t;
  for (int i = 1; i < n; i++) {
    int x = order[i], j = i - 1;
    while (j >= 0 && s.types[order[j]] < s.types[x]) { order[j + 1] = order[j]; j--; }
    order[j + 1] = x;
  }
  uint32_t mx = n ? s.types[order[0]] : 1, total = 0;
  for (int i = 0; i < n; i++) total += s.types[order[i]];
  char v[48];
  for (int r = 0; r < maxRows; r++) {
    int y = y0 + r * ROW;
    lcd.fillRect(0, y, 320, ROW - 1, C_BG);
    if (r >= n) { if (r == 0) text(4, y, "no messages yet", C_DIM, C_BG); continue; }
    int t = order[r];
    snprintf(v, sizeof(v), "%2d %-10s %7lu %4.1f%%", t, aisTypeName(t), (unsigned long)s.types[t],
             total ? 100.0 * s.types[t] / total : 0.0);
    text(4, y, v, C_TEXT, C_BG);
    int w = (int)((uint64_t)s.types[t] * 100 / mx);
    lcd.fillRect(214, y, w, 8, t == 1 || t == 2 || t == 3 ? C_A : (t == 18 || t == 19 ? C_B : C_ACC));
  }
  if (n > maxRows) {
    snprintf(v, sizeof(v), "+%d more types", n - maxRows);
    text(4, y0 + maxRows * ROW, v, C_DIM, C_BG, 1, 200);
  }
}

void typesPageDraw(bool full) {
  if (!slowDue(full, 2000)) return;
  if (full) {
    button(B_RUNBACK, "< RUN", C_BTN, 1.5f);
    text(4, TOP, "MESSAGE TYPES THIS RUN", C_ACC, C_BG);
  }
  typeList(stats.run, TOP + 16, 12);
}

bool typesPageTouch(int x, int y) {
  if (hit(B_RUNBACK, x, y)) { uiGo(PAGE_RUN); return true; }
  return false;
}

// ================= SHIPS =================
static int shipSort = 0, shipScroll = 0;
static uint32_t selMmsi = 0;
static uint16_t shipIdx[kMaxVessels];
static int shipN = 0;
static const Btn B_S0 = {2, 24, 62, 22}, B_S1 = {66, 24, 62, 22}, B_S2 = {130, 24, 62, 22},
                 B_SUP = {276, 50, 42, 72}, B_SDN = {276, 128, 42, 72};
static const int S_Y = 50, S_H = 30, S_ROWS = 5, S_W = 270;

void shipsPageDraw(bool full) {
  if (!slowDue(full, 2000)) return;
  const char* lab[3] = {"RECENT", "MSGS", "RANGE"};
  const Btn* bs[3] = {&B_S0, &B_S1, &B_S2};
  for (int i = 0; i < 3; i++) button(*bs[i], lab[i], shipSort == i ? C_ACC : C_BTN, 1.5f);
  shipN = statsSortedVessels(shipSort, shipIdx, kMaxVessels);
  char v[48];
  snprintf(v, sizeof(v), "%d in table", shipN);
  text(200, 31, v, C_DIM, C_BG, 1, 74);
  if (shipScroll > max(0, shipN - S_ROWS)) shipScroll = max(0, shipN - S_ROWS);
  uint32_t now = millis();
  for (int r = 0; r < S_ROWS; r++) {
    int i = shipScroll + r, y = S_Y + r * S_H;
    lcd.fillRect(0, y, S_W + 4, S_H, C_BG);
    if (i >= shipN) { if (r == 0) text(8, y + 8, "no vessels heard yet", C_DIM, C_BG); continue; }
    const Vessel& ve = stats.vessels[shipIdx[i]];
    lcd.fillRoundRect(2, y, S_W, S_H - 3, 5, C_ROW);
    snprintf(v, sizeof(v), "%09lu", (unsigned long)ve.mmsi);
    text(6, y + 7, v, C_TEXT, C_ROW, 2);
    text(120, y + 3, ve.name[0] ? ve.name : "-", ve.name[0] ? C_ACC : C_DIM, C_ROW);
    char age[10], rg[16];
    fmtAge(age, sizeof(age), now - ve.lastMs);
    if (ve.maxRangeNm > 0) snprintf(rg, sizeof(rg), "%.1f NM", ve.maxRangeNm);
    else if (ve.hasPos && ve.rangeNm > 0) snprintf(rg, sizeof(rg), "(%.0f NM?)", ve.rangeNm);
    else snprintf(rg, sizeof(rg), "--");
    snprintf(v, sizeof(v), "%lu msg  %s  %s", (unsigned long)ve.count, rg, age);
    text(120, y + 15, v, C_DIM, C_ROW);
  }
  button(B_SUP, "^", shipScroll > 0 ? C_BTN : C_PANEL);
  button(B_SDN, "v", shipScroll + S_ROWS < shipN ? C_BTN : C_PANEL);
}

bool shipsPageTouch(int x, int y) {
  if (hit(B_S0, x, y)) { shipSort = 0; shipScroll = 0; return true; }
  if (hit(B_S1, x, y)) { shipSort = 1; shipScroll = 0; return true; }
  if (hit(B_S2, x, y)) { shipSort = 2; shipScroll = 0; return true; }
  if (hit(B_SUP, x, y)) { shipScroll = max(0, shipScroll - S_ROWS); return true; }
  if (hit(B_SDN, x, y)) { if (shipScroll + S_ROWS < shipN) shipScroll += S_ROWS; return true; }
  if (x < S_W + 2 && y >= S_Y && y < S_Y + S_ROWS * S_H) {
    int i = shipScroll + (y - S_Y) / S_H;
    if (i < shipN) { selMmsi = stats.vessels[shipIdx[i]].mmsi; uiGo(PAGE_VESSEL); return true; }
  }
  return false;
}

// ================= VESSEL =================
static const Btn B_VBACK = {236, 24, 80, 22};

void vesselPageDraw(bool full) {
  if (!slowDue(full, 1000)) return;
  if (full) button(B_VBACK, "< SHIPS", C_BTN, 1.5f);
  char v[64], a[16], b[16];
  int i = statsFindVessel(selMmsi);
  snprintf(v, sizeof(v), "%09lu", (unsigned long)selMmsi);
  text(4, TOP, v, C_TEXT, C_BG, 2);
  if (i < 0) { text(4, TOP + 24, "no longer in the table (256 most recent kept)", C_DIM, C_BG); return; }
  const Vessel& ve = stats.vessels[i];
  text(4, TOP + 19, ve.name[0] ? ve.name : "(no name yet: needs type 5/24)", ve.name[0] ? C_ACC : C_DIM, C_BG, 1, 230);
  int y = TOP + 34;
  uint32_t now = millis();
  fmtAge(a, sizeof(a), now - ve.firstMs);
  fmtAge(b, sizeof(b), now - ve.lastMs);
  snprintf(v, sizeof(v), "%s ago   last heard %s ago", a, b);
  labelValue(4, y, "First heard", v, C_TEXT, 312); y += ROW;
  snprintf(v, sizeof(v), "%lu  (A %u / B %u)", (unsigned long)ve.count, ve.chA, ve.chB);
  labelValue(4, y, "Messages", v, C_TEXT, 312); y += ROW;
  snprintf(v, sizeof(v), "%u %s", ve.lastType, aisTypeName(ve.lastType));
  labelValue(4, y, "Last type", v, C_TEXT, 312); y += ROW;
  int k = 0;
  v[0] = 0;
  for (int t = 0; t < 28 && k < (int)sizeof(v) - 4; t++)
    if (ve.typesMask & (1u << t)) k += snprintf(v + k, sizeof(v) - k, "%d ", t);
  labelValue(4, y, "Types seen", v, C_TEXT, 312); y += ROW;
  if (ve.hasPos) snprintf(v, sizeof(v), "%.5f, %.5f", ve.lat, ve.lon);
  else snprintf(v, sizeof(v), "--");
  labelValue(4, y, "Position", v, C_TEXT, 312); y += ROW;
  if (ve.hasPos && ve.sog10 < 1023) snprintf(v, sizeof(v), "%.1f kn  %.1f deg", ve.sog10 / 10.0, ve.cog10 < 3600 ? ve.cog10 / 10.0 : 0.0);
  else snprintf(v, sizeof(v), "--");
  labelValue(4, y, "SOG / COG", v, C_TEXT, 312); y += ROW;
  if (!stats.run.ownValid) snprintf(v, sizeof(v), "needs own position (radio GPS)");
  else if (!ve.hasPos) snprintf(v, sizeof(v), "--");
  else snprintf(v, sizeof(v), "%.1f NM%s  max %.1f NM", ve.rangeNm, ve.rangeOk ? "" : " (unconfirmed)", ve.maxRangeNm);
  labelValue(4, y, "Range", v, C_WARN, 312); y += ROW;
  text(4, y + 6, "Range counts only when 2 reports agree within 5 NM.", C_DIM, C_BG, 1, 312);
}

bool vesselPageTouch(int x, int y) {
  if (hit(B_VBACK, x, y)) { uiGo(PAGE_SHIPS); return true; }
  return false;
}

// ================= LOGS =================
static int logScroll = 0;
static char selLog[44] = "";
static const Btn B_LREF = {236, 24, 80, 20}, B_LUP = {276, 48, 42, 74}, B_LDN = {276, 128, 42, 74};
static const int L_Y = 48, L_H = 31, L_ROWS = 5, L_W = 270;

void logsPageDraw(bool full) {
  if (!slowDue(full, 1500)) return;
  if (full) button(B_LREF, "REFRESH", C_BTN, 1.5f);
  char v[64], d[16], sz[16];
  int n = logsCount();
  if (!sdState.ok) snprintf(v, sizeof(v), "NO SD CARD");
  else if (logsScanningIndex() >= 0) snprintf(v, sizeof(v), "%d files  summarizing %d%%", n, logsScanPercent());
  else snprintf(v, sizeof(v), "%d files  summaries up to date", n);
  text(4, 30, v, sdState.ok ? C_DIM : C_BAD, C_BG, 1, 228);
  if (logScroll > max(0, n - L_ROWS)) logScroll = max(0, n - L_ROWS);
  for (int r = 0; r < L_ROWS; r++) {
    int i = logScroll + r, y = L_Y + r * L_H;
    lcd.fillRect(0, y, L_W + 4, L_H, C_BG);
    if (i >= n) { if (r == 0) text(8, y + 8, sdState.ok ? "no log files yet" : "insert a card", C_DIM, C_BG); continue; }
    const LogEntry& e = logsAt(i);
    bool cur = sdIsCurrentFile(e.name);
    lcd.fillRoundRect(2, y, L_W, L_H - 3, 5, C_ROW);
    logsDateText(e, d, sizeof(d));
    fmtBytes(sz, sizeof(sz), e.size);
    // long names (e.g. copied PC logs) keep their start and the .txt end so size stays visible
    char nm[32];
    size_t nl = strlen(e.name);
    if (nl > 26) snprintf(nm, sizeof(nm), "%.19s..%s", e.name, e.name + nl - 5);
    else snprintf(nm, sizeof(nm), "%s", e.name);
    snprintf(v, sizeof(v), "%-26s %s", nm, sz);
    text(6, y + 4, v, cur ? C_OK : C_TEXT, C_ROW);
    if (logsScanningIndex() == i) snprintf(v, sizeof(v), "summarizing %d%%...", logsScanPercent());
    else if (!e.hasSum) snprintf(v, sizeof(v), "summary pending");
    else {
      char h[16];
      fmtHms(h, sizeof(h), e.activeSec);
      char rg[16];
      if (e.maxRange > 0) snprintf(rg, sizeof(rg), "%.1f NM", e.maxRange);
      else snprintf(rg, sizeof(rg), "no fix");  // no own GPS position in that log
      snprintf(v, sizeof(v), "%lu ships  %s  %s  %lu mk%s", (unsigned long)e.unique, h, rg,
               (unsigned long)e.marks, e.covered < e.size ? " +" : "");
    }
    text(6, y + 16, v, C_DIM, C_ROW);
    if (cur) text(L_W - 34, y + 4, "LIVE", C_OK, C_ROW);
  }
  button(B_LUP, "^", logScroll > 0 ? C_BTN : C_PANEL);
  button(B_LDN, "v", logScroll + L_ROWS < n ? C_BTN : C_PANEL);
}

bool logsPageTouch(int x, int y) {
  int n = logsCount();
  if (hit(B_LREF, x, y)) { logsRequestRefresh(); uiToast("Reading card..."); return true; }
  if (hit(B_LUP, x, y)) { logScroll = max(0, logScroll - L_ROWS); return true; }
  if (hit(B_LDN, x, y)) { if (logScroll + L_ROWS < n) logScroll += L_ROWS; return true; }
  if (x < L_W + 2 && y >= L_Y && y < L_Y + L_ROWS * L_H) {
    int i = logScroll + (y - L_Y) / L_H;
    if (i < n) {
      strncpy(selLog, logsAt(i).name, sizeof(selLog) - 1);
      uiGo(PAGE_LOGSUM);
      return true;
    }
  }
  return false;
}

// ================= LOGSUM =================
static RunSummary selSum;
static bool selSumOk = false;
static uint32_t selCovered = 0;
static const Btn B_HEAD = {2, 182, 76, 22}, B_TAIL = {82, 182, 76, 22}, B_TYPES2 = {162, 182, 72, 22},
                 B_LBACK = {238, 182, 78, 22};
static bool showTypes = false;
static uint32_t rawOffset = 0;
static bool rawFromTail = false;

void logsumPageDraw(bool full) {
  int i = logsFind(selLog);
  bool scanningThis = i >= 0 && logsScanningIndex() == i;
  if (!slowDue(full, scanningThis ? 1500 : 10000)) return;
  if (full) {
    button(B_HEAD, "HEAD", C_BTN, 1.5f);
    button(B_TAIL, "TAIL", C_BTN, 1.5f);
    button(B_TYPES2, showTypes ? "STATS" : "TYPES", C_BTN, 1.5f);
    button(B_LBACK, "< LOGS", C_BTN, 1.5f);
  }
  selSumOk = logsLoadSummary(selLog, selSum, &selCovered);
  char v[64], sz[16], cv[16], d[16] = "";
  uint32_t size = i >= 0 ? logsAt(i).size : 0;
  if (i >= 0) logsDateText(logsAt(i), d, sizeof(d));
  fmtBytes(sz, sizeof(sz), size);
  snprintf(v, sizeof(v), "%s  %s  %s", selLog, d, sz);
  text(4, TOP, v, C_ACC, C_BG, 1, 312);
  if (!selSumOk) {
    lcd.fillRect(0, TOP + 12, 320, 140, C_BG);
    text(4, TOP + 20, scanningThis ? "summarizing now..." : "summary not ready yet", C_DIM, C_BG, 2);
    text(4, TOP + 44, "The scanner works in the background and pauses", C_DIM, C_BG);
    text(4, TOP + 56, "whenever the radio data needs the SD card.", C_DIM, C_BG);
    return;
  }
  fmtBytes(cv, sizeof(cv), selCovered);
  snprintf(v, sizeof(v), "%lu unique MMSI   summarized %s%s", (unsigned long)selSum.unique, cv,
           selCovered < size ? " (partial)" : "");
  labelValue(4, TOP + ROW, "Vessels", v, C_OK, 312);
  if (showTypes) {
    lcd.fillRect(0, TOP + 2 * ROW, 320, 182 - TOP - 2 * ROW, C_BG);
    typeList(selSum, TOP + 2 * ROW + 2, 9);
  } else {
    summaryRows(TOP + 2 * ROW, selSum, false);
  }
}

bool logsumPageTouch(int x, int y) {
  if (hit(B_HEAD, x, y)) { rawOffset = 0; rawFromTail = false; uiGo(PAGE_RAW); return true; }
  if (hit(B_TAIL, x, y)) { rawFromTail = true; uiGo(PAGE_RAW); return true; }
  if (hit(B_TYPES2, x, y)) { showTypes = !showTypes; return true; }
  if (hit(B_LBACK, x, y)) { uiGo(PAGE_LOGS); return true; }
  return false;
}

// ================= RAW =================
static const int RAW_LINES = 11, RAW_READ = 1400;
static char rawBuf[RAW_READ + 1];
static uint32_t rawSize = 0, rawShownBytes = 0;
static const Btn B_RHEAD = {2, 182, 60, 22}, B_RUP = {65, 182, 60, 22}, B_RDN = {128, 182, 60, 22},
                 B_RTAIL = {191, 182, 60, 22}, B_RBACK = {254, 182, 62, 22};

static void rawLoad() {
  uint32_t sz = 0;
  if (rawFromTail) {
    logsReadRaw(selLog, 0, rawBuf, 0, &sz);
    rawOffset = sz > 900 ? sz - 900 : 0;
    rawFromTail = false;
  }
  int n = logsReadRaw(selLog, rawOffset, rawBuf, RAW_READ, &rawSize);
  if (n < 0) n = 0;
  rawBuf[n] = 0;
}

void rawPageDraw(bool full) {
  if (!full) return;  // static until a button is pressed
  rawLoad();
  button(B_RHEAD, "HEAD", C_BTN, 1.5f);
  button(B_RUP, "PG UP", C_BTN, 1.5f);
  button(B_RDN, "PG DN", C_BTN, 1.5f);
  button(B_RTAIL, "TAIL", C_BTN, 1.5f);
  button(B_RBACK, "BACK", C_BTN, 1.5f);
  char v[64], a[16], b[16];
  fmtBytes(a, sizeof(a), rawOffset);
  fmtBytes(b, sizeof(b), rawSize);
  snprintf(v, sizeof(v), "%s  @ %s of %s", selLog, a, b);
  text(4, TOP, v, C_ACC, C_BG, 1, 312);
  char* p = rawBuf;
  if (rawOffset > 0) { char* nl = strchr(p, '\n'); if (nl) p = nl + 1; }  // start on a whole line
  int y = TOP + 13;
  for (int r = 0; r < RAW_LINES && *p; r++) {
    char* nl = strchr(p, '\n');
    if (!nl && r > 0 && rawOffset + (uint32_t)(p - rawBuf) + strlen(p) < rawSize) break;  // cut line: next page
    char line[54];
    int len = nl ? (int)(nl - p) : (int)strlen(p);
    int k = 0;
    for (int j = 0; j < len && k < 53; j++) if (p[j] != '\r') line[k++] = p[j];
    line[k] = 0;
    text(4, y, line, line[0] == '!' ? C_TEXT : (line[0] == '#' ? C_OK : C_WARN), C_BG, 1, 312);
    y += 13;
    p = nl ? nl + 1 : p + len;
  }
  rawShownBytes = (uint32_t)(p - rawBuf);
  if (y == TOP + 13) text(4, y, "(end of file)", C_DIM, C_BG);
}

bool rawPageTouch(int x, int y) {
  if (hit(B_RHEAD, x, y)) { rawOffset = 0; return true; }
  if (hit(B_RUP, x, y)) { rawOffset = rawOffset > 800 ? rawOffset - 800 : 0; return true; }
  if (hit(B_RDN, x, y)) { if (rawOffset + rawShownBytes < rawSize) rawOffset += rawShownBytes; return true; }
  if (hit(B_RTAIL, x, y)) { rawFromTail = true; return true; }
  if (hit(B_RBACK, x, y)) { uiGo(PAGE_LOGSUM); return true; }
  return false;
}
