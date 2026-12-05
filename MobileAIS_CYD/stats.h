// Live statistics for the current run (since power-up).
#pragma once
#include <Arduino.h>
#include "ais_core.h"

static const int kHistoryMin = 30;   // bar chart: last 30 minutes
static const int kRecentLines = 12;  // LIVE page
static const int kMaxVessels = 256;  // per-vessel detail table (oldest dropped when full)

struct Vessel {
  uint32_t mmsi;
  uint32_t count;
  uint32_t firstMs, lastMs;
  uint32_t typesMask;    // bit n = message type n seen
  uint16_t chA, chB;
  float lat, lon;
  float rangeNm, maxRangeNm;
  uint16_t sog10, cog10;
  uint8_t lastType;
  bool hasPos, rangeOk;
  char name[21];
  uint16_t spotTag;      // survey: last visit this vessel was counted in (v0.6)
};

struct Stats {
  RunSummary run;          // same analysis as the SD summaries
  MmsiSet set;
  uint32_t overflow = 0;
  uint32_t lastMmsi = 0, lastMmsiMs = 0, lastLineMs = 0;
  uint16_t perSec[60] = {0};
  uint16_t perMin[kHistoryMin] = {0};
  uint32_t peakPerMinLive = 0;   // busiest completed minute (by board clock)
  uint32_t minutesDone = 0;
  uint32_t lastSecTick = 0, lastMinTick = 0;
  int secIdx = 0, minIdx = 0;
  char recent[kRecentLines][54];
  int recentHead = 0;
  Vessel* vessels = nullptr;
  int vesselCount = 0;
  uint32_t marks = 0;
  int64_t runStartEpoch = 0;     // wall-clock start (once the clock is known)
  bool newVesselFlag = false;
  int lastVesselIdx = -1;        // vessel table slot of the last VDM with a header (-1 = none)
};

extern Stats stats;

void statsInit();
void statsTick();
void statsFeed(const char* line, LineInfo& info);  // every received line
uint32_t statsMsgsPerMin();
uint16_t statsMinAt(int ago);
double statsAvgPerMin();          // since power-up
int statsFindVessel(uint32_t mmsi);
// sort: 0 = most recent, 1 = most messages, 2 = farthest
int statsSortedVessels(int sortMode, uint16_t* outIdx, int maxN);
