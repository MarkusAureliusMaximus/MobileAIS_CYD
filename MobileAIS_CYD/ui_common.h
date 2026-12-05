// Shared drawing helpers and page plumbing for ui*.cpp
#pragma once
#include "display_cyd.h"
#include "ui.h"

extern LGFX_CYD lcd;

static const uint16_t C_BG = 0x0000, C_PANEL = 0x10A2, C_TEXT = 0xFFFF, C_DIM = 0x8410,
                      C_ACC = 0x07FF, C_OK = 0x07E0, C_WARN = 0xFFE0, C_BAD = 0xF800,
                      C_A = 0x041F, C_B = 0xFD20, C_BTN = 0x0210, C_ROW = 0x18E3;
static const int NAV_Y = 206, NAV_H = 34, HDR_H = 22;

struct Btn { int x, y, w, h; };

void text(int x, int y, const char* s, uint16_t fg, uint16_t bg, int size = 1, int padW = 0);
void button(const Btn& b, const char* s, uint16_t bg, float size = 2);
bool hit(const Btn& b, int x, int y);
void drawBars(int x, int y, int bars, uint16_t on, uint16_t off);
void drawLock(int x, int y, uint16_t col);
void labelValue(int x, int y, const char* label, const char* value, uint16_t vcol = C_TEXT, int padW = 0);
void fmtBytes(char* out, size_t n, uint64_t b);
void fmtAge(char* out, size_t n, uint32_t ms);
void fmtHms(char* out, size_t n, uint32_t sec);
void uiGo(Page p);               // switch page (full redraw)
Page uiPage();

// ui_run.cpp: current run, ships, past runs
void runPageDraw(bool full);   bool runPageTouch(int x, int y);
void typesPageDraw(bool full); bool typesPageTouch(int x, int y);
void shipsPageDraw(bool full); bool shipsPageTouch(int x, int y);
void vesselPageDraw(bool full); bool vesselPageTouch(int x, int y);
void logsPageDraw(bool full);  bool logsPageTouch(int x, int y);
void logsumPageDraw(bool full); bool logsumPageTouch(int x, int y);
void rawPageDraw(bool full);   bool rawPageTouch(int x, int y);

// ui_pet.cpp: the AIS pet
void petPageDraw(bool full);   bool petPageTouch(int x, int y);
void petPageLeave();           // frees the pet sprite
void petDrawPreview(int cx, int cy, uint8_t outfit);  // STYLE page

// ui_map.cpp: coverage map, best spots (v0.6)
void mapPageDraw(bool full);   bool mapPageTouch(int x, int y);
void mapPageLeave();           // frees the map sprite
void spotsPageDraw(bool full); bool spotsPageTouch(int x, int y);
void spotPageDraw(bool full);  bool spotPageTouch(int x, int y);
bool dashSpotHint(char* out, size_t n);   // "spot #2 1.3 NM NE"

// ui_games.cpp: PING games, outfits, badges, diary (v0.6)
void gamesPageDraw(bool full); bool gamesPageTouch(int x, int y);
bool gamesFastRefresh();       // a game is running: redraw every 50 ms
void gamesPageLeave();
void stylePageDraw(bool full); bool stylePageTouch(int x, int y);
void badgesPageDraw(bool full); bool badgesPageTouch(int x, int y);
void diaryPageDraw(bool full); bool diaryPageTouch(int x, int y);
void gamesOnPacket(uint8_t type);  // live packets fall into the Catch game
void gamesOnBad();

// ui_wifi.cpp: WIFI page and the on-screen keyboard
void wifiPageDraw(bool full);
bool wifiPageTouch(int x, int y);
typedef void (*KbDone)(const char* text);
void kbOpen(const char* title, int maxLen, bool showText, const char* okLabel, KbDone done);
bool kbActive();
void kbDraw();
void kbTouch(int x, int y);
