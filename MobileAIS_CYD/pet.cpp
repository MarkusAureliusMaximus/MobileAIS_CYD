#include "pet.h"
extern int appRxBacklog();  // bytes waiting in the AIS UART buffer
#include "config.h"
#include "ui.h"
#include "stats.h"
#include "sdlog.h"
#include "persist.h"
#include <Preferences.h>
#include <time.h>

PetSave pet;
PetLive petLive;

static const uint16_t kPetVer = 1;
static const uint32_t kSaveEveryMs = 60UL * 1000;   // XP / stats: at most once a minute
static const uint32_t kPetMagic = 0x31544550;       // "PET1"
static const uint32_t kSdMagic  = 0x474E4950;       // "PING"
static uint32_t petSeq = 0, sdSeq = 0, lastSdMs = 0;
static bool petNeedSd = false;
static const char* kSdA = "/pingA.bin";
static const char* kSdB = "/pingB.bin";

struct PingSd {   // one SD file holds both halves so they stay in step
  PetSave pet;
  PetExtra x;
  uint8_t areas[512];
};

static bool betterPet(const void* a, const void* b) {
  const PetSave *x = (const PetSave*)a, *y = (const PetSave*)b;
  if (x->xp != y->xp) return x->xp > y->xp;
  if (x->lifePackets != y->lifePackets) return x->lifePackets > y->lifePackets;
  if (x->lifeShips != y->lifeShips) return x->lifeShips > y->lifeShips;
  if (x->lifeBase != y->lifeBase) return x->lifeBase > y->lifeBase;
  return x->ageMin > y->ageMin;
}
static bool betterExtra(const PetExtra* a, const PetExtra* b) {
  int ba = __builtin_popcount(a->badges), bb = __builtin_popcount(b->badges);
  if (ba != bb) return ba > bb;
  if (a->badges != b->badges) return a->badges > b->badges;
  if (a->areas != b->areas) return a->areas > b->areas;
  if (a->lifeKm != b->lifeKm) return a->lifeKm > b->lifeKm;
  if (a->lifeSpots != b->lifeSpots) return a->lifeSpots > b->lifeSpots;
  return a->trips > b->trips;
}
static bool betterSnap(const void* a, const void* b) {
  const PingSd *x = (const PingSd*)a, *y = (const PingSd*)b;
  if (betterPet(&x->pet, &y->pet)) return true;
  if (betterPet(&y->pet, &x->pet)) return false;
  return betterExtra(&x->x, &y->x);
}

void petExploreSnap(PetExtra* x, uint8_t* areas);      // pet_explore.cpp
void petExploreInstall(const PetExtra* x, const uint8_t* areas);

void petRequestSd() { petNeedSd = true; }

static void flushSd(bool force) {
  if (!sdFs()) return;
  if (!force && !petNeedSd) return;
  if (!force && lastSdMs && millis() - lastSdMs < kSaveEveryMs) return;
  if (appRxBacklog() > 2048) return;
  PingSd s;
  s.pet = pet;
  petExploreSnap(&s.x, s.areas);
  if (persistSaveSd(kSdA, kSdB, kSdMagic, 1, &sdSeq, &s, sizeof(s))) {
    petNeedSd = false;
    lastSdMs = millis();
  }
}

// lifetime packets / ships needed to reach each stage
static const uint32_t kStagePkts[PS_COUNT] = {0, 1000, 50000, 300000, 2000000, 10000000};
static const uint32_t kStageShips[PS_COUNT] = {0, 0, 50, 200, 800, 2500};
static const char* kStageNames[PS_COUNT] = {"Egg", "Hatchling", "Buoy Pup", "Deckhand", "Captain", "Sea Dragon"};
static const char* kMoodNames[PM_COUNT] = {"content", "happy", "eating", "excited", "WHOA", "level up!",
                                           "evolving!", "giggly", "hungry", "bored", "sleepy", "asleep",
                                           "sick", "grumpy"};

const char* petStageName(uint8_t s) { return s < PS_COUNT ? kStageNames[s] : "?"; }
const char* petMoodName(uint8_t m) { return m < PM_COUNT ? kMoodNames[m] : "?"; }

uint32_t petXpForLevel(uint16_t lv) { return lv <= 1 ? 0 : 40UL * (lv - 1) * (lv - 1); }
uint16_t petLevel() {
  uint16_t lv = 1;
  while (lv < 999 && pet.xp >= petXpForLevel(lv + 1)) lv++;
  return lv;
}

float petStageProgress() {
  if (pet.stage + 1 >= PS_COUNT) return 1.0f;
  uint32_t np = kStagePkts[pet.stage + 1], ns = kStageShips[pet.stage + 1];
  float a = np ? (float)pet.lifePackets / np : 1, b = ns ? (float)pet.lifeShips / ns : 1;
  float p = a < b ? a : b;
  return p > 1 ? 1 : p;
}

static void save(bool now) {
  if (!petLive.dirty) return;
  if (!now && millis() - petLive.lastSaveMs < kSaveEveryMs) return;
  // no wear guard on immediate saves: a level-up must hit the flash now
  if (!persistSaveNvs("pet", "sA", "sB", kPetMagic, kPetVer, &petSeq, &pet, sizeof(pet))) {
#ifndef MOBILEAIS_HOST_MOCK
    Serial.println("PING: NVS save failed");
#endif
    return;   // keep dirty and try again later
  }
  petLive.lastSaveMs = millis();
  petLive.dirty = false;
  petNeedSd = true;
  flushSd(now);   // immediate events also update the SD mirror
}

void petSay(const char* msg, uint32_t ms) {
  strncpy(petLive.bubble, msg, sizeof(petLive.bubble) - 1);
  petLive.bubble[sizeof(petLive.bubble) - 1] = 0;
  petLive.bubbleUntil = millis() + ms;
  petLive.nextQuipMs = millis() + 40000 + (esp_random() % 30000);
}

static void chirp(int f, int ms) {
#ifndef MOBILEAIS_HOST_MOCK
  if (settings.beep) tone(SPEAKER_PIN, f, ms);
#endif
}

static void event(PetMood m, uint32_t ms) {
  if (petLive.asleep && m != PM_WHOA && m != PM_EVOLVE) return;  // only big news wakes it
  petLive.eventMood = m;
  petLive.eventUntil = millis() + ms;
  petLive.asleep = false;
}

static void addXp(uint32_t n) {
  uint16_t before = petLevel();
  pet.xp += n;
  petLive.dirty = true;
  uint16_t after = petLevel();
  if (after > before && pet.stage > PS_EGG) {
    char b[40];
    snprintf(b, sizeof(b), "Level %u!", after);
    petSay(b, 5000);
    event(PM_LEVELUP, 4000);
    chirp(1500, 80);
    save(true);
  }
}

static void clamp100(uint8_t& v, int d) {
  int n = (int)v + d;
  v = (uint8_t)(n < 0 ? 0 : (n > 100 ? 100 : n));
}

void petBegin() {
  memset(&petLive, 0, sizeof(petLive));
  petLive.forceMood = -1;
  PersistCopy c = persistLoadNvs("pet", "sA", "sB", "s", kPetMagic, kPetVer, &pet, sizeof(pet), betterPet);
  if (!c.ok) {
    memset(&pet, 0, sizeof(pet));
    pet.ver = kPetVer;
    pet.food = 60; pet.joy = 60; pet.energy = 80;
    strcpy(pet.name, "PING");
    petLive.dirty = true;
    petSeq = 0;
  } else if (pet.ver != kPetVer) {
    c.ok = false;
    memset(&pet, 0, sizeof(pet));
    pet.ver = kPetVer;
    pet.food = 60; pet.joy = 60; pet.energy = 80;
    strcpy(pet.name, "PING");
    petLive.dirty = true;
    petSeq = 0;
  } else {
    petSeq = c.seq;
  }
  if (pet.stage >= PS_COUNT) pet.stage = PS_EGG;
  petExploreBegin();
  petLive.lastDataMs = millis();
  petLive.lastSaveMs = millis();
  petLive.nextQuipMs = millis() + 15000;
#ifndef MOBILEAIS_HOST_MOCK
  Serial.printf("PING: %s Lv %u %s, %lu XP, %lu ships, %d badges from %s (seq %lu)\n",
                c.ok ? "loaded" : "new pet", petLevel(), petStageName(pet.stage),
                (unsigned long)pet.xp, (unsigned long)pet.lifeShips, petBadgeCount(),
                c.ok ? c.src : "none", (unsigned long)petSeq);
#endif
  petSay(pet.stage == PS_EGG && !c.ok ? "*wobble*" : "Good morning, skipper!", 5000);
}

void petAfterSd() {
  PingSd s;
  PersistCopy c = persistLoadSd(kSdA, kSdB, kSdMagic, 1, &s, sizeof(s), betterSnap);
  if (c.ok && c.seq > sdSeq) sdSeq = c.seq;
  bool adopted = false;
  char note[96] = "";
  if (c.ok) {
    uint16_t was = petLevel();
    if (betterPet(&s.pet, &pet)) {
      pet = s.pet;
      if (pet.stage >= PS_COUNT) pet.stage = PS_EGG;
      petLive.dirty = true;
      adopted = true;
    }
    PetExtra curX = petX;
    uint8_t curA[512];
    petExploreSnap(&curX, curA);
    if (betterExtra(&s.x, &curX)) {
      petExploreInstall(&s.x, s.areas);
      adopted = true;
    }
    if (adopted) {
      snprintf(note, sizeof(note), "PING restored from %s: Lv %u %s, %lu XP (was Lv %u)",
               c.src, petLevel(), petStageName(pet.stage), (unsigned long)pet.xp, was);
#ifndef MOBILEAIS_HOST_MOCK
      Serial.printf("%s\n", note);
#endif
      sdLogComment(note);
      save(true);          // write the recovered record back into NVS A/B
    }
  }
#ifndef MOBILEAIS_HOST_MOCK
  if (!adopted)
    Serial.printf("PING: SD mirror %s\n", c.ok ? c.src : "none yet");
#endif
  petNeedSd = true;
  flushSd(true);
}

void petOnBad() { petLive.badWindow[petLive.badIdx]++; petExploreBad(); }

void petOnLine(const LineInfo& info) {
  petExploreLine(info);
  if (info.kind != LK_VDM) return;
  uint32_t now = millis();
  petLive.lastPacketMs = now;
  petLive.lastDataMs = now;
  petLive.pktThisSec++;
  petLive.snackUntil = now + 1500;   // chew each packet, even with a full food bar
  if (petLive.asleep) {              // live AIS always wakes it
    petLive.asleep = false;
    petSay("I'm up! Ships?", 2500);
#ifndef MOBILEAIS_HOST_MOCK
    Serial.println("PING: woke, radio is busy");
#endif
  }
  pet.lifePackets++;
  if (pet.lifePackets % 15 == 0) clamp100(pet.food, 1);
  if (pet.lifePackets % 50 == 0) addXp(1);
  if (pet.lifePackets % 500 == 0) clamp100(pet.joy, 1);
  if (!info.hasHeader) return;
  if (info.newMmsi) {
    pet.lifeShips++;
    clamp100(pet.joy, 4);
    addXp(10);
    // only cheer for some, or it would never stop talking on a busy coast
    if (!petLive.asleep && now >= petLive.eventUntil && now >= petLive.bubbleUntil) {
      char b[40];
      int vi = statsFindVessel(info.mmsi);
      const char* nm = info.name[0] ? info.name : (vi >= 0 ? stats.vessels[vi].name : "");
      if (nm[0]) snprintf(b, sizeof(b), "New friend: %.20s!", nm);
      else snprintf(b, sizeof(b), "Hi %09lu!", (unsigned long)info.mmsi);
      petSay(b, 3000);
      event(PM_EXCITED, 2500);
    }
  }
  if (info.msgType == 4) {
    pet.lifeBase++;
    static uint32_t lastBaseJoy = 0;
    if (now - lastBaseJoy > 60000) { lastBaseJoy = now; clamp100(pet.joy, 1); addXp(2); }
  }
  bool lifeBest = info.hasRange && info.rangeNm > pet.bestRangeNm;
  if (lifeBest) { pet.bestRangeNm = (float)info.rangeNm; petLive.dirty = true; }
  if (info.hasRange && info.rangeNm > stats.run.maxRangeNm - 0.001 && info.rangeNm >= 5.0) {
    // new best range this run (stats.run already includes this report)
    static float lastCheer = 0;
    if (info.rangeNm > lastCheer + 0.5f) {
      lastCheer = (float)info.rangeNm;
      char b[40];
      bool life = lifeBest;
      snprintf(b, sizeof(b), life ? "WHOA! %.1f NM! Record!" : "Whoa, %.1f NM!", info.rangeNm);
      petSay(b, 4500);
      event(PM_WHOA, 3500);
      clamp100(pet.joy, 15);
      if (life) { addXp(100); chirp(2200, 120); }
      else addXp(20);
    }
  }
}

void petReward(uint32_t xp, int joy, const char* msg, PetMood mood) {
  clamp100(pet.joy, joy);
  petLive.dirty = true;
  if (msg) petSay(msg, 5000);
  if (mood < PM_COUNT) event(mood, 3500);
  if (xp) addXp(xp);
}

void petTapped() {
  static uint32_t last = 0;
  if (millis() - last < 3000) return;
  last = millis();
  if (petLive.asleep) { petSay("five more minutes...", 2500); return; }
  clamp100(pet.joy, 3);
  petLive.dirty = true;
  static const char* q[] = {"hehe!", "that tickles!", "hi skipper!", "beep boop", "*happy wiggle*"};
  petSay(pet.stage == PS_EGG ? "*tap tap*" : q[esp_random() % 5], 2000);
  event(PM_GIGGLE, 1800);
  chirp(2600, 30);
}

void petSetName(const char* n) {
  if (!n || !n[0]) return;
  strncpy(pet.name, n, sizeof(pet.name) - 1);
  pet.name[sizeof(pet.name) - 1] = 0;
  petLive.dirty = true;
  save(true);
}

static void checkEvolve() {
  if (pet.stage + 1 >= PS_COUNT) return;
  if (pet.lifePackets < kStagePkts[pet.stage + 1] || pet.lifeShips < kStageShips[pet.stage + 1]) return;
  pet.stage++;
  petLive.dirty = true;
  char b[40];
  snprintf(b, sizeof(b), pet.stage == PS_HATCH ? "*crack* ...hello world!" : "I became a %s!", petStageName(pet.stage));
  petSay(b, 6000);
  event(PM_EVOLVE, 5000);
  chirp(1800, 150);
  addXp(50);
  save(true);
#ifndef MOBILEAIS_HOST_MOCK
  Serial.printf("Pet evolved: %s\n", petStageName(pet.stage));
#endif
}

static bool nightTime() {
  if (!clockValid()) return false;
  time_t t = time(nullptr);
  struct tm lt;
  localtime_r(&t, &lt);
  return lt.tm_hour >= 0 && lt.tm_hour < 5;
}

static void idleQuip(PetMood m) {
  char b[40];
  uint32_t r = esp_random() % 6;
  switch (m) {
    case PM_HUNGRY: petSay(r & 1 ? "feed me packets..." : "is the radio on?"); return;
    case PM_SLEEP: petSay("zzz... VHF dreams..."); return;
    case PM_SICK: petSay("bad checksums... urgh"); return;
    case PM_GRUMPY: petSay(r & 1 ? "no SD card! where do I put these?" : "my packets go nowhere :("); return;
    case PM_BORED: petSay("so quiet out here..."); return;
    case PM_SLEEPY: petSay("*yawn*"); return;
    default: break;
  }
  if (pet.stage == PS_EGG) { petSay(r & 1 ? "*wobble*" : "...tap tap..."); return; }
  if ((esp_random() % 5) == 0) {   // v0.6 hints
    static const char* h[] = {"tap PLAY for games!", "try a new outfit (STYLE)", "MARK a good spot!", "tap my name to rename me"};
    petSay(h[esp_random() % 4]);
    return;
  }
  switch (r) {
    case 0: petSay("nom nom NMEA"); return;
    case 1: snprintf(b, sizeof(b), "%lu ships today!", (unsigned long)stats.run.unique); petSay(b); return;
    case 2: petSay("channel A or B? both!"); return;
    case 3: petSay("crunchy checksums"); return;
    case 4:
      if (stats.run.maxRangeNm > 0) { snprintf(b, sizeof(b), "best today: %.1f NM", stats.run.maxRangeNm); petSay(b); return; }
      petSay("mmm, type 1s"); return;
    default: petSay("AIVDM is my fave"); return;
  }
}

static PetMood computeMood(uint32_t now) {
  if (petLive.forceMood >= 0) return (PetMood)petLive.forceMood;
  if (now < petLive.eventUntil) return petLive.eventMood;
  if (petLive.asleep) return PM_SLEEP;
  uint32_t bad = 0;
  for (int i = 0; i < 6; i++) bad += petLive.badWindow[i];
  if (bad >= 10) return PM_SICK;
  bool flowing = now - petLive.lastDataMs < 30000;
  if (flowing && !sdState.ok) return PM_GRUMPY;
  if (pet.food < 25) return PM_HUNGRY;
  if (flowing && now - petLive.lastPacketMs < 1500) return PM_EATING;  // any recent packet: show it eating
  if (pet.energy < 20) return PM_SLEEPY;
  if (pet.joy < 25) return PM_BORED;
  if (pet.joy >= 60) return PM_HAPPY;
  return PM_CONTENT;
}

void petMoodLine(char* out, size_t n) {
  if (petLive.asleep) {
    if (nightTime()) snprintf(out, n, "zzz night mode until 05:00 PT");
    else {
      uint32_t mins = (millis() - petLive.lastDataMs) / 60000;
      if (mins < 1) snprintf(out, n, "zzz no traffic");
      else snprintf(out, n, "zzz no traffic for %lu min", (unsigned long)mins);
    }
    return;
  }
  snprintf(out, n, "mood: %s", petMoodName(petLive.mood));
}

void petStatusText(char* out, size_t n) {
  snprintf(out, n, "ping=%s e=%u food=%u", petMoodName(petLive.mood), pet.energy, pet.food);
}

void petService() {
  uint32_t now = millis();
  static uint32_t lastTick = 0, ticks = 0;
  // mood changes quickly (eating flickers with packets), so recompute every call
  petLive.mood = computeMood(now);
  if (now - lastTick < 1000) return;
  if (appRxBacklog() > 2048) return;   // radio is backed up: logging first, pet later
  lastTick = now;
  ticks++;
  petLive.pktRate = petLive.pktThisSec;
  petLive.pktThisSec = 0;
  if (ticks % 10 == 0) {
    petLive.badIdx = (petLive.badIdx + 1) % 6;
    petLive.badWindow[petLive.badIdx] = 0;
  }
  if (ticks % 60 == 0) { pet.ageMin++; petLive.dirty = true; }
  if (ticks % 30 == 0) clamp100(pet.food, -1);   // empty in ~50 min without data
  if (ticks % 45 == 0) clamp100(pet.joy, -1);
  bool quiet = now - petLive.lastDataMs > 3UL * 60 * 1000;
  if (!quiet && !petLive.asleep && ticks % 40 == 0) petLive.snackUntil = now + 6000;
  // Deep sleep only when the radio has been quiet for 3 minutes. Live packets wake it
  // immediately in petOnLine. Night (00-05 PT) or low energy no longer pin it asleep
  // while AIS is flowing; low energy just looks sleepy and it keeps snacking.
  if (petLive.asleep) {
    if (ticks % 10 == 0) clamp100(pet.energy, 2);
    if (!quiet) {
      petLive.asleep = false;
      petSay("I'm up! Ships?", 3000);
#ifndef MOBILEAIS_HOST_MOCK
      Serial.println("PING: woke, radio is busy");
#endif
    }
  } else {
    if (ticks % 90 == 0 && !quiet) clamp100(pet.energy, -1);
    if (quiet) {
      petLive.asleep = true;
      if (nightTime()) petSay("zzz... night watch is quiet", 3000);
      else petSay("radio's quiet... nap time", 3000);
#ifndef MOBILEAIS_HOST_MOCK
      Serial.printf("PING: asleep (%s)\n", nightTime() ? "night, no traffic" : "no traffic");
#endif
    } else if (pet.energy < 20 && ticks % 30 == 0) {
      clamp100(pet.energy, 1);   // light rest while still eating
    }
  }
  checkEvolve();
  petExploreTick();
  if (now >= petLive.nextQuipMs && now >= petLive.bubbleUntil) idleQuip(computeMood(now));
  save(false);
}
