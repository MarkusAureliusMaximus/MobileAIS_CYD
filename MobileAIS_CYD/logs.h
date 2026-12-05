// Past runs on the SD card: file index, background summary scanner, raw reads.
// Summaries are cached in /sums/<name>.sum and extended incrementally as a
// file grows, a little at a time from loop(), so logging always comes first.
#pragma once
#include <Arduino.h>
#include "ais_core.h"

static const int kMaxLogs = 64;

struct LogEntry {
  char name[44];
  uint32_t size;
  uint32_t covered;      // bytes summarized so far
  uint16_t fdate, ftime; // FAT modify date/time
  bool sumLoaded, hasSum;
  // headline numbers (from the .sum) for lists
  uint32_t valid, bad, vdm, unique, sessions, marks, activeSec, peak;
  float maxRange;
};

void logsBegin();
void logsService();                   // call from loop(); does a small slice of work
void logsRequestRefresh();            // re-list the card soon
int logsCount();
const LogEntry& logsAt(int i);
int logsFind(const char* name);
bool logsValidName(const char* name); // plain file name in the card root, .txt
// full summary of one file (from its .sum); returns false if none yet
bool logsLoadSummary(const char* name, RunSummary& s, uint32_t* covered);
// raw bytes from a log file (for HEAD/TAIL/paging)
int logsReadRaw(const char* name, uint32_t offset, char* buf, int n, uint32_t* fileSize);
// stream a whole file: writeFn gets chunks, pump() is called between chunks
// so the AIS UART keeps being read and logged during a download
bool logsStream(const char* name, size_t (*writeFn)(const uint8_t*, size_t, void*), void* ctx,
                void (*pump)());
const char* logsScanStatus();         // "idle", "scanning ais_x.txt 42%"
int logsScanningIndex();              // index being scanned, -1 if none
int logsScanPercent();
void logsDateText(const LogEntry& e, char* out, size_t n);  // "2026-11-27"
