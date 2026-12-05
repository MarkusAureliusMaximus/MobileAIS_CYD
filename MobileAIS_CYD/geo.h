// geo: plain C++ (no Arduino) survey math shared by the board and the host tests.
// Coverage (polar, around the current area), decimated track, spot accumulation,
// best-spot ranking/merging, and the GPX / CSV text formats.
// Every structure here has a FIXED size; the budgets are listed in README.md.
#pragma once
#include <stdint.h>
#include <stddef.h>

static const int kSectors = 36;              // 10 degree bearing sectors
static const int kRangeBins = 8;             // range rings for the heat view
static const float kBinEdgeNm[kRangeBins] = {2, 5, 10, 15, 20, 30, 45, 1e9f};
static const int kTrackPts = 256;            // on-screen track (whole trip, decimated)
static const int kMaxSpots = 16;             // best spots kept in NVS
static const double kAreaResetNm = 1.0;      // coverage restarts when you move this far
static const double kSpotRadiusNm = 0.3;     // a spot is "here" within this radius
static const uint32_t kSpotQualifySec = 180; // stationary this long = an automatic spot
static const uint32_t kSpotShipsWindowSec = 900;  // "ships in the first 15 min" (fair score)

double bearingDeg(double lat1, double lon1, double lat2, double lon2);   // 0..360 true
const char* compass8(double deg);                                        // "N", "NE", ...
// equirectangular offset of (lat,lon) from origin, nautical miles (east, north)
void offsetNm(double lat0, double lon0, double lat, double lon, float& eNm, float& nNm);
double distM(double lat1, double lon1, double lat2, double lon2);

// ---- coverage: what was heard from here, by bearing (664 bytes) ----
struct Coverage {
  float anchorLat, anchorLon;
  bool valid;
  uint16_t maxR10[kSectors];             // best confirmed range per sector, 0.1 NM
  uint16_t hits[kSectors][kRangeBins];   // position reports per sector and range ring (saturating)
  uint32_t total;
};
void coverageReset(Coverage& c, double lat, double lon);
void coverageAdd(Coverage& c, double ownLat, double ownLon, double lat, double lon, double rangeNm);
float coverageMaxNm(const Coverage& c, int* sector);
int coverageSectorsHeard(const Coverage& c);

// ---- on-screen track: the whole trip in 256 points (2 KB). When full, every
// second point is dropped and the spacing doubles, so the shape is kept.
struct TrackPt { float lat, lon; };
struct Track {
  TrackPt pts[kTrackPts];
  uint16_t n;
  float minStepM;      // current spacing (starts at 30 m)
};
void trackInit(Track& t);
bool trackAdd(Track& t, double lat, double lon);   // true if stored

// ---- odometer with a GPS-jitter filter ----
struct Odometer { double lat, lon; bool have; double km; uint32_t lastMs; };
void odoInit(Odometer& o);
void odoAdd(Odometer& o, double lat, double lon, uint32_t nowMs);

// ---- a spot: where the logger stayed (automatic) or a MARK ----
enum SpotKind : uint8_t { SK_AUTO = 1, SK_MARK = 2 };
struct SpotAcc {               // the visit in progress (~150 bytes)
  bool active;                 // accumulating at an anchor
  bool qualified;              // long enough (or a MARK) to be saved
  uint8_t kind;
  uint16_t id;
  bool hasPos;
  double sumLat, sumLon; uint32_t nPos;   // mean position of the fixes
  double anchorLat, anchorLon;
  uint32_t startMs, lastMs;
  int64_t startEpoch, endEpoch;           // UTC, 0 = clock not set
  uint32_t msgs, ships, ships15, bases, bad;
  float maxNm; uint32_t maxMmsi;
  uint16_t secMax10[kSectors];            // per-sector best range, 0.1 NM
};
void spotStart(SpotAcc& s, uint8_t kind, uint16_t id, bool hasPos, double lat, double lon, uint32_t nowMs, int64_t epoch);
void spotFix(SpotAcc& s, double lat, double lon);
void spotPacket(SpotAcc& s, bool newShipHere, uint32_t nowMs);
void spotRange(SpotAcc& s, double bearing, double nm, uint32_t mmsi);
uint32_t spotMinutes(const SpotAcc& s);
float spotAvgPerMin(const SpotAcc& s);
double spotLat(const SpotAcc& s);
double spotLon(const SpotAcc& s);

struct SpotRec {               // a saved best spot (72 bytes, 16 of them in NVS)
  uint16_t id;
  uint8_t kind, visits;
  float lat, lon;
  uint32_t firstEpoch, lastEpoch;
  uint32_t minutes;            // total time there, all visits
  uint16_t ships;              // most ships heard in one visit
  uint16_t ships15;            // most ships in the first 15 min of a visit
  uint16_t mpm;                // best average msgs/min of a visit
  uint16_t bestR10;            // best confirmed range, 0.1 NM
  uint16_t bases;              // most base stations in a visit
  uint16_t sectors;            // most bearing sectors heard
  uint32_t bestMmsi;
  uint8_t outline[kSectors];   // per-sector best range, 0.5 NM steps, 255 = 127.5 NM+
};
struct SpotBook { uint16_t ver, n, nextId, pad; SpotRec s[kMaxSpots]; };
// score = 2 x best range NM + ships in the first 15 min + avg msgs/min / 10
float spotScore(const SpotRec& r);
void spotToRec(const SpotAcc& a, SpotRec& r);
// merge into the book (same place within kSpotRadiusNm), or insert/replace the weakest.
// Returns the index in the book, or -1 if it was weaker than all 16 saved spots.
int spotBookAdd(SpotBook& b, const SpotRec& r, bool* merged);
// sorted indexes into b.s: mode 0 score, 1 range, 2 ships, 3 rate, 4 newest
int spotBookSorted(const SpotBook& b, int mode, uint8_t* out);
int spotBookNearest(const SpotBook& b, double lat, double lon, double* nm, double* brg);

// ---- text formats ----
// GPX 1.1. The file always ends with gpxTrailer(); new points are written over it.
const char* gpxTrailer();      // "</trkseg>\n</trk>\n</gpx>\n"
size_t gpxTrailerLen();
const char* gpxSegBreak();     // "</trkseg>\n<trkseg>\n"
int gpxHeader(char* out, size_t n, const char* creator, const char* dateText);
int gpxPoint(char* out, size_t n, double lat, double lon, int64_t epochUtc, int sats, uint32_t mpm,
             uint32_t ships, float maxNm);
// repair after a power cut: given the last bytes of the file (tail, which starts at
// file offset tailOffset), return where to cut so a trailer can be appended, or -1 if
// the file already ends with a trailer, or -2 if no point/segment marker was found.
int64_t gpxRepairCut(const char* tail, size_t tailLen, uint64_t tailOffset);
// spots.gpx (best spots as waypoints): header, one <wpt> per spot, footer
int gpxWptHeader(char* out, size_t n, const char* creator);
int gpxWpt(char* out, size_t n, int rank, const SpotRec& r);
const char* gpxWptFooter();
void utcIso(char* out, size_t n, int64_t epoch);     // 2026-11-23T16:53:42Z
const char* spotsCsvHeader();
int spotsCsvRow(char* out, size_t n, const SpotAcc& s, const char* startLocal, const char* endLocal);
