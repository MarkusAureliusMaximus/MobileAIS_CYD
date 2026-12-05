#include "geo.h"
#include "ais_core.h"
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

static const double kDeg = 3.14159265358979323846 / 180.0;

double bearingDeg(double lat1, double lon1, double lat2, double lon2) {
  double p1 = lat1 * kDeg, p2 = lat2 * kDeg, dl = (lon2 - lon1) * kDeg;
  double y = sin(dl) * cos(p2), x = cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl);
  double b = atan2(y, x) / kDeg;
  return b < 0 ? b + 360.0 : b;
}

const char* compass8(double d) {
  static const char* k[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  int i = (int)floor(fmod(d + 22.5 + 360.0, 360.0) / 45.0);
  return k[i & 7];
}

void offsetNm(double lat0, double lon0, double lat, double lon, float& e, float& n) {
  n = (float)((lat - lat0) * 60.0);
  e = (float)((lon - lon0) * 60.0 * cos(lat0 * kDeg));
}

double distM(double lat1, double lon1, double lat2, double lon2) {
  return rangeNmBetween(lat1, lon1, lat2, lon2) * 1852.0;
}

// ---------------- coverage ----------------
void coverageReset(Coverage& c, double lat, double lon) {
  memset(&c, 0, sizeof(c));
  c.anchorLat = (float)lat;
  c.anchorLon = (float)lon;
  c.valid = true;
}

static int sectorOf(double brg) {
  int s = (int)(brg / (360.0 / kSectors));
  return s < 0 ? 0 : (s >= kSectors ? kSectors - 1 : s);
}

void coverageAdd(Coverage& c, double ownLat, double ownLon, double lat, double lon, double nm) {
  if (!c.valid) return;
  int s = sectorOf(bearingDeg(ownLat, ownLon, lat, lon));
  int b = 0;
  while (b < kRangeBins - 1 && nm > kBinEdgeNm[b]) b++;
  if (c.hits[s][b] < 65535) c.hits[s][b]++;
  uint32_t r10 = (uint32_t)(nm * 10.0 + 0.5);
  if (r10 > 65535) r10 = 65535;
  if (r10 > c.maxR10[s]) c.maxR10[s] = (uint16_t)r10;
  c.total++;
}

float coverageMaxNm(const Coverage& c, int* sector) {
  int best = -1;
  uint16_t m = 0;
  for (int i = 0; i < kSectors; i++) if (c.maxR10[i] > m) { m = c.maxR10[i]; best = i; }
  if (sector) *sector = best;
  return m / 10.0f;
}

int coverageSectorsHeard(const Coverage& c) {
  int n = 0;
  for (int i = 0; i < kSectors; i++) if (c.maxR10[i]) n++;
  return n;
}

// ---------------- track ----------------
void trackInit(Track& t) { memset(&t, 0, sizeof(t)); t.minStepM = 30; }

bool trackAdd(Track& t, double lat, double lon) {
  if (t.n > 0) {
    const TrackPt& last = t.pts[t.n - 1];
    if (distM(last.lat, last.lon, lat, lon) < t.minStepM) return false;
  }
  if (t.n >= kTrackPts) {  // keep the whole trip: drop every second point, double the spacing
    int k = 0;
    for (int i = 0; i < t.n; i += 2) t.pts[k++] = t.pts[i];
    if ((t.n - 1) % 2) t.pts[k++] = t.pts[t.n - 1];  // keep the newest
    t.n = (uint16_t)k;
    t.minStepM *= 2;
  }
  t.pts[t.n].lat = (float)lat;
  t.pts[t.n].lon = (float)lon;
  t.n++;
  return true;
}

// ---------------- odometer ----------------
void odoInit(Odometer& o) { memset(&o, 0, sizeof(o)); }

void odoAdd(Odometer& o, double lat, double lon, uint32_t now) {
  if (!o.have) { o.lat = lat; o.lon = lon; o.have = true; o.lastMs = now; return; }
  double m = distM(o.lat, o.lon, lat, lon);
  if (m < 20) return;                                  // GPS jitter while parked
  double sec = (now - o.lastMs) / 1000.0;
  if (sec < 0.5) sec = 0.5;
  if (m / sec > 70) { o.lat = lat; o.lon = lon; o.lastMs = now; return; }  // > 250 km/h: a GPS jump, not driving
  o.km += m / 1000.0;
  o.lat = lat; o.lon = lon; o.lastMs = now;
}

// ---------------- spots ----------------
void spotStart(SpotAcc& s, uint8_t kind, uint16_t id, bool hasPos, double lat, double lon, uint32_t nowMs,
               int64_t epoch) {
  memset(&s, 0, sizeof(s));
  s.active = true;
  s.kind = kind;
  s.id = id;
  s.qualified = kind == SK_MARK;
  s.startMs = s.lastMs = nowMs;
  s.startEpoch = s.endEpoch = epoch;
  if (hasPos) { s.hasPos = true; s.anchorLat = lat; s.anchorLon = lon; s.sumLat = lat; s.sumLon = lon; s.nPos = 1; }
}

void spotFix(SpotAcc& s, double lat, double lon) {
  if (!s.hasPos) { s.hasPos = true; s.anchorLat = lat; s.anchorLon = lon; }
  s.sumLat += lat; s.sumLon += lon; s.nPos++;
}

void spotPacket(SpotAcc& s, bool newShipHere, uint32_t now) {
  s.msgs++;
  s.lastMs = now;
  if (newShipHere) {
    s.ships++;
    if (now - s.startMs <= kSpotShipsWindowSec * 1000UL) s.ships15++;
  }
}

void spotRange(SpotAcc& s, double brg, double nm, uint32_t mmsi) {
  int k = sectorOf(brg);
  uint32_t r10 = (uint32_t)(nm * 10 + 0.5);
  if (r10 > 65535) r10 = 65535;
  if (r10 > s.secMax10[k]) s.secMax10[k] = (uint16_t)r10;
  if (nm > s.maxNm) { s.maxNm = (float)nm; s.maxMmsi = mmsi; }
}

uint32_t spotMinutes(const SpotAcc& s) { return (s.lastMs - s.startMs) / 60000UL; }
float spotAvgPerMin(const SpotAcc& s) {
  double min = (s.lastMs - s.startMs) / 60000.0;
  return min < 1.0 ? (float)s.msgs : (float)(s.msgs / min);
}
double spotLat(const SpotAcc& s) { return s.nPos ? s.sumLat / s.nPos : s.anchorLat; }
double spotLon(const SpotAcc& s) { return s.nPos ? s.sumLon / s.nPos : s.anchorLon; }

float spotScore(const SpotRec& r) { return 2.0f * r.bestR10 / 10.0f + r.ships15 + r.mpm / 10.0f; }

static uint16_t sat16(double v) { return v < 0 ? 0 : (v > 65535 ? 65535 : (uint16_t)(v + 0.5)); }

void spotToRec(const SpotAcc& a, SpotRec& r) {
  memset(&r, 0, sizeof(r));
  r.id = a.id;
  r.kind = a.kind;
  r.visits = 1;
  r.lat = (float)spotLat(a);
  r.lon = (float)spotLon(a);
  r.firstEpoch = (uint32_t)(a.startEpoch > 0 ? a.startEpoch : 0);
  r.lastEpoch = (uint32_t)(a.endEpoch > 0 ? a.endEpoch : 0);
  r.minutes = spotMinutes(a);
  r.ships = sat16(a.ships);
  r.ships15 = sat16(a.ships15);
  r.mpm = sat16(spotAvgPerMin(a));
  r.bestR10 = sat16(a.maxNm * 10.0);
  r.bases = sat16(a.bases);
  r.bestMmsi = a.maxMmsi;
  int sec = 0;
  for (int i = 0; i < kSectors; i++) {
    uint32_t h = (a.secMax10[i] + 2) / 5;  // 0.1 NM -> 0.5 NM steps
    r.outline[i] = (uint8_t)(h > 255 ? 255 : h);
    if (a.secMax10[i]) sec++;
  }
  r.sectors = (uint16_t)sec;
}

int spotBookAdd(SpotBook& b, const SpotRec& r, bool* merged) {
  if (merged) *merged = false;
  for (int i = 0; i < b.n; i++) {
    SpotRec& o = b.s[i];
    if (rangeNmBetween(o.lat, o.lon, r.lat, r.lon) > kSpotRadiusNm) continue;
    if (o.visits < 255) o.visits++;
    o.minutes += r.minutes;
    if (r.lastEpoch) o.lastEpoch = r.lastEpoch;
    if (!o.firstEpoch) o.firstEpoch = r.firstEpoch;
    if (r.ships > o.ships) o.ships = r.ships;
    if (r.ships15 > o.ships15) o.ships15 = r.ships15;
    if (r.mpm > o.mpm) o.mpm = r.mpm;
    if (r.bases > o.bases) o.bases = r.bases;
    if (r.bestR10 > o.bestR10) { o.bestR10 = r.bestR10; o.bestMmsi = r.bestMmsi; }
    int sec = 0;
    for (int k = 0; k < kSectors; k++) {
      if (r.outline[k] > o.outline[k]) o.outline[k] = r.outline[k];
      if (o.outline[k]) sec++;
    }
    o.sectors = (uint16_t)sec;
    if (r.kind == SK_MARK) o.kind = SK_MARK;
    if (merged) *merged = true;
    return i;
  }
  if (b.n < kMaxSpots) { b.s[b.n] = r; return b.n++; }
  int weakest = 0;
  for (int i = 1; i < b.n; i++) if (spotScore(b.s[i]) < spotScore(b.s[weakest])) weakest = i;
  if (spotScore(r) <= spotScore(b.s[weakest])) return -1;
  b.s[weakest] = r;
  return weakest;
}

int spotBookSorted(const SpotBook& b, int mode, uint8_t* out) {
  int n = b.n;
  for (int i = 0; i < n; i++) out[i] = (uint8_t)i;
  auto key = [&](int i) -> float {
    const SpotRec& r = b.s[i];
    switch (mode) {
      case 1: return r.bestR10;
      case 2: return r.ships15;
      case 3: return r.mpm;
      case 4: return (float)r.lastEpoch + r.id * 1e-3f;
      default: return spotScore(r);
    }
  };
  for (int i = 1; i < n; i++) {
    uint8_t x = out[i];
    float kx = key(x);
    int j = i - 1;
    while (j >= 0 && key(out[j]) < kx) { out[j + 1] = out[j]; j--; }
    out[j + 1] = x;
  }
  return n;
}

int spotBookNearest(const SpotBook& b, double lat, double lon, double* nm, double* brg) {
  int best = -1;
  double bd = 1e9;
  for (int i = 0; i < b.n; i++) {
    double d = rangeNmBetween(lat, lon, b.s[i].lat, b.s[i].lon);
    if (d < bd) { bd = d; best = i; }
  }
  if (best >= 0) {
    if (nm) *nm = bd;
    if (brg) *brg = bearingDeg(lat, lon, b.s[best].lat, b.s[best].lon);
  }
  return best;
}

// ---------------- text formats ----------------
static const char kTrailer[] = "</trkseg>\n</trk>\n</gpx>\n";
const char* gpxTrailer() { return kTrailer; }
size_t gpxTrailerLen() { return sizeof(kTrailer) - 1; }
const char* gpxSegBreak() { return "</trkseg>\n<trkseg>\n"; }

int gpxHeader(char* out, size_t n, const char* creator, const char* dateText) {
  return snprintf(out, n,
                  "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                  "<gpx version=\"1.1\" creator=\"%s\" xmlns=\"http://www.topografix.com/GPX/1/1\" "
                  "xmlns:mais=\"urn:mobileais:1\">\n"
                  "<trk><name>MobileAIS %s</name>\n<trkseg>\n",
                  creator, dateText);
}

void utcIso(char* out, size_t n, int64_t e) {
  time_t t = (time_t)e;
  struct tm u;
  gmtime_r(&t, &u);
  snprintf(out, n, "%04d-%02d-%02dT%02d:%02d:%02dZ", u.tm_year + 1900, u.tm_mon + 1, u.tm_mday, u.tm_hour,
           u.tm_min, u.tm_sec);
}

int gpxPoint(char* out, size_t n, double lat, double lon, int64_t e, int sats, uint32_t mpm, uint32_t ships,
             float maxNm) {
  char ts[24];
  utcIso(ts, sizeof(ts), e);
  char sat[24] = "";
  if (sats >= 0) snprintf(sat, sizeof(sat), "<sat>%d</sat>", sats);
  return snprintf(out, n,
                  "<trkpt lat=\"%.6f\" lon=\"%.6f\"><time>%s</time>%s<extensions><mais:mpm>%lu</mais:mpm>"
                  "<mais:ships>%lu</mais:ships><mais:maxnm>%.1f</mais:maxnm></extensions></trkpt>\n",
                  lat, lon, ts, sat, (unsigned long)mpm, (unsigned long)ships, maxNm);
}

static const char* findLast(const char* hay, size_t n, const char* needle) {
  size_t m = strlen(needle);
  if (n < m) return nullptr;
  for (size_t i = n - m + 1; i-- > 0;)
    if (memcmp(hay + i, needle, m) == 0) return hay + i;
  return nullptr;
}

int64_t gpxRepairCut(const char* tail, size_t len, uint64_t off) {
  size_t tl = gpxTrailerLen();
  if (len >= tl && memcmp(tail + len - tl, kTrailer, tl) == 0) return -1;
  const char* p = findLast(tail, len, "</trkpt>\n");
  if (p) return (int64_t)(off + (p - tail) + 9);
  p = findLast(tail, len, "<trkseg>\n");
  if (p) return (int64_t)(off + (p - tail) + 9);
  return -2;
}

int gpxWptHeader(char* out, size_t n, const char* creator) {
  return snprintf(out, n,
                  "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                  "<gpx version=\"1.1\" creator=\"%s\" xmlns=\"http://www.topografix.com/GPX/1/1\">\n",
                  creator);
}

int gpxWpt(char* out, size_t n, int rank, const SpotRec& r) {
  char ts[24] = "";
  if (r.lastEpoch) utcIso(ts, sizeof(ts), r.lastEpoch);
  return snprintf(out, n,
                  "<wpt lat=\"%.6f\" lon=\"%.6f\">%s%s%s<name>#%d spot %u</name>"
                  "<desc>score %.0f, best %.1f NM, %u ships in 15 min (%u max), %u msgs/min, %u base stations, "
                  "%u sectors, %u visits, %lu min</desc><sym>%s</sym></wpt>\n",
                  r.lat, r.lon, ts[0] ? "<time>" : "", ts, ts[0] ? "</time>" : "", rank, r.id, spotScore(r),
                  r.bestR10 / 10.0, r.ships15, r.ships, r.mpm, r.bases, r.sectors, r.visits,
                  (unsigned long)r.minutes, r.kind == SK_MARK ? "Flag, Red" : "Flag, Blue");
}

const char* gpxWptFooter() { return "</gpx>\n"; }

const char* spotsCsvHeader() {
  return "spot,kind,start_pt,end_pt,minutes,lat,lon,ships,ships_15min,msgs,avg_per_min,max_range_nm,"
         "max_range_mmsi,base_stations,bad_checksums,sectors_heard";
}

int spotsCsvRow(char* out, size_t n, const SpotAcc& s, const char* a, const char* b) {
  int sec = 0;
  for (int i = 0; i < kSectors; i++) if (s.secMax10[i]) sec++;
  char ll[40];
  if (s.hasPos) snprintf(ll, sizeof(ll), "%.6f,%.6f", spotLat(s), spotLon(s));
  else snprintf(ll, sizeof(ll), ",");
  return snprintf(out, n, "%u,%s,%s,%s,%lu,%s,%lu,%lu,%lu,%.1f,%.1f,%lu,%lu,%lu,%d", s.id,
                  s.kind == SK_MARK ? "mark" : "auto", a, b, (unsigned long)spotMinutes(s), ll,
                  (unsigned long)s.ships, (unsigned long)s.ships15, (unsigned long)s.msgs, spotAvgPerMin(s),
                  s.maxNm, (unsigned long)s.maxMmsi, (unsigned long)s.bases, (unsigned long)s.bad, sec);
}
