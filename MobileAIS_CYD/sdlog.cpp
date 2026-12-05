// microSD logging. Carries over the ais_logger (XIAO) behavior:
// ais_YYYYMMDD.txt by Pacific date, "# version time" header per session,
// CRLF lines, flush every 25 lines / 5 s, /status.txt every 60 s,
// remount retry every 20 s, ais_pending.txt until the clock is known.
#include "sdlog.h"
#include "config.h"
#include "stats.h"
#include <SPI.h>
#include <SdFat.h>
#include <time.h>

SdState sdState;
int appRxBacklog();
static SPIClass sdSpi(VSPI);
static SdFat sd;
static FsFile logFile;
static uint32_t writesSinceSync = 0, lastSyncMs = 0, lastTryMs = 0,
                lastStatusMs = 0, lastFreeMs = 0, lastOpenTry = 0;
static bool pendingHeader = true;
static uint8_t sdMissCount = 0;

bool clockValid() { return time(nullptr) > 1700000000; }

void applyTz() {
  setenv("TZ", LOCAL_TZ, 1);
  tzset();
}

void formatNow(char* out, size_t n, bool withDate) {
  if (!clockValid()) { snprintf(out, n, withDate ? "time not set" : "--:--:--"); return; }
  struct tm ti;
  time_t now = time(nullptr);
  localtime_r(&now, &ti);
  if (withDate)
    snprintf(out, n, "%04d-%02d-%02d %02d:%02d:%02d PT", ti.tm_year + 1900, ti.tm_mon + 1,
             ti.tm_mday, ti.tm_hour, ti.tm_min, ti.tm_sec);
  else
    snprintf(out, n, "%02d:%02d:%02d", ti.tm_hour, ti.tm_min, ti.tm_sec);
}

static void currentLogName(char* out, size_t n) {
  if (!clockValid()) { snprintf(out, n, "ais_pending.txt"); return; }
  struct tm ti;
  time_t now = time(nullptr);
  localtime_r(&now, &ti);
  snprintf(out, n, "ais_%04d%02d%02d.txt", ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday);
}

// Free space. SdFat's freeClusterCount() reads the whole FAT in one go: 4 MB on a 32 GB FAT32 card,
// several seconds with the loop (and the screen) stopped, every 3 minutes. v0.7 counts FAT32/FAT16
// a few sectors per call instead (about 1-2 ms each); exFAT (a small bitmap) still uses the library.
static uint8_t fatBuf[512];
static bool freeScan = false;
static uint32_t fsSector = 0, fsEnd = 0, fsEntriesLeft = 0, fsFree = 0, fsFirstEntry = 0, fsStartMs = 0;
static uint8_t fsType = 0;

static void finishFree(int32_t freeCl) {
  uint32_t spc = sd.sectorsPerCluster();
  if (spc == 0 || freeCl < 0) { sdState.freeKnown = false; return; }
  sdState.totalBytes = (uint64_t)sd.card()->sectorCount() * 512ULL;
  sdState.freeBytes = (uint64_t)freeCl * spc * 512ULL;
  sdState.freeKnown = true;
}

static void refreshFree() {
  if (!sdState.ok || !sd.card()) { sdState.freeKnown = false; return; }
  fsType = sd.fatType();
  if (fsType == 32 || fsType == 16) {
    uint32_t entries = sd.clusterCount() + 2;            // FAT entries 0..last cluster
    uint32_t perSector = fsType == 32 ? 128 : 256;
    fsSector = sd.fatStartSector();
    fsEnd = fsSector + (entries + perSector - 1) / perSector;
    fsEntriesLeft = entries;
    fsFirstEntry = 2;                                     // entries 0 and 1 are reserved
    fsFree = 0;
    fsStartMs = millis();
    freeScan = true;
    return;
  }
  uint32_t t0 = millis();
  finishFree(sd.freeClusterCount());                     // exFAT bitmap: quick
  uint32_t dt = millis() - t0;
  if (dt > 100) Serial.printf("SD free count (exFAT) took %lu ms\n", (unsigned long)dt);
}

static void stepFree() {   // a few FAT sectors per call
  for (int k = 0; k < 4 && freeScan; k++) {
    if (fsSector >= fsEnd || !sd.card()->readSector(fsSector, fatBuf)) {
      freeScan = false;
      if (fsSector >= fsEnd) {
        finishFree((int32_t)fsFree);
        Serial.printf("SD free space counted in the background in %lu s\n", (unsigned long)((millis() - fsStartMs) / 1000));
      }
      return;
    }
    uint32_t per = fsType == 32 ? 128 : 256;
    uint32_t n = fsEntriesLeft < per ? fsEntriesLeft : per;
    for (uint32_t i = fsFirstEntry; i < n; i++) {
      uint32_t v = fsType == 32 ? (((uint32_t)fatBuf[i * 4] | ((uint32_t)fatBuf[i * 4 + 1] << 8) | ((uint32_t)fatBuf[i * 4 + 2] << 16) |
                                    ((uint32_t)fatBuf[i * 4 + 3] << 24)) & 0x0FFFFFFF)
                                 : ((uint32_t)fatBuf[i * 2] | ((uint32_t)fatBuf[i * 2 + 1] << 8));
      if (v == 0) fsFree++;
    }
    fsFirstEntry = 0;
    fsEntriesLeft -= n;
    fsSector++;
  }
}

SdFat* sdFs() { return sdState.ok ? &sd : nullptr; }

void sdFlushNow() {
  if (logFile) { logFile.flush(); writesSinceSync = 0; lastSyncMs = millis(); }
}

bool sdIsCurrentFile(const char* name) { return logFile && strcmp(name, sdState.file) == 0; }

// File timestamps on the card use the local (Pacific) clock once it is known.
static void fatDateTime(uint16_t* fdate, uint16_t* ftime, uint8_t* ms10) {
  struct tm ti;
  time_t now = time(nullptr);
  *ms10 = 0;
  if (!clockValid()) { *fdate = FS_DATE(2026, 1, 1); *ftime = FS_TIME(0, 0, 0); return; }
  localtime_r(&now, &ti);
  *fdate = FS_DATE(ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday);
  *ftime = FS_TIME(ti.tm_hour, ti.tm_min, ti.tm_sec);
}

bool sdBegin() {
  FsDateTime::setCallback(fatDateTime);
  sdSpi.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN);
  // v0.7: one attempt per call, alternating 16 MHz and 4 MHz (the slow retry the old logger needed on
  // marginal cards). With no card each failed attempt blocks for SdFat's init timeout, so retries back
  // off from 20 s to 60 s after a few misses (see sdService).
  static uint8_t attempt = 0;
  uint32_t t0 = millis();
  uint32_t mhz = (attempt++ & 1) ? 4 : SD_SPI_MHZ;
  sdState.ok = sd.begin(SdSpiConfig(SD_CS_PIN, DEDICATED_SPI, SD_SCK_MHZ(mhz), &sdSpi));
  if (!sdState.ok && attempt == 1) {   // first boot try: also try slow right away
    mhz = 4;
    attempt++;
    sdState.ok = sd.begin(SdSpiConfig(SD_CS_PIN, DEDICATED_SPI, SD_SCK_MHZ(4), &sdSpi));
  }
  Serial.printf("SD %s (%lu MHz, %lu ms)\n", sdState.ok ? "mounted" : "mount failed", (unsigned long)mhz, (unsigned long)(millis() - t0));
  if (sdState.ok) sdMissCount = 0; else if (sdMissCount < 255) sdMissCount++;
  lastTryMs = millis();
  if (sdState.ok) { refreshFree(); lastFreeMs = millis(); }
  return sdState.ok;
}

static bool ensureFile() {
  if (!sdState.ok) return false;
  char name[28];
  currentLogName(name, sizeof(name));
  if (logFile && strcmp(name, sdState.file) == 0) return true;
  if (!logFile && strcmp(name, sdState.file) == 0 && millis() - lastOpenTry < 2000) return false;
  lastOpenTry = millis();
  if (logFile) { logFile.flush(); logFile.close(); }
  strncpy(sdState.file, name, sizeof(sdState.file) - 1);
  char path[32];
  snprintf(path, sizeof(path), "/%s", name);
  if (!logFile.open(path, O_RDWR | O_CREAT | O_AT_END)) {
    sdState.writeErrors++;
    Serial.println("SD open failed");
    return false;
  }
  sdState.fileBytes = (uint32_t)logFile.fileSize();
  pendingHeader = true;
  Serial.printf("Logging to %s\n", name);
  return true;
}

static uint32_t headerCount = 0;
uint32_t sdHeaderCount() { return headerCount; }

static void writeRaw(const char* a, const char* b) {
  if (!ensureFile()) return;
  if (pendingHeader) {
    pendingHeader = false;
    char when[40];
    formatNow(when, sizeof(when));
    char hdr[96];
    int n = snprintf(hdr, sizeof(hdr), "# %s  %s\r\n", FW_VERSION, when);
    if (logFile.write(hdr, n) == (size_t)n) { sdState.fileBytes += n; sdState.sessionBytes += n; }
    headerCount++;
  }
  size_t na = strlen(a), nb = b ? strlen(b) : 0;
  bool ok = logFile.write(a, na) == na;
  if (ok && nb) ok = logFile.write(b, nb) == nb;
  if (ok) ok = logFile.write("\r\n", 2) == 2;
  if (!ok) {
    sdState.writeErrors++;
    logFile.close();
    sdState.ok = false;
    Serial.println("SD write failed");
    return;
  }
  sdState.fileBytes += na + nb + 2;
  sdState.sessionBytes += na + nb + 2;
  writesSinceSync++;
}

void sdLogLine(const char* s) { writeRaw(s, nullptr); }
void sdLogComment(const char* s) { writeRaw("# ", s); }

void sdNewSession(const char* why) {
  if (logFile) { logFile.flush(); }
  pendingHeader = true;
  if (why) sdLogComment(why);
}

static void writeStatus() {
  FsFile st;
  if (!st.open("/status.txt", O_RDWR | O_CREAT | O_TRUNC)) return;
  char when[40];
  formatNow(when, sizeof(when));
  st.printf("version=%s\r\ntime=%s\r\nuptime_s=%lu\r\nfile=%s\r\n", FW_VERSION, when,
            (unsigned long)(millis() / 1000), sdState.file[0] ? sdState.file : "-");
  st.printf("sentences=%lu\r\nbad=%lu\r\nvdm=%lu\r\nunique_mmsi=%lu\r\nmarks=%lu\r\nsd_errors=%lu\r\n",
            (unsigned long)stats.run.valid, (unsigned long)stats.run.bad, (unsigned long)stats.run.vdm,
            (unsigned long)stats.run.unique, (unsigned long)stats.marks, (unsigned long)sdState.writeErrors);
  st.close();
}

void sdService() {
  uint32_t now = millis();
  if (!sdState.ok && now - lastTryMs > (sdMissCount >= 4 ? 60000UL : (uint32_t)SD_RETRY_MS)) {
    sdBegin();
    if (sdState.ok) sdState.file[0] = 0;  // force reopen
  }
  if (!sdState.ok) return;
  if (logFile && writesSinceSync > 0 &&
      (writesSinceSync >= SYNC_EVERY_LINES || now - lastSyncMs > SYNC_EVERY_MS)) {
    logFile.flush();
    writesSinceSync = 0;
    lastSyncMs = now;
  }
  if (now - lastStatusMs > STATUS_EVERY_MS) {
    lastStatusMs = now;
    if (logFile) logFile.flush();
    writeStatus();
  }
  if (freeScan) { if (appRxBacklog() < 1024) stepFree(); return; }
  if (now - lastFreeMs > 600000 || (!sdState.freeKnown && now - lastFreeMs > 15000)) {
    lastFreeMs = now;
    refreshFree();
  }
}
