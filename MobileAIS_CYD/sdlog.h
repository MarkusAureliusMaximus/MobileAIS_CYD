#pragma once
#include <Arduino.h>
#include <SdFat.h>

struct SdState {
  bool ok = false;
  char file[28] = "";
  uint32_t fileBytes = 0;
  uint32_t sessionBytes = 0;
  uint32_t writeErrors = 0;
  uint64_t freeBytes = 0, totalBytes = 0;
  bool freeKnown = false;
};
extern SdState sdState;

bool clockValid();
void applyTz();
void formatNow(char* out, size_t n, bool withDate = true);

bool sdBegin();
void sdService();                 // retries, periodic flush, status.txt
void sdLogLine(const char* s);    // writes s + CRLF
void sdLogComment(const char* s); // writes "# " + s
void sdNewSession(const char* why);
void sdFlushNow();                // flush the open log so readers see all of it
bool sdIsCurrentFile(const char* name);
uint32_t sdHeaderCount();         // bumps each time a "# version time" header is written
SdFat* sdFs();                    // for logs.cpp (same cooperative loop, no threads)
