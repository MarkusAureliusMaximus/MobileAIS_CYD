#include "ais_core.h"
#include "nmea.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------- MmsiSet ----------------
MmsiSet::~MmsiSet() { free(slots_); free(lat_); free(lon_); }

void MmsiSet::release() { free(slots_); free(lat_); free(lon_); slots_ = nullptr; lat_ = lon_ = nullptr; cap_ = n_ = 0; }

bool MmsiSet::init(int cap) {
  free(slots_); free(lat_); free(lon_);
  slots_ = (uint32_t*)calloc(cap, sizeof(uint32_t));
  lat_ = (float*)malloc(cap * sizeof(float));
  lon_ = (float*)malloc(cap * sizeof(float));
  if (!slots_ || !lat_ || !lon_) { free(slots_); free(lat_); free(lon_); slots_ = nullptr; lat_ = lon_ = nullptr; cap_ = 0; return false; }
  cap_ = cap;
  clear();
  return true;
}

void MmsiSet::clear() {
  if (slots_) memset(slots_, 0, cap_ * sizeof(uint32_t));
  for (int i = 0; i < cap_; i++) { lat_[i] = NAN; lon_[i] = NAN; }
  n_ = 0;
}

int MmsiSet::insert(uint32_t m, bool* isNew) {
  if (isNew) *isNew = false;
  if (!slots_ || m == 0) return -1;
  uint32_t mask = cap_ - 1, h = (m * 2654435761u) & mask;
  for (int i = 0; i < cap_; i++) {
    int idx = (int)((h + i) & mask);
    uint32_t& sl = slots_[idx];
    if (sl == m) return idx;
    if (sl == 0) {
      if (n_ >= cap_ * 3 / 4) return -1;  // full enough; count stops growing
      sl = m;
      n_++;
      if (isNew) *isNew = true;
      return idx;
    }
  }
  return -1;
}

// ---------------- helpers ----------------
int64_t epochFromUtc(int y, int mo, int d, int h, int mi, int s) {
  // days from civil (Howard Hinnant)
  y -= mo <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400);
  unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  int64_t days = era * 146097 + (int64_t)doe - 719468;
  return days * 86400 + h * 3600 + mi * 60 + s;
}

int32_t daysFromCivil(int y, int m, int d) { return (int32_t)(epochFromUtc(y, m, d, 0, 0, 0) / 86400); }

void civilFromDays(int32_t z, int& y, int& m, int& d) {
  // civil from days (Howard Hinnant)
  z += 719468;
  int32_t era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = (unsigned)(z - era * 146097);
  unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int yy = (int)yoe + era * 400;
  unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned mp = (5 * doy + 2) / 153;
  d = (int)(doy - (153 * mp + 2) / 5 + 1);
  m = (int)(mp < 10 ? mp + 3 : mp - 9);
  y = yy + (m <= 2);
}

static int32_t buildDateDays() {
  static const char* mon = "JanFebMarAprMayJunJulAugSepOctNovDec";
  const char* bd = __DATE__;  // "Nov 27 2026"
  char mm[4] = {bd[0], bd[1], bd[2], 0};
  const char* p = strstr(mon, mm);
  int m = p ? (int)(p - mon) / 3 + 1 : 1;
  int d = atoi(bd + 4), y = atoi(bd + 7);
  if (y < 2024 || d < 1) return daysFromCivil(2024, 1, 1);
  return daysFromCivil(y, m, d);
}

static int32_t gDateFloor = buildDateDays() - 365;
void aisSetDateFloor(int y, int m, int d) { gDateFloor = daysFromCivil(y, m, d); }
int32_t aisDateFloorDays() { return gDateFloor; }

int gpsRolloverCorrect(int& y, int& m, int& d) {
  int32_t days = daysFromCivil(y, m, d);
  int weeks = 0;
  while (days < gDateFloor && weeks < 4096) { days += 7168; weeks += 1024; }
  if (weeks) civilFromDays(days, y, m, d);
  return weeks;
}

double rangeNmBetween(double lat1, double lon1, double lat2, double lon2) {
  const double r = 3440.065;  // earth radius, NM
  double p1 = lat1 * M_PI / 180, p2 = lat2 * M_PI / 180;
  double dp = p2 - p1, dl = (lon2 - lon1) * M_PI / 180;
  double a = sin(dp / 2) * sin(dp / 2) + cos(p1) * cos(p2) * sin(dl / 2) * sin(dl / 2);
  return 2 * r * atan2(sqrt(a), sqrt(1 - a));
}

const char* aisTypeName(int t) {
  static const char* n[kTypeN] = {"?", "Pos A", "Pos A", "Pos A", "Base stn", "Static A",
                                   "Addr bin", "Bin ack", "Bcast bin", "SAR air", "UTC req",
                                   "UTC resp", "Addr SRM", "SRM ack", "Bcast SRM", "Interrog",
                                   "Assign", "DGNSS", "Pos B", "Pos B ext", "Data link",
                                   "AtoN", "Chan mgmt", "Group asg", "Static B", "1-slot bin",
                                   "Multi bin", "Long range"};
  return (t >= 0 && t < kTypeN) ? n[t] : "?";
}

static int sixbit(char ch) {
  int v = (unsigned char)ch - 48;
  if (v < 0 || v > 71) return -1;
  if (v > 39) v -= 8;
  return (v >= 0 && v <= 63) ? v : -1;
}

struct Bits {
  uint8_t v[90];
  int nbits;
  bool load(const char* pl) {
    int n = 0;
    for (; pl[n] && pl[n] != ',' && n < 90; n++) {
      int c = sixbit(pl[n]);
      if (c < 0) return false;
      v[n] = (uint8_t)c;
    }
    nbits = n * 6;
    return n > 0;
  }
  bool has(int start, int len) const { return start + len <= nbits; }
  uint32_t u(int start, int len) const {
    uint32_t r = 0;
    for (int i = 0; i < len; i++) {
      int bi = start + i;
      r = (r << 1) | ((v[bi / 6] >> (5 - bi % 6)) & 1);
    }
    return r;
  }
  int32_t s(int start, int len) const {
    uint32_t r = u(start, len);
    if (r & (1u << (len - 1))) r |= ~0u << len;
    return (int32_t)r;
  }
  void text(int start, int chars, char* out) const {
    int n = 0;
    for (int i = 0; i < chars && has(start + i * 6, 6); i++) {
      int c = (int)u(start + i * 6, 6);
      out[n++] = (char)(c < 32 ? c + 64 : c);
    }
    out[n] = 0;
    while (n > 0 && (out[n - 1] == '@' || out[n - 1] == ' ')) out[--n] = 0;
    for (int i = 0; i < n; i++) if (out[i] == '@') out[i] = ' ';
  }
};

static void decodeBody(const Bits& b, LineInfo& o) {
  int t = o.msgType, lonS = -1, latS = -1, lonL = 28, latL = 27, sogS = -1, cogS = -1;
  double div = 600000.0;
  switch (t) {
    case 1: case 2: case 3: lonS = 61; latS = 89; sogS = 50; cogS = 116; break;
    case 9: lonS = 61; latS = 89; break;
    case 4: case 11: lonS = 79; latS = 107; break;
    case 18: case 19: lonS = 57; latS = 85; sogS = 46; cogS = 112; break;
    case 21: lonS = 164; latS = 192; break;
    case 27: lonS = 44; latS = 62; lonL = 18; latL = 17; div = 600.0; break;
    default: break;
  }
  if (lonS >= 0 && b.has(latS, latL) && b.has(lonS, lonL)) {
    int32_t lon = b.s(lonS, lonL), lat = b.s(latS, latL);
    double la = lat / div, lo = lon / div;
    if (fabs(la) <= 90.0 && fabs(lo) <= 180.0 && !(la == 0.0 && lo == 0.0)) {
      o.hasPos = true;
      o.lat = la;
      o.lon = lo;
    }
  }
  if (sogS >= 0 && b.has(cogS, 12)) {
    o.hasSogCog = true;
    o.sog10 = (uint16_t)b.u(sogS, 10);
    o.cog10 = (uint16_t)b.u(cogS, 12);
  }
  if (t == 5 && b.has(112, 6)) b.text(112, 20, o.name);
  else if (t == 24 && b.has(40, 6) && b.u(38, 2) == 0) b.text(40, 20, o.name);
  else if (t == 19 && b.has(143, 6)) b.text(143, 20, o.name);
  else if (t == 21 && b.has(43, 6)) b.text(43, 20, o.name);
}

static int32_t pshiTod(const char* s) {
  // $PSHI,001,<elapsed>,,<n1>,<n2>,<UTC hhmmss.ss>,...
  if (strncmp(s, "$PSHI,001,", 10) != 0) return -1;
  const char* p = s;
  for (int i = 0; i < 6; i++) {
    p = strchr(p, ',');
    if (!p) return -1;
    p++;
  }
  for (int i = 0; i < 6; i++) if (p[i] < '0' || p[i] > '9') return -1;
  int h = (p[0] - '0') * 10 + (p[1] - '0'), m = (p[2] - '0') * 10 + (p[3] - '0'),
      sec = (p[4] - '0') * 10 + (p[5] - '0');
  if (h > 23 || m > 59 || sec > 60) return -1;
  return h * 3600 + m * 60 + sec;
}

static void noteTod(RunSummary& s, int32_t tod) {
  if (!s.haveTod) {
    s.haveTod = true;
    s.lastTod = tod;
    return;
  }
  int32_t d = tod - s.lastTod;
  if (d < -43200) { d += 86400; s.dayRolls++; }
  if (d < 0) return;            // small step back (out of order) - ignore
  if (d <= 120) s.activeSec += d;  // gaps over 2 min are not "logging time"
  s.lastTod = tod;
}

static void noteMinute(RunSummary& s) {
  if (!s.haveTod) return;
  int64_t key = (int64_t)s.dayRolls * 1440 + s.lastTod / 60;
  if (key == s.curMinKey && s.curMinCount) { s.curMinCount++; return; }
  if (s.curMinCount) {
    if (s.curMinCount > s.peakPerMin) s.peakPerMin = s.curMinCount;
    s.minutesWithData++;
  }
  s.curMinKey = key;
  s.curMinCount = 1;
}

uint32_t summaryPeak(const RunSummary& s) {
  return s.curMinCount > s.peakPerMin ? s.curMinCount : s.peakPerMin;
}

double summaryAvgPerMin(const RunSummary& s) {
  if (s.activeSec < 60) return 0;
  return s.vdm * 60.0 / s.activeSec;
}

void summaryInit(RunSummary& s) {
  memset(&s, 0, sizeof(s));
  s.curMinKey = -1;
  s.lastFixMono = s.lastGnssDateMono = s.lastBsMono = -1;
}

// Seconds on the radio's time-of-day clock, continuous across midnight (-1 = none).
// Only used for "how long ago" comparisons, so an offset clock is fine.
static int64_t monoSec(const RunSummary& s) {
  return s.haveTod ? (int64_t)s.dayRolls * 86400 + s.lastTod : -1;
}

static void noteEpoch(RunSummary& s, int64_t e) {
  if (!s.firstEpoch) s.firstEpoch = e;
  s.lastEpoch = e;
}

static void fillDate(LineInfo& o, int64_t e, uint8_t src) {
  int32_t days = (int32_t)(e / 86400);
  int32_t sod = (int32_t)(e % 86400);
  o.hasDate = true;
  o.dateSrc = src;
  civilFromDays(days, o.year, o.month, o.day);
  o.hour = sod / 3600; o.minute = sod / 60 % 60; o.second = sod % 60;
}

// Type 4 (base station report) / 11 (UTC response) carry the station's UTC date+time.
// A time is used only when a second, different station agrees within 15 s, and only
// while the radio GPS isn't giving trusted dates.
static void noteBaseStation(RunSummary& s, const Bits& b, uint32_t mmsi, LineInfo& o) {
  if (!b.has(72, 6)) return;
  int y = (int)b.u(38, 14), mo = (int)b.u(52, 4), d = (int)b.u(56, 5);
  int h = (int)b.u(61, 5), mi = (int)b.u(66, 6), se = (int)b.u(72, 6);
  if (y < 1980 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 59) return;
  gpsRolloverCorrect(y, mo, d);  // some stations have rolled-over GPS too
  int64_t e = epochFromUtc(y, mo, d, h, mi, se);
  bool agree = false;
  int slot = -1;
  for (int i = 0; i < 4; i++) {
    if (s.bsMmsi[i] == mmsi) slot = i;
    else if (s.bsMmsi[i] && llabs((long long)(e - s.bsEpoch[i])) <= 15) agree = true;
  }
  if (slot < 0) { slot = s.bsNext; s.bsNext = (uint8_t)((s.bsNext + 1) % 4); }
  s.bsMmsi[slot] = mmsi;
  s.bsEpoch[slot] = e;
  if (!agree) return;
  int64_t m = monoSec(s);
  s.lastBsEpoch = e;
  s.lastBsMono = m;
  s.bsDates++;
  bool gnssRecent = s.gnssDateEver && (m < 0 || s.lastGnssDateMono < 0 || m - s.lastGnssDateMono <= 120);
  if (gnssRecent) return;
  s.dateSrc = 2;
  noteEpoch(s, e);
  fillDate(o, e, 2);
}

void summaryFeed(RunSummary& s, MmsiSet* set, const char* line, LineInfo* outp) {
  LineInfo tmp;
  LineInfo& o = outp ? *outp : tmp;
  memset(&o, 0, sizeof(o));
  size_t n = strlen(line);
  s.bytes += n + 2;
  if (n == 0) { o.kind = LK_EMPTY; return; }
  s.lines++;
  if (line[0] == '#') {
    o.kind = LK_COMMENT;
    if (strncmp(line, "# MARK", 6) == 0) s.marks++;
    else if (strncmp(line, "# MobileAIS", 11) == 0 || strncmp(line, "# ais-logger", 12) == 0 ||
             strncmp(line, "# Log started", 13) == 0) s.sessions++;
    return;
  }
  if (line[0] == '=' && strstr(line, "CONNECTED")) { s.sessions++; s.other++; o.kind = LK_OTHER; return; }
  if (line[0] != '!' && line[0] != '$') { s.other++; o.kind = LK_OTHER; return; }
  if (!nmeaChecksumOk(line)) { s.bad++; o.kind = LK_BAD; return; }
  s.valid++;

  VdmInfo v;
  if (parseVdm(line, v)) {
    o.kind = v.own ? LK_VDO : LK_VDM;
    o.fragCount = v.fragCount;
    o.fragNum = v.fragNum;
    o.channel = v.channel;
    o.hasHeader = v.hasHeader;
    o.msgType = v.msgType;
    o.mmsi = v.mmsi;
    if (v.own) s.vdo++;
    else {
      s.vdm++;
      if (v.channel == 'A') s.chanA++;
      else if (v.channel == 'B') s.chanB++;
      noteMinute(s);
    }
    if (!v.hasHeader) return;
    if (!v.own) {
      s.msgs++;
      if (v.msgType < kTypeN) s.types[v.msgType]++;
    }
    int slot = -1;
    if (!v.own && set) {
      bool isNew = false;
      slot = set->insert(v.mmsi, &isNew);
      o.newMmsi = isNew;
      s.unique = set->count();
    }
    // payload is field 6
    const char* p = line;
    for (int i = 0; i < 5 && p; i++) { p = strchr(p, ','); if (p) p++; }
    Bits b;
    bool loaded = p && b.load(p);
    if (loaded) decodeBody(b, o);
    if (loaded && !v.own && (v.msgType == 4 || v.msgType == 11)) noteBaseStation(s, b, v.mmsi, o);
    if (o.hasPos) {
      if (v.own) {
        if (s.ownSrc != 1) { s.ownValid = true; s.ownSrc = 2; s.ownLat = o.lat; s.ownLon = o.lon; s.ownFixes++; }
      } else {
        s.posReports++;
        bool consistent = false;
        if (slot >= 0 && set->hasPos(slot))
          consistent = rangeNmBetween(set->lat(slot), set->lon(slot), o.lat, o.lon) <= kConsistNm;
        if (slot >= 0) set->setPos(slot, (float)o.lat, (float)o.lon);
        // AtoN (21) positions are often virtual/synthetic (sent by a base station),
        // so they are not a real receive distance.
        bool rangeType = v.msgType != 21;
        if (s.ownValid) {
          double d = rangeNmBetween(s.ownLat, s.ownLon, o.lat, o.lon);
          o.rangeNm = d;
          if (!rangeType) { /* shown per vessel, not counted */ }
          else if (d > kRangeCapNm) { o.rangeRejected = true; s.rangeRejected++; }
          else if (!consistent) { o.rangeUnconfirmed = true; s.rangeUnconfirmed++; }
          else {
            o.hasRange = true;
            s.lastRangeNm = d;
            s.lastRangeMmsi = v.mmsi;
            if (d > s.maxRangeNm) { s.maxRangeNm = d; s.maxRangeMmsi = v.mmsi; }
          }
        }
      }
    }
    return;
  }

  NmeaTime t;
  NmeaFix f;
  if (parseGnss(line, t, f)) {
    o.kind = LK_GNSS;
    if (t.hasTime) {
      o.hasTime = true;
      o.hour = t.hour; o.minute = t.minute; o.second = t.second;
      if (!s.todFromGnss) { s.todFromGnss = true; s.haveTod = false; }  // GNSS wins over PSHI
      noteTod(s, t.hour * 3600 + t.minute * 60 + t.second);
    }
    // position is accepted whatever the date says
    if (f.valid) {
      o.hasFix = true;
      o.fixLat = f.lat; o.fixLon = f.lon; o.sats = f.sats;
      s.ownValid = true; s.ownSrc = 1; s.ownLat = f.lat; s.ownLon = f.lon; s.ownFixes++;
      s.fixSeen = true;
      s.lastFixMono = monoSec(s);
    }
    if (t.hasDate) {
      // A receiver without a fix free-runs from a default date/time (e.g. 1980-04-01),
      // so its date (and time) only count with a position fix in the last 10 s.
      int64_t m = monoSec(s);
      bool fixed = f.valid || (s.fixSeen && (m < 0 || s.lastFixMono < 0 || m - s.lastFixMono <= 10));
      if (!fixed) {
        s.gnssDatesNoFix++;
      } else {
        int y = t.year, mo = t.month, d = t.day;
        int w = gpsRolloverCorrect(y, mo, d);
        int64_t e = epochFromUtc(y, mo, d, t.hour, t.minute, t.second > 59 ? 59 : t.second);
        bool mismatch = false;
        if (s.lastBsMono >= 0 && m >= 0 && m - s.lastBsMono < 3600) {
          int64_t expect = s.lastBsEpoch + (m - s.lastBsMono);
          mismatch = llabs((long long)(e - expect)) > 86400;
        }
        if (mismatch) {
          s.gpsDateMismatch++;
        } else {
          fillDate(o, e, 1);
          o.rolloverWeeks = (uint16_t)w;
          if (w > s.rolloverWeeks) s.rolloverWeeks = (uint16_t)w;
          s.dateSrc = 1;
          s.gnssDateEver = true;
          s.lastGnssDateMono = m;
          noteEpoch(s, e);
        }
      }
    }
    return;
  }
  int32_t tod = pshiTod(line);
  if (tod >= 0) {
    o.kind = LK_PSHI;
    if (!s.todFromGnss) noteTod(s, tod);
    return;
  }
  o.kind = LK_NMEA;
}

// ---------------- .sum text format ----------------
void summaryWrite(const RunSummary& s, const MmsiSet* set, const char* fileName, uint64_t covered,
                  EmitFn emit, void* ctx) {
  char b[240];
#define EMIT(...) do { snprintf(b, sizeof(b), __VA_ARGS__); emit(ctx, b); } while (0)
  EMIT("v=%d", kSumVersion);
  EMIT("file=%s", fileName ? fileName : "");
  EMIT("covered=%llu", (unsigned long long)covered);
  EMIT("bytes=%llu", (unsigned long long)s.bytes);
  EMIT("lines=%lu", (unsigned long)s.lines);
  EMIT("valid=%lu", (unsigned long)s.valid);
  EMIT("bad=%lu", (unsigned long)s.bad);
  EMIT("other=%lu", (unsigned long)s.other);
  EMIT("vdm=%lu", (unsigned long)s.vdm);
  EMIT("vdo=%lu", (unsigned long)s.vdo);
  EMIT("msgs=%lu", (unsigned long)s.msgs);
  EMIT("cha=%lu", (unsigned long)s.chanA);
  EMIT("chb=%lu", (unsigned long)s.chanB);
  EMIT("sessions=%lu", (unsigned long)s.sessions);
  EMIT("marks=%lu", (unsigned long)s.marks);
  EMIT("unique=%lu", (unsigned long)s.unique);
  EMIT("have_tod=%d", s.haveTod ? 1 : 0);
  EMIT("tod_gnss=%d", s.todFromGnss ? 1 : 0);
  EMIT("last_tod=%ld", (long)s.lastTod);
  EMIT("day_rolls=%lu", (unsigned long)s.dayRolls);
  EMIT("active_s=%lu", (unsigned long)s.activeSec);
  EMIT("first_epoch=%lld", (long long)s.firstEpoch);
  EMIT("last_epoch=%lld", (long long)s.lastEpoch);
  EMIT("cur_min_key=%lld", (long long)s.curMinKey);
  EMIT("cur_min_count=%lu", (unsigned long)s.curMinCount);
  EMIT("peak_min=%lu", (unsigned long)s.peakPerMin);
  EMIT("minutes=%lu", (unsigned long)s.minutesWithData);
  EMIT("own_valid=%d", s.ownValid ? 1 : 0);
  EMIT("own_src=%u", s.ownSrc);
  EMIT("own_lat=%.6f", s.ownLat);
  EMIT("own_lon=%.6f", s.ownLon);
  EMIT("own_fixes=%lu", (unsigned long)s.ownFixes);
  EMIT("pos_reports=%lu", (unsigned long)s.posReports);
  EMIT("range_rejected=%lu", (unsigned long)s.rangeRejected);
  EMIT("range_unconfirmed=%lu", (unsigned long)s.rangeUnconfirmed);
  EMIT("max_range=%.3f", s.maxRangeNm);
  EMIT("max_range_mmsi=%lu", (unsigned long)s.maxRangeMmsi);
  EMIT("last_range=%.3f", s.lastRangeNm);
  EMIT("last_range_mmsi=%lu", (unsigned long)s.lastRangeMmsi);
  EMIT("date_src=%u", s.dateSrc);
  EMIT("roll_weeks=%u", s.rolloverWeeks);
  EMIT("gnss_nofix=%lu", (unsigned long)s.gnssDatesNoFix);
  EMIT("bs_dates=%lu", (unsigned long)s.bsDates);
  EMIT("gps_mismatch=%lu", (unsigned long)s.gpsDateMismatch);
  EMIT("fix_seen=%d", s.fixSeen ? 1 : 0);
  EMIT("gdate_ever=%d", s.gnssDateEver ? 1 : 0);
  EMIT("fix_mono=%lld", (long long)s.lastFixMono);
  EMIT("gdate_mono=%lld", (long long)s.lastGnssDateMono);
  EMIT("bs_mono=%lld", (long long)s.lastBsMono);
  EMIT("bs_epoch=%lld", (long long)s.lastBsEpoch);
  {
    int k = snprintf(b, sizeof(b), "bs_cand=%u,", s.bsNext);
    for (int i = 0; i < 4; i++)
      k += snprintf(b + k, sizeof(b) - k, "%lu:%lld,", (unsigned long)s.bsMmsi[i], (long long)s.bsEpoch[i]);
    emit(ctx, b);
  }
  {
    int k = snprintf(b, sizeof(b), "types=");
    for (int t = 0; t < kTypeN; t++)
      if (s.types[t]) k += snprintf(b + k, sizeof(b) - k, "%d:%lu,", t, (unsigned long)s.types[t]);
    emit(ctx, b);
  }
  if (set) {
    int k = 0, per = 0;
    for (int i = 0; i < set->capacity(); i++) {
      uint32_t m = set->slot(i);
      if (!m) continue;
      if (per == 0) k = snprintf(b, sizeof(b), "m=");
      if (set->hasPos(i))
        k += snprintf(b + k, sizeof(b) - k, "%lu,%.5f,%.5f ", (unsigned long)m, set->lat(i), set->lon(i));
      else
        k += snprintf(b + k, sizeof(b) - k, "%lu ", (unsigned long)m);
      if (++per == 6) { emit(ctx, b); per = 0; }
    }
    if (per) emit(ctx, b);
  }
  EMIT("end=1");
#undef EMIT
}

bool summaryParseLine(RunSummary& s, MmsiSet* set, const char* line, uint64_t* covered,
                      char* fileName, size_t fileNameLen) {
  const char* eq = strchr(line, '=');
  if (!eq) return false;
  char key[24];
  size_t kl = (size_t)(eq - line);
  if (kl >= sizeof(key)) return false;
  memcpy(key, line, kl);
  key[kl] = 0;
  const char* v = eq + 1;
  unsigned long long u = strtoull(v, nullptr, 10);
  long long ll = strtoll(v, nullptr, 10);
#define U32(k, f) if (!strcmp(key, k)) { s.f = (uint32_t)u; return true; }
  if (!strcmp(key, "file")) { if (fileName) { strncpy(fileName, v, fileNameLen - 1); fileName[fileNameLen - 1] = 0; } return true; }
  if (!strcmp(key, "covered")) { if (covered) *covered = u; return true; }
  if (!strcmp(key, "bytes")) { s.bytes = u; return true; }
  U32("lines", lines) U32("valid", valid) U32("bad", bad) U32("other", other) U32("vdm", vdm)
  U32("vdo", vdo) U32("msgs", msgs) U32("cha", chanA) U32("chb", chanB) U32("sessions", sessions)
  U32("marks", marks) U32("unique", unique) U32("day_rolls", dayRolls) U32("active_s", activeSec)
  U32("cur_min_count", curMinCount) U32("peak_min", peakPerMin) U32("minutes", minutesWithData)
  U32("own_fixes", ownFixes) U32("pos_reports", posReports) U32("range_rejected", rangeRejected)
  U32("range_unconfirmed", rangeUnconfirmed)
  U32("max_range_mmsi", maxRangeMmsi) U32("last_range_mmsi", lastRangeMmsi)
  U32("gnss_nofix", gnssDatesNoFix) U32("bs_dates", bsDates) U32("gps_mismatch", gpsDateMismatch)
#undef U32
  if (!strcmp(key, "date_src")) { s.dateSrc = (uint8_t)u; return true; }
  if (!strcmp(key, "roll_weeks")) { s.rolloverWeeks = (uint16_t)u; return true; }
  if (!strcmp(key, "fix_seen")) { s.fixSeen = u != 0; return true; }
  if (!strcmp(key, "gdate_ever")) { s.gnssDateEver = u != 0; return true; }
  if (!strcmp(key, "fix_mono")) { s.lastFixMono = ll; return true; }
  if (!strcmp(key, "gdate_mono")) { s.lastGnssDateMono = ll; return true; }
  if (!strcmp(key, "bs_mono")) { s.lastBsMono = ll; return true; }
  if (!strcmp(key, "bs_epoch")) { s.lastBsEpoch = ll; return true; }
  if (!strcmp(key, "bs_cand")) {
    char* e;
    s.bsNext = (uint8_t)(strtoul(v, &e, 10) % 4);
    for (int i = 0; i < 4 && *e == ','; i++) {
      s.bsMmsi[i] = (uint32_t)strtoul(e + 1, &e, 10);
      if (*e == ':') s.bsEpoch[i] = strtoll(e + 1, &e, 10);
    }
    return true;
  }
  if (!strcmp(key, "have_tod")) { s.haveTod = u != 0; return true; }
  if (!strcmp(key, "tod_gnss")) { s.todFromGnss = u != 0; return true; }
  if (!strcmp(key, "last_tod")) { s.lastTod = (int32_t)ll; return true; }
  if (!strcmp(key, "first_epoch")) { s.firstEpoch = ll; return true; }
  if (!strcmp(key, "last_epoch")) { s.lastEpoch = ll; return true; }
  if (!strcmp(key, "cur_min_key")) { s.curMinKey = ll; return true; }
  if (!strcmp(key, "own_valid")) { s.ownValid = u != 0; return true; }
  if (!strcmp(key, "own_src")) { s.ownSrc = (uint8_t)u; return true; }
  if (!strcmp(key, "own_lat")) { s.ownLat = atof(v); return true; }
  if (!strcmp(key, "own_lon")) { s.ownLon = atof(v); return true; }
  if (!strcmp(key, "max_range")) { s.maxRangeNm = atof(v); return true; }
  if (!strcmp(key, "last_range")) { s.lastRangeNm = atof(v); return true; }
  if (!strcmp(key, "types")) {
    const char* p = v;
    while (*p) {
      char* e;
      long t = strtol(p, &e, 10);
      if (e == p || *e != ':') break;
      unsigned long c = strtoul(e + 1, &e, 10);
      if (t >= 0 && t < kTypeN) s.types[t] = (uint32_t)c;
      p = (*e == ',') ? e + 1 : e;
    }
    return true;
  }
  if (!strcmp(key, "m")) {
    if (!set) return true;
    const char* p = v;
    while (*p) {
      char* e;
      unsigned long m = strtoul(p, &e, 10);
      if (e == p) break;
      int idx = set->insert((uint32_t)m, nullptr);
      p = e;
      if (*p == ',') {  // mmsi,lat,lon
        double la = strtod(p + 1, &e);
        p = e;
        double lo = (*p == ',') ? strtod(p + 1, &e) : NAN;
        p = e;
        if (idx >= 0 && lo == lo) set->setPos(idx, (float)la, (float)lo);
      }
      while (*p == ' ') p++;
    }
    return true;
  }
  return false;
}
