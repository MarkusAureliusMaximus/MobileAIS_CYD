#pragma once
#include <Arduino.h>

bool nmeaChecksumOk(const char* s);

struct VdmInfo {
  bool own;          // VDO (own ship) instead of VDM
  uint8_t fragCount;
  uint8_t fragNum;
  char channel;      // 'A', 'B' or 0
  bool hasHeader;    // first fragment: msgType/mmsi valid
  uint8_t msgType;
  uint32_t mmsi;
};
bool parseVdm(const char* s, VdmInfo& out);

struct NmeaTime {
  bool hasTime, hasDate;
  int year, month, day, hour, minute, second;
};
struct NmeaFix {
  bool valid;
  double lat, lon;
  int sats;
};
// ZDA, RMC, GGA. Returns true if the sentence was one of those.
bool parseGnss(const char* s, NmeaTime& t, NmeaFix& f);
