// MAP (coverage around you, ships heard, your track, best spots), SPOTS and SPOT pages.
// The map is drawn into a 320x184 4-bit palette sprite (29,440 bytes) that exists only
// while the MAP page is open; with less than kMapHeapNeed of heap it draws straight to
// the screen instead (no buffer, may flicker). Redraws once a second.
#include "ui_common.h"
#include "survey.h"
#include "stats.h"
#include "pet.h"
#include <math.h>

static const int MAP_W = 320, MAP_H = NAV_Y - HDR_H;   // 320 x 184
static const int MAP_CX = 128, MAP_CY = 92, MAP_R = 86;   // map circle
static const uint32_t kMapHeapNeed = 29440 + 30000;
static LGFX_Sprite* mspr = nullptr;
static bool msprTried = false, direct = false;
static uint32_t lastMapDraw = 0;
static int view = 0;              // 0 COVER, 1 HEAT, 2 TRACK
static int zoomIdx = -1;          // -1 = auto
static const float kZoomNm[] = {0.5f, 1, 2, 5, 10, 20, 40, 80, 160};
static const int kZoomN = sizeof(kZoomNm) / sizeof(kZoomNm[0]);
static const char* kViewName[3] = {"COVER", "HEAT", "TRACK"};
static int selSpot = -1;          // book index for the SPOT page
static int spotSort = 0, spotPage = 0;

typedef lgfx::LovyanGFX G;
static constexpr uint16_t RGB(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
static const uint8_t kPal[16][3] = {
  {6, 10, 24}, {28, 38, 58}, {58, 78, 108}, {255, 255, 255}, {140, 150, 170}, {12, 66, 78},
  {0, 220, 230}, {24, 60, 150}, {20, 140, 170}, {60, 200, 90}, {240, 210, 40}, {250, 80, 40},
  {255, 110, 220}, {80, 255, 120}, {90, 110, 130}, {255, 150, 30}};
enum { P_BG, P_GRID, P_RING, P_WHITE, P_DIM, P_FILL, P_CYAN, P_H1, P_H2, P_H3, P_H4, P_H5, P_TRACK, P_NEW, P_OLD, P_SPOT };
static uint32_t C(int i) {   // palette index in the sprite, RGB565 when drawing direct
  if (!direct) return (uint32_t)i;
  return RGB(kPal[i][0], kPal[i][1], kPal[i][2]);
}

static bool centerPos(double& lat, double& lon, bool& live) {
  live = survey.fix;
  if (survey.lastFixMs || survey.fix) { lat = survey.lat; lon = survey.lon; return true; }
  if (survey.cov.valid) { lat = survey.cov.anchorLat; lon = survey.cov.anchorLon; return true; }
  if (survey.book.n) { lat = survey.book.s[0].lat; lon = survey.book.s[0].lon; live = false; return true; }
  return false;
}

static float autoRadius(double lat, double lon) {
  float need = coverageMaxNm(survey.cov, nullptr);
  if (view == 2) {   // fit the track and the spots
    need = 0.3f;
    for (int i = 0; i < survey.track.n; i++) {
      float d = (float)rangeNmBetween(lat, lon, survey.track.pts[i].lat, survey.track.pts[i].lon);
      if (d > need) need = d;
    }
    for (int i = 0; i < survey.book.n; i++) {
      float d = (float)rangeNmBetween(lat, lon, survey.book.s[i].lat, survey.book.s[i].lon);
      if (d > need && d < 200) need = d;
    }
  }
  for (int i = 0; i < kZoomN; i++) if (kZoomNm[i] >= need * 1.08f) return kZoomNm[i];
  return kZoomNm[kZoomN - 1];
}

static void toPx(double lat0, double lon0, double lat, double lon, float rNm, int& x, int& y) {
  float e, n;
  offsetNm(lat0, lon0, lat, lon, e, n);
  x = MAP_CX + (int)lroundf(e / rNm * MAP_R);
  y = MAP_CY - (int)lroundf(n / rNm * MAP_R);
}

static void polar(int cx, int cy, float deg, float px, int& x, int& y) {
  float a = deg * 0.0174533f;
  x = cx + (int)lroundf(sinf(a) * px);
  y = cy - (int)lroundf(cosf(a) * px);
}

static int heatColor(uint16_t h) {
  if (!h) return -1;
  if (h < 10) return P_H1;
  if (h < 100) return P_H2;
  if (h < 1000) return P_H3;
  if (h < 10000) return P_H4;
  return P_H5;
}

static void drawMap(G& g, int oy) {
  g.fillRect(0, oy, MAP_W, MAP_H, C(P_BG));
  double lat0, lon0;
  bool live;
  if (!centerPos(lat0, lon0, live)) {
    g.setTextColor(C(P_WHITE));
    g.setTextSize(1.5f);
    g.setCursor(10, oy + 60);
    g.print("No position yet");
    g.setTextSize(1);
    g.setTextColor(C(P_DIM));
    g.setCursor(10, oy + 84);
    g.print("The map needs the radio's GPS (GGA/RMC).");
    g.setCursor(10, oy + 98);
    g.print("Ships, spots and the track appear here");
    g.setCursor(10, oy + 110);
    g.print("once the radio has a fix.");
    return;
  }
  float rNm = zoomIdx >= 0 ? kZoomNm[zoomIdx] : autoRadius(lat0, lon0);
  int cy = oy + MAP_CY;
  // rings, N line
  g.drawFastHLine(MAP_CX - MAP_R, cy, 2 * MAP_R, C(P_GRID));
  g.drawFastVLine(MAP_CX, cy - MAP_R, 2 * MAP_R, C(P_GRID));
  // coverage, from its anchor (within 1 NM of here)
  int ax, ay;
  toPx(lat0, lon0, survey.cov.anchorLat, survey.cov.anchorLon, rNm, ax, ay);
  ay += oy;
  float clip = rNm * 1.06f;
  if (survey.cov.valid && view == 0) {
    int px0 = 0, py0 = 0, fx = 0, fy = 0;
    for (int s = 0; s <= kSectors; s++) {
      int k = s % kSectors;
      float r = survey.cov.maxR10[k] / 10.0f;
      if (r > clip) r = clip;
      float p = r / rNm * MAP_R;
      int x1, y1, x2, y2;
      polar(ax, ay, k * 10.0f, p, x1, y1);
      polar(ax, ay, k * 10.0f + 10.0f, p, x2, y2);
      if (s < kSectors && p > 0) g.fillTriangle(ax, ay, x1, y1, x2, y2, C(P_FILL));
      if (s > 0) g.drawLine(px0, py0, x1, y1, C(P_CYAN));
      if (s < kSectors) g.drawLine(x1, y1, x2, y2, C(P_CYAN));
      if (s == 0) { fx = x1; fy = y1; }
      px0 = x2; py0 = y2;
    }
    (void)fx; (void)fy;
  }
  if (survey.cov.valid && view == 1) {
    for (int s = 0; s < kSectors; s++) {
      for (int b = 0; b < kRangeBins; b++) {
        int c = heatColor(survey.cov.hits[s][b]);
        if (c < 0) continue;
        float r0 = b ? kBinEdgeNm[b - 1] : 0, r1 = b < kRangeBins - 1 ? kBinEdgeNm[b] : survey.cov.maxR10[s] / 10.0f;
        if (r1 < r0) r1 = r0 + 1;
        if (r0 > clip) continue;
        if (r1 > clip) r1 = clip;
        float p0 = r0 / rNm * MAP_R, p1 = r1 / rNm * MAP_R;
        int a0x, a0y, a1x, a1y, b0x, b0y, b1x, b1y;
        polar(ax, ay, s * 10.0f + 0.5f, p0, a0x, a0y);
        polar(ax, ay, s * 10.0f + 9.5f, p0, a1x, a1y);
        polar(ax, ay, s * 10.0f + 0.5f, p1, b0x, b0y);
        polar(ax, ay, s * 10.0f + 9.5f, p1, b1x, b1y);
        g.fillTriangle(a0x, a0y, b0x, b0y, b1x, b1y, C(c));
        g.fillTriangle(a0x, a0y, b1x, b1y, a1x, a1y, C(c));
      }
    }
  }
  for (int k = 1; k <= 4; k++) g.drawCircle(MAP_CX, cy, MAP_R * k / 4, C(P_RING));
  // track
  for (int i = 1; i < survey.track.n; i++) {
    int x0, y0, x1, y1;
    toPx(lat0, lon0, survey.track.pts[i - 1].lat, survey.track.pts[i - 1].lon, rNm, x0, y0);
    toPx(lat0, lon0, survey.track.pts[i].lat, survey.track.pts[i].lon, rNm, x1, y1);
    if ((x0 < -400 || x0 > 700 || y0 < -400 || y0 > 600) && (x1 < -400 || x1 > 700 || y1 < -400 || y1 > 600)) continue;
    g.drawLine(x0, oy + y0, x1, oy + y1, C(P_TRACK));
    if (view == 2) g.drawLine(x0, oy + y0 + 1, x1, oy + y1 + 1, C(P_TRACK));
  }
  // ships heard in the last 15 min (64 most recent with a position)
  if (view != 1 && stats.vessels) {
    static uint16_t idx[64];
    int n = statsSortedVessels(0, idx, 64);
    uint32_t now = millis();
    int far = -1;
    float farNm = 0;
    for (int i = 0; i < n; i++) {
      const Vessel& v = stats.vessels[idx[i]];
      if (!v.hasPos || now - v.lastMs > 15UL * 60 * 1000) continue;
      int x, y;
      toPx(lat0, lon0, v.lat, v.lon, rNm, x, y);
      if ((x - MAP_CX) * (x - MAP_CX) + (y - MAP_CY) * (y - MAP_CY) > (MAP_R + 4) * (MAP_R + 4)) continue;
      uint32_t age = now - v.lastMs;
      g.fillRect(x - 1, oy + y - 1, 3, 3, C(age < 120000 ? P_NEW : (age < 360000 ? P_CYAN : P_OLD)));
      if (v.rangeOk && v.rangeNm > farNm) { farNm = v.rangeNm; far = idx[i]; }
    }
    if (far >= 0 && view == 0) {
      const Vessel& v = stats.vessels[far];
      int x, y;
      toPx(lat0, lon0, v.lat, v.lon, rNm, x, y);
      g.drawCircle(x, oy + y, 5, C(P_SPOT));
      g.setTextSize(1);
      g.setTextColor(C(P_SPOT));
      g.setCursor(x + 7 > 196 ? x - 60 : x + 7, oy + y - 3);
      char b[16];
      snprintf(b, sizeof(b), "%.10s", v.name[0] ? v.name : "far");
      g.print(b);
    }
  }
  // best spots, labeled by rank
  uint8_t ord[kMaxSpots];
  int m = spotBookSorted(survey.book, 0, ord);
  for (int i = m - 1; i >= 0; i--) {
    const SpotRec& r = survey.book.s[ord[i]];
    int x, y;
    toPx(lat0, lon0, r.lat, r.lon, rNm, x, y);
    if (x < 0 || x > 250 || y < 0 || y > MAP_H) continue;
    g.fillCircle(x, oy + y, 4, C(P_SPOT));
    g.drawCircle(x, oy + y, 5, C(P_BG));
    g.setTextSize(1);
    g.setTextColor(C(P_SPOT));
    g.setCursor(x + 6, oy + y - 8);
    g.print(i + 1);
  }
  // you
  g.fillTriangle(MAP_CX, cy - 6, MAP_CX - 4, cy + 4, MAP_CX + 4, cy + 4, C(live ? P_WHITE : P_DIM));
  // labels
  char b[48];
  g.setTextSize(1);
  g.setTextColor(C(P_WHITE));
  g.setCursor(2, oy + 2);
  snprintf(b, sizeof(b), "%s  R %g NM%s", kViewName[view], rNm, zoomIdx < 0 ? " auto" : "");
  g.print(b);
  g.setTextColor(C(P_DIM));
  g.setCursor(MAP_CX - 3, cy - MAP_R - 1 < oy + 12 ? oy + 12 : cy - MAP_R - 1);
  g.print("N");
  snprintf(b, sizeof(b), "%g", rNm);
  g.setCursor(MAP_CX + MAP_R - 14, cy + 3);
  g.print(b);
  int sec = -1;
  float best = coverageMaxNm(survey.cov, &sec);
  g.setCursor(2, oy + MAP_H - 22);
  g.setTextColor(C(P_CYAN));
  if (best > 0) snprintf(b, sizeof(b), "best %.1f NM %s  %d/36 sectors", best, compass8(sec * 10 + 5), coverageSectorsHeard(survey.cov));
  else snprintf(b, sizeof(b), "no ranges yet in this area");
  g.print(b);
  g.setCursor(2, oy + MAP_H - 11);
  g.setTextColor(C(live ? P_DIM : P_H4));
  if (live) snprintf(b, sizeof(b), "track %.1f km  %u spots", survey.odo.km, survey.book.n);
  else snprintf(b, sizeof(b), "no GPS fix: last known position");
  g.print(b);
  // buttons (right column)
  static const char* lbl[4] = {"+", "-", "AUTO", "VIEW"};
  for (int i = 0; i < 4; i++) {
    int y = oy + 4 + i * 40;
    g.fillRoundRect(262, y, 56, 34, 6, C(i == 3 ? P_FILL : P_GRID));
    g.setTextColor(C(P_WHITE));
    g.setTextSize(i < 2 ? 2 : 1);
    g.setTextDatum(middle_center);
    g.drawString(lbl[i], 290, y + 17);
    g.setTextDatum(top_left);
  }
  g.setTextSize(1);
  // legend
  int ly = oy + 159;
  g.setTextColor(C(P_DIM));
  g.fillRect(263, ly + 1, 5, 5, C(P_NEW)); g.setCursor(274, ly); g.print("ship");
  g.fillRect(262, ly + 11, 8, 2, C(P_TRACK)); g.setCursor(274, ly + 8); g.print("track");
  g.fillCircle(265, ly + 19, 3, C(P_SPOT)); g.setCursor(274, ly + 16); g.print("spot #");
}

void mapPageDraw(bool full) {
  uint32_t now = millis();
  if (!full && now - lastMapDraw < 1000) return;
  lastMapDraw = now;
  if (!mspr && !msprTried) {
    msprTried = true;
    if (ESP.getMaxAllocHeap() > kMapHeapNeed) {
      mspr = new LGFX_Sprite(&lcd);
      mspr->setColorDepth(4);
      if (!mspr->createSprite(MAP_W, MAP_H)) { delete mspr; mspr = nullptr; }
      else {
        mspr->createPalette();
        for (int i = 0; i < 16; i++) mspr->setPaletteColor(i, kPal[i][0], kPal[i][1], kPal[i][2]);
      }
    }
  }
  if (mspr) {
    direct = false;
    drawMap(*mspr, 0);
    mspr->pushSprite(0, HDR_H);
  } else {
    direct = true;
    drawMap(lcd, HDR_H);
  }
}

void mapPageLeave() {
  if (mspr) { mspr->deleteSprite(); delete mspr; mspr = nullptr; }
  msprTried = false;
}

bool mapPageTouch(int x, int y) {
  if (x < 258) return false;
  int i = (y - HDR_H - 4) / 40;
  double lat0, lon0;
  bool live;
  float cur = centerPos(lat0, lon0, live) ? autoRadius(lat0, lon0) : 10;
  int ci = zoomIdx;
  if (ci < 0) { ci = 0; while (ci < kZoomN - 1 && kZoomNm[ci] < cur) ci++; }
  if (i == 0) zoomIdx = ci > 0 ? ci - 1 : 0;
  else if (i == 1) zoomIdx = ci < kZoomN - 1 ? ci + 1 : ci;
  else if (i == 2) zoomIdx = -1;
  else if (i == 3) view = (view + 1) % 3;
  else return false;
  lastMapDraw = 0;
  return false;   // no full-frame clear needed: the map redraws itself
}

// ---------------- SPOTS ----------------
static const char* kSortName[5] = {"SCORE", "RANGE", "SHIPS", "RATE", "NEWEST"};
static const Btn B_S_SORT = {4, 178, 104, 26}, B_S_PG = {112, 178, 56, 26}, B_S_MAP = {172, 178, 68, 26},
                 B_S_BACK = {244, 178, 72, 26};

bool dashSpotHint(char* out, size_t n) {
  if (!survey.fix || !survey.book.n) return false;
  double nm, brg;
  int i = spotBookNearest(survey.book, survey.lat, survey.lon, &nm, &brg);
  if (i < 0) return false;
  int rank = surveyRankOf(i);
  if (nm <= kSpotRadiusNm) snprintf(out, n, "at spot #%d", rank);
  else snprintf(out, n, "#%d %.1fNM %s", rank, nm, compass8(brg));
  return true;
}

void spotsPageDraw(bool full) {
  static uint32_t last = 0;
  if (!full && millis() - last < 2000) return;
  last = millis();
  char b[64];
  const SpotAcc& s = survey.spot;
  if (s.active) {
    snprintf(b, sizeof(b), "NOW %s %lu min  %lu ships  %.1f NM  %.0f/min", s.kind == SK_MARK ? "MARK" : (s.qualified ? "spot" : "here"),
             (unsigned long)spotMinutes(s), (unsigned long)s.ships, s.maxNm, spotAvgPerMin(s));
  } else {
    snprintf(b, sizeof(b), "NOW moving (spots start after 3 min still)");
  }
  text(4, 26, b, C_OK, C_BG, 1, 312);
  if (survey.haveLast) {
    const SpotAcc& l = survey.last;
    snprintf(b, sizeof(b), "LAST spot %u: %lu min %lu ships %.1f NM%s", l.id, (unsigned long)spotMinutes(l),
             (unsigned long)l.ships, l.maxNm, survey.lastRank ? "" : " (not top 16)");
  } else {
    snprintf(b, sizeof(b), "MARK saves a spot; stops of 3+ min save one too");
  }
  text(4, 36, b, C_DIM, C_BG, 1, 312);
  uint8_t ord[kMaxSpots];
  int n = spotBookSorted(survey.book, spotSort, ord);
  int pages = (n + 5) / 6;
  if (spotPage >= pages) spotPage = 0;
  text(4, 48, " #  where            best  ships rate  vis", C_DIM, C_BG, 1, 312);
  for (int r = 0; r < 6; r++) {
    int y = 60 + r * 19;
    int k = spotPage * 6 + r;
    if (k >= n) { lcd.fillRect(0, y, 320, 18, C_BG); continue; }
    const SpotRec& sp = survey.book.s[ord[k]];
    int rank = spotSort == 0 ? k + 1 : surveyRankOf(ord[k]);
    char where[20];
    if (survey.fix) {
      double d = rangeNmBetween(survey.lat, survey.lon, sp.lat, sp.lon);
      if (d <= kSpotRadiusNm) snprintf(where, sizeof(where), "you're here");
      else snprintf(where, sizeof(where), "%.1f NM %s", d, compass8(bearingDeg(survey.lat, survey.lon, sp.lat, sp.lon)));
    } else snprintf(where, sizeof(where), "%.3f,%.3f", sp.lat, sp.lon);
    snprintf(b, sizeof(b), "%2d  %-15.15s %5.1f %5u %4u %4u", rank, where, sp.bestR10 / 10.0, sp.ships15, sp.mpm, sp.visits);
    lcd.fillRect(0, y, 320, 18, r % 2 ? C_BG : C_ROW);
    text(4, y + 5, b, rank == 1 ? C_WARN : C_TEXT, r % 2 ? C_BG : C_ROW, 1);
  }
  if (!n) text(4, 70, "No spots saved yet.", C_TEXT, C_BG, 1, 312);
  if (full) {
    snprintf(b, sizeof(b), "SORT %s", kSortName[spotSort]);
    button(B_S_SORT, b, C_BTN, 1.2f);
    snprintf(b, sizeof(b), "%d/%d", pages ? spotPage + 1 : 0, pages);
    button(B_S_PG, b, C_PANEL, 1.2f);
    button(B_S_MAP, "MAP", 0x0313, 1.5f);
    button(B_S_BACK, "< MORE", C_BTN, 1.2f);
    text(4, 172, "ships = in the first 15 min  rate = msgs/min", C_DIM, C_BG, 1, 312);
  }
}

bool spotsPageTouch(int x, int y) {
  if (hit(B_S_SORT, x, y)) { spotSort = (spotSort + 1) % 5; spotPage = 0; return true; }
  if (hit(B_S_PG, x, y)) { spotPage++; return true; }
  if (hit(B_S_MAP, x, y)) { uiGo(PAGE_MAP); return true; }
  if (hit(B_S_BACK, x, y)) { uiGo(PAGE_MORE); return true; }
  if (y >= 60 && y < 60 + 6 * 19) {
    uint8_t ord[kMaxSpots];
    int n = spotBookSorted(survey.book, spotSort, ord);
    int k = spotPage * 6 + (y - 60) / 19;
    if (k < n) { selSpot = ord[k]; uiGo(PAGE_SPOT); return true; }
  }
  return false;
}

// ---------------- one SPOT ----------------
static const Btn B_P_BACK = {4, 178, 100, 26}, B_P_MAP = {108, 178, 100, 26};

void spotPageDraw(bool full) {
  if (!full) return;
  if (selSpot < 0 || selSpot >= survey.book.n) { text(4, 40, "spot not found", C_TEXT, C_BG); button(B_P_BACK, "< SPOTS", C_BTN, 1.2f); return; }
  const SpotRec& r = survey.book.s[selSpot];
  // outline: best range per bearing sector, scaled to the best
  int cx = 62, cy = 100, R = 56;
  float mx = 1;
  for (int i = 0; i < kSectors; i++) if (r.outline[i] / 2.0f > mx) mx = r.outline[i] / 2.0f;
  for (int k = 1; k <= 2; k++) lcd.drawCircle(cx, cy, R * k / 2, 0x2945);
  for (int i = 0; i < kSectors; i++) {
    float p = r.outline[i] / 2.0f / mx * R;
    int x1, y1, x2, y2;
    polar(cx, cy, i * 10.0f, p, x1, y1);
    polar(cx, cy, i * 10.0f + 10, p, x2, y2);
    if (p > 0) lcd.fillTriangle(cx, cy, x1, y1, x2, y2, RGB(12, 90, 100));
    lcd.drawLine(x1, y1, x2, y2, C_ACC);
  }
  lcd.drawFastVLine(cx, cy - R - 4, 6, C_DIM);
  text(cx - 3, cy - R - 13, "N", C_DIM, C_BG);
  char b[64];
  snprintf(b, sizeof(b), "ring %.0f NM", mx / 2);
  text(cx - 30, cy + R + 4, b, C_DIM, C_BG);
  int x = 128, y = 26;
  snprintf(b, sizeof(b), "SPOT #%d (id %u) %s", surveyRankOf(selSpot), r.id, r.kind == SK_MARK ? "MARK" : "auto");
  text(x, y, b, C_ACC, C_BG, 1); y += 13;
  snprintf(b, sizeof(b), "%.5f, %.5f", r.lat, r.lon); text(x, y, b, C_TEXT, C_BG); y += 11;
  if (survey.fix) {
    double d = rangeNmBetween(survey.lat, survey.lon, r.lat, r.lon);
    snprintf(b, sizeof(b), "%.2f NM %s of you", d, compass8(bearingDeg(survey.lat, survey.lon, r.lat, r.lon)));
    text(x, y, b, C_TEXT, C_BG);
  }
  y += 13;
  snprintf(b, sizeof(b), "score %.0f", spotScore(r)); labelValue(x, y, "", b, C_WARN); y += 11;
  int vi = statsFindVessel(r.bestMmsi);
  snprintf(b, sizeof(b), "%.1f NM %lu %.12s", r.bestR10 / 10.0, (unsigned long)r.bestMmsi, vi >= 0 ? stats.vessels[vi].name : "");
  labelValue(x, y, "best", b); y += 11;
  snprintf(b, sizeof(b), "%u in 15 min, %u max", r.ships15, r.ships); labelValue(x, y, "ships", b); y += 11;
  snprintf(b, sizeof(b), "%u msgs/min", r.mpm); labelValue(x, y, "rate", b); y += 11;
  snprintf(b, sizeof(b), "%u  sectors %u/36", r.bases, r.sectors); labelValue(x, y, "base stn", b); y += 11;
  snprintf(b, sizeof(b), "%u, %lu min total", r.visits, (unsigned long)r.minutes); labelValue(x, y, "visits", b); y += 13;
  char t[24];
  localText(t, sizeof(t), r.firstEpoch); labelValue(x, y, "first", t[0] ? t : "--"); y += 11;
  localText(t, sizeof(t), r.lastEpoch); labelValue(x, y, "last ", t[0] ? t : "--");
  button(B_P_BACK, "< SPOTS", C_BTN, 1.2f);
  button(B_P_MAP, "MAP", 0x0313, 1.5f);
}

bool spotPageTouch(int x, int y) {
  if (hit(B_P_BACK, x, y)) { uiGo(PAGE_SPOTS); return true; }
  if (hit(B_P_MAP, x, y)) { uiGo(PAGE_MAP); return true; }
  return false;
}
