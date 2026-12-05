// PET page: the creature is drawn into a 160x140 sprite (~45 KB, only while the page
// is open) and pushed at the UI's 4 fps; the stats panel redraws once a second.
#include "ui_common.h"
#include "pet.h"
#include "stats.h"
#include <math.h>

static const int PW = 160, PH = 140, PX = 4, PY = 28;  // creature area
static const int PANEL_X = 170;                              // right panel x
static LGFX_Sprite* spr = nullptr;
static bool sprTried = false;
static uint32_t frame = 0, lastPanel = 0;

static constexpr uint16_t RGB(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
static const uint16_t K_INK = RGB(20, 20, 30), K_WHITE = RGB(255, 255, 255), K_PINK = RGB(255, 140, 170),
                      K_CREAM = RGB(250, 240, 215), K_GOLD = RGB(255, 200, 40), K_NAVY = RGB(20, 40, 110),
                      K_RED = RGB(230, 50, 50), K_SKY = RGB(8, 28, 62), K_NIGHT = RGB(6, 8, 34),
                      K_SEA = RGB(20, 85, 170), K_FOAM = RGB(150, 210, 255);
static const uint16_t kBody[PS_COUNT] = {RGB(250, 240, 215), RGB(255, 214, 64), RGB(110, 200, 255),
                                         RGB(90, 185, 240), RGB(70, 155, 230), RGB(80, 200, 140)};
static const int kRad[PS_COUNT] = {0, 25, 29, 31, 34, 36};

typedef lgfx::LovyanGFX G;

static void heart(G& g, int x, int y, int s, uint16_t c) {
  g.fillCircle(x - s / 2, y, s / 2 + 1, c);
  g.fillCircle(x + s / 2, y, s / 2 + 1, c);
  g.fillTriangle(x - s - 1, y + 1, x + s + 1, y + 1, x, y + s + 3, c);
}
static void sparkle(G& g, int x, int y, int s, uint16_t c) {
  g.drawFastHLine(x - s, y, 2 * s + 1, c);
  g.drawFastVLine(x, y - s, 2 * s + 1, c);
  g.drawLine(x - s / 2, y - s / 2, x + s / 2, y + s / 2, c);
  g.drawLine(x - s / 2, y + s / 2, x + s / 2, y - s / 2, c);
}
static void thickLine(G& g, int x0, int y0, int x1, int y1, uint16_t c) {
  g.drawLine(x0, y0, x1, y1, c);
  g.drawLine(x0, y0 + 1, x1, y1 + 1, c);
}

static bool happyMood(PetMood m) {
  return m == PM_HAPPY || m == PM_EXCITED || m == PM_GIGGLE || m == PM_LEVELUP || m == PM_EVOLVE;
}

static void drawFace(G& g, int cx, int cy, int r, PetMood m, uint16_t body) {
  int ex = r * 38 / 100, ey = cy - r * 15 / 100, er = r / 6 < 4 ? 4 : r / 6;
  int my = cy + r * 32 / 100;
  bool blink = (frame % 15) == 0;
  for (int side = -1; side <= 1; side += 2) {
    int x = cx + side * ex;
    switch (m) {
      case PM_SLEEP:
        thickLine(g, x - er, ey + 1, x + er, ey + 1, K_INK);
        break;
      case PM_HAPPY: case PM_EXCITED: case PM_GIGGLE: case PM_LEVELUP: case PM_EVOLVE:
        thickLine(g, x - er, ey + 2, x, ey - 3, K_INK);
        thickLine(g, x, ey - 3, x + er, ey + 2, K_INK);
        break;
      case PM_SICK:
        thickLine(g, x - er + 1, ey - er + 1, x + er - 1, ey + er - 1, K_INK);
        thickLine(g, x - er + 1, ey + er - 1, x + er - 1, ey - er + 1, K_INK);
        break;
      case PM_WHOA:
        g.fillCircle(x, ey, er + 3, K_WHITE);
        g.drawCircle(x, ey, er + 3, K_INK);
        g.fillCircle(x, ey, 2, K_INK);
        break;
      case PM_SLEEPY:
        g.fillCircle(x, ey, er, K_WHITE);
        g.fillCircle(x, ey + er / 2, er / 2 + 1, K_INK);
        g.fillRect(x - er - 1, ey - er - 1, 2 * er + 3, er + 1, body);  // heavy eyelids
        g.drawFastHLine(x - er, ey, 2 * er + 1, K_INK);
        break;
      default:
        if (blink) { thickLine(g, x - er, ey, x + er, ey, K_INK); break; }
        g.fillCircle(x, ey, er, K_WHITE);
        g.fillCircle(x + (m == PM_EATING ? 1 : 0) + side * 0, ey + (m == PM_BORED ? 2 : 0), er / 2 + 1, K_INK);
        g.fillCircle(x - 1, ey - 2, 1, K_WHITE);  // sparkle in the eye
        if (m == PM_GRUMPY) thickLine(g, x - side * er, ey - er - 2, x + side * er, ey - er - 5, K_INK);
        break;
    }
  }
  int mw = r / 4 < 5 ? 5 : r / 4;
  switch (m) {
    case PM_HAPPY: case PM_EXCITED: case PM_GIGGLE: case PM_LEVELUP: case PM_EVOLVE:
      g.fillArc(cx, my - 3, mw, mw - 3, 15, 165, K_INK);
      g.fillCircle(cx - ex - er - 1, my - 3, 3, K_PINK);
      g.fillCircle(cx + ex + er + 1, my - 3, 3, K_PINK);
      break;
    case PM_EATING:
      if (frame & 1) { g.fillCircle(cx, my, mw / 2 + 2, K_INK); g.fillCircle(cx, my + 2, 2, K_PINK); }
      else thickLine(g, cx - mw / 2, my, cx + mw / 2, my, K_INK);
      break;
    case PM_WHOA:
      g.fillCircle(cx, my + 1, 4, K_INK);
      break;
    case PM_HUNGRY:
      g.fillCircle(cx, my, 3, K_INK);
      g.fillCircle(cx + 5, my + 5 + (frame % 4), 2, K_FOAM);  // drool
      break;
    case PM_SICK: case PM_GRUMPY: case PM_BORED:
      g.fillArc(cx, my + 6, mw - 1, mw - 3, 205, 335, K_INK);
      break;
    case PM_SLEEP:
      g.fillCircle(cx, my, 2 + (frame / 2) % 2, K_INK);
      break;
    default:
      g.fillArc(cx, my - 3, mw - 2, mw - 4, 30, 150, K_INK);
      break;
  }
}

static uint8_t drawOutfitId = 0;   // outfit for the creature being drawn (preview or live)

static void antenna(G& g, int x, int topY) {
  bool rx = millis() - petLive.lastPacketMs < 250;
  bool gold = drawOutfitId == PO_GOLDANT;
  g.drawLine(x, topY, x + 2, topY - 12, gold ? K_GOLD : K_INK);
  if (gold) g.drawLine(x + 1, topY, x + 3, topY - 12, K_GOLD);
  g.fillCircle(x + 2, topY - 14, gold ? 4 : 3, rx ? RGB(80, 255, 120) : (gold ? K_GOLD : RGB(140, 60, 60)));
  if (rx) g.drawCircle(x + 2, topY - 14, 6, RGB(80, 255, 120));
}

static void drawEgg(G& g, int cx, int cy, PetMood m) {
  bool wob = (millis() - petLive.lastPacketMs < 600) || m == PM_GIGGLE || m == PM_EXCITED;
  int dx = wob ? ((frame % 4 == 1) ? 3 : (frame % 4 == 3 ? -3 : 0)) : 0;
  cx += dx;
  g.fillEllipse(cx, cy, 25, 32, K_CREAM);
  g.drawEllipse(cx, cy, 25, 32, RGB(200, 185, 160));
  uint16_t spot = m == PM_SICK ? RGB(140, 200, 90) : RGB(120, 170, 235);
  g.fillCircle(cx - 10, cy - 12, 5, spot);
  g.fillCircle(cx + 9, cy - 2, 6, spot);
  g.fillCircle(cx - 6, cy + 14, 4, spot);
  g.fillCircle(cx + 12, cy + 18, 3, spot);
  float p = petStageProgress();
  if (p > 0.35f) { g.drawLine(cx + 2, cy - 30, cx - 3, cy - 22, K_INK); g.drawLine(cx - 3, cy - 22, cx + 4, cy - 16, K_INK); }
  if (p > 0.65f) { g.drawLine(cx + 4, cy - 16, cx - 2, cy - 9, K_INK); g.drawLine(cx - 2, cy - 9, cx + 6, cy - 3, K_INK); }
  if (p > 0.9f) { g.fillCircle(cx - 4, cy - 14, 2, K_INK); g.fillCircle(cx + 6, cy - 12, 2, K_INK); }  // peeking!
}

static void drawOutfit(G& g, int cx, int cy, int r, PetMood m) {
  uint8_t o = drawOutfitId;
  if (o == PO_NONE || pet.stage == PS_EGG) return;
  int ex = r * 38 / 100, ey = cy - r * 15 / 100, er = r / 6 < 4 ? 4 : r / 6;
  int top = cy - r;
  const uint16_t K_BLACK = RGB(10, 10, 14), K_ORANGE = RGB(255, 120, 20), K_KHAKI = RGB(200, 170, 110);
  switch (o) {
    case PO_BOWTIE: {
      int y = cy + r * 62 / 100;
      g.fillTriangle(cx, y, cx - 11, y - 6, cx - 11, y + 6, K_RED);
      g.fillTriangle(cx, y, cx + 11, y - 6, cx + 11, y + 6, K_RED);
      g.fillCircle(cx, y, 3, RGB(170, 20, 30));
      break;
    }
    case PO_SHADES:
      if (m == PM_SLEEP) break;
      for (int s = -1; s <= 1; s += 2) g.fillRoundRect(cx + s * ex - er - 3, ey - er + 1, 2 * er + 7, er + 5, 3, K_BLACK);
      g.drawFastHLine(cx - ex + er, ey - er + 3, 2 * (ex - er), K_BLACK);
      g.drawFastHLine(cx - ex - er + 1, ey - er + 3, 3, K_WHITE);
      break;
    case PO_HEADSET:
      g.fillArc(cx, cy, r + 5, r + 2, 200, 340, RGB(60, 60, 70));
      for (int s = -1; s <= 1; s += 2) g.fillRoundRect(cx + s * (r + 1) - 5, ey - 6, 10, 15, 3, RGB(40, 40, 50));
      g.drawLine(cx - r + 2, ey + 8, cx - r / 3, cy + r * 32 / 100 + 2, RGB(40, 40, 50));
      g.fillCircle(cx - r / 3, cy + r * 32 / 100 + 2, 2, K_RED);
      break;
    case PO_SCARF: {
      int y = cy + r * 55 / 100;
      g.fillEllipse(cx, y, r * 75 / 100, 5, K_RED);
      g.fillRect(cx + r / 3, y, 7, 16, K_RED);
      for (int k = 0; k < 3; k++) g.drawFastHLine(cx + r / 3, y + 4 + k * 4, 7, K_WHITE);
      break;
    }
    case PO_HOLIDAY:
      g.fillTriangle(cx - r * 7 / 10, top + 6, cx + r * 7 / 10, top + 6, cx + r * 6 / 10 + 8, top - 22, K_RED);
      g.fillRoundRect(cx - r * 75 / 100, top + 1, r * 150 / 100, 8, 4, K_WHITE);
      g.fillCircle(cx + r * 6 / 10 + 8, top - 22, 5, K_WHITE);
      break;
    case PO_PIRATE:
      g.fillEllipse(cx, top + 1, r * 95 / 100, 8, K_BLACK);
      g.fillTriangle(cx - r * 8 / 10, top + 1, cx + r * 8 / 10, top + 1, cx, top - 18, K_BLACK);
      g.fillCircle(cx, top - 6, 4, K_WHITE);
      g.drawLine(cx - 4, top - 1, cx + 4, top - 11, K_WHITE);
      g.drawLine(cx + 4, top - 1, cx - 4, top - 11, K_WHITE);
      break;
    case PO_VEST:
      for (int s = -1; s <= 1; s += 2) {
        g.fillRoundRect(cx + s * (r * 45 / 100) - 8, cy + r / 6, 16, r * 7 / 10, 4, K_ORANGE);
        g.drawFastHLine(cx + s * (r * 45 / 100) - 8, cy + r / 6 + r * 35 / 100, 16, K_WHITE);
      }
      g.drawFastHLine(cx - r * 45 / 100, cy + r / 2, r * 9 / 10, K_ORANGE);
      break;
    case PO_EXPLORER:
      g.fillEllipse(cx, top + 3, r + 6, 6, K_KHAKI);
      g.fillEllipse(cx, top - 4, r * 6 / 10, 11, K_KHAKI);
      g.fillRect(cx - r * 6 / 10, top - 1, r * 12 / 10, 4, RGB(110, 80, 40));
      break;
    case PO_PARTY:
      g.fillTriangle(cx - 13, top + 4, cx + 9, top + 4, cx - 6, top - 22, RGB(170, 80, 255));
      g.drawLine(cx - 10, top - 2, cx + 4, top - 2, K_GOLD);
      g.drawLine(cx - 8, top - 10, cx + 1, top - 10, K_GOLD);
      g.fillCircle(cx - 6, top - 23, 3, K_GOLD);
      break;
    case PO_MONOCLE:
      if (m == PM_SLEEP) break;
      g.drawCircle(cx + ex, ey, er + 4, K_GOLD);
      g.drawCircle(cx + ex, ey, er + 3, K_GOLD);
      g.drawLine(cx + ex + er + 3, ey + 3, cx + ex + er + 6, cy + r / 2, K_GOLD);
      break;
    case PO_CROWN:
      g.fillRect(cx - 15, top - 4, 30, 8, K_GOLD);
      for (int k = 0; k < 4; k++) g.fillTriangle(cx - 15 + k * 10, top - 4, cx - 5 + k * 10, top - 4, cx - 10 + k * 10, top - 14, K_GOLD);
      g.fillCircle(cx, top, 2, K_RED);
      break;
    default: break;
  }
}

static void drawCreature(G& g, int cx, int cy, PetMood m) {
  uint8_t st = pet.stage;
  if (st == PS_EGG) { drawEgg(g, cx, cy, m); return; }
  int r = kRad[st];
  uint16_t body = m == PM_SICK ? RGB(170, 205, 110) : kBody[st];
  bool flap = happyMood(m) && (frame & 1);
  if (st == PS_DRAGON) {
    // tail, wings and back spikes behind the body
    g.fillTriangle(cx + r - 6, cy + r / 2, cx + r + 22, cy + r / 2 - 14, cx + r - 2, cy + r / 2 - 10, body);
    int wy = flap ? -18 : -8;
    g.fillTriangle(cx - r + 4, cy - 6, cx - r - 22, cy + wy - 10, cx - r - 10, cy + 10, RGB(60, 160, 110));
    g.fillTriangle(cx + r - 4, cy - 6, cx + r + 22, cy + wy - 10, cx + r + 10, cy + 10, RGB(60, 160, 110));
    for (int k = 0; k < 4; k++) {
      int sx = cx - 22 + k * 15;
      g.fillTriangle(sx - 6, cy - r + 6 + (k == 0 || k == 3 ? 6 : 0), sx + 6, cy - r + 6 + (k == 0 || k == 3 ? 6 : 0),
                     sx, cy - r - 6 + (k == 0 || k == 3 ? 6 : 0), RGB(255, 150, 60));
    }
  }
  if (st >= PS_PUP) {  // flippers
    int fy = cy + r * 3 / 10 + (flap ? -4 : 0);
    g.fillEllipse(cx - r - 3, fy, 9, 5, body);
    g.fillEllipse(cx + r + 3, fy, 9, 5, body);
    if (st == PS_CAPT) {  // gold sleeve stripes
      g.drawFastVLine(cx - r - 6, fy - 4, 8, K_GOLD); g.drawFastVLine(cx + r + 6, fy - 4, 8, K_GOLD);
    }
  }
  if (st == PS_HATCH) g.fillEllipse(cx, cy, r, r, body);
  else g.fillEllipse(cx, cy, r + 2, r - 1, body);
  if (st >= PS_PUP) g.fillEllipse(cx, cy + r / 2, r * 6 / 10, r * 4 / 10, st == PS_DRAGON ? K_CREAM : RGB(225, 245, 255));
  if (st == PS_DRAGON) {  // horns
    g.fillTriangle(cx - 20, cy - r + 6, cx - 10, cy - r + 2, cx - 20, cy - r - 12, K_GOLD);
    g.fillTriangle(cx + 20, cy - r + 6, cx + 10, cy - r + 2, cx + 20, cy - r - 12, K_GOLD);
  }
  antenna(g, cx, cy - r + 1);
  drawFace(g, cx, cy, r, m, body);
  if (st == PS_HATCH) {  // still wearing half its shell
    int y0 = cy + r * 2 / 10;
    g.fillEllipse(cx, cy + r * 7 / 10, r + 4, r * 6 / 10, K_CREAM);
    for (int x = cx - r - 2; x < cx + r; x += 9) g.fillTriangle(x, y0 + 6, x + 9, y0 + 6, x + 4, y0 - 1, K_CREAM);
    g.fillCircle(cx - 10, cy + r * 8 / 10, 3, RGB(120, 170, 235));
    g.fillCircle(cx + 12, cy + r * 7 / 10, 4, RGB(120, 170, 235));
  }
  bool ownHat = !petOutfitIsHat(drawOutfitId);
  if (st == PS_DECK && ownHat) {  // sailor hat + neckerchief
    int hy = cy - r - 2;
    g.fillEllipse(cx - 8, hy + 2, 16, 7, K_WHITE);
    g.fillRect(cx - 24, hy + 4, 32, 4, K_NAVY);
    g.fillTriangle(cx - 9, cy + r * 6 / 10, cx + 9, cy + r * 6 / 10, cx, cy + r * 6 / 10 + 10, K_RED);
  }
  if (st == PS_CAPT && ownHat) {  // captain's cap with a gold badge
    int hy = cy - r - 4;
    g.fillEllipse(cx, hy, 26, 9, K_WHITE);
    g.fillRect(cx - 22, hy + 2, 44, 6, K_INK);
    g.fillEllipse(cx + 4, hy + 9, 20, 3, K_INK);
    g.fillCircle(cx, hy + 1, 4, K_GOLD);
  }
  if (st == PS_DRAGON && ownHat) {  // tiny crown
    int hy = cy - r - 2;
    g.fillRect(cx - 9, hy, 18, 5, K_GOLD);
    for (int k = 0; k < 3; k++) g.fillTriangle(cx - 9 + k * 6, hy, cx - 3 + k * 6, hy, cx - 6 + k * 6, hy - 6, K_GOLD);
  }
  drawOutfit(g, cx, cy, r, m);
}

static void drawEffects(G& g, int cx, int cy, PetMood m) {
  int r = pet.stage == PS_EGG ? 30 : kRad[pet.stage];
  switch (m) {
    case PM_SLEEP:
      for (int k = 0; k < 3; k++) {
        int t = (int)((frame + k * 3) % 9);
        g.setTextSize(1 + k % 2);
        g.setTextColor(K_FOAM);
        g.setCursor(cx + r - 2 + t * 2, cy - r - t * 3);
        g.print("z");
      }
      break;
    case PM_GIGGLE: case PM_EXCITED:
      heart(g, cx - r - 12, cy - r + 2 - (int)(frame % 4) * 2, 5, K_PINK);
      heart(g, cx + r + 12, cy - r + 10 - (int)((frame + 2) % 4) * 2, 4, K_PINK);
      if (m == PM_EXCITED) { g.setTextSize(2); g.setTextColor(K_GOLD); g.setCursor(cx + r + 4, cy - r - 14); g.print("!"); }
      break;
    case PM_WHOA: case PM_LEVELUP: case PM_EVOLVE:
      for (int k = 0; k < 5; k++) {
        float a = (frame * 0.35f) + k * 1.2566f;
        sparkle(g, cx + (int)(cosf(a) * (r + 16)), cy + (int)(sinf(a) * (r + 10)), 3 + (k + frame) % 3, K_GOLD);
      }
      break;
    case PM_SICK:
      g.fillCircle(cx + r - 2, cy - r / 2 + 2, 3, K_FOAM);
      g.fillTriangle(cx + r - 5, cy - r / 2 + 1, cx + r + 1, cy - r / 2 + 1, cx + r - 2, cy - r / 2 - 6, K_FOAM);
      break;
    case PM_EATING:
      for (int k = 0; k < 3; k++) {  // packets flying into the mouth
        int t = (int)((frame * 9 + k * 23) % 60);
        int x = PW - 6 - t, y = cy + r / 3 - 14 + k * 9 - t / 6;
        if (x > cx + 8) g.fillRect(x, y, 5, 4, k == 1 ? RGB(255, 160, 40) : RGB(80, 230, 255));
      }
      break;
    case PM_GRUMPY:
      g.fillEllipse(cx + r + 6, cy - r - 8, 12, 6, RGB(110, 110, 120));
      g.fillEllipse(cx + r - 2, cy - r - 10, 8, 6, RGB(110, 110, 120));
      g.setTextSize(1); g.setTextColor(K_WHITE); g.setCursor(cx + r - 6, cy - r - 12); g.print("SD?");
      break;
    default: break;
  }
}

static void drawBubble(G& g) {
  if (millis() >= petLive.bubbleUntil || !petLive.bubble[0]) return;
  const char* s = petLive.bubble;
  char l1[28], l2[28];
  size_t n = strlen(s);
  if (n <= 25) { snprintf(l1, sizeof(l1), "%s", s); l2[0] = 0; }
  else {
    size_t cut = 25;
    while (cut > 8 && s[cut] != ' ') cut--;
    snprintf(l1, sizeof(l1), "%.*s", (int)cut, s);
    snprintf(l2, sizeof(l2), "%.25s", s + cut + (s[cut] == ' ' ? 1 : 0));
  }
  int h = l2[0] ? 26 : 16;
  g.fillRoundRect(2, 2, PW - 4, h, 6, K_WHITE);
  g.fillTriangle(PW / 2 - 6, h + 1, PW / 2 + 6, h + 1, PW / 2 + 10, h + 8, K_WHITE);
  g.setTextSize(1);
  g.setTextColor(K_INK, K_WHITE);
  g.setTextDatum(top_center);
  g.drawString(l1, PW / 2, 6);
  if (l2[0]) g.drawString(l2, PW / 2, 16);
  g.setTextDatum(top_left);
}

static void drawScene(G& g, int ox, int oy) {
  PetMood m = petLive.mood;
  bool night = m == PM_SLEEP;
  g.fillRect(ox, oy, PW, PH, night ? K_NIGHT : K_SKY);
  if (night) for (int k = 0; k < 7; k++) g.drawPixel(ox + (k * 37 + 11) % PW, oy + 34 + (k * 23) % 40, (frame + k) % 5 ? K_WHITE : K_FOAM);
  // sea
  int seaY = oy + PH - 18;
  g.fillRect(ox, seaY, PW, 18, K_SEA);
  for (int x = -(int)(frame * 3 % 20); x < PW; x += 20) g.fillCircle(ox + x + 10, seaY, 4, K_FOAM);
  g.fillRect(ox, seaY + 2, PW, 2, K_SEA);
  // bobbing creature
  float amp = happyMood(m) ? 4.0f : (m == PM_SLEEP ? 1.0f : 2.0f);
  int bob = (int)(sinf(frame * (happyMood(m) ? 1.6f : 0.8f)) * amp);
  int cx = ox + PW / 2, cy = oy + 84 + bob;
  drawCreature(g, cx, cy, m);
  drawEffects(g, cx, cy, m);
}

static void bar(int x, int y, int w, int v, uint16_t c) {
  lcd.fillRect(x, y, w, 7, C_PANEL);
  int f = v * w / 100;
  lcd.fillRect(x, y, f, 7, v < 25 ? C_BAD : c);
}

static void drawPanel() {
  char b[40];
  uint16_t lv = petLevel();
  text(PANEL_X, 28, pet.name, C_ACC, C_BG, 2, 146);
  snprintf(b, sizeof(b), "%s  Lv %u", petStageName(pet.stage), lv);
  text(PANEL_X, 46, b, C_TEXT, C_BG, 1, 146);
  uint32_t a = petXpForLevel(lv), z = petXpForLevel(lv + 1);
  text(PANEL_X, 56, "XP", C_DIM, C_BG);
  lcd.fillRect(PANEL_X + 18, 56, 126, 7, C_PANEL);
  lcd.fillRect(PANEL_X + 18, 56, (int)((uint64_t)(pet.xp - a) * 126 / (z > a ? z - a : 1)), 7, 0xA81F);
  text(PANEL_X, 67, "FOOD", C_DIM, C_BG);   bar(PANEL_X + 44, 67, 100, pet.food, RGB(255, 150, 40));
  text(PANEL_X, 77, "JOY", C_DIM, C_BG);    bar(PANEL_X + 44, 77, 100, pet.joy, K_PINK);
  text(PANEL_X, 87, "ENERGY", C_DIM, C_BG); bar(PANEL_X + 44, 87, 100, pet.energy, C_OK);
  if (pet.stage + 1 < PS_COUNT) {
    snprintf(b, sizeof(b), "next: %s", petStageName(pet.stage + 1));
    text(PANEL_X, 98, b, C_DIM, C_BG, 1, 146);
    lcd.fillRect(PANEL_X, 108, 144, 4, C_PANEL);
    lcd.fillRect(PANEL_X, 108, (int)(petStageProgress() * 144), 4, C_WARN);
  } else {
    text(PANEL_X, 98, "final form!", C_WARN, C_BG, 1, 146);
    lcd.fillRect(PANEL_X, 108, 144, 4, C_BG);
  }
  if (pet.lifePackets >= 1000000) snprintf(b, sizeof(b), "ate %.2fM packets", pet.lifePackets / 1e6);
  else snprintf(b, sizeof(b), "ate %lu packets", (unsigned long)pet.lifePackets);
  text(PANEL_X, 116, b, C_TEXT, C_BG, 1, 146);
  snprintf(b, sizeof(b), "met %lu ships", (unsigned long)pet.lifeShips);
  text(PANEL_X, 126, b, C_TEXT, C_BG, 1, 146);
  if (pet.bestRangeNm > 0) snprintf(b, sizeof(b), "best %.1f NM", pet.bestRangeNm);
  else snprintf(b, sizeof(b), "best range --");
  text(PANEL_X, 136, b, C_TEXT, C_BG, 1, 146);
  snprintf(b, sizeof(b), "age %lud %luh %lum", (unsigned long)(pet.ageMin / 1440), (unsigned long)(pet.ageMin / 60 % 24),
           (unsigned long)(pet.ageMin % 60));
  text(PANEL_X, 146, b, C_DIM, C_BG, 1, 146);
  petMoodLine(b, sizeof(b));
  text(PANEL_X, 158, b, petLive.asleep ? C_DIM : C_WARN, C_BG, 1, 146);
}

static const Btn B_PLAY = {4, 172, 76, 30}, B_STYLE = {82, 172, 76, 30}, B_BADGE = {160, 172, 76, 30},
                 B_DIARY = {238, 172, 78, 30};

// creature only (STYLE page preview), straight onto the screen
void petDrawPreview(int cx, int cy, uint8_t outfit) {
  drawOutfitId = outfit;
  drawCreature(lcd, cx, cy, PM_HAPPY);
  drawOutfitId = petX.outfit;
}

void petPageDraw(bool full) {
  drawOutfitId = petX.outfit;
  if (full) {
    button(B_PLAY, "PLAY", 0xA254, 1.5f);
    button(B_STYLE, "STYLE", 0x6198, 1.5f);
    char b[16];
    snprintf(b, sizeof(b), "BADGES %d", petBadgeCount());
    button(B_BADGE, b, 0x8400, 1.2f);
    button(B_DIARY, "DIARY", 0x0313, 1.5f);
  }
  if (!spr && !sprTried) {
    sprTried = true;
    spr = new LGFX_Sprite(&lcd);
    spr->setColorDepth(16);
    if (!spr->createSprite(PW, PH)) { delete spr; spr = nullptr; }
  }
  frame++;
  if (spr) {
    drawScene(*spr, 0, 0);
    drawBubble(*spr);
    spr->pushSprite(PX, PY);
  } else {
    drawScene(lcd, PX, PY);  // low memory: draw straight to the screen (may flicker)
  }
  if (full || millis() - lastPanel >= 1000) {
    lastPanel = millis();
    drawPanel();
  }
}

void petPageLeave() {
  if (spr) { spr->deleteSprite(); delete spr; spr = nullptr; }
  sprTried = false;
}

static void onPetName(const char* t) { petSetName(t); }

bool petPageTouch(int x, int y) {
  if (hit(B_PLAY, x, y)) { uiGo(PAGE_GAMES); return true; }
  if (hit(B_STYLE, x, y)) { uiGo(PAGE_STYLE); return true; }
  if (hit(B_BADGE, x, y)) { uiGo(PAGE_BADGES); return true; }
  if (hit(B_DIARY, x, y)) { uiGo(PAGE_DIARY); return true; }
  if (x >= PANEL_X && y < 44) { kbOpen("Pet name (max 11)", 11, true, "OK", onPetName); return false; }
  if (x >= PX && x < PX + PW && y >= PY && y < PY + PH) { petTapped(); return false; }
  return false;
}
