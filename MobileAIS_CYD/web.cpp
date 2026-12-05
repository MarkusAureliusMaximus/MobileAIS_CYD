// Web page on the logger: current run, ships, past runs (summaries, head/tail,
// download), MARK, and the same Wi-Fi scan/connect/forget as the touchscreen.
// http://mobileais.local, the board's IP, or http://192.168.4.1 on its AP.
// Optional login (HTTP Basic, user "admin"), off until a password is set on
// the SET page. Passwords are never sent back out.
#include "web.h"
#include "forwarder.h"
#include "config.h"
#include "wifi_mgr.h"
#include "stats.h"
#include "sdlog.h"
#include "logs.h"
#include "pet.h"
#include "survey.h"
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <esp_random.h>
#include "geo.h"
#include <Preferences.h>
#include <stdarg.h>

extern bool gpsFixValid;
extern uint8_t clockSource;
extern uint16_t clockRolloverWeeks;
extern double gpsLat, gpsLon;
extern int gpsSats;
extern uint32_t aisBaud();
extern void appMark();
extern void appPump();
void gamesRecent(uint32_t* seq, uint32_t* badSeq, uint8_t* types);   // ui_games.cpp

static WebServer server(80);
static bool begun = false;
static char webPw[33] = "";

void webLoadSettings() {
  Preferences p;
  p.begin("mobileais", true);
  p.getString("webpw", webPw, sizeof(webPw));
  p.end();
}

void webSetPassword(const char* pw) {
  strncpy(webPw, pw ? pw : "", sizeof(webPw) - 1);
  webPw[sizeof(webPw) - 1] = 0;
  Preferences p;
  p.begin("mobileais", false);
  p.putString("webpw", webPw);
  p.end();
}

bool webPasswordOn() { return webPw[0] != 0; }

static bool authOk() {
  if (!webPw[0]) return true;
  if (server.authenticate("admin", webPw)) return true;
  server.requestAuthentication(BASIC_AUTH, "MobileAIS", "login required");
  return false;
}

static void jsonEsc(String& out, const char* s) {
  out += '"';
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\') { out += '\\'; out += (char)c; }
    else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); out += b; }
    else out += (char)c;
  }
  out += '"';
}

static void kv(String& o, const char* k, double v, int dec = 0) {
  o += '"'; o += k; o += "\":"; o += String(v, dec); o += ',';
}
static void kvs(String& o, const char* k, const char* v) {
  o += '"'; o += k; o += "\":"; jsonEsc(o, v); o += ',';
}

static void sumJson(String& o, const RunSummary& s) {
  kv(o, "lines", s.lines); kv(o, "valid", s.valid); kv(o, "bad", s.bad); kv(o, "other", s.other);
  kv(o, "vdm", s.vdm); kv(o, "msgs", s.msgs); kv(o, "vdo", s.vdo);
  kv(o, "cha", s.chanA); kv(o, "chb", s.chanB); kv(o, "unique", s.unique);
  kv(o, "sessions", s.sessions); kv(o, "marks", s.marks);
  kv(o, "active_s", s.activeSec); kv(o, "peak_min", summaryPeak(s)); kv(o, "avg_min", summaryAvgPerMin(s), 1);
  kv(o, "first_epoch", (double)s.firstEpoch); kv(o, "last_epoch", (double)s.lastEpoch);
  kv(o, "own_valid", s.ownValid ? 1 : 0); kv(o, "own_src", s.ownSrc);
  kv(o, "own_lat", s.ownLat, 5); kv(o, "own_lon", s.ownLon, 5);
  kv(o, "pos_reports", s.posReports); kv(o, "range_rejected", s.rangeRejected);
  kv(o, "range_unconfirmed", s.rangeUnconfirmed);
  kv(o, "max_range", s.maxRangeNm, 1); kv(o, "max_range_mmsi", s.maxRangeMmsi);
  kv(o, "date_src", s.dateSrc); kv(o, "roll_weeks", s.rolloverWeeks); kv(o, "gnss_nofix", s.gnssDatesNoFix);
  kv(o, "last_range", s.lastRangeNm, 1); kv(o, "last_range_mmsi", s.lastRangeMmsi);
  o += "\"types\":[";
  bool first = true;
  for (int t = 0; t < kTypeN; t++) {
    if (!s.types[t]) continue;
    if (!first) o += ',';
    first = false;
    o += "["; o += t; o += ','; jsonEsc(o, aisTypeName(t)); o += ','; o += s.types[t]; o += ']';
  }
  o += "]";
}

#include "web_assets.h"   // gzipped web/index.html + web/ping.html (tools/gen_web_assets.py)

static void sendJson(const String& s) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", s);
}

static void fwdJson(String& o) {
  const FwdStatus& f = fwdStatus();
  uint32_t now = millis();
  o += "\"fwd\":{";
  kvs(o, "state", fwdStateName(f.state));
  kv(o, "on", f.enabled ? 1 : 0); kv(o, "rx", f.radioRx ? 1 : 0);
  kvs(o, "host", f.host); kv(o, "port", f.port);
  kv(o, "up_s", f.state == FWD_UP ? (double)((now - f.upSinceMs) / 1000) : 0.0);
  kv(o, "last_send_s", f.lastSendMs ? (double)((now - f.lastSendMs) / 1000) : -1.0);
  kv(o, "bytes", (double)f.bytesSent); kv(o, "lines", f.linesSent); kv(o, "dropped", f.linesDropped);
  kv(o, "queued", f.queued); kv(o, "connects", f.connects); kv(o, "rx_bytes", f.rxBytes);
  kvs(o, "err", f.lastErr);
  if (o[o.length() - 1] == ',') o.remove(o.length() - 1);
  o += '}';
}

static void hFwd() {   // POST host, port, on, rx
  if (!authOk()) return;
  String h = server.arg("host");
  h.trim();
  long port = server.arg("port").toInt();
  if (h.length() < 1 || h.length() > 63) { server.send(400, "text/plain", "host: 1-63 characters"); return; }
  for (size_t i = 0; i < h.length(); i++) {
    char c = h[i];
    if (!isalnum((unsigned char)c) && c != '.' && c != '-') { server.send(400, "text/plain", "host: letters, digits, . and - only"); return; }
  }
  if (port < 1 || port > 65535) { server.send(400, "text/plain", "port: 1-65535"); return; }
  fwdConfigure(h.c_str(), (uint16_t)port, server.arg("on") == "1", server.arg("rx") == "1");
  sendJson("{\"ok\":true}");
}

static void hRun() {
  if (!authOk()) return;
  String o;
  o.reserve(2200);
  char when[40], start[40] = "time not set yet";
  formatNow(when, sizeof(when));
  if (stats.runStartEpoch) {
    time_t t = (time_t)stats.runStartEpoch;
    struct tm ti;
    localtime_r(&t, &ti);
    snprintf(start, sizeof(start), "%04d-%02d-%02d %02d:%02d:%02d PT", ti.tm_year + 1900, ti.tm_mon + 1,
             ti.tm_mday, ti.tm_hour, ti.tm_min, ti.tm_sec);
  }
  o += '{';
  kvs(o, "time", when); kvs(o, "start", start);
  kv(o, "uptime_s", millis() / 1000);
  kv(o, "per_min", statsMsgsPerMin()); kv(o, "avg_min", statsAvgPerMin(), 1);
  uint32_t peak = stats.peakPerMinLive;
  if (statsMinAt(0) > peak) peak = statsMinAt(0);
  kv(o, "peak_min", peak);
  kv(o, "sd_ok", sdState.ok ? 1 : 0); kvs(o, "file", sdState.file);
  kv(o, "file_bytes", sdState.fileBytes); kv(o, "sd_free", (double)sdState.freeBytes);
  kv(o, "gps", gpsFixValid ? 1 : 0); kv(o, "lat", gpsLat, 6); kv(o, "lon", gpsLon, 6);
  kv(o, "clock_src", clockSource); kv(o, "roll_weeks", clockRolloverWeeks);
  o += "\"pet\":{";
  kvs(o, "name", pet.name); kvs(o, "stage", petStageName(pet.stage)); kv(o, "stage_n", pet.stage);
  kv(o, "level", petLevel()); kv(o, "xp", pet.xp); kv(o, "food", pet.food); kv(o, "joy", pet.joy);
  kv(o, "energy", pet.energy); kvs(o, "mood", petMoodName(petLive.mood)); kv(o, "packets", pet.lifePackets);
  kv(o, "ships", pet.lifeShips); kv(o, "best", pet.bestRangeNm, 1);
  kvs(o, "says", millis() < petLive.bubbleUntil ? petLive.bubble : "");
  if (o[o.length() - 1] == ',') o.remove(o.length() - 1);
  o += "},";
  kv(o, "baud", aisBaud());
  fwdJson(o); o += ',';
  o += "\"sum\":{";
  sumJson(o, stats.run);
  o += "}}";
  sendJson(o);
}

static void hVessels() {
  if (!authOk()) return;
  int mode = server.arg("sort").toInt();
  static uint16_t idx[kMaxVessels];
  int n = statsSortedVessels(mode, idx, kMaxVessels);
  String o;
  o.reserve(n * 110 + 32);
  o += "{\"vessels\":[";
  uint32_t now = millis();
  for (int i = 0; i < n; i++) {
    const Vessel& v = stats.vessels[idx[i]];
    if (i) o += ',';
    o += '{';
    kv(o, "mmsi", v.mmsi); kvs(o, "name", v.name); kv(o, "count", v.count);
    kv(o, "range", v.rangeNm, 1); kv(o, "max_range", v.maxRangeNm, 1); kv(o, "range_ok", v.rangeOk ? 1 : 0);
    kv(o, "age_s", (now - v.lastMs) / 1000); kv(o, "cha", v.chA); kv(o, "chb", v.chB);
    kv(o, "lat", v.hasPos ? v.lat : 0, 5); kv(o, "lon", v.hasPos ? v.lon : 0, 5);
    kv(o, "sog", v.sog10 / 10.0, 1); kv(o, "cog", v.cog10 / 10.0, 1);
    String types;
    for (int t = 0; t < 28; t++) if (v.typesMask & (1u << t)) { if (types.length()) types += ' '; types += t; }
    o += "\"types\":"; jsonEsc(o, types.c_str());
    o += '}';
  }
  o += "]}";
  sendJson(o);
}

static void hLogs() {
  if (!authOk()) return;
  String o;
  o.reserve(logsCount() * 200 + 64);
  o += "{\"scan\":"; jsonEsc(o, logsScanStatus());
  if (logsScanningIndex() >= 0) { o += ",\"scan_pct\":"; o += logsScanPercent(); }
  o += ",\"logs\":[";
  for (int i = 0; i < logsCount(); i++) {
    const LogEntry& e = logsAt(i);
    char d[16];
    logsDateText(e, d, sizeof(d));
    if (i) o += ',';
    o += '{';
    kvs(o, "name", e.name); kvs(o, "date", d); kv(o, "size", e.size); kv(o, "covered", e.covered);
    kv(o, "has_sum", e.hasSum ? 1 : 0); kv(o, "unique", e.unique); kv(o, "vdm", e.vdm);
    kv(o, "active_s", e.activeSec); kv(o, "max_range", e.maxRange, 1); kv(o, "marks", e.marks);
    o += "\"current\":"; o += sdIsCurrentFile(e.name) ? "true" : "false";
    o += '}';
  }
  o += "]}";
  sendJson(o);
}

static void hLog() {
  if (!authOk()) return;
  String name = server.arg("name");
  if (!logsValidName(name.c_str())) { server.send(400, "text/plain", "bad name"); return; }
  RunSummary s;
  uint32_t cov = 0;
  bool ok = logsLoadSummary(name.c_str(), s, &cov);
  int i = logsFind(name.c_str());
  String o = "{";
  kv(o, "ok", ok ? 1 : 0); kv(o, "covered", cov); kv(o, "size", i >= 0 ? logsAt(i).size : 0);
  kvs(o, "scan", logsScanStatus());
  o += "\"sum\":{";
  if (ok) sumJson(o, s);
  else o += "\"types\":[]";
  o += "}}";
  sendJson(o);
}

static void hRaw() {
  if (!authOk()) return;
  String name = server.arg("name");
  if (!logsValidName(name.c_str())) { server.send(400, "text/plain", "bad name"); return; }
  int want = constrain(server.arg("bytes").toInt(), 256, 8192);
  uint32_t size = 0;
  char probe[1];
  if (logsReadRaw(name.c_str(), 0, probe, 0, &size) < 0) { server.send(404, "text/plain", "not found"); return; }
  uint32_t off = 0;
  if (server.arg("from") == "tail") off = size > (uint32_t)want ? size - want : 0;
  else if (server.hasArg("offset")) off = (uint32_t)server.arg("offset").toInt();
  char* buf = (char*)malloc(want + 1);
  if (!buf) { server.send(500, "text/plain", "no memory"); return; }
  int n = logsReadRaw(name.c_str(), off, buf, want, &size);
  if (n < 0) n = 0;
  buf[n] = 0;
  char* start = buf;
  if (off > 0) { char* nl = strchr(buf, '\n'); if (nl) start = nl + 1; }  // begin on a whole line
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "text/plain", start);
  free(buf);
}

static void hDownload() {
  if (!authOk()) return;
  String name = server.arg("name");
  uint32_t size = 0;
  char probe[1];
  if (!logsValidName(name.c_str()) || logsReadRaw(name.c_str(), 0, probe, 0, &size) < 0) {
    server.send(404, "text/plain", "not found");
    return;
  }
  // today's file keeps growing; send what is there now
  server.sendHeader("Content-Disposition", "attachment; filename=\"" + name + "\"");
  server.setContentLength(size);
  server.send(200, "text/plain", "");
  WiFiClient c = server.client();
  struct Ctx { WiFiClient* c; uint32_t left; } ctx = {&c, size};
  logsStream(name.c_str(), [](const uint8_t* b, size_t n, void* p) -> size_t {
      Ctx* x = (Ctx*)p;
      if (x->left == 0) return n;            // file grew during the download: stop at the promised size
      size_t m = n > x->left ? x->left : n;
      size_t w = x->c->write(b, m);
      x->left -= w;
      return w == m ? n : 0;
    }, &ctx, appPump);
}

// ---- v0.6: map, spots, files, PING ----
// Streamed in ~1 KB chunks so a full map (36x8 coverage, 64 ships, 256 track points,
// 16 spots, ~14 KB of JSON) never needs a big String on the heap.
struct Chunk {
  String s;
  Chunk() { s.reserve(1300); }
  void flush() { if (s.length()) { server.sendContent(s); s = ""; } appPump(); }
  void add(const char* t) { s += t; if (s.length() > 1100) flush(); }
  void addf(const char* fmt, ...) {
    char b[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    add(b);
  }
};

static void beginStream(const char* type) {
  server.sendHeader("Cache-Control", "no-store");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, type, "");
}

static void hMap() {
  if (!authOk()) return;
  beginStream("application/json");
  Chunk c;
  double lat = survey.lat, lon = survey.lon;
  bool ok = survey.lastFixMs || survey.fix;
  if (!ok && survey.cov.valid) { lat = survey.cov.anchorLat; lon = survey.cov.anchorLon; ok = true; }
  c.addf("{\"own\":{\"ok\":%d,\"live\":%d,\"lat\":%.6f,\"lon\":%.6f},", ok ? 1 : 0, survey.fix ? 1 : 0, lat, lon);
  c.addf("\"anchor\":[%.6f,%.6f],\"km\":%.2f,\"edges\":[2,5,10,15,20,30,45],\"maxr\":[",
         survey.cov.valid ? survey.cov.anchorLat : lat, survey.cov.valid ? survey.cov.anchorLon : lon, survey.odo.km);
  for (int i = 0; i < kSectors; i++) c.addf("%s%.1f", i ? "," : "", survey.cov.maxR10[i] / 10.0);
  c.add("],\"hits\":[");
  for (int i = 0; i < kSectors; i++) {
    c.add(i ? ",[" : "[");
    for (int b = 0; b < kRangeBins; b++) c.addf("%s%u", b ? "," : "", survey.cov.hits[i][b]);
    c.add("]");
  }
  c.add("],\"ships\":[");
  static uint16_t idx[64];
  int n = stats.vessels ? statsSortedVessels(0, idx, 64) : 0;
  uint32_t now = millis();
  bool first = true;
  for (int i = 0; i < n; i++) {
    const Vessel& v = stats.vessels[idx[i]];
    if (!v.hasPos || now - v.lastMs > 15UL * 60 * 1000) continue;
    String nm;
    jsonEsc(nm, v.name);
    c.addf("%s[%.5f,%.5f,%lu,%.1f,%d,%lu,%s]", first ? "" : ",", v.lat, v.lon, (unsigned long)((now - v.lastMs) / 1000),
           v.rangeNm, v.rangeOk ? 1 : 0, (unsigned long)v.mmsi, nm.c_str());
    first = false;
  }
  c.add("],\"track\":[");
  for (int i = 0; i < survey.track.n; i++) c.addf("%s[%.5f,%.5f]", i ? "," : "", survey.track.pts[i].lat, survey.track.pts[i].lon);
  c.add("],\"spots\":[");
  uint8_t ord[kMaxSpots];
  int m = spotBookSorted(survey.book, 0, ord);
  for (int i = 0; i < m; i++) {
    const SpotRec& r = survey.book.s[ord[i]];
    char t0[24], t1[24];
    localText(t0, sizeof(t0), r.firstEpoch);
    localText(t1, sizeof(t1), r.lastEpoch);
    c.addf("%s{\"rank\":%d,\"id\":%u,\"kind\":\"%s\",\"lat\":%.6f,\"lon\":%.6f,\"score\":%.0f,\"best\":%.1f,\"best_mmsi\":%lu,",
           i ? "," : "", i + 1, r.id, r.kind == SK_MARK ? "mark" : "auto", r.lat, r.lon, spotScore(r), r.bestR10 / 10.0,
           (unsigned long)r.bestMmsi);
    c.addf("\"ships15\":%u,\"ships\":%u,\"mpm\":%u,\"bases\":%u,\"sectors\":%u,\"visits\":%u,\"minutes\":%lu,\"first\":\"%s\",\"last\":\"%s\",\"outline\":[",
           r.ships15, r.ships, r.mpm, r.bases, r.sectors, r.visits, (unsigned long)r.minutes, t0, t1);
    for (int k = 0; k < kSectors; k++) c.addf("%s%.1f", k ? "," : "", r.outline[k] / 2.0);
    c.add("]}");
  }
  const SpotAcc& sp = survey.spot;
  c.addf("],\"cur\":{\"active\":%d,\"kind\":\"%s\",\"minutes\":%lu,\"ships\":%lu,\"maxnm\":%.1f,\"mpm\":%.1f},",
         sp.active ? 1 : 0, sp.kind == SK_MARK ? "MARK" : (sp.qualified ? "spot" : "here"), (unsigned long)spotMinutes(sp),
         (unsigned long)sp.ships, sp.maxNm, spotAvgPerMin(sp));
  c.addf("\"gpx\":{\"on\":%d,\"file\":\"%s\",\"points\":%lu,\"repairs\":%lu,\"errors\":%lu}}", survey.gpxOn ? 1 : 0,
         survey.gpxOpen ? survey.gpxName : "", (unsigned long)survey.gpxPoints, (unsigned long)survey.gpxRepairs,
         (unsigned long)survey.gpxErrors);
  c.flush();
  server.sendContent("");
}

static void hFiles() {
  if (!authOk()) return;
  String o = "{\"tracks\":[";
  struct L { String* o; int n; } l = {&o, 0};
  surveyListTracks([](const char* name, uint32_t size, void* p) {
      L* x = (L*)p;
      if (x->n++) *x->o += ',';
      *x->o += "{\"name\":"; jsonEsc(*x->o, name); *x->o += ",\"size\":"; *x->o += size; *x->o += '}';
    }, &l);
  o += "],\"spots_csv\":"; o += surveyFileSize("spots.csv");
  o += ",\"diary_csv\":"; o += surveyFileSize("diary.csv");
  o += '}';
  sendJson(o);
}

static void hFile() {
  if (!authOk()) return;
  String name = server.arg("name");
  if (!surveyFileOk(name.c_str())) { server.send(400, "text/plain", "bad name"); return; }
  surveyFlush();
  uint32_t size = surveyFileSize(name.c_str());
  if (!size) { server.send(404, "text/plain", "not found"); return; }
  const char* base = strrchr(name.c_str(), '/');
  base = base ? base + 1 : name.c_str();
  bool gpx = name.endsWith(".gpx");
  server.sendHeader("Content-Disposition", String("attachment; filename=\"") + base + "\"");
  server.setContentLength(size);
  server.send(200, gpx ? "application/gpx+xml" : "text/csv", "");
  WiFiClient cl = server.client();
  struct Ctx { WiFiClient* c; uint32_t left; } ctx = {&cl, size};
  surveyStream(name.c_str(), [](const uint8_t* b, size_t n, void* p) -> size_t {
      Ctx* x = (Ctx*)p;
      if (x->left == 0) return n;
      size_t m = n > x->left ? x->left : n;
      size_t w = x->c->write(b, m);
      x->left -= w;
      return w == m ? n : 0;
    }, &ctx, appPump, nullptr);
}

static void hDiary() {
  if (!authOk()) return;
  const int kN = 6144;
  char* buf = (char*)malloc(kN);
  if (!buf) { server.send(500, "text/plain", "no memory"); return; }
  int got = surveyReadTail("/diary.csv", buf, kN);
  if (got < 0) { buf[0] = 0; }
  char* start = buf;
  if (got == kN - 1) { char* nl = strchr(buf, '\n'); if (nl) start = nl + 1; }   // whole lines only
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "text/plain", start);
  free(buf);
}

static void hPing() {
  if (!authOk()) return;
  beginStream("application/json");
  Chunk c;
  String nm;
  jsonEsc(nm, pet.name);
  c.addf("{\"pet\":{\"name\":%s,\"stage\":\"%s\",\"level\":%u,\"mood\":\"%s\"},\"outfit\":\"%s\",", nm.c_str(),
         petStageName(pet.stage), petLevel(), petMoodName(petLive.mood), petOutfitName(petX.outfit));
  c.addf("\"areas\":%lu,\"km\":%.1f,\"games\":%lu,\"best_catch\":%u,\"best_streak\":%u,", (unsigned long)petX.areas,
         petX.lifeKm, (unsigned long)petX.games, petX.bestCatch, petX.bestStreak);
  c.addf("\"trip\":{\"n\":%u,\"hours\":%.2f,\"km\":%.1f,\"ships\":%lu,\"best\":%.1f,\"spots\":%lu,\"areas\":%lu},\"badges\":[",
         trip.n, millis() / 3600000.0, survey.odo.km, (unsigned long)stats.run.unique, stats.run.maxRangeNm,
         (unsigned long)survey.spotsRun, (unsigned long)trip.areas);
  for (int i = 0; i < PB_COUNT; i++) {
    bool got = petX.badges & (1UL << i);
    char t[24] = "";
    if (got) localText(t, sizeof(t), petX.badgeEpoch[i]);
    c.addf("%s{\"name\":\"%s\",\"how\":\"%s\",\"got\":%d,\"when\":\"%s\"}", i ? "," : "", petBadgeInfo(i).name,
           petBadgeInfo(i).how, got ? 1 : 0, t);
  }
  c.add("]}");
  c.flush();
  server.sendContent("");
}

static void hMark() { if (!authOk()) return; appMark(); sendJson("{\"ok\":true}"); }

static void hStatus() {
  if (!authOk()) return;
  String o;
  o.reserve(700);
  o += "{\"web_login\":"; o += webPasswordOn() ? "true" : "false";
  o += ",\"wifi\":{\"enabled\":"; o += wifiEnabled() ? "true" : "false";
  o += ",\"status\":"; jsonEsc(o, wifiStatusText());
  o += ",\"sta\":"; o += wifiStaConnected() ? "true" : "false";
  o += ",\"ssid\":"; jsonEsc(o, wifiStaSsid());
  o += ",\"ip\":\""; o += wifiStaIp().toString(); o += "\"";
  o += ",\"rssi\":"; o += wifiRssi();
  o += ",\"ap\":"; o += wifiApOn() ? "true" : "false";
  o += ",\"ap_ssid\":"; jsonEsc(o, wifiApSsid());
  o += ",\"ap_ip\":\""; o += wifiApIp().toString(); o += "\"";
  o += ",\"tcp_port\":"; o += TCP_PORT;
  o += ",\"tcp_clients\":"; o += wifiTcpClients();
  o += ",\"saved\":[";
  for (int i = 0; i < wifiSavedCount(); i++) { if (i) o += ','; jsonEsc(o, wifiSavedSsid(i)); }
  o += "]},";
  fwdJson(o);
  o += '}';
  sendJson(o);
}

static void hScanGet() {
  if (!authOk()) return;
  String o = "{\"scanning\":";
  o += wifiScanning() ? "true" : "false";
  o += ",\"networks\":[";
  for (int i = 0; i < wifiScanCount(); i++) {
    const ScanNet& n = wifiScanAt(i);
    if (i) o += ',';
    o += "{\"ssid\":"; jsonEsc(o, n.ssid);
    o += ",\"rssi\":"; o += n.rssi;
    o += ",\"bars\":"; o += rssiBars(n.rssi);
    o += ",\"secure\":"; o += n.secure ? "true" : "false";
    o += ",\"saved\":"; o += wifiIsSaved(n.ssid) ? "true" : "false";
    o += '}';
  }
  o += "]}";
  sendJson(o);
}

static void hScanPost() { if (!authOk()) return; wifiStartScan(); sendJson("{\"ok\":true}"); }

static void hConnect() {
  if (!authOk()) return;
  String ssid = server.arg("ssid");
  if (ssid.length() == 0 || ssid.length() > 32) { server.send(400, "text/plain", "bad ssid"); return; }
  if (server.hasArg("pass")) {
    String pass = server.arg("pass");
    if (pass.length() > 63) { server.send(400, "text/plain", "password too long"); return; }
    wifiConnect(ssid.c_str(), pass.c_str());
  } else {
    wifiConnect(ssid.c_str(), nullptr);
  }
  sendJson("{\"ok\":true}");
}

static void hForget() { if (!authOk()) return; wifiForget(server.arg("ssid").c_str()); sendJson("{\"ok\":true}"); }

static void hWifi() {
  if (!authOk()) return;
  bool on = server.arg("on") == "1";
  sendJson("{\"ok\":true}");  // answer first: turning Wi-Fi off ends this connection
  delay(50);
  wifiSetEnabled(on);
}


// =====================================================================================
// v0.7.3: PING page (/ping) with live pet JSON, browser games and the outfit picker.
// Static pages are gzipped in flash (web_assets.h) and sent in ~1.4 KB pieces with
// appPump() in between, so the AIS UART is read while a page goes out.
// Anti-cheat: the board hands out a round id, remembers the answer / start time, and
// only accepts one plausible result per round; game XP still goes through
// petGameScore() (60 XP per hour cap, same durable save path as the touchscreen).
// RAM: ~120 B of round state here; replies are built in a 1 KB stack buffer or a String.
// =====================================================================================
static void sendGz(const uint8_t* data, size_t len, const char* type) {
  server.sendHeader("Content-Encoding", "gzip");
  server.sendHeader("Cache-Control", "no-cache");
  server.setContentLength(len);
  server.send(200, type, "");
  WiFiClient c = server.client();
  size_t off = 0;
  uint32_t t0 = millis();
  while (off < len && c.connected() && millis() - t0 < 8000) {
    size_t n = len - off > 1436 ? 1436 : len - off;
    size_t w = c.write(data + off, n);   // flash is memory-mapped on the ESP32
    off += w;
    appPump();                           // keep logging AIS while the page goes out
    if (!w) delay(2);
  }
}

static uint32_t lastGamePost = 0;
static bool rateOk(uint32_t& last, uint32_t ms) {
  uint32_t now = millis();
  if (last && now - last < ms) {
    server.sendHeader("Retry-After", "1");
    server.send(429, "application/json", "{\"err\":\"slow down a little\"}");
    return false;
  }
  last = now;
  return true;
}
static void jsonErr(int code, const char* msg) {
  char b[96];
  snprintf(b, sizeof(b), "{\"err\":\"%s\"}", msg);
  server.send(code, "application/json", b);
}

static void hPet() {
  if (!authOk()) return;
  char b[1024];
  char ml[48], nm[40], bub[64];
  petMoodLine(ml, sizeof(ml));
  String t; jsonEsc(t, pet.name); snprintf(nm, sizeof(nm), "%s", t.c_str());
  t = ""; jsonEsc(t, millis() < petLive.bubbleUntil ? petLive.bubble : ""); snprintf(bub, sizeof(bub), "%s", t.c_str());
  uint16_t lv = petLevel();
  uint32_t seq, bseq;
  uint8_t ty[6];
  gamesRecent(&seq, &bseq, ty);
  uint32_t now = millis();
  snprintf(b, sizeof(b),
           "{\"n\":%s,\"st\":%u,\"sn\":\"%s\",\"nx\":\"%s\",\"sp\":%.3f,\"lv\":%u,\"xp\":%lu,\"xa\":%lu,\"xz\":%lu,"
           "\"f\":%u,\"j\":%u,\"e\":%u,\"m\":%u,\"mn\":\"%s\",\"ml\":\"%s\",\"sl\":%d,\"o\":%u,\"on\":\"%s\","
           "\"pk\":%lu,\"sh\":%lu,\"br\":%.1f,\"rx\":%lu,\"pr\":%u,\"b\":%s,\"bc\":%u,\"bs\":%u,\"g\":%lu,\"xl\":%lu,"
           "\"bd\":%d,\"nb\":%d,\"bm\":%lu,\"ps\":%lu,\"bq\":%lu,\"ty\":[%u,%u,%u,%u,%u,%u],\"heap\":%lu}",
           nm, pet.stage, petStageName(pet.stage), pet.stage + 1 < PS_COUNT ? petStageName(pet.stage + 1) : "",
           petStageProgress(), lv, (unsigned long)pet.xp, (unsigned long)petXpForLevel(lv),
           (unsigned long)petXpForLevel(lv + 1), pet.food, pet.joy, pet.energy, petLive.mood, petMoodName(petLive.mood),
           ml, petLive.asleep ? 1 : 0, petX.outfit, petOutfitName(petX.outfit), (unsigned long)pet.lifePackets,
           (unsigned long)pet.lifeShips, pet.bestRangeNm,
           (unsigned long)(petLive.lastPacketMs ? (now - petLive.lastPacketMs > 99999 ? 99999 : now - petLive.lastPacketMs) : 99999),
           petLive.pktRate, bub, petX.bestCatch, petX.bestStreak, (unsigned long)petX.games,
           (unsigned long)petGameXpLeft(), petBadgeCount(), (int)PB_COUNT, (unsigned long)petX.badges,
           (unsigned long)seq, (unsigned long)bseq, ty[0], ty[1], ty[2], ty[3], ty[4], ty[5],
           (unsigned long)ESP.getFreeHeap());
  sendJson(b);
}

static uint32_t lastTap = 0;
static void hPetTap() {
  if (!authOk()) return;
  if (!rateOk(lastTap, 1000)) return;
  petTapped();   // has its own 3 s limit
  sendJson("{\"ok\":true}");
}

static void hOutfits() {
  if (!authOk()) return;
  String o;
  o.reserve(900);
  o += "{\"cur\":"; o += petX.outfit; o += ",\"list\":[";
  for (int i = 0; i < PO_COUNT; i++) {
    char why[40] = "";
    bool ok = petOutfitUnlocked(i, why, sizeof(why));
    if (i) o += ',';
    o += "{\"name\":"; jsonEsc(o, petOutfitName(i));
    o += ",\"ok\":"; o += ok ? "true" : "false";
    o += ",\"why\":"; jsonEsc(o, ok ? "" : why);
    o += '}';
  }
  o += "]}";
  sendJson(o);
}

static uint32_t lastOutfit = 0;
static void hOutfit() {
  if (!authOk()) return;
  if (!rateOk(lastOutfit, 800)) return;
  long o = server.arg("o").toInt();
  if (o < 0 || o >= PO_COUNT) { jsonErr(400, "no such outfit"); return; }
  char why[40] = "";
  if (!petOutfitUnlocked((int)o, why, sizeof(why))) {
    char m[64];
    snprintf(m, sizeof(m), "locked: needs %s", why);
    jsonErr(403, m);
    return;
  }
  petSetOutfit((uint8_t)o);   // saves at once (A/B NVS + SD mirror)
  char m[48];
  snprintf(m, sizeof(m), o ? "ooh, my %s!" : "au naturel!", petOutfitName((int)o));
  petSay(m, 2500);
  sendJson("{\"ok\":true}");
}

// ---- game rounds ----
static const int kCatchMaxScore = 75, kCatchMaxCaught = 60;   // 30 s round: ~56 drops at most, gold is a minority
static uint32_t catchSid = 0, catchStartMs = 0, lastCatchStart = 0;
struct NearRound { uint32_t rid, issuedMs; uint8_t answer, mode; float val[3]; };
static NearRound near = {0, 0, 0, 0, {0, 0, 0}};
static int webStreak = 0;
static uint32_t lastNearest = 0;

static void hGameStart() {
  if (!authOk()) return;
  if (server.arg("g") != "0") { jsonErr(400, "only Catch has a start"); return; }
  if (!rateOk(lastCatchStart, 3000)) return;
  catchSid = esp_random() | 1;
  catchStartMs = millis();
  char b[48];
  snprintf(b, sizeof(b), "{\"sid\":%lu}", (unsigned long)catchSid);
  sendJson(b);
}

static bool ownPosWeb(double& la, double& lo) {
  if (survey.fix) { la = survey.lat; lo = survey.lon; return true; }
  if (stats.run.ownValid) { la = stats.run.ownLat; lo = stats.run.ownLon; return true; }
  return false;
}

// Quiz modes: 0 NEAREST (needs own position), 1 FASTEST (no fix, ships moving), 2 MOST HEARD (always works)
static bool pickThree(const uint16_t* cand, int n, int mode, double la, double lo, int* k3, float* val) {
  float gap = mode == 0 ? 0.3f : (mode == 1 ? 1.0f : 3.0f);
  for (int tries = 0; tries < 80; tries++) {
    for (int k = 0; k < 3; k++) {
      k3[k] = cand[esp_random() % n];
      const Vessel& v = stats.vessels[k3[k]];
      val[k] = mode == 0 ? (float)rangeNmBetween(la, lo, v.lat, v.lon) : (mode == 1 ? v.sog10 / 10.0f : (float)v.count);
    }
    if (k3[0] == k3[1] || k3[0] == k3[2] || k3[1] == k3[2]) continue;
    if (fabsf(val[0] - val[1]) < gap || fabsf(val[0] - val[2]) < gap || fabsf(val[1] - val[2]) < gap) continue;
    return true;
  }
  return false;
}

static void hNearest() {
  if (!authOk()) return;
  if (!rateOk(lastNearest, 400)) return;
  double la = 0, lo = 0;
  bool pos = ownPosWeb(la, lo);
  if (!stats.vessels) { sendJson("{\"ok\":false,\"why\":\"No ships yet. Wait for the radio to hear a few!\"}"); return; }
  static uint16_t cand[96];
  uint32_t now = millis();
  int k3[3];
  float val[3];
  int mode = -1;
  for (int m = pos ? 0 : 1; m <= 2 && mode < 0; m++) {
    int n = 0;
    for (int i = 0; i < stats.vesselCount && n < 96; i++) {
      const Vessel& v = stats.vessels[i];
      if (now - v.lastMs > 10UL * 60 * 1000) continue;
      if (m == 0 && (!v.hasPos || rangeNmBetween(la, lo, v.lat, v.lon) > 150)) continue;
      if (m == 1 && (v.sog10 >= 1023 || v.sog10 < 5)) continue;
      cand[n++] = (uint16_t)i;
    }
    if (n >= 3 && pickThree(cand, n, m, la, lo, k3, val)) mode = m;
  }
  if (mode < 0) { sendJson("{\"ok\":false,\"why\":\"Need a few more ships heard in the last 10 minutes. Try again soon!\"}"); return; }
  near.rid = esp_random() | 1;
  near.issuedMs = now;
  near.mode = (uint8_t)mode;
  near.answer = 0;
  for (int k = 0; k < 3; k++) {
    near.val[k] = val[k];
    if (mode == 0 ? val[k] < val[near.answer] : val[k] > val[near.answer]) near.answer = k;
  }
  static const char* kQ[3] = {"Which ship is NEAREST to PING?", "No GPS fix, so: which ship is going FASTEST?",
                              "Which ship has PING heard the MOST times?"};
  String o;
  o.reserve(600);
  o += "{\"ok\":true,\"rid\":"; o += near.rid;
  o += ",\"mode\":"; o += mode;
  o += ",\"q\":"; jsonEsc(o, kQ[mode]);
  o += ",\"ships\":[";
  for (int k = 0; k < 3; k++) {
    const Vessel& v = stats.vessels[k3[k]];
    char nm[32], hint[64];
    if (v.name[0]) snprintf(nm, sizeof(nm), "%s", v.name);
    else snprintf(nm, sizeof(nm), "MMSI %09lu", (unsigned long)v.mmsi);
    if (mode == 0) snprintf(hint, sizeof(hint), "to the %s \xc2\xb7 type %u \xc2\xb7 %.1f kn",
                            compass8(bearingDeg(la, lo, v.lat, v.lon)), v.lastType, v.sog10 < 1023 ? v.sog10 / 10.0 : 0.0);
    else if (mode == 1) snprintf(hint, sizeof(hint), "MMSI %09lu \xc2\xb7 type %u", (unsigned long)v.mmsi, v.lastType);
    else snprintf(hint, sizeof(hint), "MMSI %09lu \xc2\xb7 type %u%s", (unsigned long)v.mmsi, v.lastType,
                  v.sog10 < 1023 && v.sog10 >= 5 ? " \xc2\xb7 moving" : "");
    if (k) o += ',';
    o += "{\"name\":"; jsonEsc(o, nm); o += ",\"hint\":"; jsonEsc(o, hint); o += '}';
  }
  o += "]}";
  sendJson(o);
}

static void hGameEnd() {
  if (!authOk()) return;
  if (!rateOk(lastGamePost, 600)) return;
  int g = server.arg("g").toInt();
  uint32_t now = millis();
  bool hadCatch = petX.badges & (1UL << PB_CATCH), hadSharp = petX.badges & (1UL << PB_SHARP);
  char b[200];
  if (g == 0) {
    uint32_t sid = (uint32_t)strtoul(server.arg("sid").c_str(), nullptr, 10);
    if (!catchSid || sid != catchSid) { jsonErr(409, "that round is over, press START"); return; }
    uint32_t el = now - catchStartMs;
    if (el < 29000 || el > 180000) { catchSid = 0; jsonErr(400, "round time doesn't look right"); return; }
    catchSid = 0;   // one result per round
    long score = server.arg("score").toInt(), caught = server.arg("caught").toInt();
    if (score < 0 || caught < 0 || caught > kCatchMaxCaught || score > caught * 2 + 6) { jsonErr(400, "score doesn't add up"); return; }
    if (score > kCatchMaxScore) score = kCatchMaxScore;
    uint32_t xpLeft = petGameXpLeft();
    uint32_t xp = petGameScore(0, (int)score, 0);
    if (xp) petSay(score >= 30 ? "wow, packet champion!" : "yum, web packets!", 3000);
    Serial.printf("WEB game: catch score=%ld caught=%ld xp=%lu\n", score, caught, (unsigned long)xp);
    bool badge = !hadCatch && (petX.badges & (1UL << PB_CATCH));
    snprintf(b, sizeof(b), "{\"ok\":true,\"xp\":%lu,\"capped\":%s,\"badge\":%s,\"best\":%u}", (unsigned long)xp,
             (xpLeft == 0 && score > 1) ? "true" : "false", badge ? "true" : "false", petX.bestCatch);
    sendJson(b);
    return;
  }
  if (g == 1) {
    uint32_t rid = (uint32_t)strtoul(server.arg("rid").c_str(), nullptr, 10);
    long pick = server.arg("pick").toInt();
    if (!near.rid || rid != near.rid) { jsonErr(409, "that question is over, press NEXT"); return; }
    if (now - near.issuedMs < 700) { jsonErr(429, "think first!"); return; }
    if (now - near.issuedMs > 300000UL) { near.rid = 0; jsonErr(409, "too slow, press NEXT"); return; }
    if (pick < 0 || pick > 2) { jsonErr(400, "pick 1, 2 or 3"); return; }
    near.rid = 0;   // one answer per question
    bool right = pick == near.answer;
    webStreak = right ? webStreak + 1 : 0;
    uint32_t xp = petGameScore(1, right ? 1 : 0, webStreak);
    petSay(right ? (webStreak >= 3 ? "you've got the eye!" : "good guess!") : "hmm, radio waves are tricky", 2500);
    Serial.printf("WEB game: nearest %s streak=%d xp=%lu\n", right ? "right" : "wrong", webStreak, (unsigned long)xp);
    const char* u = near.mode == 0 ? "NM" : (near.mode == 1 ? "kn" : "msgs");
    bool badge = !hadSharp && (petX.badges & (1UL << PB_SHARP));
    int dec = near.mode == 2 ? 0 : 1;
    snprintf(b, sizeof(b), "{\"ok\":true,\"right\":%s,\"answer\":%u,\"vals\":[\"%.*f %s\",\"%.*f %s\",\"%.*f %s\"],\"xp\":%lu,\"streak\":%d,\"badge\":%s}",
             right ? "true" : "false", near.answer, dec, near.val[0], u, dec, near.val[1], u, dec, near.val[2], u, (unsigned long)xp, webStreak,
             badge ? "true" : "false");
    sendJson(b);
    return;
  }
  jsonErr(400, "unknown game");
}

// ---- captive portal on the fallback AP ----
static DNSServer dns;
static bool dnsOn = false;
static bool isOwnHost(const String& h) {
  if (h.length() == 0) return true;
  String host = h;
  int c = host.indexOf(':');
  if (c >= 0) host = host.substring(0, c);
  return host == WiFi.softAPIP().toString() || host == WiFi.localIP().toString() || host.equalsIgnoreCase("mobileais.local") ||
         host.equalsIgnoreCase("mobileais");
}
static void hNotFound() {
  if (wifiApOn() && !isOwnHost(server.hostHeader())) {   // phone/laptop captive-portal checks land here
    String to = "http://" + WiFi.softAPIP().toString() + "/";
    server.sendHeader("Location", to);
    server.sendHeader("Cache-Control", "no-store");
    server.send(302, "text/plain", "MobileAIS: open " + to);
    return;
  }
  server.send(404, "text/plain", "not found");
}

void webBegin() {
  if (begun) return;
  const char* hdrs[] = {"Authorization"};
  server.collectHeaders(hdrs, 1);
  server.on("/", HTTP_GET, [] { if (!authOk()) return; sendGz(kIndexGz, kIndexGzLen, "text/html"); });
  server.on("/ping", HTTP_GET, [] { if (!authOk()) return; sendGz(kPingGz, kPingGzLen, "text/html"); });
  server.on("/api/pet", HTTP_GET, hPet);
  server.on("/api/pet/tap", HTTP_POST, hPetTap);
  server.on("/api/outfits", HTTP_GET, hOutfits);
  server.on("/api/outfit", HTTP_POST, hOutfit);
  server.on("/api/nearest", HTTP_GET, hNearest);
  server.on("/api/game/start", HTTP_POST, hGameStart);
  server.on("/api/game/end", HTTP_POST, hGameEnd);
  server.on("/api/run", HTTP_GET, hRun);
  server.on("/api/vessels", HTTP_GET, hVessels);
  server.on("/api/logs", HTTP_GET, hLogs);
  server.on("/api/log", HTTP_GET, hLog);
  server.on("/api/raw", HTTP_GET, hRaw);
  server.on("/download", HTTP_GET, hDownload);
  server.on("/api/mark", HTTP_POST, hMark);
  server.on("/api/map", HTTP_GET, hMap);
  server.on("/api/files", HTTP_GET, hFiles);
  server.on("/file", HTTP_GET, hFile);
  server.on("/api/diary", HTTP_GET, hDiary);
  server.on("/api/ping", HTTP_GET, hPing);
  server.on("/api/status", HTTP_GET, hStatus);
  server.on("/api/fwd", HTTP_POST, hFwd);
  server.on("/api/scan", HTTP_GET, hScanGet);
  server.on("/api/scan", HTTP_POST, hScanPost);
  server.on("/api/connect", HTTP_POST, hConnect);
  server.on("/api/forget", HTTP_POST, hForget);
  server.on("/api/wifi", HTTP_POST, hWifi);
  server.onNotFound(hNotFound);
  server.begin();
  begun = true;
}

void webService() {
  if (!begun) return;
  bool ap = wifiApOn();
  if (ap && !dnsOn) {            // captive portal: every name -> 192.168.4.1 while the AP is up
    dns.setErrorReplyCode(DNSReplyCode::NoError);
    dnsOn = dns.start(53, "*", WiFi.softAPIP());
    if (dnsOn) Serial.println("Captive portal DNS on (AP)");
  } else if (!ap && dnsOn) {
    dns.stop();
    dnsOn = false;
  }
  server.handleClient();
}
