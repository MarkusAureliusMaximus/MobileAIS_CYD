#pragma once
#include <Arduino.h>

enum Page {
  PAGE_DASH = 0,
  PAGE_RUN, PAGE_TYPES,                 // current run
  PAGE_SHIPS, PAGE_VESSEL,              // vessels heard this run
  PAGE_LOGS, PAGE_LOGSUM, PAGE_RAW,     // past runs on the SD card
  PAGE_MORE, PAGE_LIVE, PAGE_WIFI, PAGE_SET,
  PAGE_PET,                             // PING the AIS pet (MORE > PET)
  PAGE_MAP, PAGE_SPOTS, PAGE_SPOT,      // v0.6: coverage map, best spots, one spot
  PAGE_GAMES, PAGE_STYLE, PAGE_BADGES, PAGE_DIARY,  // v0.6: PING extras
  PAGE_COUNT
};

struct UiSettings {
  uint32_t baud;
  bool beep;
  uint8_t brightness;  // 10..255
};

void uiBegin(bool forceCalibrate);
Page uiPage();             // current page (loop timing reports)
void uiService();         // ~4 Hz redraw + touch handling
void uiToast(const char* msg);
void uiPopup(const char* title, const char* l1, const char* l2, const char* l3);  // MARK summary, 4 s

// provided by MobileAIS_CYD.ino
extern UiSettings settings;
void appSetBaud(uint32_t baud);
void appMark();
void appNewSession();
void appSaveSettings();
extern bool gpsFixValid;
extern double gpsLat, gpsLon;
extern int gpsSats;
extern uint32_t gpsFixMs;
extern uint8_t clockSource;          // what set the clock: 0 not set, 1 radio GPS, 2 AIS base stations
extern uint16_t clockRolloverWeeks;  // GPS week-rollover correction in use (0 = none)
