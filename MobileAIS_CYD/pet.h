// PING, the AIS pet: a small creature that lives on the received AIS data.
// All work is cheap and non-blocking: petOnLine() is a few counters per sentence,
// petService() runs its logic once a second. XP is saved at most every 60 s;
// level-up, evolve, badge and outfit saves happen immediately. A/B NVS slots + CRC + SD mirror.
#pragma once
#include <Arduino.h>
#include "ais_core.h"

enum PetStage : uint8_t { PS_EGG, PS_HATCH, PS_PUP, PS_DECK, PS_CAPT, PS_DRAGON, PS_COUNT };
enum PetMood : uint8_t {
  PM_CONTENT, PM_HAPPY, PM_EATING, PM_EXCITED, PM_WHOA, PM_LEVELUP, PM_EVOLVE, PM_GIGGLE,
  PM_HUNGRY, PM_BORED, PM_SLEEPY, PM_SLEEP, PM_SICK, PM_GRUMPY, PM_COUNT
};

struct PetSave {        // persisted in NVS "pet" keys sA/sB (legacy key "s" is still read)
  uint16_t ver;
  uint8_t stage;
  uint8_t food, joy, energy;   // 0..100
  char name[12];
  uint32_t xp;
  uint32_t lifePackets;  // valid AIS sentences it has "eaten"
  uint32_t lifeShips;    // new MMSIs met (counted per power-up run)
  uint32_t lifeBase;     // base-station reports heard
  uint32_t ageMin;       // minutes alive (powered on)
  float bestRangeNm;     // lifetime best confirmed range
};

struct PetLive {
  PetMood mood;
  bool asleep;
  uint32_t lastPacketMs, lastDataMs;
  uint16_t pktThisSec, pktRate;      // packets in the last full second
  uint16_t badWindow[6];             // bad checksums per 10 s, last minute
  uint8_t badIdx;
  PetMood eventMood;
  uint32_t eventUntil;
  uint32_t snackUntil;               // eating animation bursts while data flows
  char bubble[40];
  uint32_t bubbleUntil;
  uint32_t nextQuipMs;
  uint32_t lastSaveMs;
  bool dirty;
  int forceMood;                     // -1 = live (screenshot previews set this)
};

extern PetSave pet;
extern PetLive petLive;

void petBegin();
void petOnLine(const LineInfo& info);  // every valid sentence (after statsFeed)
void petOnBad();                       // bad checksum
void petService();                     // call from loop(); does real work at 1 Hz
void petTapped();                      // user tapped the creature
void petSetName(const char* name);
uint16_t petLevel();
uint32_t petXpForLevel(uint16_t lv);   // total XP needed to reach level lv
const char* petStageName(uint8_t stage);
const char* petMoodName(uint8_t mood);
float petStageProgress();              // 0..1 towards the next stage
void petSay(const char* msg, uint32_t ms = 4000);
void petMoodLine(char* out, size_t n);
void petStatusText(char* out, size_t n);
void petReward(uint32_t xp, int joy, const char* msg, PetMood mood);   // badges, games

// ---------------- v0.6: explorer badges, travel diary, outfits, mini-games ----------------
enum PetBadge : uint8_t {
  PB_FIRSTFIX, PB_AREA5, PB_AREA25, PB_AREA100, PB_AREA500, PB_FAR25, PB_FAR50, PB_FAR75, PB_BASE5,
  PB_ROAD50, PB_VOYAGER, PB_NIGHT, PB_EARLY, PB_BUSY, PB_CROWD, PB_SPOT5, PB_MARK10, PB_CLEAN,
  PB_MARATHON, PB_CATCH, PB_SHARP, PB_DRAGON, PB_COUNT
};
struct PetBadgeInfo { const char* name; const char* how; };
const PetBadgeInfo& petBadgeInfo(int b);
int petBadgeCount();

enum PetOutfit : uint8_t {
  PO_NONE, PO_BOWTIE, PO_SHADES, PO_HEADSET, PO_SCARF, PO_HOLIDAY, PO_PIRATE, PO_VEST, PO_EXPLORER,
  PO_GOLDANT, PO_PARTY, PO_MONOCLE, PO_CROWN, PO_COUNT
};
const char* petOutfitName(int o);
bool petOutfitUnlocked(int o, char* why, size_t n);   // why = how to unlock (when locked)
bool petOutfitIsHat(int o);                           // replaces the stage's own hat
void petSetOutfit(uint8_t o);

struct PetExtra {                // NVS "pet" xA/xB (legacy "x"); v0.5 pets carry over
  uint16_t ver;
  uint8_t outfit, pad;
  uint32_t badges;               // bit per PetBadge
  uint32_t areas;                // distinct ~1 km areas visited (lifetime)
  float lifeKm;
  uint32_t lifeMarks, lifeSpots, games;
  uint16_t bestCatch, bestStreak;
  uint16_t trips, pad2;
  uint32_t badgeEpoch[PB_COUNT]; // when each badge was earned (UTC, 0 = clock unknown)
};
struct TripRec {                 // one diary entry (a power-up to power-off trip)
  uint16_t ver, n;
  uint32_t startEpoch, endEpoch, upSec;
  float km;
  uint32_t packets, ships, bases, spots, marks, areas;
  float bestNm;
  uint32_t bestMmsi;
  char bestName[21];
  uint8_t stage0, stage1, pad;
  uint16_t lv0, lv1;
  uint32_t badges;               // badges earned on this trip
  float lat0, lon0, lat1, lon1;  // 0,0 = no fix
  uint32_t nightSec, earlySec, cleanSec;
};
extern PetExtra petX;
extern TripRec trip;
void petAfterSd();                // after sdBegin(): adopt a newer SD mirror, write one if needed
void petExploreBegin();          // from petBegin()
void petExploreLine(const LineInfo& info);
void petExploreBad();
void petExploreTick();           // 1 Hz, from petService()
void petExploreFix(double lat, double lon);
void petExploreSpot(bool mark);  // a visit was saved
void petExploreMark();           // MARK tapped
const char* diaryCsvHeader();
int diaryCsvRow(char* out, size_t n, const TripRec& t);
// mini-games: game 0 = catch the packets, 1 = nearest ship. XP is capped per hour.
uint32_t petGameScore(int game, int score, int streak);   // returns XP given
uint32_t petGameXpLeft();
