#include "stats.h"
#include <string.h>

Stats stats;

void statsInit() {
  summaryInit(stats.run);
  stats.run.sessions = 1;
  stats.set.init(2048);
  stats.vessels = (Vessel*)calloc(kMaxVessels, sizeof(Vessel));
  memset(stats.recent, 0, sizeof(stats.recent));
  stats.lastSecTick = stats.lastMinTick = millis();
}

void statsTick() {
  uint32_t now = millis();
  while (now - stats.lastSecTick >= 1000) {
    stats.lastSecTick += 1000;
    stats.secIdx = (stats.secIdx + 1) % 60;
    stats.perSec[stats.secIdx] = 0;
  }
  while (now - stats.lastMinTick >= 60000) {
    stats.lastMinTick += 60000;
    uint16_t done = stats.perMin[stats.minIdx];
    if (done > stats.peakPerMinLive) stats.peakPerMinLive = done;
    stats.minutesDone++;
    stats.minIdx = (stats.minIdx + 1) % kHistoryMin;
    stats.perMin[stats.minIdx] = 0;
  }
}

int statsFindVessel(uint32_t mmsi) {
  for (int i = 0; i < stats.vesselCount; i++) if (stats.vessels[i].mmsi == mmsi) return i;
  return -1;
}

static Vessel* vesselFor(uint32_t mmsi, uint32_t now) {
  if (!stats.vessels) return nullptr;
  int i = statsFindVessel(mmsi);
  if (i >= 0) return &stats.vessels[i];
  if (stats.vesselCount < kMaxVessels) i = stats.vesselCount++;
  else {  // replace the one heard longest ago
    i = 0;
    for (int k = 1; k < kMaxVessels; k++) if (stats.vessels[k].lastMs < stats.vessels[i].lastMs) i = k;
  }
  Vessel& v = stats.vessels[i];
  memset(&v, 0, sizeof(v));
  v.mmsi = mmsi;
  v.firstMs = now;
  return &v;
}

void statsFeed(const char* line, LineInfo& info) {
  statsTick();
  summaryFeed(stats.run, &stats.set, line, &info);
  stats.lastVesselIdx = -1;
  if (info.kind == LK_BAD || info.kind == LK_EMPTY) return;
  uint32_t now = millis();
  stats.lastLineMs = now;
  strncpy(stats.recent[stats.recentHead], line, sizeof(stats.recent[0]) - 1);
  stats.recent[stats.recentHead][sizeof(stats.recent[0]) - 1] = 0;
  stats.recentHead = (stats.recentHead + 1) % kRecentLines;
  if (info.kind != LK_VDM) return;
  if (stats.perSec[stats.secIdx] < 65535) stats.perSec[stats.secIdx]++;
  if (stats.perMin[stats.minIdx] < 65535) stats.perMin[stats.minIdx]++;
  if (!info.hasHeader) return;
  stats.lastMmsi = info.mmsi;
  stats.lastMmsiMs = now;
  if (info.newMmsi) stats.newVesselFlag = true;
  Vessel* v = vesselFor(info.mmsi, now);
  if (!v) return;
  stats.lastVesselIdx = (int)(v - stats.vessels);
  v->count++;
  v->lastMs = now;
  v->lastType = info.msgType;
  if (info.msgType < 32) v->typesMask |= 1u << info.msgType;
  if (info.channel == 'A' && v->chA < 65535) v->chA++;
  else if (info.channel == 'B' && v->chB < 65535) v->chB++;
  if (info.hasPos) {
    v->hasPos = true;
    v->lat = (float)info.lat;
    v->lon = (float)info.lon;
    if (stats.run.ownValid && info.msgType != 21) {
      v->rangeNm = (float)info.rangeNm;
      v->rangeOk = info.hasRange;
      if (info.hasRange && v->rangeNm > v->maxRangeNm) v->maxRangeNm = v->rangeNm;
    } else if (stats.run.ownValid) {
      v->rangeNm = (float)info.rangeNm;
      v->rangeOk = false;
    }
  }
  if (info.hasSogCog) { v->sog10 = info.sog10; v->cog10 = info.cog10; }
  if (info.name[0]) strncpy(v->name, info.name, sizeof(v->name) - 1);
}

uint32_t statsMsgsPerMin() {
  uint32_t sum = 0;
  for (int i = 0; i < 60; i++) sum += stats.perSec[i];
  return sum;
}

uint16_t statsMinAt(int ago) {
  int i = (stats.minIdx - ago) % kHistoryMin;
  if (i < 0) i += kHistoryMin;
  return stats.perMin[i];
}

double statsAvgPerMin() {
  uint32_t s = millis() / 1000;
  if (s < 60) return 0;
  return stats.run.vdm * 60.0 / s;
}

int statsSortedVessels(int mode, uint16_t* out, int maxN) {
  int n = stats.vesselCount < maxN ? stats.vesselCount : maxN;
  for (int i = 0; i < n; i++) out[i] = (uint16_t)i;
  auto key = [&](int i) -> float {
    const Vessel& v = stats.vessels[i];
    if (mode == 1) return (float)v.count;
    if (mode == 2) return v.maxRangeNm;
    return (float)v.lastMs;
  };
  // insertion sort, descending (n <= 256, only run when the page is drawn)
  for (int i = 1; i < n; i++) {
    uint16_t x = out[i];
    float kx = key(x);
    int j = i - 1;
    while (j >= 0 && key(out[j]) < kx) { out[j + 1] = out[j]; j--; }
    out[j + 1] = x;
  }
  return n;
}
