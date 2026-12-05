#include "survey.h"
#include "config.h"
#include "stats.h"
#include "sdlog.h"
#include "pet.h"
#include <Preferences.h>
#include <SdFat.h>
#include <time.h>

extern int appRxBacklog();
SurveyState survey;

static const uint16_t kBookVer = 1;
static const uint32_t kCheckpointMs = 5UL * 60 * 1000;   // power-cut safety for the visit in progress
static const uint32_t kGpxMinMs = 5000, kGpxIdleMs = 60000, kGpxFlushMs = 30000;
static const double kGpxMinM = 20;
static const int kBacklogPause = 2048;

static FsFile gpxFile;
static uint32_t gpxPos = 0, gpxUnflushed = 0, gpxLastPtMs = 0, gpxLastFlushMs = 0, gpxRetryMs = 0;
static double gpxLastLat = 0, gpxLastLon = 0;
static bool gpxNeedBreak = false;
static bool bookDirty = false, wptDirty = false;
static uint32_t bookSavedMs = 0, wptMs = 0, ckptMs = 0;
static SpotAcc pendingRows[2];     // closed visits waiting for an SD card
static uint8_t pendingN = 0;

void localText(char* out, size_t n, int64_t e) {
  if (e <= 0) { if (n) out[0] = 0; return; }
  time_t t = (time_t)e;
  struct tm lt;
  localtime_r(&t, &lt);
  snprintf(out, n, "%04d-%02d-%02d %02d:%02d:%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour,
           lt.tm_min, lt.tm_sec);
}

// ---------------- NVS ----------------
static void saveBook() {
  Preferences p;
  p.begin("survey", false);
  p.putBytes("book", &survey.book, sizeof(survey.book));
  p.end();
  bookDirty = false;
  bookSavedMs = millis();
}

static void saveCheckpoint(bool clear) {
  Preferences p;
  p.begin("survey", false);
  if (clear) p.remove("sc");
  else {
    survey.spot.endEpoch = appEpochNow() ? appEpochNow() : survey.spot.endEpoch;
    p.putBytes("sc", &survey.spot, sizeof(survey.spot));
  }
  p.end();
  ckptMs = millis();
}

// ---------------- SD helpers ----------------
bool surveyAppendLine(const char* path, const char* header, const char* line) {
  SdFat* fs = sdFs();
  if (!fs) return false;
  FsFile f;
  bool isNew = !fs->exists(path);
  if (!f.open(path, O_RDWR | O_CREAT | O_AT_END)) return false;
  if (isNew && header) { f.write(header, strlen(header)); f.write("\r\n", 2); }
  size_t n = strlen(line);
  bool ok = f.write(line, n) == n && f.write("\r\n", 2) == 2;
  f.close();
  return ok;
}

int surveyReadTail(const char* path, char* buf, int n) {
  SdFat* fs = sdFs();
  if (!fs || n <= 1) return -1;
  FsFile f;
  if (!f.open(path, O_RDONLY)) return -1;
  uint32_t sz = (uint32_t)f.fileSize();
  uint32_t off = sz > (uint32_t)(n - 1) ? sz - (n - 1) : 0;
  f.seekSet(off);
  int got = f.read(buf, n - 1);
  f.close();
  if (got < 0) got = 0;
  buf[got] = 0;
  return got;
}

bool surveyFileOk(const char* rel) {
  if (!rel) return false;
  if (!strcmp(rel, "spots.csv") || !strcmp(rel, "diary.csv")) return true;
  if (strncmp(rel, "tracks/", 7) != 0) return false;
  const char* n = rel + 7;
  size_t l = strlen(n);
  if (l < 5 || l > 40 || strcasecmp(n + l - 4, ".gpx") != 0) return false;
  for (size_t i = 0; i < l; i++) {
    char c = n[i];
    if (!(isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.')) return false;
  }
  return strstr(n, "..") == nullptr;
}

void surveyFlush() {
  if (gpxFile.isOpen()) { gpxFile.flush(); gpxUnflushed = 0; gpxLastFlushMs = millis(); }
}

uint32_t surveyFileSize(const char* rel) {
  SdFat* fs = sdFs();
  if (!fs || !surveyFileOk(rel)) return 0;
  char path[52];
  snprintf(path, sizeof(path), "/%s", rel);
  FsFile f;
  if (!f.open(path, O_RDONLY)) return 0;
  uint32_t s = (uint32_t)f.fileSize();
  f.close();
  return s;
}

bool surveyStream(const char* rel, size_t (*writeFn)(const uint8_t*, size_t, void*), void* ctx, void (*pump)(),
                  uint32_t* size) {
  SdFat* fs = sdFs();
  if (!fs || !surveyFileOk(rel)) return false;
  surveyFlush();
  char path[52];
  snprintf(path, sizeof(path), "/%s", rel);
  FsFile f;
  if (!f.open(path, O_RDONLY)) return false;
  uint32_t left = (uint32_t)f.fileSize();
  if (size) *size = left;
  uint8_t buf[1024];
  bool ok = true;
  while (left > 0) {
    int n = f.read(buf, left < sizeof(buf) ? left : sizeof(buf));
    if (n <= 0) break;
    left -= n;
    if (writeFn(buf, (size_t)n, ctx) != (size_t)n) { ok = false; break; }
    if (pump) pump();
  }
  f.close();
  return ok;
}

int surveyListTracks(FileCb cb, void* ctx) {
  SdFat* fs = sdFs();
  if (!fs) return 0;
  FsFile dir, f;
  if (!dir.open("/tracks")) return 0;
  int n = 0;
  char nm[44];
  while (n < 64 && f.openNext(&dir, O_RDONLY)) {
    if (!f.isDir()) {
      f.getName(nm, sizeof(nm));
      size_t l = strlen(nm);
      if (l > 4 && strcasecmp(nm + l - 4, ".gpx") == 0) { cb(nm, (uint32_t)f.fileSize(), ctx); n++; }
    }
    f.close();
  }
  dir.close();
  return n;
}

// ---------------- GPX ----------------
static void gpxClose() {
  if (gpxFile.isOpen()) { gpxFile.flush(); gpxFile.close(); }
  survey.gpxOpen = false;
}

static bool gpxWriteAt(const char* a, size_t na, bool trailer) {
  if (!gpxFile.seekSet(gpxPos)) return false;
  if (na && gpxFile.write(a, na) != na) return false;
  if (trailer && gpxFile.write(gpxTrailer(), gpxTrailerLen()) != gpxTrailerLen()) return false;
  gpxPos += na;
  gpxUnflushed++;
  return true;
}

static bool gpxEnsure() {
  if (!clockValid()) return false;
  int64_t e = appEpochNow();
  time_t t = (time_t)e;
  struct tm lt;
  localtime_r(&t, &lt);
  char name[28], path[48], day[16];
  snprintf(name, sizeof(name), "trk_%04d%02d%02d.gpx", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
  snprintf(day, sizeof(day), "%04d-%02d-%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
  if (survey.gpxOpen && gpxFile.isOpen() && strcmp(name, survey.gpxName) == 0) return true;
  if (millis() - gpxRetryMs < 10000 && gpxRetryMs) return false;
  gpxRetryMs = millis();
  gpxClose();
  SdFat* fs = sdFs();
  if (!fs) return false;
  if (!fs->exists("/tracks")) fs->mkdir("/tracks");
  snprintf(path, sizeof(path), "/tracks/%s", name);
  bool existed = fs->exists(path);
  if (!gpxFile.open(path, O_RDWR | O_CREAT)) { survey.gpxErrors++; return false; }
  uint32_t size = (uint32_t)gpxFile.fileSize();
  if (existed && size > 0) {
    char tail[513];
    uint32_t off = size > 512 ? size - 512 : 0;
    gpxFile.seekSet(off);
    int got = gpxFile.read(tail, size - off);
    int64_t cut = got > 0 ? gpxRepairCut(tail, (size_t)got, off) : -2;
    if (cut == -1) {
      gpxPos = size - (uint32_t)gpxTrailerLen();
    } else if (cut >= 0) {   // power cut mid-write: drop the partial point, close the file again
      gpxFile.truncate((uint64_t)cut);
      gpxPos = (uint32_t)cut;
      survey.gpxRepairs++;
      sdLogComment("GPX track repaired after a power cut");
    } else {                 // not ours / unreadable: keep it aside, start fresh
      gpxFile.close();
      char bad[52];
      snprintf(bad, sizeof(bad), "/tracks/%.*s_bad.gpx", (int)strlen(name) - 4, name);
      fs->remove(bad);
      fs->rename(path, bad);
      if (!gpxFile.open(path, O_RDWR | O_CREAT | O_TRUNC)) { survey.gpxErrors++; return false; }
      existed = false;
    }
    if (existed) {
      // the last line before the trailer might be our trailer-less "<trkseg>": a break is still valid GPX
      const char* br = gpxSegBreak();
      if (!gpxWriteAt(br, strlen(br), true)) { survey.gpxErrors++; gpxFile.close(); return false; }
    }
  }
  if (!existed || size == 0) {
    char hdr[300];
    int n = gpxHeader(hdr, sizeof(hdr), FW_VERSION, day);
    gpxPos = 0;
    gpxFile.truncate(0);
    if (!gpxWriteAt(hdr, (size_t)n, true)) { survey.gpxErrors++; gpxFile.close(); return false; }
  }
  gpxFile.flush();
  strncpy(survey.gpxName, name, sizeof(survey.gpxName) - 1);
  survey.gpxOpen = true;
  gpxNeedBreak = false;
  gpxRetryMs = 0;
  return true;
}

static void gpxService(uint32_t now) {
  if (!survey.gpxOn || !sdState.ok) { if (survey.gpxOpen && !sdState.ok) { gpxFile.close(); survey.gpxOpen = false; } return; }
  if (survey.gpxOpen && gpxUnflushed && (gpxUnflushed >= 10 || now - gpxLastFlushMs > kGpxFlushMs)) surveyFlush();
  if (!survey.fix || now - survey.lastFixMs > 3000 || !clockValid()) return;
  bool first = gpxLastPtMs == 0;
  double moved = first ? 1e9 : distM(gpxLastLat, gpxLastLon, survey.lat, survey.lon);
  bool due = first || (moved >= kGpxMinM && now - gpxLastPtMs >= kGpxMinMs) || now - gpxLastPtMs >= kGpxIdleMs;
  if (!due) return;
  if (!gpxEnsure()) return;
  if (gpxNeedBreak) {
    const char* br = gpxSegBreak();
    gpxWriteAt(br, strlen(br), true);
    gpxNeedBreak = false;
  }
  char pt[300];
  int n = gpxPoint(pt, sizeof(pt), survey.lat, survey.lon, appEpochNow(), survey.sats, statsMsgsPerMin(),
                   stats.run.unique, (float)stats.run.maxRangeNm);
  if (n <= 0 || !gpxWriteAt(pt, (size_t)n, true)) { survey.gpxErrors++; gpxClose(); return; }
  survey.gpxPoints++;
  gpxLastPtMs = now;
  gpxLastLat = survey.lat;
  gpxLastLon = survey.lon;
}

void surveySetGpx(bool on) {
  survey.gpxOn = on;
  Preferences p;
  p.begin("survey", false);
  p.putUChar("gpx", on ? 1 : 0);
  p.end();
  if (!on) gpxClose();
  else gpxNeedBreak = true;
}

void surveyNewSession() { if (survey.gpxOpen) gpxNeedBreak = true; }

// ---------------- spots ----------------
int surveyRankOf(int idx) {
  uint8_t o[kMaxSpots];
  int n = spotBookSorted(survey.book, 0, o);
  for (int i = 0; i < n; i++) if (o[i] == idx) return i + 1;
  return 0;
}

static void writeRow(const SpotAcc& s) {
  char a[24], b[24], row[220];
  localText(a, sizeof(a), s.startEpoch);
  localText(b, sizeof(b), s.endEpoch);
  spotsCsvRow(row, sizeof(row), s, a, b);
  if (!surveyAppendLine("/spots.csv", spotsCsvHeader(), row)) {
    if (pendingN < 2) pendingRows[pendingN++] = s;
  }
}

static void closeVisit(bool fromCheckpoint) {
  SpotAcc& s = survey.spot;
  if (!s.active) return;
  bool keep = s.qualified && (s.kind == SK_MARK ? (s.lastMs - s.startMs) >= 60000UL || s.msgs > 0 : true);
  if (keep) {
    if (!fromCheckpoint) s.endEpoch = appEpochNow();
    if (!s.id) s.id = survey.book.nextId++;
    if (sdState.ok && !(appRxBacklog() > kBacklogPause)) writeRow(s);
    else if (pendingN < 2) pendingRows[pendingN++] = s;
    survey.last = s;
    survey.haveLast = true;
    survey.lastRank = 0;
    if (s.hasPos) {
      SpotRec r;
      spotToRec(s, r);
      bool merged = false;
      int idx = spotBookAdd(survey.book, r, &merged);
      if (idx >= 0) survey.lastRank = surveyRankOf(idx);
      bookDirty = true;
      wptDirty = true;
    }
    survey.spotsRun++;
    petExploreSpot(s.kind == SK_MARK);
  }
  s.active = false;
  saveCheckpoint(true);
}

static void startVisit(uint8_t kind, uint32_t now) {
  if (++survey.visitTag == 0) survey.visitTag = 1;
  spotStart(survey.spot, kind, kind == SK_MARK ? survey.book.nextId++ : 0, survey.fix, survey.lat, survey.lon, now,
            appEpochNow());
  if (kind == SK_MARK) bookDirty = true;   // nextId moved
}

void surveyMark() {
  closeVisit(false);
  startVisit(SK_MARK, millis());
}

static void onFix(double lat, double lon, int sats, uint32_t now) {
  survey.fix = true;
  survey.lat = lat;
  survey.lon = lon;
  if (sats >= 0) survey.sats = sats;
  survey.lastFixMs = now;
  odoAdd(survey.odo, lat, lon, now);
  trackAdd(survey.track, lat, lon);
  if (!survey.cov.valid || rangeNmBetween(survey.cov.anchorLat, survey.cov.anchorLon, lat, lon) > kAreaResetNm)
    coverageReset(survey.cov, lat, lon);
  petExploreFix(lat, lon);
  SpotAcc& s = survey.spot;
  if (!s.active) { startVisit(SK_AUTO, now); return; }
  if (!s.hasPos) { spotFix(s, lat, lon); return; }
  if (rangeNmBetween(s.anchorLat, s.anchorLon, lat, lon) > kSpotRadiusNm) {
    closeVisit(false);
    startVisit(SK_AUTO, now);
    return;
  }
  spotFix(s, lat, lon);
}

void surveyOnBad() { if (survey.spot.active) survey.spot.bad++; }

void surveyOnLine(const LineInfo& info) {
  uint32_t now = millis();
  if (info.hasFix) { onFix(info.fixLat, info.fixLon, info.sats, now); return; }
  if (info.kind != LK_VDM || !info.hasHeader) return;
  SpotAcc& s = survey.spot;
  if (!s.active) startVisit(SK_AUTO, now);   // no GPS yet: a visit without a position (MARK still works)
  bool newHere = false;
  int vi = stats.lastVesselIdx;
  if (vi >= 0 && stats.vessels && stats.vessels[vi].spotTag != survey.visitTag) {
    stats.vessels[vi].spotTag = survey.visitTag;
    newHere = true;
    if (info.msgType == 4) s.bases++;
  }
  if (!s.startEpoch && appEpochNow()) s.startEpoch = appEpochNow() - (int64_t)((now - s.startMs) / 1000);  // clock came after the visit began
  spotPacket(s, newHere, now);
  if (info.hasRange && stats.run.ownValid) {
    double brg = bearingDeg(stats.run.ownLat, stats.run.ownLon, info.lat, info.lon);
    coverageAdd(survey.cov, stats.run.ownLat, stats.run.ownLon, info.lat, info.lon, info.rangeNm);
    spotRange(s, brg, info.rangeNm, info.mmsi);
  }
}

static void writeWaypoints() {
  SdFat* fs = sdFs();
  if (!fs) return;
  if (!fs->exists("/tracks")) fs->mkdir("/tracks");
  FsFile f;
  if (!f.open("/tracks/spots.tmp", O_RDWR | O_CREAT | O_TRUNC)) return;
  char b[400];
  int n = gpxWptHeader(b, sizeof(b), FW_VERSION);
  f.write(b, n);
  uint8_t o[kMaxSpots];
  int m = spotBookSorted(survey.book, 0, o);
  for (int i = 0; i < m; i++) {
    n = gpxWpt(b, sizeof(b), i + 1, survey.book.s[o[i]]);
    if (n > 0) f.write(b, n < (int)sizeof(b) ? n : (int)sizeof(b) - 1);
  }
  f.write(gpxWptFooter(), strlen(gpxWptFooter()));
  f.close();
  fs->remove("/tracks/spots.gpx");
  fs->rename("/tracks/spots.tmp", "/tracks/spots.gpx");
}

void surveyService() {
  uint32_t now = millis();
  if (appRxBacklog() > kBacklogPause) return;   // logging first
  if (survey.fix && now - survey.lastFixMs > 10000) survey.fix = false;
  gpxService(now);
  static uint32_t last = 0;
  if (now - last < 1000) return;
  last = now;
  SpotAcc& s = survey.spot;
  if (s.active && !s.qualified && s.hasPos && now - s.startMs >= kSpotQualifySec * 1000UL) {
    s.qualified = true;
    s.id = survey.book.nextId++;
    bookDirty = true;
  }
  if (s.active && s.qualified && now - ckptMs > kCheckpointMs) saveCheckpoint(false);
  if (bookDirty && now - bookSavedMs > 60000) saveBook();
  if (sdState.ok && pendingN) {
    SpotAcc tmp[2];
    uint8_t n = pendingN;
    memcpy(tmp, pendingRows, sizeof(tmp));
    pendingN = 0;
    for (int i = 0; i < n; i++) writeRow(tmp[i]);
  }
  if (wptDirty && sdState.ok && now - wptMs > 10000) { wptMs = now; wptDirty = false; writeWaypoints(); }
}

void surveyBegin() {
  memset(&survey, 0, sizeof(survey));
  trackInit(survey.track);
  odoInit(survey.odo);
  survey.sats = -1;
  Preferences p;
  p.begin("survey", true);
  bool ok = p.getBytes("book", &survey.book, sizeof(survey.book)) == sizeof(survey.book) && survey.book.ver == kBookVer;
  SpotAcc ck;
  bool haveCk = p.getBytes("sc", &ck, sizeof(ck)) == sizeof(ck) && ck.active && ck.qualified;
  survey.gpxOn = p.getUChar("gpx", 1) != 0;
  p.end();
  if (!ok || survey.book.n > kMaxSpots) {
    memset(&survey.book, 0, sizeof(survey.book));
    survey.book.ver = kBookVer;
    survey.book.nextId = 1;
  }
  if (haveCk) {        // the power went off during a visit: save it as it was at the last checkpoint
    survey.spot = ck;
    closeVisit(true);
    saveBook();
#ifndef MOBILEAIS_HOST_MOCK
    Serial.printf("Spot %u restored after power-off (%lu min)\n", ck.id, (unsigned long)spotMinutes(ck));
#endif
  }
  ckptMs = millis();
}
