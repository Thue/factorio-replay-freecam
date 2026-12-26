/* In which version of Factorio was a replay recorded? The start of level-init.dat in the save (a zip file) tells: 3 numbers of 16 bits.
 * Unpacks only these few bytes. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct { const uint8_t *p, *end; uint32_t bits; int n; bool bad; } RvIn;
static int rv_take(RvIn *s, int k) {
  while (s->n < k) { if (s->p >= s->end) { s->bad = true; return 0; } s->bits |= (uint32_t)*s->p++ << s->n; s->n += 8; }
  int v = s->bits & ((1u << k) - 1); s->bits >>= k; s->n -= k; return v;
}
typedef struct { uint16_t count[16], symbol[320]; } RvTable;
static void rv_table(RvTable *t, const uint8_t *len, int n) {
  uint16_t at[16] = {0}; memset(t, 0, sizeof *t);
  for (int i = 0; i < n; i++) t->count[len[i]]++;
  t->count[0] = 0; for (int i = 1; i < 16; i++) at[i] = at[i-1] + t->count[i-1];
  for (int i = 0; i < n; i++) if (len[i]) t->symbol[at[len[i]]++] = i;
}
static int rv_symbol(RvIn *s, const RvTable *t) {
  int code = 0, first = 0, index = 0;
  for (int len = 1; len < 16; len++) {
    code |= rv_take(s, 1); if (s->bad) return -1;
    int c = t->count[len]; if (code - c < first) return t->symbol[index + (code - first)];
    index += c; first = (first + c) << 1; code <<= 1;
  }
  s->bad = true; return -1;
}
/* The first `want` bytes of deflated data. */
static bool rv_inflate(const uint8_t *z, size_t size, uint8_t *out, int want) {
  static const uint16_t lb[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258},
    db[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
  static const uint8_t le[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0}, order[] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
  RvIn s = {z, z + size, 0, 0, false}; int have = 0; RvTable a, d;
  while (have < want && !s.bad) {
    int last = rv_take(&s, 1), type = rv_take(&s, 2);
    if (type == 0) {
      rv_take(&s, s.n & 7); int k = rv_take(&s, 16); rv_take(&s, 16);
      while (k-- && have < want && !s.bad) out[have++] = rv_take(&s, 8);
    } else if (type == 3) return false;
    else {
      uint8_t l[320] = {0}; int nl = 288, nd = 30;
      if (type == 1) for (int i = 0; i < 318; i++) l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : i < 288 ? 8 : 5;
      else {
        uint8_t c[19] = {0}; nl = rv_take(&s, 5) + 257; nd = rv_take(&s, 5) + 1; int nc = rv_take(&s, 4) + 4;
        for (int i = 0; i < nc; i++) c[order[i]] = rv_take(&s, 3);
        rv_table(&a, c, 19);
        for (int i = 0; i < nl + nd && !s.bad; ) {
          int y = rv_symbol(&s, &a), rep = 1, v = y;
          if (y == 16) { if (!i) return false; v = l[i-1]; rep = 3 + rv_take(&s, 2); }
          else if (y == 17) { v = 0; rep = 3 + rv_take(&s, 3); } else if (y == 18) { v = 0; rep = 11 + rv_take(&s, 7); }
          if (s.bad || i + rep > nl + nd) return false;
          while (rep--) l[i++] = v;
        }
      }
      rv_table(&a, l, nl); rv_table(&d, l + nl, nd);
      while (have < want && !s.bad) {
        int y = rv_symbol(&s, &a); if (y == 256) break;
        if (y < 0) return false;
        if (y < 256) { out[have++] = y; continue; }
        if ((y -= 257) >= 29) return false;
        int k = lb[y] + rv_take(&s, le[y]), q = rv_symbol(&s, &d); if (q < 0 || q >= 30) return false;
        int back = db[q] + rv_take(&s, q < 2 ? 0 : q / 2 - 1); if (back > have) return false;
        for (; k-- && have < want; have++) out[have] = out[have - back];
      }
    }
    if (last) break;
  }
  return have >= want && !s.bad;
}
/* False: not a save with a replay, or not readable. */
static bool replay_version(FILE *f, unsigned v[3]) {
  static uint8_t b[70000], z[8192]; uint8_t h[30], o[8]; uint32_t w[3]; static const char name[] = "/level-init.dat";
  fseek(f, 0, SEEK_END); long size = ftell(f), tail = size < (long)sizeof b ? size : (long)sizeof b;
  if (tail < 22 || fseek(f, size - tail, SEEK_SET) || fread(b, 1, tail, f) != (size_t)tail) return false;
  long e = tail - 22; while (e >= 0 && memcmp(b + e, "PK\5\6", 4)) e--;
  if (e < 0) return false;
  memcpy(w, b + e + 12, 8);                          /* size and place of the directory */
  for (uint32_t at = w[1], end = w[0] + w[1]; at + 46 <= end; ) {
    uint8_t d[46]; char n[512] = ""; uint16_t k[3];
    if (fseek(f, at, SEEK_SET) || fread(d, 1, 46, f) != 46 || memcmp(d, "PK\1\2", 4)) return false;
    memcpy(k, d + 28, 6); if (k[0] < sizeof n && fread(n, 1, k[0], f) != k[0]) return false;
    at += 46 + k[0] + k[1] + k[2];
    if (k[0] < sizeof name || k[0] >= sizeof n || strcmp(n + k[0] - (sizeof name - 1), name)) continue;
    uint16_t method, l[2]; memcpy(&method, d + 10, 2); memcpy(w, d + 42, 4);
    if (fseek(f, w[0], SEEK_SET) || fread(h, 1, 30, f) != 30 || memcmp(h, "PK\3\4", 4)) return false;
    memcpy(l, h + 26, 4); if (fseek(f, l[0] + l[1], SEEK_CUR)) return false;
    size_t got = fread(z, 1, sizeof z, f); if (got < 8) return false;
    if (method == 0) memcpy(o, z, 8); else if (method != 8 || !rv_inflate(z, got, o, 8)) return false;
    uint16_t x[3]; memcpy(x, o, 6); for (int i = 0; i < 3; i++) v[i] = x[i];
    return x[0] > 0 && x[0] < 100;
  }
  return false;
}
