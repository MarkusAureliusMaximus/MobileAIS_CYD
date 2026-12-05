// PING extras: GAMES (Catch the packets, Nearest ship), STYLE (outfits), BADGES, DIARY.
// Games never block: each frame is a few small rectangles drawn from uiService()
// (every 50 ms while a game runs, so loop() still reads the UART between frames).
// Memory: game state ~250 B static, diary page 6 rows x 96 B static + a 3 KB
// buffer only while the file is read (freed at once).
#include "ui_common.h"
#include "pet.h"
#include "stats.h"
#include "survey.h"
#include "sdlog.h"
#include <math.h>

static constexpr uint16_t RGB(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
static const uint16_t K_SEA = RGB(20, 85, 170), K_NIGHT = RGB(6, 12, 34), K_GOLD = RGB(255, 200, 40);

enum GMode : uint8_t { G_MENU, G_CATCH, G_CATCH_END, G_GUESS, G_GUESS_REVEAL, G_GUESS_NONE };
static GMode gmode = G_MENU;

// ---------------- Catch the packets ----------------
struct Drop { bool on; float x, y, vy; uint8_t kind, type; int16_t dx, dy; };   // kind 0 normal, 1 gold, 2 bad
static const int kDrops = 8, DROP_W = 26, DROP_H = 16, DROP_TOP = HDR_H + 14, SEA_Y = NAV_Y - 12;
static Drop drops[kDrops];
static uint32_t gStart = 0, gLast = 0, lastSpawn = 0, lastReal = 0;
static int gScore = 0, gCaught = 0, gMissed = 0, gBadHit = 0;
static uint32_t gXp = 0;
static uint8_t pendType = 0;
static bool pendBad = false, pendReal = false;
static const uint32_t kRoundMs = 30000;

// v0.7.3: the web Catch game drops the same live packets (12 B ring, read by /api/pet)
static uint8_t webTypes[6];
static uint32_t webSeq = 0, webBadSeq = 0;
void gamesOnPacket(uint8_t type) {
  webTypes[webSeq % 6] = type;
  webSeq++;
  if (gmode == G_CATCH) { pendReal = true; pendType = type; lastReal = millis(); }
}
void gamesOnBad() { webBadSeq++; if (gmode == G_CATCH) pendBad = true; }
void gamesRecent(uint32_t* seq, uint32_t* badSeq, uint8_t* types) {   // newest first
  *seq = webSeq;
  *badSeq = webBadSeq;
  for (int i = 0; i < 6; i++) types[i] = webTypes[(webSeq + 5 - i) % 6];
}
bool gamesFastRefresh() { return gmode == G_CATCH; }

struct Fx { int16_t x, y; uint32_t until; };
static Fx fx[4];
static void fxAdd(int x, int y, const char* t, uint16_t c) {
  for (auto& f : fx) if (!f.until) { f = Fx{(int16_t)x, (int16_t)y, millis() + 700}; text(x, y, t, c, K_NIGHT); return; }
}
static void fxService(uint32_t now) {
  for (auto& f : fx) if (f.until && (int32_t)(now - f.until) >= 0) { lcd.fillRect(f.x, f.y, 14, 8, K_NIGHT); f.until = 0; }
}

static void spawn(uint8_t kind, uint8_t type) {
  for (auto& d : drops) {
    if (d.on) continue;
    d.on = true;
    d.kind = kind;
    d.type = type;
    d.x = 6 + (float)(esp_random() % (320 - DROP_W - 12));
    d.y = DROP_TOP;
    uint32_t t = millis() - gStart;
    d.vy = 45.0f + t / 1000.0f * 2.2f + (esp_random() % 20);   // px/s, a bit faster as the round goes on
    d.dx = -1000;
    return;
  }
}

static void drawDrop(const Drop& d, int x, int y) {
  uint16_t c = d.kind == 1 ? K_GOLD : (d.kind == 2 ? C_BAD : C_ACC);
  lcd.fillRoundRect(x, y, DROP_W, DROP_H, 4, c);
  char b[6];
  if (d.kind == 2) snprintf(b, sizeof(b), "!!");
  else snprintf(b, sizeof(b), "%u", d.type);
  lcd.setTextSize(1);
  lcd.setTextColor(C_BG, c);
  lcd.setTextDatum(middle_center);
  lcd.drawString(b, x + DROP_W / 2, y + DROP_H / 2);
  lcd.setTextDatum(top_left);
}

static void catchStart() {
  memset(drops, 0, sizeof(drops));
  memset(fx, 0, sizeof(fx));
  gmode = G_CATCH;
  gStart = gLast = lastSpawn = millis();
  gScore = gCaught = gMissed = gBadHit = 0;
  pendReal = pendBad = false;
  lcd.fillRect(0, HDR_H, 320, NAV_Y - HDR_H, K_NIGHT);
  lcd.fillRect(0, SEA_Y, 320, NAV_Y - SEA_Y, K_SEA);
}

static void catchHud() {
  char b[48];
  uint32_t t = millis() - gStart;
  int left = t >= kRoundMs ? 0 : (int)((kRoundMs - t + 999) / 1000);
  snprintf(b, sizeof(b), "CATCH  score %d  %2ds  best %u", gScore, left, petX.bestCatch);
  text(4, HDR_H + 2, b, C_TEXT, K_NIGHT, 1, 312);
}

static void catchFrame() {
  uint32_t now = millis();
  float dt = (now - gLast) / 1000.0f;
  if (dt > 0.2f) dt = 0.2f;
  gLast = now;
  uint32_t t = now - gStart;
  uint32_t gap = t < 10000 ? 700 : (t < 20000 ? 550 : 420);
  if (now - lastSpawn >= gap) {
    if (pendBad) { spawn(2, 0); pendBad = false; lastSpawn = now; }
    else if (pendReal) {   // a real packet just arrived: drop its message type
      uint8_t ty = pendType;
      spawn(ty == 5 || ty == 24 || ty == 21 ? 1 : 0, ty);
      pendReal = false;
      lastSpawn = now;
    } else if (now - lastReal > 1200) {   // quiet radio: practice packets
      uint32_t r = esp_random() % 10;
      spawn(r == 0 ? 1 : (r == 1 ? 2 : 0), r == 0 ? 5 : 1);
      lastSpawn = now;
    }
  }
  for (auto& d : drops) {
    if (!d.on) continue;
    int ox = d.dx, oy = d.dy;
    d.y += d.vy * dt;
    int nx = (int)d.x, ny = (int)d.y;
    if (ny + DROP_H >= SEA_Y) {   // splash: missed
      if (ox > -1000) lcd.fillRect(ox, oy, DROP_W, DROP_H, K_NIGHT);
      if (d.kind != 2) gMissed++;
      d.on = false;
      continue;
    }
    if (ox == nx && oy == ny) continue;
    if (ox > -1000) {   // erase only the strip the drop moved out of
      if (ny > oy) lcd.fillRect(ox, oy, DROP_W, ny - oy < DROP_H ? ny - oy : DROP_H, K_NIGHT);
      else lcd.fillRect(ox, oy, DROP_W, DROP_H, K_NIGHT);
    }
    drawDrop(d, nx, ny);
    d.dx = (int16_t)nx;
    d.dy = (int16_t)ny;
  }
  fxService(now);
  static uint32_t hud = 0;
  if (now - hud > 250) { hud = now; catchHud(); }
  if (t >= kRoundMs) {
    gmode = G_CATCH_END;
    gXp = petGameScore(0, gScore, 0);
    uiGo(PAGE_GAMES);   // full redraw: results
  }
}

static bool catchTouch(int x, int y) {
  for (auto& d : drops) {
    if (!d.on || d.dx <= -1000) continue;
    if (x < d.dx - 10 || x > d.dx + DROP_W + 10 || y < d.dy - 10 || y > d.dy + DROP_H + 10) continue;
    lcd.fillRect(d.dx, d.dy, DROP_W, DROP_H, K_NIGHT);
    d.on = false;
    if (d.kind == 2) { gScore -= 2; gBadHit++; fxAdd(d.dx + 6, d.dy + 4, "-2", C_BAD); }
    else { gScore += d.kind == 1 ? 3 : 1; gCaught++; fxAdd(d.dx + 6, d.dy + 4, d.kind == 1 ? "+3" : "+1", d.kind == 1 ? K_GOLD : C_OK); }
    if (gScore < 0) gScore = 0;
    catchHud();
    return false;
  }
  return false;
}

// ---------------- Nearest ship ----------------
struct Pick { int vi; float nm; float brg; };
static Pick picks[3];
static int answer = -1, chosen = -1, streak = 0, rounds = 0;
static bool askFarthest = false;
static uint32_t guessXp = 0;

static bool ownPos(double& la, double& lo) {
  if (survey.fix) { la = survey.lat; lo = survey.lon; return true; }
  if (stats.run.ownValid) { la = stats.run.ownLat; lo = stats.run.ownLon; return true; }
  return false;
}

static void guessNew() {
  double la, lo;
  chosen = -1;
  if (!ownPos(la, lo) || !stats.vessels) { gmode = G_GUESS_NONE; return; }
  static uint16_t cand[96];
  int n = 0;
  uint32_t now = millis();
  for (int i = 0; i < stats.vesselCount && n < 96; i++) {
    const Vessel& v = stats.vessels[i];
    if (!v.hasPos || now - v.lastMs > 10UL * 60 * 1000) continue;
    float d = (float)rangeNmBetween(la, lo, v.lat, v.lon);
    if (d > 150) continue;
    cand[n++] = (uint16_t)i;
  }
  if (n < 3) { gmode = G_GUESS_NONE; return; }
  for (int tries = 0; tries < 40; tries++) {
    for (int k = 0; k < 3; k++) {
      int vi = cand[esp_random() % n];
      const Vessel& v = stats.vessels[vi];
      picks[k] = {vi, (float)rangeNmBetween(la, lo, v.lat, v.lon), (float)bearingDeg(la, lo, v.lat, v.lon)};
    }
    if (picks[0].vi == picks[1].vi || picks[0].vi == picks[2].vi || picks[1].vi == picks[2].vi) continue;
    if (fabsf(picks[0].nm - picks[1].nm) < 0.3f || fabsf(picks[0].nm - picks[2].nm) < 0.3f || fabsf(picks[1].nm - picks[2].nm) < 0.3f) continue;
    askFarthest = (rounds++ % 2) == 1;
    answer = 0;
    for (int k = 1; k < 3; k++)
      if (askFarthest ? picks[k].nm > picks[answer].nm : picks[k].nm < picks[answer].nm) answer = k;
    gmode = G_GUESS;
    return;
  }
  gmode = G_GUESS_NONE;
}

static const Btn B_G_CATCH = {8, 52, 148, 70}, B_G_GUESS = {164, 52, 148, 70}, B_G_BACK = {8, 172, 100, 30},
                 B_G_AGAIN = {112, 172, 100, 30}, B_G_PICK[3] = {{8, 46, 304, 38}, {8, 88, 304, 38}, {8, 130, 304, 38}};

static void pickLabel(int k, bool reveal) {
  const Vessel& v = stats.vessels[picks[k].vi];
  uint16_t bg = C_PANEL;
  if (reveal) bg = k == answer ? 0x0400 : (k == chosen ? 0x8000 : C_PANEL);
  const Btn& b = B_G_PICK[k];
  lcd.fillRoundRect(b.x, b.y, b.w, b.h, 6, bg);
  char l1[40], l2[48];
  if (v.name[0]) snprintf(l1, sizeof(l1), "%.20s", v.name);
  else snprintf(l1, sizeof(l1), "MMSI %09lu", (unsigned long)v.mmsi);
  text(b.x + 8, b.y + 5, l1, C_TEXT, bg, 2);
  if (reveal) snprintf(l2, sizeof(l2), "%.1f NM %s", picks[k].nm, compass8(picks[k].brg));
  else snprintf(l2, sizeof(l2), "to the %s  type %u  %.1f kn", compass8(picks[k].brg), v.lastType, v.sog10 < 1023 ? v.sog10 / 10.0 : 0.0);
  text(b.x + 8, b.y + 25, l2, reveal && k == answer ? C_WARN : C_DIM, bg, 1);
}

void gamesPageLeave() { gmode = G_MENU; }

void gamesPageDraw(bool full) {
  char b[64];
  switch (gmode) {
    case G_CATCH:
      if (full) {   // e.g. after a MARK popup or toast: repaint the night sky and every live drop
        lcd.fillRect(0, HDR_H, 320, NAV_Y - HDR_H, K_NIGHT);
        lcd.fillRect(0, SEA_Y, 320, NAV_Y - SEA_Y, K_SEA);
        for (auto& d : drops) d.dx = -1000;
        for (auto& f : fx) f.until = 0;
        catchHud();
      }
      catchFrame();
      return;
    case G_MENU:
      if (!full) return;
      text(8, 28, "PLAY WITH PING", C_ACC, C_BG, 2);
      button(B_G_CATCH, "CATCH", 0xA254, 2);
      button(B_G_GUESS, "NEAREST?", 0x0313, 2);
      text(8, 126, "Tap falling packets: live AIS types,", C_DIM, C_BG);
      text(8, 136, "gold = static data +3, red = bad -2.", C_DIM, C_BG);
      text(8, 148, "NEAREST: which real ship is closest?", C_DIM, C_BG);
      snprintf(b, sizeof(b), "best catch %u  best streak %u  XP left this hour %lu", petX.bestCatch, petX.bestStreak,
               (unsigned long)petGameXpLeft());
      text(8, 160, b, C_TEXT, C_BG, 1, 304);
      button(B_G_BACK, "< PET", C_BTN, 1.5f);
      return;
    case G_CATCH_END:
      if (!full) return;
      text(8, 30, "ROUND OVER", C_ACC, C_BG, 2);
      snprintf(b, sizeof(b), "score %d   caught %d   missed %d", gScore, gCaught, gMissed);
      text(8, 60, b, C_TEXT, C_BG, 1.5f);
      snprintf(b, sizeof(b), "bad packets tapped %d   best %u", gBadHit, petX.bestCatch);
      text(8, 82, b, C_DIM, C_BG, 1);
      snprintf(b, sizeof(b), "PING got %lu XP%s", (unsigned long)gXp, petGameXpLeft() ? "" : " (hourly cap reached)");
      text(8, 100, b, C_WARN, C_BG, 1.5f);
      text(8, 124, gScore >= 30 ? "PING: you're a packet pro!" : (gScore >= 15 ? "PING: yum, nice catches!" : "PING: again! again!"), C_OK, C_BG, 1);
      button(B_G_BACK, "< GAMES", C_BTN, 1.5f);
      button(B_G_AGAIN, "AGAIN", 0xA254, 1.5f);
      return;
    case G_GUESS:
    case G_GUESS_REVEAL:
      if (!full) return;
      snprintf(b, sizeof(b), "Which ship is %s?", askFarthest ? "FARTHEST" : "NEAREST");
      text(8, 28, b, C_ACC, C_BG, 2);
      for (int k = 0; k < 3; k++) pickLabel(k, gmode == G_GUESS_REVEAL);
      if (gmode == G_GUESS_REVEAL) {
        if (chosen == answer) snprintf(b, sizeof(b), "Right! +%lu XP", (unsigned long)guessXp);
        else snprintf(b, sizeof(b), "Not quite!");
        text(220, 176, b, chosen == answer ? C_OK : C_BAD, C_BG, 1, 98);
        snprintf(b, sizeof(b), "streak %d", streak);
        text(220, 188, b, C_DIM, C_BG, 1, 98);
        button(B_G_AGAIN, "NEXT", 0x0313, 1.5f);
      } else {
        snprintf(b, sizeof(b), "streak %d", streak);
        text(220, 182, b, C_DIM, C_BG, 1, 96);
      }
      button(B_G_BACK, "< GAMES", C_BTN, 1.5f);
      return;
    case G_GUESS_NONE:
      if (!full) return;
      text(8, 30, "NEAREST SHIP", C_ACC, C_BG, 2);
      text(8, 60, "Needs a GPS fix and 3 ships with", C_TEXT, C_BG, 1.5f);
      text(8, 80, "positions heard in the last 10 min.", C_TEXT, C_BG, 1.5f);
      button(B_G_BACK, "< GAMES", C_BTN, 1.5f);
      return;
  }
}

bool gamesPageTouch(int x, int y) {
  switch (gmode) {
    case G_CATCH: return catchTouch(x, y);
    case G_MENU:
      if (hit(B_G_CATCH, x, y)) { catchStart(); return false; }
      if (hit(B_G_GUESS, x, y)) { guessNew(); return true; }
      if (hit(B_G_BACK, x, y)) { uiGo(PAGE_PET); return true; }
      return false;
    case G_CATCH_END:
      if (hit(B_G_AGAIN, x, y)) { catchStart(); return false; }
      if (hit(B_G_BACK, x, y)) { gmode = G_MENU; return true; }
      return false;
    case G_GUESS:
      for (int k = 0; k < 3; k++) if (hit(B_G_PICK[k], x, y)) {
        chosen = k;
        if (k == answer) streak++; else streak = 0;
        guessXp = petGameScore(1, k == answer ? 1 : 0, streak);
        if (k == answer) petSay(streak >= 3 ? "you've got the eye!" : "good guess!", 2500);
        else petSay("hmm, radio waves are tricky", 2500);
        gmode = G_GUESS_REVEAL;
        return true;
      }
      if (hit(B_G_BACK, x, y)) { gmode = G_MENU; return true; }
      return false;
    case G_GUESS_REVEAL:
      if (hit(B_G_AGAIN, x, y)) { guessNew(); return true; }
      if (hit(B_G_BACK, x, y)) { gmode = G_MENU; return true; }
      return false;
    case G_GUESS_NONE:
      if (hit(B_G_BACK, x, y)) { gmode = G_MENU; return true; }
      return false;
  }
  return false;
}

// ---------------- STYLE (outfits) ----------------
static const Btn B_ST_BACK = {4, 180, 104, 24};
static Btn styleBtn(int i) { return Btn{116 + (i % 2) * 101, 24 + (i / 2) * 22, 98, 20}; }

void stylePageDraw(bool full) {
  if (!full) return;
  lcd.fillRoundRect(2, 24, 110, 152, 6, RGB(8, 28, 62));
  lcd.setClipRect(2, 24, 110, 152);
  petDrawPreview(57, 108, petX.outfit);
  lcd.clearClipRect();
  for (int i = 0; i < PO_COUNT; i++) {
    Btn b = styleBtn(i);
    char why[32];
    bool ok = petOutfitUnlocked(i, why, sizeof(why));
    uint16_t bg = i == petX.outfit ? C_ACC : (ok ? C_PANEL : RGB(30, 30, 36));
    lcd.fillRoundRect(b.x, b.y, b.w, b.h, 4, bg);
    if (ok) text(b.x + 4, b.y + 6, petOutfitName(i), i == petX.outfit ? C_BG : C_TEXT, bg, 1, b.w - 6);
    else {   // locked: name, and what unlocks it underneath
      const char* need = strncmp(why, "badge: ", 7) ? why : why + 7;
      text(b.x + 4, b.y + 2, petOutfitName(i), RGB(120, 120, 130), bg, 1, b.w - 6);
      text(b.x + 4, b.y + 11, need, RGB(150, 120, 60), bg, 1, b.w - 6);
    }
  }
  text(4, 168, petOutfitName(petX.outfit), C_WARN, C_BG, 1, 108);
  button(B_ST_BACK, "< PET", C_BTN, 1.5f);
}

bool stylePageTouch(int x, int y) {
  if (hit(B_ST_BACK, x, y)) { uiGo(PAGE_PET); return true; }
  for (int i = 0; i < PO_COUNT; i++) {
    Btn b = styleBtn(i);
    if (!hit(b, x, y)) continue;
    if (petOutfitUnlocked(i, nullptr, 0)) {
      petSetOutfit((uint8_t)i);
      char m[40];
      snprintf(m, sizeof(m), i ? "ooh, my %s!" : "au naturel!", petOutfitName(i));
      petSay(m, 3000);
    } else {
      char why[32], m[48];
      petOutfitUnlocked(i, why, sizeof(why));
      snprintf(m, sizeof(m), "locked: %s", why);
      uiToast(m);
    }
    return true;
  }
  return false;
}

// ---------------- BADGES ----------------
static int badgeSel = -1;
static const Btn B_B_BACK = {256, 24, 60, 16};

void badgesPageDraw(bool full) {
  if (!full) return;
  char b[64];
  snprintf(b, sizeof(b), "BADGES %d/%d  areas %lu  %.0f km", petBadgeCount(), PB_COUNT, (unsigned long)petX.areas, petX.lifeKm);
  text(4, 28, b, C_ACC, C_BG, 1, 250);
  button(B_B_BACK, "< PET", C_BTN, 1);
  for (int i = 0; i < PB_COUNT; i++) {
    int x = 4 + (i % 2) * 158, y = 44 + (i / 2) * 12;
    bool got = petX.badges & (1UL << i);
    snprintf(b, sizeof(b), "%s %s", got ? "*" : "-", petBadgeInfo(i).name);
    text(x, y, b, got ? K_GOLD : RGB(100, 100, 110), i == badgeSel ? C_ROW : C_BG, 1, 154);
  }
  int y = 44 + ((PB_COUNT + 1) / 2) * 12 + 6;
  if (badgeSel >= 0) {
    bool got = petX.badges & (1UL << badgeSel);
    snprintf(b, sizeof(b), "%s: %s", petBadgeInfo(badgeSel).name, petBadgeInfo(badgeSel).how);
    text(4, y, b, C_TEXT, C_BG, 1, 312);
    char t[24] = "";
    if (got) localText(t, sizeof(t), petX.badgeEpoch[badgeSel]);
    text(4, y + 12, got ? (t[0] ? t : "earned") : "not yet", got ? C_OK : C_DIM, C_BG, 1, 312);
  } else {
    text(4, y, "tap a badge to see how to earn it", C_DIM, C_BG, 1, 312);
  }
}

bool badgesPageTouch(int x, int y) {
  if (hit(B_B_BACK, x, y)) { uiGo(PAGE_PET); return true; }
  if (y >= 44 && y < 44 + ((PB_COUNT + 1) / 2) * 12) {
    int i = ((y - 44) / 12) * 2 + (x >= 160 ? 1 : 0);
    if (i < PB_COUNT) { badgeSel = i; return true; }
  }
  return false;
}

// ---------------- DIARY ----------------
struct DiaryRow { uint16_t n; char start[17]; float hours, km, best; uint32_t ships; uint16_t spots; char extra[48]; };
static DiaryRow rows[6];
static int rowN = 0;
static bool diaryLoaded = false, diaryNoSd = false;

static int splitCsv(char* line, char** f, int maxF) {
  int n = 0;
  f[n++] = line;
  for (char* p = line; *p && n < maxF; p++) if (*p == ',') { *p = 0; f[n++] = p + 1; }
  return n;
}

static void loadDiary() {
  diaryLoaded = true;
  rowN = 0;
  diaryNoSd = !sdState.ok;
  if (diaryNoSd) return;
  const int kBuf = 3072;
  char* buf = (char*)malloc(kBuf);
  if (!buf) return;
  int got = surveyReadTail("/diary.csv", buf, kBuf);
  if (got > 0) {
    // walk lines from the end
    char* end = buf + got;
    while (rowN < 6 && end > buf) {
      char* e = end;
      while (e > buf && (e[-1] == '\n' || e[-1] == '\r')) *--e = 0;
      char* s = e;
      while (s > buf && s[-1] != '\n') s--;
      if (s == buf && got == kBuf - 1) break;   // first line may be cut off
      end = s;
      if (!isdigit((unsigned char)s[0])) continue;   // header
      char* f[24];
      int nf = splitCsv(s, f, 24);
      if (nf < 18) continue;
      DiaryRow& r = rows[rowN++];
      memset(&r, 0, sizeof(r));
      r.n = (uint16_t)atoi(f[0]);
      snprintf(r.start, sizeof(r.start), "%.16s", f[1]);
      r.hours = (float)atof(f[3]);
      r.km = (float)atof(f[4]);
      r.ships = (uint32_t)atol(f[6]);
      r.best = (float)atof(f[8]);
      r.spots = (uint16_t)atoi(f[11]);
      if (f[14][0]) snprintf(r.extra, sizeof(r.extra), "%s", f[14]);
      else if (f[10][0]) snprintf(r.extra, sizeof(r.extra), "farthest %s", f[10]);
      else snprintf(r.extra, sizeof(r.extra), "Lv %s -> %s, %s", f[15], f[16], f[17]);
    }
  }
  free(buf);
}

static const Btn B_D_BACK = {256, 24, 60, 16};

static void fitLine(char* s, int maxChars) {   // size-1 text: cut with ".." instead of wrapping
  if ((int)strlen(s) > maxChars && maxChars > 2) { s[maxChars - 2] = '.'; s[maxChars - 1] = '.'; s[maxChars] = 0; }
}

void diaryPageDraw(bool full) {
  if (!full) return;
  loadDiary();   // small tail read, only on a full redraw
  char b[96], t[24];
  text(4, 28, "PING'S TRAVEL DIARY", C_ACC, C_BG, 1);
  button(B_D_BACK, "< PET", C_BTN, 1);
  // this trip, live
  localText(t, sizeof(t), stats.runStartEpoch);
  snprintf(b, sizeof(b), "Trip %u (now)  %.16s  %.1f h  %.1f km", trip.n, t[0] ? t : "clock not set",
           millis() / 3600000.0, survey.odo.km);
  fitLine(b, 52);
  text(4, 42, b, C_OK, C_BG, 1, 312);
  int nb = 0;
  for (int i = 0; i < PB_COUNT; i++) if (trip.badges & (1UL << i)) nb++;
  snprintf(b, sizeof(b), "  %lu ships  best %.1f NM  %lu spots  %d badge%s  %lu areas", (unsigned long)stats.run.unique,
           stats.run.maxRangeNm, (unsigned long)survey.spotsRun, nb, nb == 1 ? "" : "s", (unsigned long)trip.areas);
  fitLine(b, 52);
  text(4, 52, b, C_TEXT, C_BG, 1, 312);
  int y = 68;
  if (diaryNoSd) text(4, y, "No SD card: trips are kept on the card in diary.csv.", C_DIM, C_BG, 1, 312);
  else if (!rowN) text(4, y, "Earlier trips appear here after the next power-up.", C_DIM, C_BG, 1, 312);
  for (int i = 0; i < rowN && y + 28 <= NAV_Y - 2; i++, y += 32) {   // newest first, 3 lines each
    const DiaryRow& r = rows[i];
    lcd.drawFastHLine(4, y - 3, 312, C_PANEL);
    snprintf(b, sizeof(b), "Trip %u  %s  %.1f h  %.1f km", r.n, r.start[0] ? r.start : "--", r.hours, r.km);
    fitLine(b, 52);
    text(4, y, b, C_TEXT, C_BG, 1, 312);
    snprintf(b, sizeof(b), "  %lu ships  best %.1f NM  %u spots", (unsigned long)r.ships, r.best, r.spots);
    fitLine(b, 52);
    text(4, y + 10, b, C_DIM, C_BG, 1, 312);
    char e[sizeof(r.extra) + 8];
    int k = 0;
    for (const char* p = r.extra; *p && k < (int)sizeof(e) - 3; p++) {   // "A+B" -> "A, B"
      if (*p == '+') { e[k++] = ','; e[k++] = ' '; } else e[k++] = *p;
    }
    e[k] = 0;
    snprintf(b, sizeof(b), "  %s", e);
    fitLine(b, 52);
    text(4, y + 20, b, C_WARN, C_BG, 1, 312);
  }
}

bool diaryPageTouch(int x, int y) {
  if (hit(B_D_BACK, x, y)) { diaryLoaded = false; uiGo(PAGE_PET); return true; }
  return false;
}
