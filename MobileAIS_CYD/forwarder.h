#pragma once
// Forwards every valid NMEA line to a remote AIS server over TCP (v0.7), like the old
// ais_logger: raw line + CRLF, no login or station ID. Never blocks: non-blocking socket,
// connect timeout 2 s, reconnect backoff 5 s .. 2 min, a 4 KB line ring while it catches up.
#include <Arduino.h>

#define FWD_DEFAULT_HOST "208.200.251.186"   // from the old ais_logger sketch
#define FWD_DEFAULT_PORT 3044

enum FwdState : uint8_t { FWD_OFF, FWD_NO_WIFI, FWD_WAIT, FWD_RESOLVING, FWD_CONNECTING, FWD_UP };

struct FwdStatus {
  FwdState state;
  bool enabled, radioRx;
  char host[64];
  uint16_t port;
  uint32_t upSinceMs, lastSendMs, lastTryMs, nextTryMs;
  uint64_t bytesSent;
  uint32_t linesSent, linesDropped, connects, rxBytes, queued;
  char lastErr[40];
};

void fwdBegin();                    // loads host/port/on from NVS ("fwd")
void fwdService();                  // call every loop(): connect, send, receive
void fwdQueue(const char* line);    // one NMEA line (no CRLF)
const FwdStatus& fwdStatus();
void fwdConfigure(const char* host, uint16_t port, bool enabled, bool radioRx);  // saves to NVS, reconnects
const char* fwdStateName(FwdState s);
void fwdShortText(char* out, size_t n);   // "SRV up 12m 340K" for the DASH
