#include "persist.h"
#include "sdlog.h"
#include <Preferences.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

static uint32_t crc32Update(uint32_t c, const void* data, size_t n) {
  const uint8_t* p = (const uint8_t*)data;
  while (n--) {
    c ^= *p++;
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (uint32_t)-(int)(c & 1));
  }
  return c;
}

uint32_t persistCrc32(const void* data, size_t n) { return ~crc32Update(0xFFFFFFFFu, data, n); }

static void wr32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void wr16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

size_t persistPack(uint8_t* out, size_t cap, uint32_t magic, uint16_t ver, uint32_t seq,
                   const void* payload, size_t n) {
  if (!out || cap < PERSIST_HDR + n) return 0;
  wr32(out, magic);
  wr16(out + 4, ver);
  wr16(out + 6, (uint16_t)n);
  wr32(out + 8, seq);
  wr32(out + 12, 0);
  memcpy(out + PERSIST_HDR, payload, n);
  wr32(out + 12, persistCrc32(out, PERSIST_HDR + n));
  return PERSIST_HDR + n;
}

bool persistUnpack(const uint8_t* in, size_t inN, uint32_t magic, uint16_t ver,
                   void* payload, size_t n, uint32_t* seq) {
  if (!in || inN < PERSIST_HDR + n) return false;
  if (rd32(in) != magic || rd16(in + 4) != ver || rd16(in + 6) != n) return false;
  uint8_t hdr[PERSIST_HDR];
  memcpy(hdr, in, PERSIST_HDR);
  wr32(hdr + 12, 0);   // CRC is computed with the crc field zeroed
  if (~crc32Update(crc32Update(0xFFFFFFFFu, hdr, PERSIST_HDR), in + PERSIST_HDR, n) != rd32(in + 12)) return false;
  memcpy(payload, in + PERSIST_HDR, n);
  if (seq) *seq = rd32(in + 8);
  return true;
}

// ---- pick the better of two valid payloads ----
struct Cand { bool ok; uint32_t seq; char src[12]; uint8_t* data; size_t n; };

static void consider(Cand& best, Cand& c, bool (*better)(const void*, const void*)) {
  if (!c.ok) return;
  if (!best.ok) { best = c; return; }
  bool cBetter = better ? better(c.data, best.data) : false;
  bool bBetter = better ? better(best.data, c.data) : false;
  if (cBetter && !bBetter) { best = c; return; }          // strictly better payload (higher XP, etc.)
  if (bBetter && !cBetter) return;
  if (c.seq >= best.seq) best = c;                         // same quality: newest seq wins
}

static bool readNvsRaw(Preferences& p, const char* key, uint8_t* buf, size_t cap, size_t* got) {
  size_t n = p.getBytes(key, buf, cap);
  if (got) *got = n;
  return n > 0;
}

PersistCopy persistLoadNvs(const char* ns, const char* ka, const char* kb, const char* legacy,
                           uint32_t magic, uint16_t ver, void* payload, size_t n,
                           bool (*better)(const void* a, const void* b)) {
  PersistCopy out = {false, 0, ""};
  if (!payload || !n) return out;
  uint8_t *a = (uint8_t*)malloc(PERSIST_HDR + n), *b = (uint8_t*)malloc(PERSIST_HDR + n),
          *pa = (uint8_t*)malloc(n), *pb = (uint8_t*)malloc(n), *pl = (uint8_t*)malloc(n);
  if (!a || !b || !pa || !pb || !pl) { free(a); free(b); free(pa); free(pb); free(pl); return out; }
  Preferences p;
  p.begin(ns, true);
  size_t na = 0, nb = 0, nl = 0;
  readNvsRaw(p, ka, a, PERSIST_HDR + n, &na);
  readNvsRaw(p, kb, b, PERSIST_HDR + n, &nb);
  if (legacy) nl = p.getBytes(legacy, pl, n);
  p.end();

  uint32_t sa = 0, sb = 0;
  Cand ca = {persistUnpack(a, na, magic, ver, pa, n, &sa), sa, "NVS-A", pa, n};
  Cand cb = {persistUnpack(b, nb, magic, ver, pb, n, &sb), sb, "NVS-B", pb, n};
  Cand cl = {legacy && nl == n, 0, "legacy", pl, n};  // old unheadered blob, seq 0
  Cand best = {false, 0, "", nullptr, 0};
  consider(best, ca, better);
  consider(best, cb, better);
  consider(best, cl, better);
  if (best.ok) {
    memcpy(payload, best.data, n);
    out.ok = true;
    out.seq = best.seq;
    snprintf(out.src, sizeof(out.src), "%s", best.src);
  }
  free(a); free(b); free(pa); free(pb); free(pl);
  return out;
}

bool persistSaveNvs(const char* ns, const char* ka, const char* kb,
                    uint32_t magic, uint16_t ver, uint32_t* seq, const void* payload, size_t n) {
  if (!payload || !n || !seq) return false;
  uint32_t next = *seq + 1;
  uint8_t* buf = (uint8_t*)malloc(PERSIST_HDR + n);
  if (!buf) return false;
  size_t packed = persistPack(buf, PERSIST_HDR + n, magic, ver, next, payload, n);
  if (!packed) { free(buf); return false; }

  // peek both slots' seq and write the older one (or A if neither is valid)
  uint8_t *ta = (uint8_t*)malloc(PERSIST_HDR + n), *tb = (uint8_t*)malloc(PERSIST_HDR + n);
  uint8_t *da = (uint8_t*)malloc(n), *db = (uint8_t*)malloc(n);
  uint32_t sa = 0, sb = 0;
  bool oa = false, ob = false;
  if (ta && tb && da && db) {
    Preferences r;
    r.begin(ns, true);
    size_t na = r.getBytes(ka, ta, PERSIST_HDR + n);
    size_t nb = r.getBytes(kb, tb, PERSIST_HDR + n);
    r.end();
    oa = persistUnpack(ta, na, magic, ver, da, n, &sa);
    ob = persistUnpack(tb, nb, magic, ver, db, n, &sb);
  }
  const char* key = (!oa || (ob && sb < sa) || !kb) ? ka : kb;
  if (oa && !ob) key = kb;
  if (!oa && !ob) key = ka;
  Preferences w;
  w.begin(ns, false);
  size_t wrote = w.putBytes(key, buf, packed);
  w.end();
  free(buf); free(ta); free(tb); free(da); free(db);
  if (wrote != packed) return false;
  *seq = next;
  return true;
}

static bool sdReadFile(const char* path, uint8_t* buf, size_t cap, size_t* got) {
  *got = 0;
  SdFat* fs = sdFs();
  if (!fs) return false;
  FsFile f;
  if (!f.open(path, O_RDONLY)) return false;
  int n = f.read(buf, cap);
  f.close();
  if (n < 0) return false;
  *got = (size_t)n;
  return true;
}

PersistCopy persistLoadSd(const char* pathA, const char* pathB, uint32_t magic, uint16_t ver,
                          void* payload, size_t n, bool (*better)(const void* a, const void* b)) {
  PersistCopy out = {false, 0, ""};
  if (!sdFs() || !payload) return out;
  uint8_t *a = (uint8_t*)malloc(PERSIST_HDR + n), *b = (uint8_t*)malloc(PERSIST_HDR + n);
  uint8_t *pa = (uint8_t*)malloc(n), *pb = (uint8_t*)malloc(n);
  if (!a || !b || !pa || !pb) { free(a); free(b); free(pa); free(pb); return out; }
  size_t na = 0, nb = 0;
  sdReadFile(pathA, a, PERSIST_HDR + n, &na);
  sdReadFile(pathB, b, PERSIST_HDR + n, &nb);
  uint32_t sa = 0, sb = 0;
  Cand ca = {persistUnpack(a, na, magic, ver, pa, n, &sa), sa, "SD-A", pa, n};
  Cand cb = {persistUnpack(b, nb, magic, ver, pb, n, &sb), sb, "SD-B", pb, n};
  Cand best = {false, 0, "", nullptr, 0};
  consider(best, ca, better);
  consider(best, cb, better);
  if (best.ok) {
    memcpy(payload, best.data, n);
    out.ok = true;
    out.seq = best.seq;
    snprintf(out.src, sizeof(out.src), "%s", best.src);
  }
  free(a); free(b); free(pa); free(pb);
  return out;
}

bool persistSaveSd(const char* pathA, const char* pathB, uint32_t magic, uint16_t ver,
                   uint32_t* seq, const void* payload, size_t n) {
  SdFat* fs = sdFs();
  if (!fs || !payload || !seq) return false;
  uint32_t next = *seq + 1;
  uint8_t* buf = (uint8_t*)malloc(PERSIST_HDR + n);
  if (!buf) return false;
  size_t packed = persistPack(buf, PERSIST_HDR + n, magic, ver, next, payload, n);
  if (!packed) { free(buf); return false; }

  uint8_t *ta = (uint8_t*)malloc(PERSIST_HDR + n), *da = (uint8_t*)malloc(n);
  uint8_t *tb = (uint8_t*)malloc(PERSIST_HDR + n), *db = (uint8_t*)malloc(n);
  uint32_t sa = 0, sb = 0;
  size_t na = 0, nb = 0;
  bool oa = false, ob = false;
  if (ta && da) { sdReadFile(pathA, ta, PERSIST_HDR + n, &na); oa = persistUnpack(ta, na, magic, ver, da, n, &sa); }
  if (tb && db) { sdReadFile(pathB, tb, PERSIST_HDR + n, &nb); ob = persistUnpack(tb, nb, magic, ver, db, n, &sb); }
  const char* path = pathA;
  if (oa && !ob) path = pathB;
  else if (oa && ob && sb < sa) path = pathB;
  else if (oa && ob) path = (sa <= sb) ? pathA : pathB;

  fs->remove(path);
  FsFile f;
  bool ok = f.open(path, O_RDWR | O_CREAT | O_TRUNC) && f.write(buf, packed) == (int)packed;
  if (ok) f.flush();
  f.close();
  free(buf); free(ta); free(tb); free(da); free(db);
  if (!ok) return false;
  *seq = next;
  return true;
}
