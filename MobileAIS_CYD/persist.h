#pragma once
// Power-loss-safe blobs for PING: two NVS slots (A/B) with a sequence number and a CRC,
// plus an optional pair of files on the SD card. A brownout mid-write can only damage the
// slot being written; the other slot (and the SD copy) stays valid. Load picks the best
// *valid* copy and will not fall back to a blank/new record if any copy checks out.
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define PERSIST_HDR 16

uint32_t persistCrc32(const void* p, size_t n);

struct PersistCopy {
  bool ok;
  uint32_t seq;
  char src[12];   // "NVS-A", "NVS-B", "legacy", "SD-A", "SD-B"
};

// Packed record: magic u32, ver u16, size u16, seq u32, crc u32, then payload.
size_t persistPack(uint8_t* out, size_t cap, uint32_t magic, uint16_t ver, uint32_t seq,
                   const void* payload, size_t n);
bool persistUnpack(const uint8_t* in, size_t inN, uint32_t magic, uint16_t ver,
                   void* payload, size_t n, uint32_t* seq);

// Load NVS keys ka/kb (and optional legacy key with no header) into *payload.
// better(a,b) is true if a should win over b when both are valid (used on a seq tie, and
// also to refuse a newer-but-worse record so a pet's level can't go backwards).
PersistCopy persistLoadNvs(const char* ns, const char* ka, const char* kb, const char* legacy,
                           uint32_t magic, uint16_t ver, void* payload, size_t n,
                           bool (*better)(const void* a, const void* b));

// Write to the older/invalid NVS slot. *seq is incremented. Returns false if NVS failed.
bool persistSaveNvs(const char* ns, const char* ka, const char* kb,
                    uint32_t magic, uint16_t ver, uint32_t* seq, const void* payload, size_t n);

// SD A/B files (e.g. "/pingA.bin"). skipped quietly when there's no card.
PersistCopy persistLoadSd(const char* pathA, const char* pathB, uint32_t magic, uint16_t ver,
                          void* payload, size_t n, bool (*better)(const void* a, const void* b));
bool persistSaveSd(const char* pathA, const char* pathB, uint32_t magic, uint16_t ver,
                   uint32_t* seq, const void* payload, size_t n);
