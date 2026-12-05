#include "nmea.h"
#include <string.h>
#include <stdlib.h>

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

bool nmeaChecksumOk(const char* s) {
  if (!s || (s[0] != '!' && s[0] != '$')) return false;
  uint8_t x = 0;
  const char* p = s + 1;
  while (*p && *p != '*') x ^= (uint8_t)*p++;
  if (*p != '*') return false;
  int h = hexVal(p[1]), l = hexVal(p[2]);
  if (h < 0 || l < 0) return false;
  return x == (uint8_t)((h << 4) | l);
}

// Split a copy of s (up to '*') on commas. Empty fields are kept.
static int splitFields(const char* s, char* buf, size_t bufLen, char** f, int maxF) {
  size_t n = 0;
  while (s[n] && s[n] != '*' && n < bufLen - 1) { buf[n] = s[n]; n++; }
  buf[n] = 0;
  int c = 0;
  char* p = buf;
  f[c++] = p;
  while (*p && c < maxF) {
    if (*p == ',') { *p = 0; f[c++] = p + 1; }
    p++;
  }
  return c;
}

static int sixbit(char ch) {
  int v = (unsigned char)ch - 48;
  if (v < 0 || v > 71) return -1;
  if (v > 39) v -= 8;
  return (v >= 0 && v <= 63) ? v : -1;
}

static bool payloadBits(const char* pl, int start, int len, uint32_t* out) {
  uint32_t v = 0;
  for (int i = 0; i < len; i++) {
    int bi = start + i;
    int c = sixbit(pl[bi / 6]);
    if (c < 0) return false;
    v = (v << 1) | ((c >> (5 - (bi % 6))) & 1);
  }
  *out = v;
  return true;
}

bool parseVdm(const char* s, VdmInfo& out) {
  memset(&out, 0, sizeof(out));
  if (s[0] != '!' || strlen(s) < 15) return false;
  if (strncmp(s + 3, "VDM,", 4) == 0) out.own = false;
  else if (strncmp(s + 3, "VDO,", 4) == 0) out.own = true;
  else return false;
  char buf[100];
  char* f[8];
  int n = splitFields(s, buf, sizeof(buf), f, 8);
  if (n < 7) return false;
  out.fragCount = (uint8_t)atoi(f[1]);
  out.fragNum = (uint8_t)atoi(f[2]);
  char ch = f[4][0];
  if (ch == 'A' || ch == '1') out.channel = 'A';
  else if (ch == 'B' || ch == '2') out.channel = 'B';
  const char* pl = f[5];
  if (out.fragNum == 1 && strlen(pl) >= 7) {
    uint32_t t = 0, m = 0;
    if (payloadBits(pl, 0, 6, &t) && payloadBits(pl, 8, 30, &m)) {
      out.hasHeader = true;
      out.msgType = (uint8_t)t;
      out.mmsi = m;
    }
  }
  return true;
}

// hhmmss[.ss] - require all 6 digits (lesson from AIS Survey 1.5.8: 5-digit
// times like 00000.01 must not be read as midnight).
static bool parseHms(const char* p, int& h, int& m, int& sec) {
  for (int i = 0; i < 6; i++) if (p[i] < '0' || p[i] > '9') return false;
  h = (p[0] - '0') * 10 + (p[1] - '0');
  m = (p[2] - '0') * 10 + (p[3] - '0');
  sec = (p[4] - '0') * 10 + (p[5] - '0');
  if (p[6] != 0 && p[6] != '.') return false;
  return h < 24 && m < 60 && sec < 61;
}

static double nmeaCoord(const char* v, const char* hemi) {
  if (!v[0]) return NAN;
  double raw = atof(v);
  int deg = (int)(raw / 100);
  double d = deg + (raw - deg * 100) / 60.0;
  if (hemi[0] == 'S' || hemi[0] == 'W') d = -d;
  return d;
}

bool parseGnss(const char* s, NmeaTime& t, NmeaFix& fx) {
  memset(&t, 0, sizeof(t));
  memset(&fx, 0, sizeof(fx));
  if (s[0] != '$' || strlen(s) < 10) return false;
  const char* type = s + 3;
  char buf[100];
  char* f[20];
  if (strncmp(type, "ZDA,", 4) == 0) {
    int n = splitFields(s, buf, sizeof(buf), f, 20);
    if (n < 5) return true;
    if (parseHms(f[1], t.hour, t.minute, t.second)) t.hasTime = true;
    t.day = atoi(f[2]); t.month = atoi(f[3]); t.year = atoi(f[4]);
    // raw receiver date; may be a week-rollover date (e.g. 2007) or a no-fix default (1980).
    // ais_core decides whether to trust it (needs a position fix) and corrects rollover.
    t.hasDate = t.hasTime && t.year >= 1980 && t.year <= 2099 && t.month >= 1 && t.month <= 12 && t.day >= 1 && t.day <= 31;
    return true;
  }
  if (strncmp(type, "RMC,", 4) == 0) {
    int n = splitFields(s, buf, sizeof(buf), f, 20);
    if (n < 10) return true;
    bool active = f[2][0] == 'A';
    if (active && parseHms(f[1], t.hour, t.minute, t.second)) t.hasTime = true;
    if (t.hasTime && strlen(f[9]) == 6) {
      t.day = (f[9][0] - '0') * 10 + (f[9][1] - '0');
      t.month = (f[9][2] - '0') * 10 + (f[9][3] - '0');
      t.year = 2000 + (f[9][4] - '0') * 10 + (f[9][5] - '0');
      t.hasDate = t.month >= 1 && t.month <= 12 && t.day >= 1 && t.day <= 31;
    }
    if (active) {
      fx.lat = nmeaCoord(f[3], f[4]);
      fx.lon = nmeaCoord(f[5], f[6]);
      fx.valid = !isnan(fx.lat) && !isnan(fx.lon);
      fx.sats = -1;
    }
    return true;
  }
  if (strncmp(type, "GGA,", 4) == 0) {
    int n = splitFields(s, buf, sizeof(buf), f, 20);
    if (n < 8) return true;
    int q = atoi(f[6]);
    if (q > 0) {
      fx.lat = nmeaCoord(f[2], f[3]);
      fx.lon = nmeaCoord(f[4], f[5]);
      fx.valid = !isnan(fx.lat) && !isnan(fx.lon);
      fx.sats = atoi(f[7]);
    }
    return true;  // GGA time has no date; not used for the clock
  }
  return false;
}
