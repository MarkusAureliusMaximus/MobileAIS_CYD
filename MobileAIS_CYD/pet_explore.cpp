// PING v0.6: explorer badges, the travel diary (/diary.csv), outfits and game rewards.
// Fixed memory: PetExtra 128 B, TripRec 132 B, area bitmap 512 B. NVS writes: badges
// right away (10 s guard), the trip every 5 min, areas only when a new one is found.
#include "pet.h"
#include "config.h"
#include "stats.h"
#include "sdlog.h"
#include "survey.h"
#include "ui.h"
#include "persist.h"
#include <Preferences.h>
#include <math.h>
#include <time.h>

PetExtra petX;
TripRec trip;
static uint8_t areaBits[512];          // 4096-bit set of ~1 km areas (hashed)
static bool xDirty = false, areaDirty = false, tripDirty = false;
static uint32_t xSavedMs = 0, tripSavedMs = 0;
static TripRec pending[2];             // ended trips waiting for the SD card
static uint8_t pendingN = 0;
static uint32_t gameHourMs = 0, gameXpHour = 0;
static uint32_t lastBadMs = 0, tripBases = 0;
static double lastKm = 0;
static const uint16_t kXVer = 1, kTripVer = 1;
static const uint32_t kXMagic = 0x31584550;   // "PEX1"
static uint32_t xSeq = 0;
struct PetXSnap { PetExtra x; uint8_t areas[512]; };
extern void petRequestSd();

static bool betterXSnap(const void* a, const void* b) {
  const PetXSnap *x = (const PetXSnap*)a, *y = (const PetXSnap*)b;
  int ba = __builtin_popcount(x->x.badges), bb = __builtin_popcount(y->x.badges);
  if (ba != bb) return ba > bb;
  if (x->x.badges != y->x.badges) return x->x.badges > y->x.badges;
  if (x->x.areas != y->x.areas) return x->x.areas > y->x.areas;
  if (x->x.lifeKm != y->x.lifeKm) return x->x.lifeKm > y->x.lifeKm;
  if (x->x.lifeSpots != y->x.lifeSpots) return x->x.lifeSpots > y->x.lifeSpots;
  return x->x.trips > y->x.trips;
}

void petExploreSnap(PetExtra* x, uint8_t* areas) {
  *x = petX;
  memcpy(areas, areaBits, sizeof(areaBits));
}
void petExploreInstall(const PetExtra* x, const uint8_t* areas) {
  petX = *x;
  memcpy(areaBits, areas, sizeof(areaBits));
  xDirty = areaDirty = true;
}
static const uint32_t kGameXpPerHour = 60;

static const PetBadgeInfo kBadges[PB_COUNT] = {
  {"First Fix", "radio GPS gives a position"},
  {"Wanderer", "visit 5 different ~1 km areas"},
  {"Explorer", "visit 25 areas"},
  {"Navigator", "visit 100 areas"},
  {"Cartographer", "visit 500 areas"},
  {"Far Ear", "hear a ship 25 NM away"},
  {"Long Ear", "hear a ship 50 NM away"},
  {"Legend Ear", "hear a ship 75 NM away"},
  {"Base Collector", "5 base stations in one trip"},
  {"Road Trip", "drive 50 km in one trip"},
  {"Voyager", "500 km in total"},
  {"Night Owl", "30 min of packets 00-04 h"},
  {"Early Bird", "10 min of packets 05-06 h"},
  {"Busy Harbor", "1,000 msgs in one minute"},
  {"Crowd Pleaser", "300 ships in one trip"},
  {"Spot Hunter", "save 5 spots"},
  {"Marksman", "tap MARK 10 times"},
  {"Clean Signal", "1 h of data, no bad checksums"},
  {"Marathon", "12 h of logging in one trip"},
  {"Packet Catcher", "score 30 in Catch"},
  {"Sharp Eye", "5 right in a row in Nearest"},
  {"Here Be Dragons", "become a Sea Dragon"},
};
const PetBadgeInfo& petBadgeInfo(int b) { return kBadges[b < 0 || b >= PB_COUNT ? 0 : b]; }
int petBadgeCount() {
  int n = 0;
  for (int i = 0; i < PB_COUNT; i++) if (petX.badges & (1UL << i)) n++;
  return n;
}

// ---------------- outfits ----------------
struct OutfitRule { const char* name; uint16_t level; int8_t badge; bool hat; };
static const OutfitRule kOutfits[PO_COUNT] = {
  {"none", 0, -1, false},          {"bow tie", 3, -1, false},      {"sunglasses", 6, -1, false},
  {"VHF headset", 0, PB_FAR25, false}, {"scarf", 10, -1, false}, {"holiday hat", 12, -1, true},
  {"pirate hat", 0, PB_ROAD50, true}, {"life vest", 0, PB_MARATHON, false}, {"explorer hat", 0, PB_AREA25, true},
  {"gold antenna", 25, -1, false}, {"party hat", 0, PB_CATCH, true}, {"monocle", 0, PB_SHARP, false},
  {"crown", 0, PB_FAR75, true},
};
const char* petOutfitName(int o) { return o >= 0 && o < PO_COUNT ? kOutfits[o].name : "?"; }
bool petOutfitIsHat(int o) { return o >= 0 && o < PO_COUNT && kOutfits[o].hat; }
bool petOutfitUnlocked(int o, char* why, size_t n) {
  if (o < 0 || o >= PO_COUNT) return false;
  const OutfitRule& r = kOutfits[o];
  bool ok = r.badge >= 0 ? (petX.badges & (1UL << r.badge)) != 0 : petLevel() >= r.level;
  if (!ok && why) {
    if (r.badge >= 0) snprintf(why, n, "badge: %s", kBadges[r.badge].name);
    else snprintf(why, n, "level %u", r.level);
  }
  return ok;
}

// ---------------- persistence ----------------
static void saveX(bool force) {
  uint32_t now = millis();
  if (!xDirty && !areaDirty) return;
  if (!force && now - xSavedMs < 60UL * 1000) return;
  // no wear guard on immediate badge/outfit saves
  PetXSnap s;
  s.x = petX;
  memcpy(s.areas, areaBits, sizeof(areaBits));
  if (!persistSaveNvs("pet", "xA", "xB", kXMagic, kXVer, &xSeq, &s, sizeof(s))) {
#ifndef MOBILEAIS_HOST_MOCK
    Serial.println("PING: explorer NVS save failed");
#endif
    return;
  }
  xDirty = areaDirty = false;
  xSavedMs = now;
  petRequestSd();
}

static void tripFill() {
  trip.upSec = millis() / 1000;
  trip.km = (float)survey.odo.km;
  trip.packets = stats.run.vdm;
  trip.ships = stats.run.unique;
  trip.bases = tripBases;
  trip.spots = survey.spotsRun;
  trip.marks = stats.marks;
  trip.bestNm = (float)stats.run.maxRangeNm;
  if (trip.bestMmsi != stats.run.maxRangeMmsi) {
    trip.bestMmsi = stats.run.maxRangeMmsi;
    trip.bestName[0] = 0;
  }
  if (!trip.bestName[0] && trip.bestMmsi) {
    int vi = statsFindVessel(trip.bestMmsi);
    if (vi >= 0) strncpy(trip.bestName, stats.vessels[vi].name, sizeof(trip.bestName) - 1);
  }
  if (!trip.startEpoch && stats.runStartEpoch) trip.startEpoch = (uint32_t)stats.runStartEpoch;
  int64_t e = appEpochNow();
  if (e) trip.endEpoch = (uint32_t)e;
  trip.stage1 = pet.stage;
  trip.lv1 = petLevel();
  if (survey.fix) { trip.lat1 = (float)survey.lat; trip.lon1 = (float)survey.lon; }
}

static void saveTrip() {
  tripFill();
  Preferences p;
  p.begin("pet", false);
  p.putBytes("t", &trip, sizeof(trip));
  p.end();
  tripSavedMs = millis();
  tripDirty = false;
}

static void savePending() {
  Preferences p;
  p.begin("pet", false);
  if (pendingN) p.putBytes("tp", pending, sizeof(TripRec) * pendingN);
  else p.remove("tp");
  p.end();
}

const char* diaryCsvHeader() {
  return "trip,start_pt,end_pt,hours,km,packets,ships,base_stations,best_nm,best_mmsi,best_name,spots,marks,"
         "new_areas,badges,level_start,level_end,stage_end,from_lat,from_lon,to_lat,to_lon";
}

int diaryCsvRow(char* out, size_t n, const TripRec& t) {
  char a[24], b[24], badges[200] = "";
  localText(a, sizeof(a), t.startEpoch);
  localText(b, sizeof(b), t.endEpoch);
  size_t k = 0;
  for (int i = 0; i < PB_COUNT && k < sizeof(badges) - 24; i++)
    if (t.badges & (1UL << i)) k += snprintf(badges + k, sizeof(badges) - k, "%s%s", k ? "+" : "", kBadges[i].name);
  char nm[22];
  size_t j = 0;
  for (const char* p = t.bestName; *p && j < sizeof(nm) - 1; p++) if (*p != ',' && *p != '"') nm[j++] = *p;
  nm[j] = 0;
  while (j > 0 && nm[j - 1] == ' ') nm[--j] = 0;
  char from[32] = ",", to[32] = ",";
  if (t.lat0 || t.lon0) snprintf(from, sizeof(from), "%.5f,%.5f", t.lat0, t.lon0);
  if (t.lat1 || t.lon1) snprintf(to, sizeof(to), "%.5f,%.5f", t.lat1, t.lon1);
  return snprintf(out, n, "%u,%s,%s,%.2f,%.1f,%lu,%lu,%lu,%.1f,%lu,%s,%lu,%lu,%lu,%s,%u,%u,%s,%s,%s", t.n, a, b,
                  t.upSec / 3600.0, t.km, (unsigned long)t.packets, (unsigned long)t.ships, (unsigned long)t.bases,
                  t.bestNm, (unsigned long)t.bestMmsi, nm, (unsigned long)t.spots, (unsigned long)t.marks,
                  (unsigned long)t.areas, badges, t.lv0, t.lv1, petStageName(t.stage1), from, to);
}

static void writePending() {
  if (!pendingN || !sdState.ok) return;
  char row[400];
  uint8_t done = 0;
  for (; done < pendingN; done++) {
    diaryCsvRow(row, sizeof(row), pending[done]);
    if (!surveyAppendLine("/diary.csv", diaryCsvHeader(), row)) break;
  }
  if (!done) return;
  for (uint8_t i = done; i < pendingN; i++) pending[i - done] = pending[i];
  pendingN -= done;
  savePending();
}

void petExploreBegin() {
  PetXSnap snap;
  PersistCopy cx = persistLoadNvs("pet", "xA", "xB", nullptr, kXMagic, kXVer, &snap, sizeof(snap), betterXSnap);
  Preferences p;
  p.begin("pet", true);
  bool ok = cx.ok;
  if (ok) {
    petX = snap.x;
    memcpy(areaBits, snap.areas, sizeof(areaBits));
    xSeq = cx.seq;
  } else {
    // v0.5 / v0.7 unheadered keys, used only when A/B are missing
    ok = p.getBytes("x", &petX, sizeof(petX)) == sizeof(petX) && petX.ver == kXVer;
    if (p.getBytes("c", areaBits, sizeof(areaBits)) != sizeof(areaBits)) memset(areaBits, 0, sizeof(areaBits));
    xSeq = 0;
  }
  TripRec last;
  bool haveTrip = p.getBytes("t", &last, sizeof(last)) == sizeof(last) && last.ver == kTripVer && last.n > 0;
  size_t pl = p.getBytes("tp", pending, sizeof(pending));
  p.end();
  pendingN = (uint8_t)(pl / sizeof(TripRec));
  if (pendingN > 2) pendingN = 0;
  if (!ok) {
    memset(&petX, 0, sizeof(petX));
    memset(areaBits, 0, sizeof(areaBits));
    petX.ver = kXVer;
    xDirty = true;
  }
  if (petX.outfit >= PO_COUNT) petX.outfit = PO_NONE;
  if (haveTrip && last.packets == 0 && last.upSec < 300) haveTrip = false;  // a quick reboot, not a trip
  if (haveTrip) {   // last power-up ended without warning: its diary entry is the last checkpoint
    if (pendingN >= 2) { pending[0] = pending[1]; pendingN = 1; }
    pending[pendingN++] = last;
    savePending();
  }
  memset(&trip, 0, sizeof(trip));
  tripBases = 0;
  lastKm = 0;
  trip.ver = kTripVer;
  trip.n = ++petX.trips;
  trip.stage0 = trip.stage1 = pet.stage;
  trip.lv0 = trip.lv1 = petLevel();
  xDirty = true;
  saveX(true);
  tripDirty = true;
  tripSavedMs = millis();
}

// ---------------- badges ----------------
static void award(int b) {
  if (b < 0 || b >= PB_COUNT || (petX.badges & (1UL << b))) return;
  petX.badges |= 1UL << b;
  trip.badges |= 1UL << b;
  int64_t e = appEpochNow();
  petX.badgeEpoch[b] = (uint32_t)(e > 0 ? e : 0);
  xDirty = true;
  char msg[40];
  snprintf(msg, sizeof(msg), "Badge: %s!", kBadges[b].name);
  petReward(75, 20, msg, PM_EXCITED);
#ifndef MOBILEAIS_HOST_MOCK
  if (settings.beep) tone(SPEAKER_PIN, 2000, 90);
  Serial.printf("PING badge: %s\n", kBadges[b].name);
#endif
  saveX(true);
  saveTrip();
}

void petExploreFix(double lat, double lon) {
  award(PB_FIRSTFIX);
  if (!trip.lat0 && !trip.lon0) { trip.lat0 = (float)lat; trip.lon0 = (float)lon; }
  int32_t a = (int32_t)floor(lat * 100.0), o = (int32_t)floor(lon * 100.0);
  uint32_t h = ((uint32_t)a * 73856093u) ^ ((uint32_t)o * 19349663u);
  h ^= h >> 13;
  h *= 0x5bd1e995u;
  h ^= h >> 15;
  uint32_t bit = h & 4095;
  if (areaBits[bit >> 3] & (1 << (bit & 7))) return;
  areaBits[bit >> 3] |= 1 << (bit & 7);
  areaDirty = true;
  petX.areas++;
  trip.areas++;
  xDirty = true;
  if (petX.areas > 1 && pet.stage > PS_EGG) {
    char m[40];
    snprintf(m, sizeof(m), "New area! That's %lu", (unsigned long)petX.areas);
    petSay(m, 3000);
  }
  if (petX.areas >= 5) award(PB_AREA5);
  if (petX.areas >= 25) award(PB_AREA25);
  if (petX.areas >= 100) award(PB_AREA100);
  if (petX.areas >= 500) award(PB_AREA500);
}

void petExploreSpot(bool mark) {
  (void)mark;
  petX.lifeSpots++;
  xDirty = true;
  if (petX.lifeSpots >= 5) award(PB_SPOT5);
}

void petExploreMark() {
  petX.lifeMarks++;
  xDirty = true;
  if (petX.lifeMarks >= 10) award(PB_MARK10);
}

void petExploreBad() { lastBadMs = millis(); trip.cleanSec = 0; }

void petExploreLine(const LineInfo& info) {
  if (info.kind != LK_VDM || !info.hasHeader) return;
  if (info.newMmsi && info.msgType == 4) { tripBases++; if (tripBases >= 5) award(PB_BASE5); }
  if (info.hasRange) {
    if (info.rangeNm >= 25) award(PB_FAR25);
    if (info.rangeNm >= 50) award(PB_FAR50);
    if (info.rangeNm >= 75) award(PB_FAR75);
  }
}

void petExploreTick() {
  uint32_t now = millis();
  double km = survey.odo.km;
  if (km > lastKm) { petX.lifeKm += (float)(km - lastKm); lastKm = km; xDirty = true; }
  if (km >= 50) award(PB_ROAD50);
  if (petX.lifeKm >= 500) award(PB_VOYAGER);
  bool flowing = petLive.pktRate > 0;
  if (flowing) {
    trip.cleanSec++;
    if (trip.cleanSec >= 3600) award(PB_CLEAN);
    int64_t e = appEpochNow();
    if (e) {
      time_t t = (time_t)e;
      struct tm lt;
      localtime_r(&t, &lt);
      if (lt.tm_hour < 4) { if (++trip.nightSec >= 1800) award(PB_NIGHT); }
      else if (lt.tm_hour == 5) { if (++trip.earlySec >= 600) award(PB_EARLY); }
    }
  }
  if (stats.peakPerMinLive >= 1000) award(PB_BUSY);
  if (stats.run.unique >= 300) award(PB_CROWD);
  if (stats.run.activeSec >= 12UL * 3600) award(PB_MARATHON);
  if (pet.stage == PS_DRAGON) award(PB_DRAGON);
  if (now - tripSavedMs > 5UL * 60 * 1000) saveTrip();
  writePending();
  saveX(false);
}

void petSetOutfit(uint8_t o) {
  if (o >= PO_COUNT || !petOutfitUnlocked(o, nullptr, 0)) return;
  petX.outfit = o;
  xDirty = true;
  saveX(true);
}

// ---------------- games ----------------
uint32_t petGameXpLeft() {
  if (millis() - gameHourMs > 3600000UL) { gameHourMs = millis(); gameXpHour = 0; }
  return gameXpHour >= kGameXpPerHour ? 0 : kGameXpPerHour - gameXpHour;
}

uint32_t petGameScore(int game, int score, int streak) {
  petX.games++;
  xDirty = true;
  if (game == 0 && score > petX.bestCatch) petX.bestCatch = (uint16_t)score;
  if (game == 1 && streak > petX.bestStreak) petX.bestStreak = (uint16_t)streak;
  if (game == 0 && score >= 30) award(PB_CATCH);
  if (game == 1 && streak >= 5) award(PB_SHARP);
  uint32_t want = game == 0 ? (uint32_t)(score > 0 ? score / 2 : 0) : (uint32_t)(score > 0 ? 5 : 0);
  uint32_t left = petGameXpLeft();
  uint32_t xp = want < left ? want : left;
  gameXpHour += xp;
  petReward(xp, 6, nullptr, PM_COUNT);   // playing always cheers PING up
  return xp;
}
