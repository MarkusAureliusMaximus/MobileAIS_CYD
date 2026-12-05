// Survey layer (v0.6): coverage map data, decimated track, best spots + MARK
// visits, and GPX track files on the SD card. Fixed memory (see README "Memory
// budget"); all SD work is small, rate-limited, and skipped while the UART backs up.
#pragma once
#include <Arduino.h>
#include "geo.h"
#include "ais_core.h"

struct SurveyState {
  Coverage cov;            // around the current area (restarts after moving 1 NM)
  Track track;             // the whole trip, 256 points
  Odometer odo;
  SpotAcc spot;            // the visit in progress
  SpotBook book;           // 16 best spots (NVS)
  bool fix;                // radio GPS fix in the last 10 s
  double lat, lon;
  int sats;
  uint32_t lastFixMs;
  // GPX
  bool gpxOn;              // setting (MORE > GPX), default on
  bool gpxOpen;
  char gpxName[28];        // trk_YYYYMMDD.gpx (in /tracks)
  uint32_t gpxPoints, gpxRepairs, gpxErrors;
  // last closed visit (MARK popup, SPOTS page)
  SpotAcc last;
  bool haveLast;
  int lastRank;            // 1-based rank among the best spots, 0 = not in the top 16
  uint32_t spotsRun;       // visits saved this run
  uint16_t visitTag;       // per-visit tag for "new ship here" (Vessel.spotTag)
};
extern SurveyState survey;

void surveyBegin();                        // after sdBegin(): loads spots, restores a power-cut visit
void surveyOnLine(const LineInfo& info);   // every valid sentence
void surveyOnBad();
void surveyService();                      // from loop(): 1 Hz work + GPX writes
void surveyMark();                         // MARK: close the visit, start a MARK visit here
void surveyNewSession();                   // GPX segment break
void surveySetGpx(bool on);
void surveyFlush();                        // flush the GPX file (web download)
int surveyRankOf(int bookIdx);             // 1-based rank by score
int64_t appEpochNow();                     // UTC now, 0 if the clock isn't set (in the .ino)
void localText(char* out, size_t n, int64_t epoch);   // "2026-11-23 09:03:12", "" if 0

// files for the web page / downloads (whitelist): spots.csv, diary.csv, tracks/<name>.gpx
bool surveyFileOk(const char* rel);
bool surveyStream(const char* rel, size_t (*writeFn)(const uint8_t*, size_t, void*), void* ctx, void (*pump)(),
                  uint32_t* size);
uint32_t surveyFileSize(const char* rel);  // 0 = missing
typedef void (*FileCb)(const char* name, uint32_t size, void* ctx);
int surveyListTracks(FileCb cb, void* ctx);
bool surveyAppendLine(const char* path, const char* header, const char* line);  // CSV append (+header if new)
int surveyReadTail(const char* path, char* buf, int n);   // last n bytes (diary page)
