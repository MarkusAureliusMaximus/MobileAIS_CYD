#include "logs.h"
#include "config.h"
#include "sdlog.h"
#include <SdFat.h>

extern int appRxBacklog();  // bytes waiting in the AIS UART buffer

static LogEntry entries[kMaxLogs];
static int entryN = 0;
static bool refreshWanted = true;
static uint32_t lastListMs = 0;
static const uint32_t kRelistMs = 60000;
static const int kBacklogPause = 2048;   // stop background reads while the UART backs up
static const uint32_t kSliceUs = 3000;   // at most ~3 ms of SD reading per loop()
static const uint32_t kCheckpointBytes = 2UL * 1024 * 1024;

// scan job
static bool jobActive = false;
static int jobIdx = -1;
static FsFile jobFile;
static RunSummary jobSum;
static MmsiSet jobSet;
static bool jobSetReady = false;
static uint32_t jobIdleSinceMs = 0;   // v0.7: the 24 KB set is freed after 30 s with no job
static uint32_t jobPos = 0, jobTarget = 0, jobLineEnd = 0, jobSinceCkpt = 0;
static char jobLine[256];
static int jobLineLen = 0;
static bool jobLineOverflow = false;
static char scanStatus[48] = "idle";

bool logsValidName(const char* n) {
  size_t l = strlen(n);
  if (l < 5 || l > 40) return false;
  for (size_t i = 0; i < l; i++) {
    char c = n[i];
    if (!(isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.')) return false;
  }
  if (strcasecmp(n + l - 4, ".txt") != 0) return false;
  return strcasecmp(n, "status.txt") != 0;
}

static void sumPath(const char* name, char* out, size_t n) {
  char base[44];
  strncpy(base, name, sizeof(base) - 1);
  base[sizeof(base) - 1] = 0;
  char* dot = strrchr(base, '.');
  if (dot) *dot = 0;
  snprintf(out, n, "/sums/%s.sum", base);
}

int logsCount() { return entryN; }
const LogEntry& logsAt(int i) { return entries[constrain(i, 0, kMaxLogs - 1)]; }
int logsFind(const char* name) {
  for (int i = 0; i < entryN; i++) if (strcmp(entries[i].name, name) == 0) return i;
  return -1;
}
void logsRequestRefresh() { refreshWanted = true; }
int logsScanningIndex() { return jobActive ? jobIdx : -1; }
int logsScanPercent() {
  if (!jobActive || jobTarget == 0) return 0;
  return (int)((uint64_t)jobPos * 100 / jobTarget);
}
const char* logsScanStatus() { return scanStatus; }

void logsDateText(const LogEntry& e, char* out, size_t n) {
  int y, m, d;
  if (sscanf(e.name, "ais_%4d%2d%2d", &y, &m, &d) == 3) { snprintf(out, n, "%04d-%02d-%02d", y, m, d); return; }
  if (e.fdate) { snprintf(out, n, "%04d-%02d-%02d", FS_YEAR(e.fdate), FS_MONTH(e.fdate), FS_DAY(e.fdate)); return; }
  snprintf(out, n, "----------");
}

// read a .sum line by line; set may be null (headline only)
static bool readSum(const char* name, RunSummary& s, MmsiSet* set, uint32_t* covered) {
  SdFat* fs = sdFs();
  if (!fs) return false;
  char path[56];
  sumPath(name, path, sizeof(path));
  FsFile f;
  if (!f.open(path, O_RDONLY)) return false;
  summaryInit(s);
  uint64_t cov = 0;
  char line[240];
  bool ended = false, versionOk = false;
  while (f.available()) {
    int n = f.fgets(line, sizeof(line));
    if (n <= 0) break;
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    if (!set && strncmp(line, "m=", 2) == 0) continue;  // skip the MMSI list for headlines
    if (strcmp(line, "end=1") == 0) { ended = true; break; }
    if (strncmp(line, "v=", 2) == 0) { versionOk = atoi(line + 2) == kSumVersion; continue; }
    summaryParseLine(s, set, line, &cov, nullptr, 0);
  }
  f.close();
  if (!ended || !versionOk) return false;  // partial write (power cut) or older format - rescan
  if (covered) *covered = (uint32_t)cov;
  return true;
}

static void fillHeadline(LogEntry& e, const RunSummary& s) {
  e.valid = s.valid; e.bad = s.bad; e.vdm = s.vdm; e.unique = s.unique;
  e.sessions = s.sessions; e.marks = s.marks; e.activeSec = s.activeSec;
  e.peak = summaryPeak(s); e.maxRange = (float)s.maxRangeNm;
}

struct SumWriter { FsFile* f; };
static void emitSum(void* ctx, const char* line) {
  FsFile* f = ((SumWriter*)ctx)->f;
  f->write(line, strlen(line));
  f->write("\n", 1);
}

static bool writeSum(const char* name, uint32_t covered) {
  SdFat* fs = sdFs();
  if (!fs) return false;
  if (!fs->exists("/sums")) fs->mkdir("/sums");
  char path[56], tmp[60];
  sumPath(name, path, sizeof(path));
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  FsFile f;
  if (!f.open(tmp, O_RDWR | O_CREAT | O_TRUNC)) return false;
  SumWriter w = {&f};
  summaryWrite(jobSum, &jobSet, name, covered, emitSum, &w);
  f.close();
  fs->remove(path);
  return fs->rename(tmp, path);  // old .sum stays valid until the new one is complete
}

static void listCard() {
  SdFat* fs = sdFs();
  lastListMs = millis();
  refreshWanted = false;
  if (!fs) { entryN = 0; return; }
  sdFlushNow();  // so today's file shows its real size
  static LogEntry old[kMaxLogs];  // static: keep 5 KB off the loop stack
  int oldN = entryN;
  memcpy(old, entries, sizeof(LogEntry) * oldN);
  entryN = 0;
  FsFile root, f;
  if (!root.open("/")) return;
  char nm[48];
  while (entryN < kMaxLogs && f.openNext(&root, O_RDONLY)) {
    if (!f.isDir()) {
      f.getName(nm, sizeof(nm));
      if (logsValidName(nm)) {
        LogEntry& e = entries[entryN];
        memset(&e, 0, sizeof(e));
        strncpy(e.name, nm, sizeof(e.name) - 1);
        e.size = (uint32_t)f.fileSize();
        f.getModifyDateTime(&e.fdate, &e.ftime);
        for (int i = 0; i < oldN; i++)
          if (strcmp(old[i].name, e.name) == 0) {
            uint32_t sz = e.size;
            uint16_t fd = e.fdate, ft = e.ftime;
            e = old[i];
            e.size = sz; e.fdate = fd; e.ftime = ft;
          }
        entryN++;
      }
    }
    f.close();
  }
  root.close();
  // newest first (names sort by date for ais_YYYYMMDD.txt)
  for (int i = 1; i < entryN; i++) {
    LogEntry x = entries[i];
    int j = i - 1;
    while (j >= 0 && strcmp(entries[j].name, x.name) < 0) { entries[j + 1] = entries[j]; j--; }
    entries[j + 1] = x;
  }
  // (listCard only runs while no scan job is active, so job indexes stay valid)
}

static void startJob(int idx) {
  LogEntry& e = entries[idx];
  if (!jobSetReady) jobSetReady = jobSet.init(2048);
  if (!jobSetReady) return;
  jobSet.clear();
  uint32_t cov = 0;
  if (!(e.covered > 0 && readSum(e.name, jobSum, &jobSet, &cov) && cov <= e.size)) {
    summaryInit(jobSum);
    jobSet.clear();
    cov = 0;
  }
  if (sdIsCurrentFile(e.name)) sdFlushNow();
  char path[48];
  snprintf(path, sizeof(path), "/%s", e.name);
  if (!jobFile.open(path, O_RDONLY)) return;
  jobTarget = (uint32_t)jobFile.fileSize();
  if (!jobFile.seekSet(cov)) { jobFile.close(); return; }
  jobPos = jobLineEnd = cov;
  jobSinceCkpt = 0;
  jobLineLen = 0;
  jobLineOverflow = false;
  jobIdx = idx;
  jobActive = true;
  snprintf(scanStatus, sizeof(scanStatus), "scanning %s", e.name);
}

static void finishJob(bool complete) {
  if (jobFile.isOpen()) jobFile.close();
  if (jobIdx >= 0 && jobIdx < entryN) {
    LogEntry& e = entries[jobIdx];
    if (writeSum(e.name, jobLineEnd)) {
      e.covered = jobLineEnd;
      e.hasSum = true;
      e.sumLoaded = true;
      fillHeadline(e, jobSum);
    }
  }
  if (complete) { jobActive = false; jobIdx = -1; jobIdleSinceMs = millis(); snprintf(scanStatus, sizeof(scanStatus), "idle"); }
}

static void stepJob() {
  uint32_t t0 = micros();
  uint8_t buf[512];
  while (micros() - t0 < kSliceUs) {
    if (appRxBacklog() > kBacklogPause) return;
    if (jobPos >= jobTarget) { finishJob(true); return; }
    uint32_t want = jobTarget - jobPos;
    if (want > sizeof(buf)) want = sizeof(buf);
    int n = jobFile.read(buf, want);
    if (n <= 0) { finishJob(true); return; }
    for (int i = 0; i < n; i++) {
      char c = (char)buf[i];
      jobPos++;
      if (c == '\r') continue;
      if (c != '\n') {
        if (jobLineLen < (int)sizeof(jobLine) - 1) jobLine[jobLineLen++] = c;
        else jobLineOverflow = true;
        continue;
      }
      jobLine[jobLineLen] = 0;
      if (!jobLineOverflow) summaryFeed(jobSum, &jobSet, jobLine, nullptr);
      jobLineLen = 0;
      jobLineOverflow = false;
      jobLineEnd = jobPos;  // resume point = just after a complete line
    }
    jobSinceCkpt += n;
    if (jobSinceCkpt >= kCheckpointBytes) {  // survive a power cut on big files
      jobSinceCkpt = 0;
      if (jobIdx >= 0) {
        LogEntry& e = entries[jobIdx];
        if (writeSum(e.name, jobLineEnd)) { e.covered = jobLineEnd; e.hasSum = true; fillHeadline(e, jobSum); }
      }
      return;
    }
  }
}

void logsBegin() { refreshWanted = true; }

void logsService() {
  if (!sdState.ok) {
    if (jobActive) { if (jobFile.isOpen()) jobFile.close(); jobActive = false; jobIdx = -1; }
    if (jobSetReady) { jobSet.release(); jobSetReady = false; }
    entryN = 0;
    return;
  }
  if (appRxBacklog() > kBacklogPause) return;
  if (jobActive) { stepJob(); return; }
  if (jobSetReady && millis() - jobIdleSinceMs > 30000) { jobSet.release(); jobSetReady = false; }   // give PET/MAP the heap back
  if (refreshWanted || millis() - lastListMs > kRelistMs) { listCard(); return; }
  // load one missing headline per call
  for (int i = 0; i < entryN; i++) {
    LogEntry& e = entries[i];
    if (e.sumLoaded) continue;
    RunSummary s;
    uint32_t cov = 0;
    e.sumLoaded = true;
    if (readSum(e.name, s, nullptr, &cov)) { e.hasSum = true; e.covered = cov; fillHeadline(e, s); }
    return;
  }
  // then extend one stale summary (oldest file first, today's file last)
  for (int i = entryN - 1; i >= 0; i--) {
    LogEntry& e = entries[i];
    bool current = sdIsCurrentFile(e.name);
    // today's file grows all the time: catch up when it's 64 KB+ behind
    uint32_t slack = current ? 65536 : 0;
    if (e.size > e.covered + slack) { startJob(i); return; }
  }
}

bool logsLoadSummary(const char* name, RunSummary& s, uint32_t* covered) {
  if (jobActive && jobIdx >= 0 && strcmp(entries[jobIdx].name, name) == 0) {
    s = jobSum;  // in progress: show what we have so far
    if (covered) *covered = jobLineEnd;
    return true;
  }
  return readSum(name, s, nullptr, covered);
}

int logsReadRaw(const char* name, uint32_t offset, char* buf, int n, uint32_t* fileSize) {
  SdFat* fs = sdFs();
  if (!fs || !logsValidName(name)) return -1;
  if (sdIsCurrentFile(name)) sdFlushNow();
  char path[48];
  snprintf(path, sizeof(path), "/%s", name);
  FsFile f;
  if (!f.open(path, O_RDONLY)) return -1;
  uint32_t sz = (uint32_t)f.fileSize();
  if (fileSize) *fileSize = sz;
  if (offset > sz) offset = sz;
  f.seekSet(offset);
  int got = f.read(buf, n);
  f.close();
  return got;
}

bool logsStream(const char* name, size_t (*writeFn)(const uint8_t*, size_t, void*), void* ctx,
                void (*pump)()) {
  SdFat* fs = sdFs();
  if (!fs || !logsValidName(name)) return false;
  if (sdIsCurrentFile(name)) sdFlushNow();
  char path[48];
  snprintf(path, sizeof(path), "/%s", name);
  FsFile f;
  if (!f.open(path, O_RDONLY)) return false;
  uint8_t buf[1460];
  bool ok = true;
  while (true) {
    int n = f.read(buf, sizeof(buf));
    if (n <= 0) break;
    if (writeFn(buf, (size_t)n, ctx) != (size_t)n) { ok = false; break; }
    if (pump) pump();  // keep logging while we send
  }
  f.close();
  return ok;
}
