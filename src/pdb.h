/* Minimal reader for the factorio.pdb that ships with the Windows game: addresses of functions by their
 * decorated name, offsets of class members, and values of enum members.
 * Format: https://llvm.org/docs/PDB/ . Works on the whole file mapped in memory. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *name; uint32_t rva; bool shared; } PdbSym;          /* rva 0 = not found */
typedef struct { const char *type, *member; int32_t off; uint32_t size; } PdbMember; /* off -1 = not found;
                                                    member NULL = only the size of the type; enum: value */

typedef struct { const uint8_t *f; size_t n; uint32_t bs, nstreams; uint8_t *dir; size_t dirsize; } Pdb;

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

/* Joins the blocks listed at map (n bytes of data). */
static uint8_t *pdb_join(const Pdb *p, const uint8_t *map, size_t n) {
  uint8_t *out = malloc(n + 16);
  if (!out) return NULL;
  memset(out + n, 0, 16);
  for (size_t o = 0, i = 0; o < n; o += p->bs, i++) {
    size_t at = (size_t)rd32(map + 4 * i) * p->bs, len = n - o < p->bs ? n - o : p->bs;
    if (at + len > p->n) { free(out); return NULL; }
    memcpy(out + o, p->f + at, len);
  }
  return out;
}
static bool pdb_open(Pdb *p, const uint8_t *f, size_t n) {
  memset(p, 0, sizeof *p);
  if (n < 64 || memcmp(f, "Microsoft C/C++ MSF 7.00\r\n\x1a" "DS", 29)) return false;
  p->f = f; p->n = n; p->bs = rd32(f + 32); p->dirsize = rd32(f + 44);
  size_t map = (size_t)rd32(f + 52) * p->bs;
  if (p->bs < 512 || p->bs > 65536 || p->dirsize < 4 || map + (p->dirsize / p->bs + 1) * 4 > n) return false;
  if (!(p->dir = pdb_join(p, f + map, p->dirsize))) return false;
  p->nstreams = rd32(p->dir);
  return 4 + 4 * (size_t)p->nstreams <= p->dirsize;
}
static uint8_t *pdb_stream(const Pdb *p, uint32_t want, size_t *n) {
  size_t o = 4 + 4 * (size_t)p->nstreams;
  if (want >= p->nstreams) return NULL;
  for (uint32_t i = 0; ; i++) {
    uint32_t s = rd32(p->dir + 4 + 4 * i);
    size_t blocks = s == 0xffffffff ? 0 : ((size_t)s + p->bs - 1) / p->bs;
    if (o + 4 * blocks > p->dirsize) return NULL;
    if (i == want) { *n = blocks ? s : 0; return blocks ? pdb_join(p, p->dir + o, s) : NULL; }
    o += 4 * blocks;
  }
}
/* The 16 bytes that must match the debug entry in the .exe. */
static bool pdb_guid(const Pdb *p, uint8_t guid[16]) {
  size_t n; uint8_t *s = pdb_stream(p, 1, &n);
  bool ok = s && n >= 28;
  if (ok) memcpy(guid, s + 12, 16);
  free(s); return ok;
}

static bool pdb_symbols(const Pdb *p, PdbSym *want, int nw) {
  size_t dn, rn = 0, hn = 0;
  uint8_t *d = pdb_stream(p, 3, &dn), *r = NULL, *h = NULL;
  bool ok = false;
  if (!d || dn < 64) goto out;
  size_t dbg = 64;
  static const int sub[] = {24, 28, 32, 36, 40, 52};    /* sizes of the substreams before the debug header */
  for (int i = 0; i < 6; i++) dbg += rd32(d + sub[i]);
  if (dbg + 12 > dn) goto out;
  r = pdb_stream(p, rd16(d + 20), &rn); h = pdb_stream(p, rd16(d + dbg + 10), &hn);
  if (!r || !h) goto out;
  ok = true;
  for (int pass = 0; pass < 2; pass++)
    for (size_t o = 0; o + 16 <= rn; o += rd16(r + o) + 2) {
      if (rd16(r + o + 2) != 0x110e) continue;           /* S_PUB32: flags, offset, section, name */
      const char *name = (const char *)r + o + 14;
      uint32_t sec = rd16(r + o + 12);
      if (!sec || sec * 40 > hn) continue;
      uint32_t rva = rd32(h + (sec - 1) * 40 + 12) + rd32(r + o + 8);
      for (int i = 0; i < nw; i++) {
        if (!pass) { if (!want[i].rva && !strcmp(name, want[i].name)) want[i].rva = rva; }
        /* the linker merges functions with identical code; those must not be patched */
        else if (want[i].rva == rva && strcmp(name, want[i].name)) want[i].shared = true;
      }
    }
out:
  free(d); free(r); free(h); return ok;
}

static const uint8_t *pdb_num(const uint8_t *p, int64_t *v) {
  uint32_t k = rd16(p); p += 2;
  switch (k) {
    case 0x8000: *v = (int8_t)*p; return p + 1;
    case 0x8001: *v = (int16_t)rd16(p); return p + 2;
    case 0x8002: *v = rd16(p); return p + 2;
    case 0x8003: *v = (int32_t)rd32(p); return p + 4;
    case 0x8004: *v = rd32(p); return p + 4;
    case 0x8009: case 0x800a: memcpy(v, p, 8); return p + 8;
    default: *v = k; return p;
  }
}
static bool pdb_types(const Pdb *p, PdbMember *want, int nw) {
  size_t n;
  uint8_t *t = pdb_stream(p, 2, &n);
  uint32_t *at = NULL;
  if (!t || n < 56) { free(t); return false; }
  uint32_t lo = rd32(t + 8), hi = rd32(t + 12), cnt = hi - lo;
  if (hi < lo || !(at = calloc((size_t)cnt + 1, 4))) { free(t); return false; }
  uint32_t fl[64] = {0};
  for (int i = 0; i < nw; i++) { want[i].off = -1; want[i].size = 0; }
  size_t o = rd32(t + 4);
  for (uint32_t i = 0; i < cnt && o + 4 <= n; i++) {
    at[i] = (uint32_t)o;
    const uint8_t *q = t + o;
    uint32_t kind = rd16(q + 2);
    if ((kind == 0x1504 || kind == 0x1505 || kind == 0x1507) && !(q[6] & 0x80)) {    /* class, struct, enum; defined */
      int64_t size = 0;
      const char *name = (const char *)(kind == 0x1507 ? q + 16 : pdb_num(q + 20, &size));
      for (int w = 0; w < nw && w < 64; w++)
        if (!fl[w] && !strcmp(name, want[w].type)) { fl[w] = rd32(q + (kind == 0x1507 ? 12 : 8)); want[w].size = (uint32_t)size; }
    }
    o += rd16(q) + 2;
  }
  for (int w = 0; w < nw && w < 64; w++) {
    uint32_t f = fl[w];
    while (want[w].member && f >= lo && f < hi && at[f - lo]) {
      const uint8_t *q = t + at[f - lo], *e = q + 2 + rd16(q);
      q += 4; f = 0;
      while (q < e && want[w].off < 0) {
        if (*q >= 0xf0) { q += *q & 15; continue; }                                  /* padding */
        int64_t v, v2; const uint8_t *s = NULL; uint32_t kind = rd16(q);
        if (kind == 0x150d) s = pdb_num(q + 8, &v);                                  /* member */
        else if (kind == 0x1502) s = pdb_num(q + 4, &v);                             /* enumerator */
        else if (kind == 0x1400) { q = pdb_num(q + 8, &v); continue; }               /* base class */
        else if (kind == 0x1401 || kind == 0x1402) { q = pdb_num(pdb_num(q + 12, &v), &v2); continue; }
        else if (kind == 0x1409) { q += 8; continue; }                               /* vtable pointer */
        else if (kind == 0x1404) { f = rd32(q + 4); q += 8; continue; }              /* continued in another record */
        else if (kind == 0x150e || kind == 0x150f || kind == 0x1510) { q += 8; q += strlen((const char *)q) + 1; continue; }
        else if (kind == 0x1511) { int m = rd16(q + 2) >> 2 & 7; q += m == 4 || m == 6 ? 12 : 8; q += strlen((const char *)q) + 1; continue; }
        else break;
        if (!strcmp((const char *)s, want[w].member)) want[w].off = (int32_t)v;
        q = s + strlen((const char *)s) + 1;
      }
      if (want[w].off >= 0) break;
    }
  }
  free(t); free(at); return true;
}
