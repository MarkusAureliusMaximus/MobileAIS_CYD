// ais_core: plain C++ (no Arduino) analysis shared by the live run stats,
// the SD-card run summaries and the host unit tests.
#pragma once
#include <stdint.h>
#include <stddef.h>

// .sum format version: 2 = v0.4 date rules (older .sum files are rebuilt)
static const int kSumVersion = 2;
static const int kTypeN = 28;            // AIS message types 0..27
static const double kRangeCapNm = 200.0; // farther than this = phantom/outlier, not counted
static const double kConsistNm = 5.0;    // a report only counts for range if it is within
                                         // 5 NM of that MMSI's previous report (kills
                                         // one-shot "infinite monkey" phantoms)

// Open-addressing set of MMSIs with each one's last reported position.
class MmsiSet {
 public:
  ~MmsiSet();
  bool init(int capacityPow2);
  void release();   // free the buffers (init() again before use)
  void clear();
  int insert(uint32_t m, bool* isNew);  // slot index, -1 if full
  int count() const { return n_; }
  int capacity() const { return cap_; }
  uint32_t slot(int i) const { return slots_ ? slots_[i] : 0; }
  bool hasPos(int i) const { return lat_ && !(lat_[i] != lat_[i]); }
  float lat(int i) const { return lat_[i]; }
  float lon(int i) const { return lon_[i]; }
  void setPos(int i, float la, float lo) { if (lat_) { lat_[i] = la; lon_[i] = lo; } }
 private:
  uint32_t* slots_ = nullptr;
  float *lat_ = nullptr, *lon_ = nullptr;
  int cap_ = 0, n_ = 0;
};

enum LineKind : uint8_t { LK_EMPTY, LK_BAD, LK_VDM, LK_VDO, LK_GNSS, LK_PSHI, LK_NMEA, LK_COMMENT, LK_OTHER };

struct LineInfo {
  LineKind kind;
  // VDM/VDO
  uint8_t fragCount, fragNum;
  char channel;
  bool hasHeader;
  uint8_t msgType;
  uint32_t mmsi;
  bool newMmsi;
  bool hasPos;
  double lat, lon;
  bool hasSogCog;
  uint16_t sog10, cog10;   // 0.1 kn, 0.1 deg (1023 / 3600 = not available)
  bool hasRange, rangeRejected, rangeUnconfirmed;
  double rangeNm;
  char name[21];
  // GNSS
  bool hasTime, hasDate;
  int year, month, day, hour, minute, second;
  bool hasFix;
  double fixLat, fixLon;
  int sats;
  // hasDate/year..second above = a TRUSTED UTC date+time from this line, already
  // rollover-corrected: radio GPS (only with a position fix) or AIS base stations.
  uint8_t dateSrc;         // 1 = radio GPS, 2 = AIS base stations (type 4/11)
  uint16_t rolloverWeeks;  // weeks added to the radio's GPS date (multiple of 1024), 0 = none
};

struct RunSummary {
  uint64_t bytes;
  uint32_t lines, valid, bad, other;
  uint32_t vdm, vdo, msgs, chanA, chanB;
  uint32_t types[kTypeN];
  uint32_t sessions, marks, unique;
  // time (time-of-day from ZDA/RMC, or PSHI if there is no ZDA/RMC at all)
  bool haveTod, todFromGnss;
  int32_t lastTod;
  uint32_t dayRolls, activeSec;
  int64_t firstEpoch, lastEpoch;  // UTC, only from sentences with a real date; 0 = none
  int64_t curMinKey;
  uint32_t curMinCount, peakPerMin, minutesWithData;
  // own position (radio GGA/RMC, else own-ship VDO)
  bool ownValid;
  uint8_t ownSrc;  // 1 = GGA/RMC, 2 = VDO
  double ownLat, ownLon;
  uint32_t ownFixes;
  // range from cheap position decode
  uint32_t posReports, rangeRejected, rangeUnconfirmed;
  double maxRangeNm, lastRangeNm;
  uint32_t maxRangeMmsi, lastRangeMmsi;
  // trusted date (v0.4)
  uint8_t dateSrc;            // source of the last trusted date: 0 none, 1 radio GPS, 2 AIS base stations
  uint16_t rolloverWeeks;     // GPS week-rollover correction seen (weeks), 0 = none
  uint32_t gnssDatesNoFix;    // ZDA/RMC dates ignored because the radio had no position fix
  uint32_t bsDates;           // base-station times confirmed by a second station
  uint32_t gpsDateMismatch;   // GPS dates ignored because base stations disagreed by > 1 day
  bool fixSeen, gnssDateEver;
  int64_t lastFixMono, lastGnssDateMono, lastBsMono, lastBsEpoch;  // -1 = never
  uint32_t bsMmsi[4];
  int64_t bsEpoch[4];
  uint8_t bsNext;
};

void summaryInit(RunSummary& s);
// Feed one line (no CR/LF). set may be null. out may be null.
void summaryFeed(RunSummary& s, MmsiSet* set, const char* line, LineInfo* out);
uint32_t summaryPeak(const RunSummary& s);       // includes the minute in progress
double summaryAvgPerMin(const RunSummary& s);    // AIS sentences per active minute

// .sum file text format (key=value lines). Writer calls emit() per line.
typedef void (*EmitFn)(void* ctx, const char* line);
void summaryWrite(const RunSummary& s, const MmsiSet* set, const char* fileName, uint64_t covered,
                  EmitFn emit, void* ctx);
// Parse one .sum line. Returns false for unknown keys (ignored).
bool summaryParseLine(RunSummary& s, MmsiSet* set, const char* line, uint64_t* covered,
                      char* fileName, size_t fileNameLen);

const char* aisTypeName(int t);
double rangeNmBetween(double lat1, double lon1, double lat2, double lon2);
int64_t epochFromUtc(int y, int mo, int d, int h, int mi, int s);

// ---- GPS week-number rollover ----
// GPS dates count weeks in 10 bits, so receivers with old firmware report a date
// 1024 weeks (7168 days, ~19.6 years) too early. Any date before the floor gets
// +1024 weeks until it is >= the floor. Default floor = firmware build date - 365 days
// (so replaying older logs still works); valid for ~18 years after the build.
int32_t daysFromCivil(int y, int m, int d);
void civilFromDays(int32_t z, int& y, int& m, int& d);
void aisSetDateFloor(int y, int m, int d);
int32_t aisDateFloorDays();
int gpsRolloverCorrect(int& y, int& m, int& d);  // returns weeks added (0, 1024, 2048, ...)
