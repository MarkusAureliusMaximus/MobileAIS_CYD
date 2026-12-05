// =====================================================================
//  MobileAIS_CYD - mobile AIS site-survey logger
//  Board : ESP32-2432S028R "Cheap Yellow Display", 2-USB version with ILI9341 panel (see config.h)
//          Tools > Board > ESP32 Dev Module, Partition Scheme > Huge APP
//  Input : SM1610-4 RS-232 NMEA 115200 -> MAX3232 adapter (3.3 V) -> CN1 IO27
//  Output: raw NMEA to microSD, ais_YYYYMMDD.txt (Pacific date), AIS Survey-ready
//  Libs  : LovyanGFX, SdFat 2.3.0; WiFi/WebServer come with the core
//  See README.md for wiring and the menu map.
// =====================================================================
#include <Arduino.h>
#include <Preferences.h>
#include <sys/time.h>
#include <time.h>
#include "config.h"
#include "nmea.h"
#include "ais_core.h"
#include "stats.h"
#include "sdlog.h"
#include "logs.h"
#include "pet.h"
#include "survey.h"
#include "ui.h"
void gamesOnPacket(uint8_t type);  // ui_games.cpp: live packets fall into the Catch game
void gamesOnBad();
#include "wifi_mgr.h"
#include "forwarder.h"
#include "web.h"

HardwareSerial aisSerial(2);
UiSettings settings = {AIS_BAUD_DEFAULT, false, 200};

bool gpsFixValid = false;
double gpsLat = 0, gpsLon = 0;
int gpsSats = -1;
uint32_t gpsFixMs = 0;
uint8_t clockSource = 0;
uint16_t clockRolloverWeeks = 0;
static uint32_t noteHdr = 0xFFFFFFFF;
static uint8_t noteSrc = 0;
static uint16_t noteWeeks = 0;

static char lineBuf[200];
static size_t lineLen = 0;
static bool lineOverflow = false;
static uint32_t lastClockSetMs = 0;
static bool clockEverSet = false;
static uint32_t ledOffAt = 0;

// ---------------- LED / beep ----------------
static void ledSet(bool r, bool g, bool b) {  // active LOW
  digitalWrite(LED_R_PIN, r ? LOW : HIGH);
  digitalWrite(LED_G_PIN, g ? LOW : HIGH);
  digitalWrite(LED_B_PIN, b ? LOW : HIGH);
}

static void serviceLed() {
  uint32_t now = millis();
  if (!sdState.ok) { ledSet((now / 150) % 2, false, false); return; }  // fast red: no SD
  if (ledOffAt && now < ledOffAt) return;
  ledOffAt = 0;
  if (!clockValid()) ledSet(false, false, (now / 1000) % 2);           // slow blue: no time yet
  else ledSet(false, false, false);
}

static void flashGreen() {
  ledSet(false, true, false);
  ledOffAt = millis() + 30;
}

static void beep(int freq, int ms) {
  if (settings.beep) tone(SPEAKER_PIN, freq, ms);
}

// ---------------- settings ----------------
uint32_t aisBaud() { return settings.baud; }
int64_t appEpochNow() { return clockValid() ? (int64_t)time(nullptr) : 0; }
int appRxBacklog() { return aisSerial.available(); }
// bytes from the remote AIS server go to the radio, as the old logger's "mux" did (IO22 -> adapter RXD)
void appRadioWrite(const uint8_t* b, size_t n) { aisSerial.write(b, n); }

// ---------------- loop timing (v0.7) ----------------
// Each loop() section is timed. Anything over 250 ms prints "SLOW <section> <ms>" right away, and
// the 15 s status line shows the worst section, the UART backlog peak and UART receive errors.
enum { SEC_AIS, SEC_SD, SEC_UI, SEC_WIFI, SEC_LOGS, SEC_SURVEY, SEC_PET, SEC_FWD, SEC_N };
static const char* const kSecName[SEC_N] = {"ais", "sd", "ui", "wifi/web", "logs", "survey", "pet", "fwd"};
static uint32_t secMax[SEC_N], loopMaxMs = 0, rxPeak = 0;
static volatile uint32_t rxErrors = 0;
static uint8_t worstSec = 0;
static void timed(int i, void (*fn)()) {
  uint32_t t0 = millis();
  fn();
  uint32_t dt = millis() - t0;
  if (dt > secMax[i]) secMax[i] = dt;
  if (dt > loopMaxMs) { loopMaxMs = dt; worstSec = (uint8_t)i; }
  if (dt >= 250) {
    if (i == SEC_UI) Serial.printf("SLOW %s %lu ms (page %d)\n", kSecName[i], (unsigned long)dt, (int)uiPage());
    else Serial.printf("SLOW %s %lu ms\n", kSecName[i], (unsigned long)dt);
  }
}

void appSaveSettings() {
  Preferences p;
  p.begin("mobileais", false);
  p.putUInt("baud", settings.baud);
  p.putBool("beep", settings.beep);
  p.putUChar("bright", settings.brightness);
  p.end();
}

static void loadSettings() {
  Preferences p;
  p.begin("mobileais", true);
  settings.baud = p.getUInt("baud", AIS_BAUD_DEFAULT);
  settings.beep = p.getBool("beep", false);
  settings.brightness = p.getUChar("bright", 200);
  p.end();
}

void appSetBaud(uint32_t baud) {
  settings.baud = baud;
  aisSerial.updateBaudRate(baud);
  appSaveSettings();
  char m[48];
  snprintf(m, sizeof(m), "baud changed to %lu", (unsigned long)baud);
  sdLogComment(m);
  snprintf(m, sizeof(m), "%lu baud", (unsigned long)baud);
  uiToast(m);
}

void appMark() {
  stats.marks++;
  stats.run.marks++;
  char when[40], m[120];
  formatNow(when, sizeof(when));
  if (gpsFixValid)
    snprintf(m, sizeof(m), "MARK %lu %s %.6f,%.6f", (unsigned long)stats.marks, when, gpsLat, gpsLon);
  else
    snprintf(m, sizeof(m), "MARK %lu %s no-fix", (unsigned long)stats.marks, when);
  sdLogComment(m);
  Serial.println(m);
  tone(SPEAKER_PIN, 1800, 60);  // marks always beep
  // v0.6: the visit so far becomes a spot (/spots.csv), and a new MARK visit starts here
  uint32_t before = survey.spotsRun;
  surveyMark();
  petExploreMark();
  char t[40], l1[48], l2[48], l3[48];
  snprintf(t, sizeof(t), "MARK %lu saved", (unsigned long)stats.marks);
  if (survey.spotsRun > before && survey.haveLast) {
    const SpotAcc& s = survey.last;
    snprintf(l1, sizeof(l1), "Spot %u closed: %lu min, %lu ships", s.id, (unsigned long)spotMinutes(s),
             (unsigned long)s.ships);
    snprintf(l2, sizeof(l2), "best %.1f NM, %.0f msgs/min", s.maxNm, spotAvgPerMin(s));
    if (survey.lastRank) snprintf(l3, sizeof(l3), "rank #%d of %u best spots", survey.lastRank, survey.book.n);
    else snprintf(l3, sizeof(l3), "%s", s.hasPos ? "not in the top 16" : "no GPS fix: saved in spots.csv only");
    sdLogComment(l1);
  } else {
    snprintf(l1, sizeof(l1), "%s", gpsFixValid ? "new spot started here" : "no GPS fix: spot without position");
    snprintf(l2, sizeof(l2), "stats from now until the next MARK");
    l3[0] = 0;
  }
  uiPopup(t, l1, l2, l3);
}

void appNewSession() {
  sdNewSession("new session (split from screen)");
  surveyNewSession();
  uiToast("New session");
}

// ---------------- clock from radio GNSS / AIS base stations ----------------
// t.hasDate is only set for a trusted, rollover-corrected date (see ais_core):
// radio GPS with a position fix, else two AIS base stations that agree.
static void noteClockSource(const LineInfo& t) {
  clockSource = t.dateSrc;
  clockRolloverWeeks = t.dateSrc == 1 ? t.rolloverWeeks : 0;
  if (!clockValid()) return;
  // write the note once into each log file (and again if the source changes)
  if (noteHdr == sdHeaderCount() && noteSrc == clockSource && noteWeeks == clockRolloverWeeks) return;
  char m[80];
  if (clockSource == 1 && clockRolloverWeeks)
    snprintf(m, sizeof(m), "GPS rollover corrected +%u weeks", clockRolloverWeeks);
  else if (clockSource == 2)
    snprintf(m, sizeof(m), "Clock from AIS base station time (radio GPS has no fix)");
  else if (noteSrc != 0 && noteHdr == sdHeaderCount())
    snprintf(m, sizeof(m), "Clock from radio GPS");  // source changed back within this file
  else
    m[0] = 0;  // plain good GPS date in a new file: nothing to note
  if (m[0]) {
    sdLogComment(m);
    Serial.printf("# %s\n", m);
  }
  noteHdr = sdHeaderCount();
  noteSrc = clockSource;
  noteWeeks = clockRolloverWeeks;
}

static void maybeSetClock(const LineInfo& t) {
  if (!t.hasDate) return;
  bool due = !clockEverSet || millis() - lastClockSetMs > CLOCK_RESYNC_MS;
  if (!due) return;
  int64_t utc = epochFromUtc(t.year, t.month, t.day, t.hour, t.minute, t.second > 59 ? 59 : t.second);
  if (utc < 1700000000) return;
  time_t now = time(nullptr);
  if (clockEverSet && llabs((long long)(utc - now)) < 2) { lastClockSetMs = millis(); return; }
  struct timeval tv = {(time_t)utc, 0};
  settimeofday(&tv, nullptr);
  bool first = !clockEverSet;
  clockEverSet = true;
  lastClockSetMs = millis();
  if (first) stats.runStartEpoch = utc - (int64_t)(millis() / 1000);
  Serial.printf("%s from %s\n", first ? "Clock set" : "Clock re-synced", t.dateSrc == 2 ? "AIS base stations" : "radio GPS");
}

// ---------------- sentence handling ----------------
static void acceptSentence(char* s) {
  while (*s == ' ' || *s == '\t') s++;
  size_t n = strlen(s);
  while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == ' ')) s[--n] = 0;
  if (n < 6 || (s[0] != '!' && s[0] != '$')) return;
  LineInfo info;
  statsFeed(s, info);  // checksum, counts, decode, vessel table
  if (info.kind == LK_BAD) {
    petOnBad();
    surveyOnBad();
    gamesOnBad();
    if (stats.run.bad <= 5) Serial.printf("Bad checksum: %.80s\n", s);
#if LOG_BAD_CHECKSUM
    sdLogLine(s);
#endif
    return;
  }
  sdLogLine(s);  // raw line, untouched, exactly as the radio sent it
  fwdQueue(s);   // remote AIS server (queued; sent from fwdService, never blocks)
  petOnLine(info);  // a few counters; the pet's real work is in petService()
  surveyOnLine(info);  // coverage, spots, track (fixed-size, no SD here)
  if (info.kind == LK_VDM) {
    flashGreen();
    if (info.hasHeader) gamesOnPacket(info.msgType);
    if (stats.newVesselFlag) {
      stats.newVesselFlag = false;
      beep(2400, 25);
    }
  }
  if (info.hasDate) {
    maybeSetClock(info);
    noteClockSource(info);
  }
  if (info.hasFix) {
    gpsFixValid = true;
    gpsLat = info.fixLat;
    gpsLon = info.fixLon;
    if (info.sats >= 0) gpsSats = info.sats;
    gpsFixMs = millis();
  }
  wifiBroadcast(s);
}

static void serviceAis() {
  int budget = 2048;  // keep the UI responsive under heavy traffic
  uint32_t av = (uint32_t)aisSerial.available();
  if (av > rxPeak) rxPeak = av;
  while (aisSerial.available() && budget-- > 0) {
    char c = (char)aisSerial.read();
    if (c == '\r') continue;
    if (c != '\n') {
      if (lineLen < sizeof(lineBuf) - 1) lineBuf[lineLen++] = c;
      else lineOverflow = true;
      continue;
    }
    lineBuf[lineLen] = 0;
    if (!lineOverflow && lineLen > 0) acceptSentence(lineBuf);
    else if (lineOverflow) stats.overflow++;
    lineLen = 0;
    lineOverflow = false;
  }
}

// Called between chunks of long jobs (web downloads) so logging never stops.
void appPump() {
  serviceAis();
  statsTick();
  sdService();
  serviceLed();
  fwdService();
}

static void reportSerial() {
  static uint32_t last = 0;
  if (millis() - last < 15000) return;
  last = millis();
  const FwdStatus& f = fwdStatus();
  Serial.printf("sd=%d file=%s ok=%lu bad=%lu vdm=%lu mmsi=%lu /min=%lu scan=%s heap=%lu min=%lu big=%lu gpx=%lu spots=%u "
                "loopmax=%lu(%s) rxpeak=%lu rxerr=%lu srv=%s sent=%llu drop=%lu\n",
                sdState.ok, sdState.file[0] ? sdState.file : "-", (unsigned long)stats.run.valid,
                (unsigned long)stats.run.bad, (unsigned long)stats.run.vdm,
                (unsigned long)stats.run.unique, (unsigned long)statsMsgsPerMin(), logsScanStatus(),
                (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMinFreeHeap(),
                (unsigned long)ESP.getMaxAllocHeap(), (unsigned long)survey.gpxPoints, survey.book.n,
                (unsigned long)loopMaxMs, kSecName[worstSec], (unsigned long)rxPeak, (unsigned long)rxErrors,
                fwdStateName(f.state), (unsigned long long)f.bytesSent, (unsigned long)f.linesDropped);
  char ping[40];
  petStatusText(ping, sizeof(ping));
  Serial.printf("%s\n", ping);
  static uint32_t lastWifiLine = 0, lastWifiVer = 0;
  if (millis() - lastWifiLine > 60000 || wifiVersion() != lastWifiVer || !lastWifiLine) {
    lastWifiLine = millis();
    lastWifiVer = wifiVersion();
    char w[200];
    wifiStatusLine(w, sizeof(w));
    Serial.println(w);
  }
  loopMaxMs = 0; rxPeak = 0;
  for (auto& m : secMax) m = 0;
}

void setup() {
  pinMode(LED_R_PIN, OUTPUT);
  pinMode(LED_G_PIN, OUTPUT);
  pinMode(LED_B_PIN, OUTPUT);
  ledSet(false, false, true);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  Serial.begin(115200);
  delay(200);
  Serial.printf("\n=== %s  ESP32-2432S028R ===\n", FW_VERSION);
  applyTz();
  loadSettings();
  statsInit();
  petBegin();

  bool forceCal = digitalRead(BOOT_BTN_PIN) == LOW;  // hold BOOT at power-up
  uiBegin(forceCal);

  sdBegin();
  petAfterSd();    // adopt a newer SD mirror of PING, then write one if needed
  surveyBegin();   // best spots from NVS; a visit cut off by a power loss is saved now

  aisSerial.setRxBufferSize(AIS_RX_BUFFER);
  aisSerial.begin(settings.baud, SERIAL_8N1, AIS_RX_PIN, AIS_TX_PIN);
  aisSerial.onReceiveError([](hardwareSerial_error_t e) { rxErrors++; });   // FIFO/buffer overflow = lost radio data
  Serial.printf("AIS UART2 RX=IO%d %lu baud\n", AIS_RX_PIN, (unsigned long)settings.baud);

  logsBegin();
  webLoadSettings();
  wifiMgrBegin();  // starts only if Wi-Fi was left ON
  fwdBegin();      // remote AIS server (host/port from NVS, default from the old logger)
}

static void secSd() { statsTick(); sdService(); }
static void secLed() { serviceLed(); petService(); }

void loop() {
  timed(SEC_AIS, serviceAis);      // 1. logging first
  timed(SEC_SD, secSd);
  serviceAis();
  timed(SEC_UI, uiService);        // 2. screen and touch
  serviceAis();
  timed(SEC_WIFI, wifiMgrService); // 3. Wi-Fi, web page, TCP feed
  serviceAis();
  timed(SEC_FWD, fwdService);      // 4. remote AIS server (non-blocking socket)
  serviceAis();
  timed(SEC_LOGS, logsService);    // 5. background SD summaries (pauses if the UART backs up)
  serviceAis();
  timed(SEC_SURVEY, surveyService);// 6. GPX points, spots (small SD writes, pauses if the UART backs up)
  timed(SEC_PET, secLed);          // 7. LED + the pet: 1 Hz logic, NVS save at most every 5 min
  reportSerial();
}
