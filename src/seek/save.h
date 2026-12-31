// Saves (zip files) with a replay, and the checkpoints for it. Everything read is verified: a damaged checkpoint gives an error here,
// before the running game is closed. The only library is zstd (zstd/zstd.c).
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include "zstd/zstd.h"

namespace seek {
using Bytes = std::vector<uint8_t>;
namespace fs = std::filesystem;
struct Error : std::runtime_error { using std::runtime_error::runtime_error; };
struct BadCheckpoint : Error { using Error::Error; };             // another one may work; after other errors not
template <class T> T rd(const uint8_t *p) { T v; memcpy(&v, p, sizeof v); return v; }
template <class T> void put(Bytes &b, T v) { b.insert(b.end(), (uint8_t *)&v, (uint8_t *)&v + sizeof v); }

inline uint32_t crc32(const uint8_t *p, size_t n, uint32_t c = 0) {
  static const auto &t = *new auto([] {
    std::vector<uint32_t> t(8 * 256);
    for (uint32_t i = 0; i < 256; i++) { uint32_t x = i; for (int k = 0; k < 8; k++) x = x >> 1 ^ (x & 1 ? 0xedb88320 : 0); t[i] = x; }
    for (int s = 1; s < 8; s++) for (int i = 0; i < 256; i++) t[s * 256 + i] = t[(s - 1) * 256 + i] >> 8 ^ t[t[(s - 1) * 256 + i] & 255];
    return t;
  }());                                                          // never deleted: a thread may still use it when the game quits
  c = ~c;
  for (; n >= 8; n -= 8, p += 8) {
    uint64_t x = rd<uint64_t>(p) ^ c;
    c = 0; for (int i = 0; i < 8; i++) c ^= t[(7 - i) * 256 + (x >> 8 * i & 255)];
  }
  while (n--) c = c >> 8 ^ t[(c ^ *p++) & 255];
  return ~c;
}
inline uint32_t adler32(const uint8_t *p, size_t n) {
  uint32_t a = 1, b = 0;
  while (n) { size_t k = std::min<size_t>(n, 5552); n -= k; while (k--) { a += *p++; b += a; } a %= 65521; b %= 65521; }
  return b << 16 | a;
}

// Deflate decoder: canonical Huffman codes through one table each, of 2^longest code entries.
class Inflate {
  const uint8_t *p, *end; uint64_t bits = 0; int n = 0; Bytes &out; size_t used = 0, most;   // most: allowed size of the result
  struct Table { std::vector<uint16_t> e; int len = 0; };        // symbol << 4 | length of its code; 0: no such code
  void fill() { while (n <= 56) { if (p < end) bits |= (uint64_t)*p++ << n; else if (++used > 16) throw Error("compressed data ends early"); n += 8; } }
  uint32_t take(int k) { uint32_t v = bits & ((1ull << k) - 1); bits >>= k; n -= k; return v; }
  static Table table(const uint8_t *l, int count) {
    int c[16] = {}, next[16] = {}, left = 1; Table t;
    for (int i = 0; i < count; i++) c[l[i]]++;
    c[0] = 0;
    for (int i = 1; i < 16; i++) { if (c[i]) t.len = i; left = left * 2 - c[i]; if (left < 0) throw Error("bad compressed data"); next[i] = (next[i - 1] + c[i - 1]) << 1; }
    if (!t.len) t.len = 1;
    t.e.assign(1u << t.len, 0);
    for (int i = 0; i < count; i++) if (int k = l[i]) {
      uint32_t code = next[k]++, r = 0; for (int j = 0; j < k; j++) r |= (code >> j & 1) << (k - 1 - j);
      for (; r < t.e.size(); r += 1u << k) t.e[r] = i << 4 | k;
    }
    return t;
  }
  int symbol(const Table &t) { uint16_t e = t.e[bits & (t.e.size() - 1)]; if (!e) throw Error("bad compressed data"); take(e & 15); return e >> 4; }
public:
  Inflate(const uint8_t *from, size_t size, Bytes &o, size_t limit) : p(from), end(from + size), out(o), most(limit) {}
  void run() {
    static const uint16_t lb[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258},
      db[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const uint8_t le[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0},
      de[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13}, order[] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    size_t w = out.size(); const size_t start = w;
    auto room = [&](size_t k) {
      if (out.size() - w >= k) return;
      if (w - start > most) throw Error("compressed data is larger than expected");
      out.resize(std::max(std::min(out.size() * 2, start + most + 65536), w + k + 65536)); };
    for (bool last = false; !last;) {
      fill(); last = take(1); int type = take(2);
      if (type == 0) {
        take(n & 7); fill(); uint32_t k = take(16); if ((take(16) ^ 0xffff) != k) throw Error("bad compressed data");
        room(k); for (size_t have = n / 8 - used; k && have; have--, k--) out[w++] = take(8);   // read already
        if ((size_t)(end - p) < k) throw Error("compressed data ends early");
        if (k) { memcpy(&out[w], p, k); p += k; w += k; }
        continue;
      }
      if (type == 3) throw Error("bad compressed data");
      uint8_t l[320] = {}; int nl = 288, nd = 30;
      if (type == 1) { for (int i = 0; i < 288; i++) l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8; memset(l + 288, 5, 30); }
      else {
        nl = take(5) + 257; nd = take(5) + 1; int nc = take(4) + 4; uint8_t c[19] = {};
        if (nl > 286) throw Error("bad compressed data");
        for (int i = 0; i < nc; i++) { fill(); c[order[i]] = take(3); }
        Table t = table(c, 19);
        for (int i = 0; i < nl + nd;) {
          fill(); int s = symbol(t), rep = 1; uint8_t v = s;
          if (s == 16) { if (!i) throw Error("bad compressed data"); v = l[i - 1]; rep = 3 + take(2); }
          else if (s == 17) { v = 0; rep = 3 + take(3); } else if (s == 18) { v = 0; rep = 11 + take(7); }
          if (i + rep > nl + nd) throw Error("bad compressed data");
          while (rep--) l[i++] = v;
        }
      }
      Table a = table(l, nl), d = table(l + nl, nd);
      for (;;) {
        fill(); int s = symbol(a);
        if (s < 256) {                                           // up to 3 literals from one fill: 15 bits each
          room(300); out[w++] = s; s = symbol(a);
          if (s < 256) { out[w++] = s; continue; }
          fill();
        }
        if (s == 256) break;
        if ((s -= 257) >= 29) throw Error("bad compressed data");
        size_t k = lb[s] + take(le[s]); int q = symbol(d); if (q >= 30) throw Error("bad compressed data");
        size_t back = db[q] + take(de[q]); if (back > w - start) throw Error("bad compressed data");
        room(k); uint8_t *o = &out[w], *f = o - back; w += k;
        if (back >= k) memcpy(o, f, k); else while (k--) *o++ = *f++;
      }
    }
    out.resize(w);
  }
};
inline Bytes zlib_decompress(const Bytes &z) {
  if (z.size() < 6 || (z[0] & 15) != 8 || (z[0] * 256 + z[1]) % 31 || z[1] & 32) throw Error("not compressed as expected");
  Bytes o; o.reserve(z.size() * 4); Inflate(z.data() + 2, z.size() - 2, o, 64 << 20).run();      // (the game makes parts of 1 MB or less)
  uint32_t a = z[z.size() - 4] << 24 | z[z.size() - 3] << 16 | z[z.size() - 2] << 8 | z[z.size() - 1];
  if (adler32(o.data(), o.size()) != a) throw Error("wrong checksum");
  return o;
}

struct File {
  FILE *f; uint64_t length = 0;                                  // length: when reading
  File(const fs::path &p, bool write = false) {
#ifdef _WIN32
    f = _wfopen(p.c_str(), write ? L"wb" : L"rb");
#else
    f = fopen(p.c_str(), write ? "wb" : "rb");
#endif
    if (!f) throw Error("cannot open " + p.u8string());
    if (!write) { std::error_code ec; length = fs::file_size(p, ec); if (ec) length = 0; }
  }
  File(const File &) = delete;
  ~File() { if (f) fclose(f); }
  void seek(uint64_t at) {
#ifdef _WIN32
    int bad = _fseeki64(f, at, SEEK_SET);
#else
    int bad = fseeko(f, at, SEEK_SET);
#endif
    if (bad) throw Error("cannot read the file");
  }
  Bytes read(uint64_t at, size_t n) { if (at > length || n > length - at) throw Error("the file is too short"); Bytes b(n); seek(at); if (n && fread(b.data(), 1, n, f) != n) throw Error("the file is too short"); return b; }
  void write(const Bytes &b) { if (!b.empty() && fwrite(b.data(), 1, b.size(), f) != b.size()) throw Error("cannot write (disk full?)"); }
  void close() { FILE *g = f; f = nullptr; if (fclose(g)) throw Error("cannot write (disk full?)"); }
};

// Runs f(0) ... f(n-1) on some threads; passes on an error.
inline void parallel(size_t n, const std::function<void(size_t)> &f) {
  std::atomic<size_t> next{0}; std::atomic<bool> failed{false}; std::string what;
  auto work = [&] { for (size_t i; !failed && (i = next++) < n;) try { f(i); } catch (const std::exception &e) { if (!failed.exchange(true)) what = e.what(); } };
  std::vector<std::thread> t; size_t k = std::min<size_t>({n, 8, std::max(1u, std::thread::hardware_concurrency() / 2)});
  try { for (size_t i = 1; i < k; i++) t.emplace_back(work); } catch (const std::system_error &) {}    // then with fewer
  work(); for (auto &x : t) x.join();
  if (failed) throw Error(what);
}

// A new zip file; it gets its name when it is complete.
class Zip {
  fs::path out, tmp; File f; Bytes dir; uint64_t pos = 0; uint16_t count = 0; bool done = false;
  static fs::path with_tmp(fs::path p) { p += ".tmp"; return p; }
public:
  explicit Zip(const fs::path &p) : out(p), tmp(with_tmp(p)), f(tmp, true) {}
  ~Zip() { if (!done) { try { f.close(); } catch (const Error &) {} std::error_code ec; fs::remove(tmp, ec); } }
  void add(const std::string &name, uint16_t method, uint32_t crc, uint64_t packed_size, uint64_t size, const std::vector<const Bytes *> &data) {
    Bytes h; if (pos + packed_size > 0xfffff000 || size > 0xfffff000) throw Error("the save is too large");
    auto common = [&](Bytes &b) { put<uint16_t>(b, 20); put<uint16_t>(b, 0x800); put(b, method); put<uint32_t>(b, 0x210000); put(b, crc);
      put<uint32_t>(b, packed_size); put<uint32_t>(b, size); put<uint16_t>(b, name.size()); put<uint16_t>(b, 0); };
    put<uint32_t>(h, 0x04034b50); common(h); h.insert(h.end(), name.begin(), name.end());
    put<uint32_t>(dir, 0x02014b50); put<uint16_t>(dir, 20); common(dir); put<uint16_t>(dir, 0); put<uint16_t>(dir, 0); put<uint16_t>(dir, 0);
    put<uint32_t>(dir, 0); put<uint32_t>(dir, pos); dir.insert(dir.end(), name.begin(), name.end());
    f.write(h); for (auto *b : data) f.write(*b);
    pos += h.size() + packed_size; count++;
  }
  void add_zstd(const std::string &name, const Bytes &b) {
    Bytes z(ZSTD_compressBound(b.size())); size_t n = ZSTD_compress(z.data(), z.size(), b.data(), b.size(), 1); if (ZSTD_isError(n)) throw Error("cannot compress");
    z.resize(n); add(name, 93, crc32(b.data(), b.size()), n, b.size(), {&z});
  }
  void finish() {
    Bytes e; put<uint32_t>(e, 0x06054b50); put<uint32_t>(e, 0); put(e, count); put(e, count); put<uint32_t>(e, dir.size()); put<uint32_t>(e, pos); put<uint16_t>(e, 0);
    f.write(dir); f.write(e); f.close(); done = true; std::error_code ec; fs::rename(tmp, out, ec); if (ec) { fs::remove(tmp); throw Error("cannot write (" + ec.message() + ")"); }
  }
};

struct Entry { std::string name; uint16_t method; uint32_t crc; uint64_t packed, size, at; };   // at: position of its header
class Save {
  fs::path path; File file;
public:
  std::string root;                                              // the folder in the zip, with "/"
  std::vector<Entry> files;                                      // names without that folder
  explicit Save(const fs::path &p) : path(p), file(p) {
    uint64_t len = fs::file_size(p); size_t tail = std::min<uint64_t>(len, 65536 + 22 + 20);
    Bytes b = file.read(len - tail, tail); int64_t e = -1;
    for (int64_t i = (int64_t)tail - 22; i >= 0 && e < 0; i--) if (rd<uint32_t>(&b[i]) == 0x06054b50) e = i;
    if (e < 0) throw Error("not a zip file");
    uint64_t count = rd<uint16_t>(&b[e + 10]), size = rd<uint32_t>(&b[e + 12]), at = rd<uint32_t>(&b[e + 16]);
    if (at == 0xffffffff || count == 0xffff) throw Error("zip files over 4 GB are not supported");
    if (at + size > len) throw Error("damaged zip file");
    Bytes d = file.read(at, size); size_t i = 0;
    std::vector<Entry> all;
    while (count--) {
      if (i + 46 > d.size() || rd<uint32_t>(&d[i]) != 0x02014b50) throw Error("damaged zip file");
      size_t n = rd<uint16_t>(&d[i + 28]), skip = rd<uint16_t>(&d[i + 30]) + rd<uint16_t>(&d[i + 32]);
      if (i + 46 + n + skip > d.size()) throw Error("damaged zip file");
      Entry x{std::string((char *)&d[i + 46], n), rd<uint16_t>(&d[i + 10]), rd<uint32_t>(&d[i + 16]), rd<uint32_t>(&d[i + 20]), rd<uint32_t>(&d[i + 24]), rd<uint32_t>(&d[i + 42])};
      if (rd<uint16_t>(&d[i + 8]) & 1) throw Error("encrypted zip file");
      i += 46 + n + skip; if (n && x.name.back() != '/') all.push_back(x);
    }
    for (auto &x : all) {
      size_t s = x.name.find('/'); if (s == std::string::npos) continue;
      std::string n = x.name.substr(s + 1); if (n == "level.dat0" || n == "level.datmetadata" || n == "level.dat" || n == "level.raw") { root = x.name.substr(0, s + 1); break; }
    }
    if (root.empty()) throw Error("not a save");
    for (auto &x : all) if (!x.name.compare(0, root.size(), root)) { x.name.erase(0, root.size()); files.push_back(x); }
  }
  static bool shared(const Entry &x) { return x.name.rfind("replay-checkpoints/", 0) == 0; }       // see Replay::share
  const Entry *find(const std::string &n) const { for (auto &x : files) if (x.name == n) return &x; return nullptr; }
  Bytes packed(const Entry &x) {
    Bytes h = file.read(x.at, 30); if (rd<uint32_t>(&h[0]) != 0x04034b50) throw Error("damaged zip file");
    return file.read(x.at + 30 + rd<uint16_t>(&h[26]) + rd<uint16_t>(&h[28]), x.packed);
  }
  static Bytes unpack(const Entry &x, Bytes b) {
    if (x.method == 8) { Bytes o; o.reserve(std::min<uint64_t>(x.size, b.size() * 8 + 65536)); Inflate(b.data(), b.size(), o, x.size).run(); b.swap(o); }
    else if (x.method == 93) { if (x.size > b.size() * 1000 + 65536) throw Error(x.name + " is damaged"); Bytes o(x.size); size_t n = ZSTD_decompress(o.data(), o.size(), b.data(), b.size()); if (ZSTD_isError(n) || n != x.size) throw Error(x.name + " is damaged"); b.swap(o); }
    else if (x.method) throw Error("unknown compression");
    if (b.size() != x.size || crc32(b.data(), b.size()) != x.crc) throw Error(x.name + " is damaged");
    return b;
  }
  Bytes read(const std::string &n, uint64_t most = UINT64_MAX) { auto *x = find(n); if (!x) throw Error("no " + n + " in the save"); if (x->size > most) throw Error(n + " is too large"); return unpack(*x, packed(*x)); }
  // The uncompressed map, in parts: level.dat0, level.dat1, ... are each compressed. Our own files have it as level.raw.
  std::vector<Bytes> level() {
    if (find("level.raw")) return {read("level.raw")};
    std::vector<std::pair<int, const Entry *>> p;
    for (auto &x : files) if (x.name.size() > 9 && !x.name.compare(0, 9, "level.dat") && x.name.find_first_not_of("0123456789", 9) == std::string::npos) p.push_back({atoi(&x.name[9]), &x});
    if (p.empty()) throw Error("no map in the save");
    std::sort(p.begin(), p.end()); std::vector<Bytes> in, out(p.size());
    for (size_t i = 0; i < p.size(); i++) { if (p[i].first != (int)i) throw Error("a part of the map is missing"); in.push_back(packed(*p[i].second)); }
    parallel(p.size(), [&](size_t i) { out[i] = zlib_decompress(unpack(*p[i].second, std::move(in[i]))); });
    return out;
  }
  // A copy of this save with other contents for some files (given in parts; stored without compression), and without the checkpoints in it.
  void write_as(const fs::path &out, const std::vector<std::pair<std::string, std::vector<Bytes>>> &changed) {
    std::error_code ec; if (fs::equivalent(out, path, ec)) throw Error("the new save would replace the replay");
    Zip z(out);
    for (auto &x : files) {
      if (shared(x) || std::any_of(changed.begin(), changed.end(), [&](auto &c) { return c.first == x.name; })) continue;
      Bytes b = packed(x); z.add(root + x.name, x.method, x.crc, x.packed, x.size, {&b});
    }
    for (auto &[n, parts] : changed) {
      uint32_t c = 0; uint64_t size = 0; std::vector<const Bytes *> d;
      for (auto &b : parts) { c = crc32(b.data(), b.size(), c); size += b.size(); d.push_back(&b); }
      z.add(root + n, 0, c, size, size, d);
    }
    z.finish();
  }
};

// The checkpoints of a replay are kept in <folder>/<crc of replay.dat>-<its length>/<tick>.zip
class Replay {
  Bytes data;                                                    // replay.dat
  std::string own_id;
  static constexpr uint64_t GB = 1ull << 30;                     // more than any real replay.dat
  static std::string id(const Entry &x) { char n[40]; snprintf(n, sizeof n, "%08x-%llu", x.crc, (unsigned long long)x.size); return n; }
  // The number of the replay in the name of a folder: "<8 hex digits>-<digits>", alone or in brackets after the name; or "". For a
  // shared replay " shared <8 hex digits>" follows: its checkpoints are somebody else's, and must not be used for one's own copy of the same replay.
  static std::string number(const fs::path &p) {
    std::string n = p.filename().u8string(); size_t b = n.rfind('(');
    if (!n.empty() && n.back() == ')' && b != n.npos) n = n.substr(b + 1, n.size() - b - 2);
    std::string m = n; if (size_t s = n.find(" shared "); s != n.npos) { if (n.size() != s + 16 || n.find_first_not_of("0123456789abcdef", s + 8) != n.npos) return ""; m.resize(s); }
    bool ok = m.size() > 9 && m[8] == '-' && m.find_first_not_of("0123456789abcdef") == 8 && m.find_first_not_of("0123456789", 9) == m.npos;
    return ok ? n : "";
  }
  // Calls f for everything in a folder; what cannot be read is left out.
  template <class F> static void each(const fs::path &folder, F f) {
    std::error_code ec; fs::directory_iterator i(folder, ec), end;
    for (; !ec && i != end; i.increment(ec)) try { f(*i); } catch (const std::exception &) {}
  }
  static int64_t point(const fs::path &p, const char *type = ".zip") {      // the tick of a checkpoint (or of its picture), or -1 if it is another file
    std::string n = p.stem().u8string();
    return p.extension() == type && !n.empty() && n.size() < 16 && n.find_first_not_of("0123456789") == std::string::npos ? std::stoll(n) : -1;
  }
  // The checksum record of a tick: type (1 or 3 bytes), tick (u64), player (1 or 3 bytes), checksum (u32), tick - 1 (u64).
  bool checksum(uint64_t tick, size_t &from, size_t &to) const {
    uint64_t before = tick - 1; const uint8_t *b = data.data(), *e = b + data.size(), *p = b;
    while ((p = std::search(p, e, std::boyer_moore_horspool_searcher<const uint8_t *>((uint8_t *)&tick, (uint8_t *)&tick + 8))) != e) {
      for (int w : {1, 3}) if (p > b && p + 20 + w <= e && !memcmp(p + 12 + w, &before, 8)) { from = p - b - 1; to = p - b + 20 + w; return true; }
      p++;
    }
    return false;
  }
public:
  fs::path path, store; std::set<uint64_t> points, bad; uint64_t bytes = 0, all = 0;   // on the disk: for this replay, for all replays
  std::set<uint64_t> pictures;                                   // <tick>.jpg: what the player saw at a checkpoint
  uint64_t near_tick = 0; fs::path near_file;                    // a temporary checkpoint, for going back in small steps; 0: none
  std::map<uint64_t, std::string> marks;                         // moments that the user marked, with a checkpoint exactly there: tick, name
  static constexpr uint64_t unknown = 1ull << 60;
  uint64_t save_size = 0;                                        // of the replay, without checkpoints in it
  uint64_t limit, keep_free, available = 0;                      // limit: for the checkpoints of this replay; keep_free: so much of the disk stays free

  Replay(const fs::path &replay, const fs::path &folder, uint64_t max_bytes, uint64_t free_bytes = 5000000000) : path(replay), limit(max_bytes), keep_free(free_bytes) {
    Save s(replay); if (!s.find("level-init.dat")) throw Error("no replay in the save");
    data = s.read("replay.dat", GB); auto *x = s.find("replay.dat"); for (auto &f : s.files) if (!Save::shared(f)) save_size += f.packed;
    std::string n = own_id = id(*x);
    if (auto *p = s.find(PACK)) { char c[20]; snprintf(c, sizeof c, " shared %08x", p->crc); n += c; }
    fs::create_directories(folder);
    each(folder, [&](auto &d) { if (number(d.path()) == n) store = d.path(); });     // (the save may have got another name)
    if (store.empty()) {
      auto name = replay.stem().native(); size_t k = std::min<size_t>(name.size(), 60);
      while (k && k < name.size() && (sizeof name[0] == 1 ? (name[k] & 0xc0) == 0x80 : (name[k] & 0xfc00) == 0xdc00)) k--;     // not in the middle of a letter
      name.resize(k); store = folder / fs::path(name); store += " ("; store += n; store += ")";
    }
    fs::create_directories(store);
    std::error_code ec; fs::last_write_time(store, fs::file_time_type::clock::now(), ec);       // most recently used
    each(store, [&](auto &f) { if (unfinished(f.path()) && fs::file_time_type::clock::now() - f.last_write_time() > std::chrono::hours(1)) fs::remove(f.path()); });
    count();
  }
  // A temporary file (saving-123.zip, start-123.zip). A game that crashed leaves them behind.
  static bool unfinished(const fs::path &p) {
    std::string s; auto name = p.filename().native(); for (auto c : name) s += c > 0 && c < 127 ? (char)c : '?';
    size_t k = s.rfind("saving-", 0) == 0 ? 7 : s.rfind("start-", 0) == 0 || s.rfind("share-", 0) == 0 || s.rfind("found-", 0) == 0 ? 6 : s.rfind("near-", 0) == 0 || s.rfind("play-", 0) == 0 ? 5 : 0, e = s.find_first_not_of("0123456789", k);
    return k && e != k && e != std::string::npos && (s.substr(e) == ".zip" || s.substr(e) == ".zip.tmp" || s.substr(e) == ".tmp.zip");
  }
  // Another game may use the same folder, or the user deletes something there, so this is called often. Temporary files count too.
  void count() {
    uint64_t sum = 0, own = 0; std::set<uint64_t> found, seen;
    each(store.parent_path(), [&](auto &d) {
      uint64_t n = 0; std::error_code ec; if (number(d.path()).empty()) return;
      each(d.path(), [&](auto &f) { auto k = f.file_size(ec); if (!ec) n += k; });
      sum += n; if (d.path() != store) return;
      own = n; each(store, [&](auto &f) { if (int64_t t = point(f.path()); t > 0 && !bad.count(t)) found.insert(t); else if ((t = point(f.path(), ".jpg")) >= 0) seen.insert(t); }); });
    points.swap(found); pictures.swap(seen); read_marks();
    all = sum; bytes = own;
    std::error_code ec; auto s = fs::space(store, ec); if (ec) s = fs::space(store.parent_path().parent_path(), ec);
    available = ec ? unknown : s.available;
  }
  // marks.txt, one per line: the tick, a space, the name. The user may edit it, or copy it to somebody with the same replay.
  void read_marks() {
    marks.clear(); std::ifstream f(store / "marks.txt", std::ios::binary); std::string s(MARKS_SIZE, 0); f.read(&s[0], s.size()); s.resize(f.gcount());
    std::istringstream t(s); parse_marks(t, marks);
  }
  // At most `most` bytes, without control characters (also those that turn the direction of the text) and without anything that is not UTF-8: the game draws this text.
  static std::string clean(const std::string &s, size_t most) {
    std::string o;
    for (size_t i = 0; i < s.size();) {
      uint8_t c = s[i]; int n = c < 0x80 ? 1 : c >= 0xc2 && c < 0xe0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : c >= 0xf0 && c < 0xf5 ? 4 : 0;
      bool ok = n && i + n <= s.size(); for (int k = 1; ok && k < n; k++) ok = (s[i + k] & 0xc0) == 0x80;
      if (ok && n > 2) { uint8_t d = s[i + 1]; ok = !(c == 0xe0 && d < 0xa0) && !(c == 0xed && d > 0x9f) && !(c == 0xf0 && d < 0x90) && !(c == 0xf4 && d > 0x8f); }
      if (o.size() + (ok ? n : 1) > most) break;
      if (!ok) { o += '?'; i++; } else if (c < 32 || c == 127) { o += ' '; i++; }
      else if ((c == 0xc2 && (uint8_t)s[i + 1] < 0xa0) || (c == 0xe2 && turns(s[i + 1], s[i + 2]))) { o += ' '; i += n; } else { o.append(s, i, n); i += n; }
    }
    return o;
  }
  static bool turns(uint8_t b, uint8_t c) { return (b == 0x80 && (c == 0x8e || c == 0x8f || (c >= 0xaa && c <= 0xae))) || (b == 0x81 && c >= 0xa6 && c <= 0xa9); }
  static constexpr size_t MARKS_SIZE = 4000000, MARKS = 10000, SHARED = 1000;      // SHARED: checkpoints or marks in a shared replay
  static void parse_marks(std::istream &f, std::map<uint64_t, std::string> &marks, size_t most = MARKS) {
    std::string line; for (; marks.size() < most && std::getline(f, line);) {
      line = clean(line, 200);
      while (!line.empty() && line.back() == ' ') line.pop_back();
      size_t k = line.find_first_not_of("0123456789"); if (k == std::string::npos) k = line.size();
      if (k && k < 16 && (k == line.size() || line[k] == ' ')) marks[std::stoull(line)] = k < line.size() ? line.substr(k + 1) : "";
    }
  }
  std::string marks_text() const {
    std::string s = "# Marked moments of this replay: tick (60 per second) and name\n"; for (auto &[t, name] : marks) s += std::to_string(t) + ' ' + name + '\n';
    return s;
  }
  bool write_marks() const {
    std::error_code ec; fs::create_directories(store, ec); fs::path tmp = store / "marks.tmp";
    { std::ofstream f(tmp, std::ios::binary); f << marks_text(); f.close(); if (!f) return false; }
    fs::rename(tmp, store / "marks.txt", ec); return !ec;
  }
  bool limited() const { return limit < bytes + available - std::min(bytes + available, keep_free); }      // room() is the limit, not the disk
  // Space for the checkpoints of this replay, those there are included.
  uint64_t room() const { return std::min(limit, bytes + available > keep_free ? bytes + available - keep_free : 0); }
  fs::path file(uint64_t tick) const { return store / (std::to_string(tick) + ".zip"); }
  fs::path picture(uint64_t tick) const { return store / (std::to_string(tick) + ".jpg"); }
  // The game shows these files, and they may come from anybody: only a JPEG of a normal size.
  static constexpr size_t PICTURE = 4000000;
  static bool good_picture(const Bytes &b, int *width = nullptr, int *height = nullptr) {
    if (b.size() < 100 || b.size() > PICTURE || b[0] != 0xff || b[1] != 0xd8 || b[b.size() - 2] != 0xff || b.back() != 0xd9) return false;      // (without its end it is not complete)
    for (size_t p = 2; p + 9 < b.size() && b[p] == 0xff;) {
      uint8_t t = b[p + 1]; if (t < 0xc0 || (t > 0xc2 && t < 0xdb && t != 0xc4) || t == 0xff) return false;      // strict, so that the game cannot find another size than this does: no filling, no other kinds, no image data yet
      size_t n = b[p + 2] << 8 | b[p + 3]; if (n < 2) return false;
      if (t >= 0xc0 && t <= 0xc2) { int h = b[p + 5] << 8 | b[p + 6], w = b[p + 7] << 8 | b[p + 8]; if (width) *width = w, *height = h; return w >= 16 && h >= 16 && w <= 4096 && h <= 4096; }
      p += n + 2;
    }
    return false;
  }
  bool good_picture(uint64_t tick, int *w = nullptr, int *h = nullptr) const { std::ifstream f(picture(tick), std::ios::binary); Bytes b(PICTURE + 1); f.read((char *)b.data(), b.size()); b.resize(f.gcount()); return good_picture(b, w, h); }
  // One that is in a save, such as the preview of an autosave. No picture is no problem.
  void take_picture(Save &s, const std::string &name, uint64_t tick) {
    std::error_code ec; auto *x = s.find(name); if (!x || x->size > PICTURE || room() < bytes + x->size || good_picture(tick)) return;
    try {
      Bytes b = s.read(name, PICTURE); if (!good_picture(b)) return;
      fs::path tmp = store / ("found-" + std::to_string(tick) + ".zip.tmp"); { std::ofstream f(tmp, std::ios::binary); f.write((const char *)b.data(), b.size()); f.close(); if (!f) { fs::remove(tmp, ec); return; } }
      fs::rename(tmp, picture(tick), ec); if (ec) fs::remove(tmp, ec); else { bytes += b.size(); available -= std::min<uint64_t>(available, b.size()); }
    } catch (const std::exception &) {}
  }
  void add(uint64_t tick) { bad.erase(tick); count(); }
  // Not usable. The file stays, until a new checkpoint for the same tick replaces it: this program never deletes any.
  void ignore(uint64_t tick) { points.erase(tick); bad.insert(tick); }
  // ... and it should not be tried again next time.
  void refuse(uint64_t tick) { ignore(tick); std::error_code ec; fs::path to = file(tick); to.replace_extension(".bad"); fs::rename(file(tick), to, ec); fs::remove(picture(tick), ec); pictures.erase(tick); }
  // Is the replay still there and the same? Before the running game is closed.
  void check() const { Save s(path); auto *x = s.find("replay.dat"); if (!x || id(*x) != own_id) throw Error("the replay file has changed"); s.read("level-init.dat", GB); }
  // How far apart new checkpoints must be to have enough space until the end; `size`: of one. 0: there is no space.
  uint64_t plan(uint64_t end, uint64_t every, uint64_t size) const {
    uint64_t r = room(), n = r > bytes ? (r - bytes) / size : 0;
    for (uint64_t d = every; d < end; d += every) {
      uint64_t missing = 0;
      for (uint64_t t = d; t < end && missing <= n; t += d) { auto p = points.lower_bound(t - d / 2); missing += p == points.end() || *p > t + d / 2; }
      if (missing <= n) return d;
    }
    return n ? std::max(end / 2, every) : 0;
  }

  // Where in replay.dat the inputs from this tick on begin, without the checksum of the tick itself: that one is about the tick before, which the game will not have seen.
  // `sum`: length of that checksum, 0 if there is none in this tick.
  size_t inputs_at(uint64_t tick, size_t *sum = nullptr) const {
    uint64_t first = tick / 60 * 60; size_t a0, a1, b0, b1; if (sum) *sum = 0;
    if (!checksum(first, a0, a1) || !checksum(first + 60, b0, b1)) throw Error("the tick is outside the replay");
    if (tick == first) { if (sum) *sum = a1 - a0; return a1; }
    for (size_t p = a1 + 1; p < b0 + 2 && p + 8 <= data.size(); p++) {
      uint64_t t = rd<uint64_t>(&data[p]);
      if (t < tick || t > first + 60) continue;
      bool wide = p >= a1 + 3 && data[p - 3] == 0xff && data[p - 1] < 4;                        // type: 1 byte, or ff and u16
      return p - (wide ? 3 : 1);
    }
    throw Error("no inputs after the tick");
  }
  Bytes inputs_from(uint64_t tick) const { return Bytes(data.begin() + inputs_at(tick), data.end()); }
  // Not in the last, incomplete second of the replay: it has no checksum after it.
  bool usable(uint64_t tick) const { try { inputs_at(tick); return true; } catch (const Error &) { return false; } }
  // The replay's save, but starting with the state of a checkpoint.
  void start_at(uint64_t tick, const fs::path &out) const {
    std::vector<std::pair<std::string, std::vector<Bytes>>> x;
    try {
      Save c(tick == near_tick ? near_file : file(tick));
      x.push_back({"level-init.dat", c.level()}); x.push_back({"script-init.dat", {c.read("script.dat")}}); x.push_back({"replay.dat", {inputs_from(tick)}});
    } catch (const Error &e) { throw BadCheckpoint(e.what()); }
    check();
    Save(path).write_as(out, x);
  }

  // ---- the player's own saves of this run ----
  // An autosave has the same contents as a checkpoint. It belongs to this replay if the map was the same at the start and all inputs recorded until
  // then are the beginning of this replay's: not so if the player loaded an older save afterwards, or in another run.
  static uint64_t tick_of(Save &s) {                             // it follows the pictures for the end of the game
    auto *x = s.find("level.dat0"); if (!x) throw Error("no map in the save");
    Bytes b = zlib_decompress(Save::unpack(*x, s.packed(*x))); static const char name[] = "/defeat.png"; auto e = b.begin() + std::min<size_t>(b.size(), 20000), p = std::search(b.begin(), e, name, name + 11);
    if (e - p < 20 || p[11] > 1) throw Error("cannot find the tick in the save");
    return rd<uint64_t>(&p[12]);
  }
  // Makes checkpoints from the saves in these folders; the saves themselves stay as they are. Returns how many; `left_out`: too little space for them. `tmp`: a file to work with.
  size_t adopt(const std::vector<fs::path> &folders, const fs::path &tmp, size_t &left_out, const std::atomic<bool> &cancel) {
    left_out = 0; Save own(path); const Entry *start = own.find("level-init.dat"); std::map<uint64_t, fs::path> found; std::set<fs::path> seen; if (!start) return 0;
    for (auto &folder : folders) if (seen.insert(folder).second) each(folder, [&](auto &d) {
      const fs::path &p = d.path(); if (cancel || p.extension() != ".zip" || p.stem().extension() == ".tmp" || !d.is_regular_file()) return;
      Save s(p); auto *a = s.find("level-init.dat"), *r = s.find("replay.dat");      // most saves are of other games: only their list of files is read
      if (!a || !r || a->crc != start->crc || a->size != start->size || r->size >= data.size()) return;
      Bytes b = s.read("replay.dat", data.size()); if (memcmp(b.data(), data.data(), b.size())) return;
      uint64_t t = tick_of(s); size_t sum, at = inputs_at(t, &sum); std::error_code ec; fs::path refused = file(t); refused.replace_extension(".bad");
      if (t >= 60 && (b.size() == at || b.size() + sum == at) && !fs::exists(file(t), ec) && !fs::exists(refused, ec)) found[t] = p;
    });
    size_t done = 0; fs::create_directories(store); count();
    for (auto i = found.rbegin(); i != found.rend() && !cancel; ++i) try {      // the late ones first: going there without them takes longest
      Save s(i->second); std::vector<const Entry *> x; uint64_t n = 0;
      for (auto &f : s.files) if ((f.name.rfind("level.dat", 0) == 0 && f.name.find_first_not_of("0123456789", 9) == f.name.npos && f.name.size() > 9) || f.name == "script.dat") { x.push_back(&f); n += f.packed; }
      if (room() < bytes + n) { left_out++; continue; }
      { Zip z(tmp); for (auto *f : x) { Bytes b = s.packed(*f); z.add("c/" + f->name, f->method, f->crc, f->packed, f->size, {&b}); } z.finish(); }
      if (Save c(tmp); tick_of(c) != i->first) continue;          // (overwritten meanwhile)
      fs::rename(tmp, file(i->first)); take_picture(s, "preview.jpg", i->first); bytes += n; available -= std::min(available, n); done++;
    } catch (const std::exception &) {}
    std::error_code ec; fs::remove(tmp, ec); return done;
  }

  // ---- a replay with checkpoints in it, for others ----
  // The save, with two more files that the game ignores: replay-checkpoints/checkpoints.zst (one after the other, so that zstd finds what they
  // have in common: tick, size of the map, size of script.dat (u64), the map, script.dat, crc32 of all this) and replay-checkpoints/marks.txt. Since v1.3 also <tick>.jpg, which older versions ignore.
  static constexpr const char *PACK = "replay-checkpoints/checkpoints.zst", *PACK_MARKS = "replay-checkpoints/marks.txt", *PICTURES = "replay-checkpoints/";
  static constexpr int WINDOW = 27;                              // 128 MB of memory for unpacking: more than one checkpoint
  // Which n to include: those of the marks, then always one where most time would be needed for simulating. The square of the size stands for the time of a tick (measured: 2 to 3), and leaves some for the early part.
  std::vector<uint64_t> choose(size_t n) const {
    std::vector<uint64_t> t(points.begin(), points.end()); while (!t.empty() && !usable(t.back())) t.pop_back();
    n = std::min(n, SHARED); std::vector<double> cost{0}; std::error_code ec;      // cost: from the start to t[i]
    for (size_t i = 0; i < t.size(); i++) { double size = fs::file_size(file(t[i]), ec); if (ec) size = 0; cost.push_back(cost[i] + (t[i] - (i ? t[i - 1] : 0)) * size * size); }
    std::set<size_t> chosen{0};                                  // index + 1; 0: the start of the replay
    for (size_t i = 0; i < t.size() && chosen.size() <= SHARED; i++) if (marks.count(t[i])) chosen.insert(i + 1);
    while (chosen.size() <= n && chosen.size() <= t.size()) {
      double worst = -1; size_t from = 0, to = 0;
      for (auto a = chosen.begin(); a != chosen.end(); ++a) {
        auto b = std::next(a); size_t e = b == chosen.end() ? t.size() + 1 : *b; if (e - *a < 2) continue;
        if (double c = cost[e == t.size() + 1 ? e - 1 : e] - cost[*a]; c > worst) worst = c, from = *a, to = e;
      }
      if (worst < 0) break;
      double middle = cost[from] + worst / 2; size_t best = from + 1;
      for (size_t i = from + 1; i < to; i++) if (std::abs(cost[i] - middle) < std::abs(cost[best] - middle)) best = i;
      chosen.insert(best);
    }
    std::vector<uint64_t> r; for (size_t i : chosen) if (i) r.push_back(t[i - 1]);
    return r;
  }
  // How large it will be, roughly: measured with 5 to 40 checkpoints of a large base.
  uint64_t shared_size(const std::vector<uint64_t> &ticks) const {
    uint64_t sum = 0; std::error_code ec; for (auto t : ticks) if (auto n = fs::file_size(file(t), ec); !ec) sum += n;
    return save_size + sum * 3 / 10;
  }
  // A new name next to the replay: "<name> (20 checkpoints).zip"
  fs::path shared_name(size_t n) const {
    std::string s = path.stem().u8string(); size_t b = s.rfind(" ("); if (b != s.npos && b && s.back() == ')' && s.find(" checkpoint", b) != s.npos) s.resize(b);
    s += " (" + std::to_string(n) + (n == 1 ? " checkpoint" : " checkpoints"); std::error_code ec;
    for (int i = 1;; i++) { fs::path p = path.parent_path() / fs::u8path(s + (i > 1 ? ", " + std::to_string(i) : "") + ").zip"); if (i > 999 || !fs::exists(p, ec)) return p; }
  }
  void share(const fs::path &out, const std::vector<uint64_t> &ticks, const std::function<void(size_t)> &progress = {}) const {
    std::unique_ptr<ZSTD_CCtx, size_t (*)(ZSTD_CCtx *)> c(ZSTD_createCCtx(), ZSTD_freeCCtx); std::vector<Bytes> packed; Bytes buffer(1 << 20);
    for (auto [p, v] : {std::pair{ZSTD_c_compressionLevel, 9}, {ZSTD_c_windowLog, WINDOW}, {ZSTD_c_enableLongDistanceMatching, 1}, {ZSTD_c_checksumFlag, 1}}) ZSTD_CCtx_setParameter(c.get(), p, v);
    auto add = [&](const Bytes &b, ZSTD_EndDirective end) {
      ZSTD_inBuffer in{b.data(), b.size(), 0}; size_t left;
      do {
        ZSTD_outBuffer o{buffer.data(), buffer.size(), 0}; left = ZSTD_compressStream2(c.get(), &o, &in, end); if (ZSTD_isError(left)) throw Error("cannot compress");
        if (o.pos) packed.emplace_back(buffer.begin(), buffer.begin() + o.pos);
      } while (end == ZSTD_e_end ? left > 0 : in.pos < in.size);
    };
    for (size_t i = 0; i < ticks.size(); i++) {
      if (progress) progress(i);
      Save s(file(ticks[i])); auto map = s.level(); Bytes script = s.read("script.dat"), h; uint64_t size = 0; for (auto &m : map) size += m.size();
      put(h, ticks[i]); put(h, size); put<uint64_t>(h, script.size()); uint32_t c = crc32(h.data(), h.size());
      add(h, ZSTD_e_continue); for (auto &m : map) { c = crc32(m.data(), m.size(), c); add(m, ZSTD_e_continue); }
      add(script, ZSTD_e_continue); Bytes end; put(end, crc32(script.data(), script.size(), c)); add(end, ZSTD_e_continue);
    }
    add({}, ZSTD_e_end); check();
    std::string m = marks_text(); std::vector<std::pair<std::string, std::vector<Bytes>>> x; x.push_back({PACK, std::move(packed)}); x.push_back({PACK_MARKS, {Bytes(m.begin(), m.end())}});
    for (auto t : ticks) if (good_picture(t)) { std::ifstream f(picture(t), std::ios::binary); x.push_back({PICTURES + std::to_string(t) + ".jpg", {Bytes(std::istreambuf_iterator<char>(f), {})}}); }
    Save(path).write_as(out, x);
  }
  // Unpacks the checkpoints of a shared replay, once: the user may delete them again. Returns how many; `left_out`: too little space for them.
  size_t unpack_shared(size_t &left_out) {
    left_out = 0; Save s(path); auto *x = s.find(PACK); if (!x) return 0;
    char n[40]; snprintf(n, sizeof n, "unpacked-%08x.txt", x->crc); if (fs::exists(store / n)) return 0;
    // The file may be from anybody, and a small one can become very large. Real ones: a map has 1 MB for each part of the save's own map, a bit
    // more or less, and all maps together are 10 to 40 times as large as the pack.
    const char *damaged = "the checkpoints in the save are damaged"; size_t parts = 0; for (auto &f : s.files) parts += f.name.rfind("level.dat", 0) == 0 && f.size > 1000;
    const uint64_t most = std::min<uint64_t>(2048, std::max<uint64_t>(512, parts * 4)) << 20; uint64_t left = x->packed * 100 + GB;
    if (x->size > x->packed * 2 + 65536) throw Error(damaged);   // (somebody may have packed the save again)
    Bytes b = s.read(PACK); ZSTD_inBuffer in{b.data(), b.size(), 0};
    std::unique_ptr<ZSTD_DCtx, size_t (*)(ZSTD_DCtx *)> d(ZSTD_createDCtx(), ZSTD_freeDCtx); ZSTD_DCtx_setParameter(d.get(), ZSTD_d_windowLogMax, WINDOW); bool end = false;
    auto get = [&](uint64_t size) {                              // in steps: the size may be nonsense
      Bytes o; if (size > most || size > left) throw Error(damaged); left -= size;
      while (o.size() < size && !end) {
        size_t had = o.size(); o.resize(std::min<uint64_t>(size, had + (64 << 20))); ZSTD_outBuffer q{o.data(), o.size(), had}; size_t was = in.pos, r = ZSTD_decompressStream(d.get(), &q, &in);
        if (ZSTD_isError(r)) throw Error(damaged);
        o.resize(q.pos); end = !r || (q.pos == had && in.pos == was);
      }
      return o;
    };
    size_t done = 0, seen = 0; uint64_t last = 0; fs::create_directories(store); count();
    for (;;) {
      Bytes h = get(24); if (h.empty()) break;
      if (h.size() != 24) throw Error(damaged);
      uint64_t tick = rd<uint64_t>(&h[0]), size = rd<uint64_t>(&h[8]), script_size = rd<uint64_t>(&h[16]); Bytes map = get(size), script = get(script_size), sum = get(4);
      if (tick <= last || tick >= 1000000000000000 || ++seen > SHARED || map.empty() || script.empty()) throw Error(damaged);      // as share() writes them
      last = tick;
      if (sum.size() != 4 || rd<uint32_t>(sum.data()) != crc32(script.data(), script.size(), crc32(map.data(), map.size(), crc32(h.data(), h.size())))) throw Error(damaged);
      if (points.count(tick) || !usable(tick)) continue;
      if (left_out || room() < bytes + (size + script_size) / 2) { left_out++; continue; }
      fs::path tmp = store / ("saving-" + std::to_string(tick) + ".zip"); { Zip z(tmp); z.add_zstd("c/level.raw", map); z.add_zstd("c/script.dat", script); z.finish(); }
      uint64_t n = fs::file_size(tmp); bytes += n; available -= std::min(available, n); fs::rename(tmp, file(tick)); done++;
    }
    count(); for (auto t : points) take_picture(s, PICTURES + std::to_string(t) + ".jpg", t);
    std::map<uint64_t, std::string> theirs; if (auto *m = s.find(PACK_MARKS); m && m->size < MARKS_SIZE) { Bytes t = s.read(PACK_MARKS); std::istringstream f(std::string(t.begin(), t.end())); parse_marks(f, theirs, SHARED); }
    read_marks(); size_t had = marks.size(); if (had + theirs.size() <= MARKS) marks.insert(theirs.begin(), theirs.end()); if (marks.size() != had) write_marks();
    if (!left_out) std::ofstream(store / n) << "The checkpoints in the save were unpacked. Without this file they are unpacked again.\n";
    count(); return done;
  }
};
}
