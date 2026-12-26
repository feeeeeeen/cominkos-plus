#include "ProgressiveJpeg.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <new>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#if defined(ESP_PLATFORM)
#include <esp_attr.h>
// The entropy decoding loop: in internal RAM, so it does not wait on the
// flash cache that the other core's tasks share.
#define PJ_HOT IRAM_ATTR
// decodeRow() itself: kept out of line, or it would be inlined into its
// caller in flash and take the inner loops with it.
#define PJ_HOT_LOOP IRAM_ATTR __attribute__((noinline))
#define PJ_INLINE __attribute__((always_inline))
// Helpers of decodeRow(): inlined into it (and so into IRAM).
#define PJ_HOT_INLINE __attribute__((always_inline))
#else
#define PJ_HOT_INLINE
#define PJ_HOT
#define PJ_HOT_LOOP
#define PJ_INLINE
#endif

namespace progressive_jpeg {

namespace {

// Natural (row-major) position of each zigzag index.
constexpr uint8_t kZigzag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                                 41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                                 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

constexpr int kMaxComponents = 3;
constexpr int kMaxScans = 64;
constexpr int kLookupBits = 9;

struct Component {
  uint8_t id = 0;
  uint8_t h = 1;
  uint8_t v = 1;
  uint8_t tq = 0;
};

struct Frame {
  bool found = false;
  int width = 0;
  int height = 0;
  int count = 0;
  Component comps[kMaxComponents];
  int hmax = 1;
  int vmax = 1;
  int mcusWide = 0;
  int mcusHigh = 0;
  // Luma blocks: the padded grid, and the part that holds the image.
  int blocksWide = 0;
  int blocksHigh = 0;
  int usedWide = 0;
  int usedHigh = 0;
};

struct Scan {
  uint8_t count = 0;
  uint8_t comp[4] = {};  // index into Frame::comps
  uint8_t td[4] = {};
  uint8_t ta[4] = {};
  uint8_t ss = 0;
  uint8_t se = 0;
  uint8_t ah = 0;
  uint8_t al = 0;
  bool hasLuma = false;
  bool decode = false;
};

struct HuffTable {
  bool defined = false;
  uint16_t lookup[1 << kLookupBits];  // (length << 8) | symbol, 0 = longer code
  // Code and the value bits after it, when both fit in kLookupBits:
  // value * 4096 + (run << 8) + total length; 0 = not here (AC end-of-band
  // and zero runs, longer codes or values).
  int32_t fast[1 << kLookupBits];
  int32_t maxcode[17];
  int32_t valoffset[17];
  uint8_t values[256];
};

inline int readU16(const uint8_t* p) { return (p[0] << 8) | p[1]; }

// 64-bit masks with 32-bit operations only: the device's CPU has no 64-bit
// variable shift or count-trailing-zeros, and GCC would call a ROM routine for
// each one in the innermost loops.
PJ_INLINE inline int ctz32(const uint32_t x) {
#if defined(_MSC_VER)
  unsigned long index;
  _BitScanForward(&index, x);
  return static_cast<int>(index);
#else
  return __builtin_ctz(x);
#endif
}

// Index of the lowest set bit (x != 0).
PJ_INLINE inline int lowestBit(const uint64_t x) {
  const auto low = static_cast<uint32_t>(x);
  return low ? ctz32(low) : 32 + ctz32(static_cast<uint32_t>(x >> 32));
}

PJ_INLINE inline uint64_t bitAt(const int k) {
  const uint32_t word = 1u << (k & 31);
  return k < 32 ? uint64_t{word} : uint64_t{word} << 32;
}

// Bits 0..k-1 (k = 0..64).
PJ_INLINE inline uint64_t bitsBelow(const int k) {
  if (k >= 64) return ~uint64_t{0};
  if (k >= 32) return (uint64_t{(1u << (k - 32)) - 1} << 32) | 0xFFFFFFFFu;
  return (1u << k) - 1;
}

// Zigzag positions lo..hi (empty when lo > hi).
PJ_INLINE inline uint64_t bandMask(const int lo, const int hi) {
  return lo > hi ? 0 : bitsBelow(hi + 1) & ~bitsBelow(lo);
}

bool isRst(const uint8_t m) { return m >= 0xD0 && m <= 0xD7; }

// From p, the next marker that ends entropy-coded data (not a stuffed 0xFF00
// or a restart marker). Returns end when there is none.
const uint8_t* nextMarker(const uint8_t* p, const uint8_t* end) {
  while (p + 1 < end) {
    const auto* ff = static_cast<const uint8_t*>(memchr(p, 0xFF, static_cast<size_t>(end - p - 1)));
    if (!ff) return end;
    const uint8_t m = ff[1];
    if (m == 0x00 || isRst(m) || m == 0xFF) {
      p = ff + 1;
      continue;
    }
    return ff;
  }
  return end;
}

Result parseSof(const uint8_t* seg, const int len, Frame& f) {
  if (len < 6) return Result::BadData;
  if (seg[0] != 8) return Result::Unsupported;  // 12-bit
  f.height = readU16(seg + 1);
  f.width = readU16(seg + 3);
  f.count = seg[5];
  if (f.width == 0 || f.height == 0) return Result::Unsupported;  // DNL
  if (f.count != 1 && f.count != 3) return Result::Unsupported;   // CMYK, ...
  if (len < 6 + f.count * 3) return Result::BadData;
  f.hmax = f.vmax = 1;
  for (int i = 0; i < f.count; i++) {
    Component& c = f.comps[i];
    c.id = seg[6 + i * 3];
    c.h = seg[7 + i * 3] >> 4;
    c.v = seg[7 + i * 3] & 15;
    c.tq = seg[8 + i * 3];
    if (c.h < 1 || c.h > 4 || c.v < 1 || c.v > 4 || c.tq > 3) return Result::BadData;
    if (c.h > f.hmax) f.hmax = c.h;
    if (c.v > f.vmax) f.vmax = c.v;
  }
  if (f.count == 1) f.hmax = f.vmax = f.comps[0].h = f.comps[0].v = 1;  // one component: no MCU padding
  if (f.comps[0].h != f.hmax || f.comps[0].v != f.vmax) return Result::Unsupported;
  f.mcusWide = (f.width + 8 * f.hmax - 1) / (8 * f.hmax);
  f.mcusHigh = (f.height + 8 * f.vmax - 1) / (8 * f.vmax);
  f.blocksWide = f.mcusWide * f.hmax;
  f.blocksHigh = f.mcusHigh * f.vmax;
  f.usedWide = (f.width + 7) / 8;
  f.usedHigh = (f.height + 7) / 8;
  f.found = true;
  return Result::Ok;
}

Result parseSos(const uint8_t* seg, const int len, const Frame& f, Scan& s) {
  if (!f.found || len < 1) return Result::BadData;
  s.count = seg[0];
  if (s.count < 1 || s.count > f.count || len < 4 + s.count * 2) return Result::BadData;
  s.hasLuma = false;
  for (int i = 0; i < s.count; i++) {
    const uint8_t id = seg[1 + i * 2];
    int index = -1;
    for (int c = 0; c < f.count; c++) {
      if (f.comps[c].id == id) index = c;
    }
    if (index < 0) return Result::BadData;
    s.comp[i] = static_cast<uint8_t>(index);
    s.td[i] = seg[2 + i * 2] >> 4;
    s.ta[i] = seg[2 + i * 2] & 15;
    if (s.td[i] > 3 || s.ta[i] > 3) return Result::BadData;
    if (index == 0) s.hasLuma = true;
  }
  const uint8_t* p = seg + 1 + s.count * 2;
  s.ss = p[0];
  s.se = p[1];
  s.ah = p[2] >> 4;
  s.al = p[2] & 15;
  if (s.ss == 0 ? s.se != 0 : (s.se < s.ss || s.se > 63 || s.count != 1)) return Result::BadData;
  if (s.al > 13 || s.ah > 13) return Result::BadData;
  return Result::Ok;
}

// Walks the markers without decoding: the frame and the list of scans.
Result survey(const uint8_t* data, const size_t size, Frame& f, Scan* scans, int* scanCount) {
  const uint8_t* end = data + size;
  if (size < 4 || data[0] != 0xFF || data[1] != 0xD8) return Result::BadData;
  const uint8_t* p = data + 2;
  int count = 0;
  while (p + 4 <= end) {
    if (p[0] != 0xFF) {
      p = nextMarker(p, end);
      continue;
    }
    const uint8_t m = p[1];
    if (m == 0xFF) {
      p++;
      continue;
    }
    if (m == 0xD9) break;
    if (m == 0xD8 || m == 0x01 || isRst(m)) {
      p += 2;
      continue;
    }
    const int len = readU16(p + 2);
    if (len < 2 || p + 2 + len > end) return Result::BadData;
    const uint8_t* seg = p + 4;
    if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
      if (f.found) return Result::BadData;
      if (m != 0xC2) return Result::NotProgressive;
      const Result r = parseSof(seg, len - 2, f);
      if (r != Result::Ok) return r;
      if (!scans) return Result::Ok;  // header only
    } else if (m == 0xDA) {
      if (!scans) return Result::BadData;  // scan before the frame
      if (count >= kMaxScans) return Result::Unsupported;
      const Result r = parseSos(seg, len - 2, f, scans[count]);
      if (r != Result::Ok) return r;
      count++;
      p = nextMarker(p + 2 + len, end);
      continue;
    }
    p += 2 + len;
  }
  if (!f.found) return Result::BadData;
  *scanCount = count;
  return Result::Ok;
}

// DC tables code a value size; AC tables a zero run and a size.
bool buildHuff(const uint8_t* counts, const uint8_t* values, const int total, const bool isAc, HuffTable& t) {
  memset(t.lookup, 0, sizeof(t.lookup));
  memset(t.fast, 0, sizeof(t.fast));
  memcpy(t.values, values, total);
  int code = 0;
  int k = 0;
  for (int len = 1; len <= 16; len++) {
    t.valoffset[len] = k - code;
    const int n = counts[len - 1];
    for (int i = 0; i < n; i++, code++, k++) {
      if (code >= (1 << len)) return false;
      if (len <= kLookupBits) {
        const int shift = kLookupBits - len;
        const uint16_t entry = static_cast<uint16_t>((len << 8) | values[k]);
        for (int j = 0; j < (1 << shift); j++) t.lookup[(code << shift) + j] = entry;
        const int run = isAc ? values[k] >> 4 : 0;
        const int size = isAc ? values[k] & 15 : values[k];
        if ((size == 0 && isAc) || len + size > kLookupBits) continue;
        for (int j = 0; j < (1 << shift); j++) {
          int value = 0;
          if (size) {
            const int extra = (j >> (shift - size)) & ((1 << size) - 1);
            value = extra < (1 << (size - 1)) ? extra - (1 << size) + 1 : extra;
          }
          t.fast[(code << shift) + j] = value * 4096 + (run << 8) + len + size;
        }
      }
    }
    t.maxcode[len] = n ? code - 1 : -1;
    code <<= 1;
  }
  t.defined = true;
  return true;
}

class BitReader {
 public:
  void start(const uint8_t* p, const uint8_t* end) {
    p_ = p;
    end_ = end;
    acc_ = 0;
    bits_ = 0;
    marker_ = false;
  }
  const uint8_t* position() const { return p_; }

  // After a restart interval: drop the leftover bits and step over RSTn.
  void restart() {
    acc_ = 0;
    bits_ = 0;
    if (!marker_) {
      while (p_ + 1 < end_ && !(p_[0] == 0xFF && isRst(p_[1]))) p_++;
    }
    if (p_ + 1 < end_ && p_[0] == 0xFF && isRst(p_[1])) p_ += 2;
    marker_ = false;
  }

  PJ_HOT_INLINE int bits(const int n) {
    if (n == 0) return 0;
    if (bits_ < n) refill();
    const int v = static_cast<int>(acc_ >> (32 - n));
    acc_ <<= n;
    bits_ -= n;
    return v;
  }

  PJ_HOT_INLINE int extend(const int s) {
    const int v = bits(s);
    return v < (1 << (s - 1)) ? v - (1 << s) + 1 : v;
  }

  // A code and its value bits in one lookup (HuffTable::fast). False, with
  // nothing read, when they do not fit: symbol() and extend() then.
  PJ_HOT_INLINE bool fastValue(const HuffTable& t, int& run, int& value) {
    if (bits_ < 16) refill();
    const int32_t entry = t.fast[acc_ >> (32 - kLookupBits)];
    if (!entry) return false;
    const int len = entry & 15;
    acc_ <<= len;
    bits_ -= len;
    run = (entry >> 8) & 15;
    value = entry >> 12;  // arithmetic: the low 12 bits are below 4096
    return true;
  }

  // Next Huffman symbol; -1 on an invalid code.
  PJ_HOT_INLINE int symbol(const HuffTable& t) {
    if (bits_ < 16) refill();
    const uint16_t entry = t.lookup[acc_ >> (32 - kLookupBits)];
    if (entry) {
      const int len = entry >> 8;
      acc_ <<= len;
      bits_ -= len;
      return entry & 0xFF;
    }
    return longSymbol(t);
  }

 private:
  // Whole bytes into the accumulator while they are plain data; fill() for
  // a 0xFF (stuffed byte or marker) or the end.
  PJ_HOT_INLINE void refill() {
    while (bits_ <= 24) {
      if (p_ >= end_ || *p_ == 0xFF) {
        fill();
        return;
      }
      acc_ |= static_cast<uint32_t>(*p_++) << (24 - bits_);
      bits_ += 8;
    }
  }

  // Codes longer than the lookup table (rare).
  PJ_HOT_LOOP int longSymbol(const HuffTable& t) {
    for (int len = kLookupBits + 1; len <= 16; len++) {
      const int32_t code = static_cast<int32_t>(acc_ >> (32 - len));
      if (code <= t.maxcode[len]) {
        acc_ <<= len;
        bits_ -= len;
        const int index = code + t.valoffset[len];
        return index >= 0 && index < 256 ? t.values[index] : -1;
      }
    }
    return -1;
  }

  // At a marker (or the end) zeros are fed in, as libjpeg does.
  PJ_HOT void fill() {
    while (bits_ <= 24) {
      uint32_t b = 0;
      if (!marker_ && p_ < end_) {
        b = *p_;
        if (b == 0xFF) {
          if (p_ + 1 < end_ && p_[1] == 0x00) {
            p_ += 2;
          } else {
            marker_ = true;
            b = 0;
          }
        } else {
          p_++;
        }
      }
      acc_ |= b << (24 - bits_);
      bits_ += 8;
    }
  }

  const uint8_t* p_ = nullptr;
  const uint8_t* end_ = nullptr;
  uint32_t acc_ = 0;
  int bits_ = 0;
  bool marker_ = false;
};

// One scan to decode, with what it reads: its entropy-coded data, the
// Huffman tables and restart interval in force at its SOS, and its own bit
// reader and predictions, so that scans can be read side by side, a row at a
// time (decode()).
struct ScanRun {
  Scan s;
  const uint8_t* start = nullptr;
  const uint8_t* end = nullptr;  // the marker after its data
  int restartInterval = 0;
  HuffTable* tables = nullptr;  // owned (Hooks::alloc): the ones it uses
  const HuffTable* dc[4] = {};
  const HuffTable* ac[4] = {};
  BitReader in;
  int preds[kMaxComponents] = {};
  int eobrun = 0;
  int restartsLeft = 0;
  float cost = 0;  // expected work, for the split
  uint32_t us = 0;
  // MCU rows finished: the next scan may read up to here.
  std::atomic<int> rowsDone{0};
};

struct Decoder {
  const Hooks* hooks = nullptr;
  Frame frame;
  // Kept coefficients: n x n per block (row-major), and for n > 1 a mask of
  // the zigzag positions that are nonzero.
  int n = 1;
  int nk = 1;
  int8_t keptIndex[64];  // zigzag index -> slot in the block, -1 = not kept
  // One record a block: [nonzero mask (n > 1)][n x n int16], so a block's
  // update touches one place in PSRAM.
  uint8_t* store = nullptr;
  size_t recordBytes = 0;
  size_t coefOffset = 0;
  // Table definitions as the file stands so far: DHT counts (16 bytes, then
  // the values) by class and id, read when a scan needs them.
  const uint8_t* dhtDefs[2][4] = {};
  int dhtTotals[2][4] = {};
  uint16_t quant[4][64];  // zigzag order
  bool quantDefined[4] = {};
  uint16_t lumaQuant[64];
  bool lumaQuantLatched = false;
  int restartInterval = 0;
  ScanRun* runs = nullptr;  // the scans to decode, in file order
  int runCount = 0;
  // Set by either task on an error or cancel: the other one stops.
  std::atomic<bool> abort{false};
  uint32_t helperWaitUs = 0;

  ~Decoder() {
    if (store) hooks->release(store);
    for (int i = 0; i < runCount; i++) {
      if (runs[i].tables) hooks->release(runs[i].tables);
      runs[i].~ScanRun();
    }
    if (runs) hooks->release(runs);
  }

  bool cancelled() const { return hooks->cancel && *hooks->cancel; }
  void poll(const bool helper) const {
    if (hooks->poll) hooks->poll(helper ? hooks->helperUser : hooks->user);
  }
  uint32_t now() const { return hooks->micros ? hooks->micros() : 0; }

  uint8_t* record(const int bx, const int by) {
    return store + (static_cast<size_t>(by) * frame.blocksWide + bx) * recordBytes;
  }
  int16_t* block(const int bx, const int by) { return reinterpret_cast<int16_t*>(record(bx, by) + coefOffset); }

  // ---- Coefficient updates for one luma block ------------------------------

  // A DC difference: one lookup when it fits, else code then value bits.
  PJ_HOT_INLINE bool dcDiff(BitReader& in, const HuffTable& t, int& diff) {
    int run;
    if (in.fastValue(t, run, diff)) return true;
    const int s = in.symbol(t);
    if (s < 0 || s > 11) return false;
    diff = s ? in.extend(s) : 0;
    return true;
  }

  PJ_HOT_INLINE bool dcFirst(BitReader& in, const HuffTable& t, int& pred, const int al, int16_t* b) {
    int diff;
    if (!dcDiff(in, t, diff)) return false;
    pred += diff;
    b[0] = static_cast<int16_t>(pred * (1 << al));
    return true;
  }

  PJ_HOT_INLINE void setCoef(int16_t* b, uint64_t& m, const int k, const int value) {
    const int slot = keptIndex[k];
    if (slot >= 0) b[slot] = static_cast<int16_t>(value);
    m |= bitAt(k);
  }

  PJ_HOT_INLINE bool acFirst(BitReader& in, const HuffTable& t, const Scan& s, int& eobrun, int16_t* b,
                             uint64_t& m) {
    if (eobrun > 0) {
      eobrun--;
      return true;
    }
    for (int k = s.ss; k <= s.se; k++) {
      int run, value;
      if (in.fastValue(t, run, value)) {
        k += run;
        if (k > 63) return false;
        setCoef(b, m, k, value * (1 << s.al));
        continue;
      }
      const int rs = in.symbol(t);
      if (rs < 0) return false;
      const int r = rs >> 4;
      const int size = rs & 15;
      if (size) {
        k += r;
        if (k > 63) return false;
        setCoef(b, m, k, in.extend(size) * (1 << s.al));
      } else if (r < 15) {
        eobrun = (1 << r) - 1;
        if (r) eobrun += in.bits(r);
        break;
      } else {
        k += 15;
      }
    }
    return true;
  }

  // Correction bit for a coefficient that is already nonzero.
  PJ_HOT_INLINE void refine(BitReader& in, int16_t* b, const int k, const int p1) {
    if (!in.bits(1)) return;
    const int slot = keptIndex[k];
    if (slot < 0) return;
    int16_t& c = b[slot];
    if ((c & p1) == 0) c = static_cast<int16_t>(c >= 0 ? c + p1 : c - p1);
  }

  // Correction bits for the nonzero coefficients among zigzag lo..hi, in
  // order.
  PJ_HOT_INLINE void refineBand(BitReader& in, int16_t* b, const uint64_t m, const int lo, const int hi,
                                const int p1) {
    for (uint64_t nonzero = m & bandMask(lo, hi); nonzero; nonzero &= nonzero - 1) {
      refine(in, b, lowestBit(nonzero), p1);
    }
  }

  // libjpeg's decode_mcu_AC_refine, on the kept slots and the mask. Where
  // libjpeg steps through the band one coefficient at a time, this jumps
  // with the mask: past r zero-history positions to the one the new
  // coefficient takes, refining the nonzero ones on the way.
  PJ_HOT_INLINE bool acRefine(BitReader& in, const HuffTable& t, const Scan& s, int& eobrun, int16_t* b,
                              uint64_t& m) {
    const int p1 = 1 << s.al;
    int k = s.ss;
    if (eobrun == 0) {
      while (k <= s.se) {
        // A new coefficient is a size-1 value: its code and sign bit in one
        // lookup when they fit.
        int r, value, sign;
        if (in.fastValue(t, r, sign)) {
          value = sign > 0 ? p1 : -p1;
        } else {
          const int rs = in.symbol(t);
          if (rs < 0) return false;
          r = rs >> 4;
          value = 0;
          if (rs & 15) {
            value = in.bits(1) ? p1 : -p1;
          } else if (r != 15) {
            eobrun = 1 << r;
            if (r) eobrun += in.bits(r);
            break;
          }
        }
        // The (r + 1)th zero-history position from k (ZRL: the 16th), or past
        // the band when there are not that many.
        uint64_t zeros = ~m & bandMask(k, s.se);
        for (int i = 0; i < r && zeros; i++) zeros &= zeros - 1;
        const int target = zeros ? lowestBit(zeros) : s.se + 1;
        refineBand(in, b, m, k, target - 1, p1);
        k = target;
        if (value) {
          if (k > 63) return false;
          setCoef(b, m, k, value);
        }
        k++;
      }
    }
    if (eobrun > 0) {
      refineBand(in, b, m, k, s.se, p1);
      eobrun--;
    }
    return true;
  }

  // ---- Scans ----------------------------------------------------------------

  // One MCU row `my` of a scan: for a scan of luma alone, the block rows of
  // that MCU row.
  PJ_HOT_LOOP Result decodeRow(ScanRun& r, const int my) {
    const Scan& s = r.s;
    BitReader& in = r.in;
    // After each MCU / block: at a restart interval, reset the bit reader and
    // the predictions.
    const auto afterUnit = [&](const bool last) PJ_INLINE {
      if (r.restartInterval == 0 || last) return;
      if (--r.restartsLeft == 0) {
        in.restart();
        for (int& p : r.preds) p = 0;
        r.eobrun = 0;
        r.restartsLeft = r.restartInterval;
      }
    };

    if (s.count > 1) {
      // Interleaved: a DC scan with chroma. Chroma is read and dropped.
      for (int mx = 0; mx < frame.mcusWide; mx++) {
        for (int i = 0; i < s.count; i++) {
          const Component& c = frame.comps[s.comp[i]];
          const bool luma = s.comp[i] == 0;
          for (int v = 0; v < c.v; v++) {
            for (int h = 0; h < c.h; h++) {
              if (s.ah == 0) {
                if (luma) {
                  if (!dcFirst(in, *r.dc[s.td[i]], r.preds[0], s.al, block(mx * c.h + h, my * c.v + v))) {
                    return Result::BadData;
                  }
                } else {
                  int diff;
                  if (!dcDiff(in, *r.dc[s.td[i]], diff)) return Result::BadData;
                }
              } else {
                const int bit = in.bits(1);
                if (luma && bit) block(mx * c.h + h, my * c.v + v)[0] |= static_cast<int16_t>(1 << s.al);
              }
            }
          }
        }
        afterUnit(my == frame.mcusHigh - 1 && mx == frame.mcusWide - 1);
      }
      return Result::Ok;
    }

    // One component (always luma here): blocks in raster order over the part
    // of the grid that holds the image.
    const HuffTable* dcTable = r.dc[s.td[0]];
    const HuffTable* acTable = r.ac[s.ta[0]];
    const int byEnd = std::min((my + 1) * frame.vmax, frame.usedHigh);
    for (int by = my * frame.vmax; by < byEnd; by++) {
      for (int bx = 0; bx < frame.usedWide; bx++) {
        uint8_t* rec = record(bx, by);
        int16_t* b = reinterpret_cast<int16_t*>(rec + coefOffset);
        bool ok = true;
        if (s.ss == 0) {
          if (s.ah == 0) {
            ok = dcFirst(in, *dcTable, r.preds[0], s.al, b);
          } else if (in.bits(1)) {
            b[0] |= static_cast<int16_t>(1 << s.al);
          }
        } else if (s.ah == 0) {
          ok = acFirst(in, *acTable, s, r.eobrun, b, *reinterpret_cast<uint64_t*>(rec));
        } else {
          ok = acRefine(in, *acTable, s, r.eobrun, b, *reinterpret_cast<uint64_t*>(rec));
        }
        if (!ok) return Result::BadData;
        afterUnit(by == frame.usedHigh - 1 && bx == frame.usedWide - 1);
      }
    }
    return Result::Ok;
  }

  // Scans [first, last), row by row: each row of each scan in turn, so the
  // next scan's row always has the previous scan's row behind it. The first
  // of them waits for scan first - 1 (on the other task) to be a row ahead.
  Result runRows(const int first, const int last, const bool helper) {
    for (int my = 0; my < frame.mcusHigh; my++) {
      if (cancelled()) {
        abort.store(true);
        return Result::Cancelled;
      }
      if (abort.load(std::memory_order_relaxed)) return Result::Cancelled;
      poll(helper);
      for (int j = first; j < last; j++) {
        ScanRun& r = runs[j];
        if (j == first && first > 0) {
          const uint32_t w0 = now();
          while (runs[j - 1].rowsDone.load(std::memory_order_acquire) <= my) {
            if (abort.load(std::memory_order_relaxed)) return Result::Cancelled;
            if (hooks->pause) hooks->pause();
          }
          if (helper) helperWaitUs += now() - w0;
        }
        const uint32_t t0 = now();
        const Result res = decodeRow(r, my);
        r.us += now() - t0;
        if (res != Result::Ok) {
          abort.store(true);
          return res;
        }
        r.rowsDone.store(my + 1, std::memory_order_release);
      }
    }
    return Result::Ok;
  }

  // ---- Markers ----------------------------------------------------------------

  Result parseDqt(const uint8_t* seg, int len) {
    while (len > 0) {
      const int precision = seg[0] >> 4;
      const int id = seg[0] & 15;
      const int bytes = 1 + 64 * (precision ? 2 : 1);
      if (id > 3 || precision > 1 || len < bytes) return Result::BadData;
      for (int k = 0; k < 64; k++)
        quant[id][k] = static_cast<uint16_t>(precision ? readU16(seg + 1 + k * 2) : seg[1 + k]);
      quantDefined[id] = true;
      seg += bytes;
      len -= bytes;
    }
    return Result::Ok;
  }

  // Records where each table is defined; scans build their own copies.
  Result parseDht(const uint8_t* seg, int len) {
    while (len > 0) {
      if (len < 17) return Result::BadData;
      const int cls = seg[0] >> 4;
      const int id = seg[0] & 15;
      if (cls > 1 || id > 3) return Result::BadData;
      int total = 0;
      for (int i = 0; i < 16; i++) total += seg[1 + i];
      if (total > 256 || len < 17 + total) return Result::BadData;
      dhtDefs[cls][id] = seg + 1;
      dhtTotals[cls][id] = total;
      seg += 17 + total;
      len -= 17 + total;
    }
    return Result::Ok;
  }

  // Sets up run `r` for scan `s`, whose data starts at `start`: the tables
  // it uses, built from the definitions in force now.
  Result planRun(ScanRun& r, const Scan& s, const uint8_t* start, const uint8_t* end) {
    r.s = s;
    r.start = start;
    r.end = nextMarker(start, end);
    r.restartInterval = restartInterval;
    r.restartsLeft = restartInterval;
    r.in.start(r.start, r.end);
    int wanted[4][2];  // class, id
    int count = 0;
    for (int i = 0; i < s.count; i++) {
      const int cls = s.ss > 0 ? 1 : 0;
      if (cls == 0 && s.ah != 0) continue;  // DC refinement: no codes
      const int id = cls ? s.ta[i] : s.td[i];
      bool have = false;
      for (int k = 0; k < count; k++) have = have || (wanted[k][0] == cls && wanted[k][1] == id);
      if (!have) {
        wanted[count][0] = cls;
        wanted[count][1] = id;
        count++;
      }
    }
    if (count == 0) return Result::Ok;
    r.tables = static_cast<HuffTable*>(hooks->alloc(count * sizeof(HuffTable)));
    if (!r.tables) return Result::OutOfMemory;
    for (int k = 0; k < count; k++) {
      const int cls = wanted[k][0];
      const int id = wanted[k][1];
      const uint8_t* def = dhtDefs[cls][id];
      if (!def || !buildHuff(def, def + 16, dhtTotals[cls][id], cls != 0, r.tables[k])) return Result::BadData;
      (cls ? r.ac : r.dc)[id] = &r.tables[k];
    }
    return Result::Ok;
  }

  // Expected work of each run, from its data size by kind (measured on the
  // device: per KB a refinement scan takes about twice a first AC scan).
  void estimateCosts() {
    for (int i = 0; i < runCount; i++) {
      ScanRun& r = runs[i];
      const float kb = static_cast<float>(r.end - r.start) / 1024.0f;
      const float perKb = r.s.ss == 0 ? (r.s.ah == 0 ? 2.5f : 4.0f) : (r.s.ah == 0 ? 1.0f : 2.0f);
      r.cost = kb * perKb + (r.s.ss == 0 ? 20.0f : 0.0f);
    }
  }

  // Where the helper's scans start: the split that best balances the costs
  // (runCount: no split).
  int splitPoint() const {
    float total = 0;
    for (int i = 0; i < runCount; i++) total += runs[i].cost;
    int best = runCount;
    float bestWorst = total;
    float before = 0;
    for (int k = 1; k < runCount; k++) {
      before += runs[k - 1].cost;
      const float worst = std::max(before, total - before);
      if (worst < bestWorst) {
        bestWorst = worst;
        best = k;
      }
    }
    return best;
  }

  // ---- Output -----------------------------------------------------------------

  // IDCT output to a pixel: level shift, round, clamp (no lround: a library
  // call per pixel on the device).
  static uint8_t toPixel(const float v) {
    const float shifted = v + 128.5f;
    if (shifted <= 0.0f) return 0;
    if (shifted >= 255.0f) return 255;
    return static_cast<uint8_t>(static_cast<int>(shifted));
  }

  static uint8_t clampPixel(const int v) { return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v); }

  PJ_HOT_LOOP void writePixels(uint8_t* out, const int stride, const int outWidth, const int outHeight) {
    // basis[y][v] = C(v) / 2 * cos((2y + 1) v pi / 2n): the 8-point DCT basis
    // sampled at the centres of n pixels, so the DC term alone is the mean.
    float basis[8][8];
    for (int y = 0; y < n; y++) {
      for (int v = 0; v < n; v++) {
        const float c = v == 0 ? 0.70710678f : 1.0f;
        basis[y][v] = 0.5f * c * std::cos(static_cast<float>((2 * y + 1) * v) * 3.14159265f / (2.0f * n));
      }
    }
    float q[64];
    int qi[64];
    for (int k = 0; k < 64; k++) {
      if (keptIndex[k] < 0) continue;
      qi[keptIndex[k]] = lumaQuant[k];
      q[keptIndex[k]] = static_cast<float>(lumaQuant[k]);
    }
    float f[64];
    float tmp[64];
    uint8_t px[64];
    for (int by = 0; by < frame.usedHigh; by++) {
      if (by % 16 == 0) poll(false);
      const int y0 = by * n;
      if (y0 >= outHeight) break;
      const int rows = outHeight - y0 < n ? outHeight - y0 : n;
      for (int bx = 0; bx < frame.usedWide; bx++) {
        const int x0 = bx * n;
        if (x0 >= outWidth) break;
        const int cols = outWidth - x0 < n ? outWidth - x0 : n;
        const int16_t* b = block(bx, by);
        bool dcOnly = true;
        for (int i = 1; i < nk; i++) {
          if (b[i]) {
            dcOnly = false;
            break;
          }
        }
        if (dcOnly) {
          // The mean: DC / 8, rounded.
          const uint8_t g = clampPixel(((b[0] * lumaQuant[0] + 4) >> 3) + 128);
          for (int r = 0; r < rows; r++) memset(out + static_cast<size_t>(y0 + r) * stride + x0, g, cols);
          continue;
        }
        if (n == 2) {
          // Every 2-point basis value is +-1 / (2 sqrt 2), so each pixel is
          // (F00 +- F01 +- F10 +- F11) / 8: integers only.
          const int f00 = b[0] * qi[0];
          const int f01 = b[1] * qi[1];
          const int f10 = b[2] * qi[2];
          const int f11 = b[3] * qi[3];
          const int sum[4] = {f00 + f01 + f10 + f11, f00 - f01 + f10 - f11, f00 + f01 - f10 - f11,
                              f00 - f01 - f10 + f11};
          for (int i = 0; i < 4; i++) px[i] = clampPixel(((sum[i] + 4) >> 3) + 128);
          for (int r = 0; r < rows; r++) memcpy(out + static_cast<size_t>(y0 + r) * stride + x0, px + r * 2, cols);
          continue;
        }
        for (int i = 0; i < nk; i++) f[i] = b[i] * q[i];
        // Rows: tmp[v][x] = sum_u basis[x][u] f[v][u]
        for (int v = 0; v < n; v++) {
          for (int x = 0; x < n; x++) {
            float sum = 0;
            for (int u = 0; u < n; u++) sum += basis[x][u] * f[v * n + u];
            tmp[v * n + x] = sum;
          }
        }
        // Columns: pixel[y][x] = sum_v basis[y][v] tmp[v][x]
        for (int y = 0; y < n; y++) {
          for (int x = 0; x < n; x++) {
            float sum = 0;
            for (int v = 0; v < n; v++) sum += basis[y][v] * tmp[v * n + x];
            px[y * n + x] = toPixel(sum);
          }
        }
        for (int r = 0; r < rows; r++) memcpy(out + static_cast<size_t>(y0 + r) * stride + x0, px + r * n, cols);
      }
    }
  }
};

// The helper task's share of decode(): the later scans.
struct HelperJob {
  Decoder* decoder;
  int first;
  int last;
  Result result;
};

void helperMain(void* arg) {
  auto* job = static_cast<HelperJob*>(arg);
  job->result = job->decoder->runRows(job->first, job->last, true);
}

int scaleToN(const int scale) {
  switch (scale) {
    case 1:
      return 8;
    case 2:
      return 4;
    case 4:
      return 2;
    case 8:
      return 1;
    default:
      return 0;
  }
}

}  // namespace

const char* resultName(const Result result) {
  switch (result) {
    case Result::Ok:
      return "ok";
    case Result::NotProgressive:
      return "not-progressive";
    case Result::Unsupported:
      return "unsupported";
    case Result::BadData:
      return "bad-data";
    case Result::OutOfMemory:
      return "oom";
    case Result::Cancelled:
      return "cancelled";
  }
  return "unknown";
}

Result readHeader(const uint8_t* data, const size_t size, Header* header) {
  Frame f;
  int count = 0;
  const Result r = survey(data, size, f, nullptr, &count);
  if (r != Result::Ok) return r;
  if (header) {
    header->width = f.width;
    header->height = f.height;
    header->components = f.count;
    header->blocksWide = f.blocksWide;
    header->blocksHigh = f.blocksHigh;
  }
  return Result::Ok;
}

size_t workBytes(const Header& header, const int scale) {
  const int n = scaleToN(scale);
  if (n == 0) return 0;
  const size_t blocks = static_cast<size_t>(header.blocksWide) * header.blocksHigh;
  return blocks * (n * n * sizeof(int16_t) + (n > 1 ? sizeof(uint64_t) : 0)) + 8 * sizeof(HuffTable);
}

Result decode(const uint8_t* data, const size_t size, const int scale, uint8_t* out, const int stride,
              const Hooks& hooks, Stats* stats) {
  const int n = scaleToN(scale);
  if (n == 0 || !out || !hooks.alloc || !hooks.release) return Result::Unsupported;

  Decoder d;
  d.hooks = &hooks;
  Scan scans[kMaxScans];
  int scanCount = 0;
  Result r = survey(data, size, d.frame, scans, &scanCount);
  if (r != Result::Ok) return r;
  const Frame& f = d.frame;

  // Kept slots: the top-left n x n of the block.
  d.n = n;
  d.nk = n * n;
  uint64_t needed = 0;
  for (int k = 0; k < 64; k++) {
    const int row = kZigzag[k] >> 3;
    const int col = kZigzag[k] & 7;
    d.keptIndex[k] = static_cast<int8_t>(row < n && col < n ? row * n + col : -1);
    if (d.keptIndex[k] >= 0) needed |= bitAt(k);
  }
  // Scans to decode: every luma DC scan, every luma AC scan whose band holds
  // a kept coefficient, and (repeatedly) every one whose band overlaps a band
  // already decoded, since the refinement scans read the nonzero history of
  // their whole band.
  for (int i = 0; i < scanCount; i++) scans[i].decode = scans[i].hasLuma && scans[i].ss == 0;
  for (bool changed = true; changed;) {
    changed = false;
    for (int i = 0; i < scanCount; i++) {
      Scan& s = scans[i];
      if (s.decode || !s.hasLuma) continue;
      const uint64_t band = bandMask(s.ss, s.se);
      if (band & needed) {
        s.decode = true;
        needed |= band;
        changed = true;
      }
    }
  }
  int decodeCount = 0;
  for (int i = 0; i < scanCount; i++) decodeCount += scans[i].decode ? 1 : 0;
  if (stats) {
    stats->scans = scanCount;
    stats->skippedScans = scanCount - decodeCount;
  }
  if (decodeCount == 0) return Result::BadData;

  const size_t blocks = static_cast<size_t>(f.blocksWide) * f.blocksHigh;
  d.coefOffset = n > 1 ? sizeof(uint64_t) : 0;
  d.recordBytes = d.coefOffset + d.nk * sizeof(int16_t);
  d.store = static_cast<uint8_t*>(hooks.alloc(blocks * d.recordBytes));
  d.runs = static_cast<ScanRun*>(hooks.alloc(decodeCount * sizeof(ScanRun)));
  if (!d.store || !d.runs) return Result::OutOfMemory;
  for (int i = 0; i < decodeCount; i++) new (&d.runs[i]) ScanRun();
  d.runCount = decodeCount;
  memset(d.store, 0, blocks * d.recordBytes);

  // Second walk: each scan to decode gets the tables and restart interval in
  // force at its SOS.
  const uint8_t* end = data + size;
  const uint8_t* p = data + 2;
  int scanIndex = 0;
  int runIndex = 0;
  while (p + 4 <= end) {
    if (p[0] != 0xFF) {
      p = nextMarker(p, end);
      continue;
    }
    const uint8_t m = p[1];
    if (m == 0xFF) {
      p++;
      continue;
    }
    if (m == 0xD9) break;
    if (m == 0xD8 || m == 0x01 || isRst(m)) {
      p += 2;
      continue;
    }
    const int len = readU16(p + 2);
    if (len < 2 || p + 2 + len > end) return Result::BadData;
    const uint8_t* seg = p + 4;
    if (m == 0xDB) {
      r = d.parseDqt(seg, len - 2);
    } else if (m == 0xC4) {
      r = d.parseDht(seg, len - 2);
    } else if (m == 0xDD) {
      r = len >= 4 ? Result::Ok : Result::BadData;
      if (r == Result::Ok) d.restartInterval = readU16(seg);
    } else if (m == 0xDA) {
      if (scanIndex >= scanCount) return Result::BadData;
      const Scan& s = scans[scanIndex++];
      const uint8_t* start = p + 2 + len;
      if (s.decode) {
        if (runIndex >= d.runCount) return Result::BadData;
        if (!d.lumaQuantLatched) {
          const int tq = f.comps[0].tq;
          if (!d.quantDefined[tq]) return Result::BadData;
          memcpy(d.lumaQuant, d.quant[tq], sizeof(d.lumaQuant));
          d.lumaQuantLatched = true;
        }
        r = d.planRun(d.runs[runIndex++], s, start, end);
        if (r != Result::Ok) return r;
      }
      p = nextMarker(start, end);
      continue;
    }
    if (r != Result::Ok) return r;
    p += 2 + len;
  }
  if (runIndex != d.runCount) return Result::BadData;

  // The later scans on the helper when there is one, the earlier ones here.
  d.estimateCosts();
  int split = d.runCount;
  HelperJob job{&d, 0, 0, Result::Ok};
  bool helperRunning = false;
  if (hooks.startHelper && hooks.joinHelper && d.runCount > 1) {
    split = d.splitPoint();
    if (split < d.runCount) {
      job.first = split;
      job.last = d.runCount;
      helperRunning = hooks.startHelper(helperMain, &job);
      if (!helperRunning) split = d.runCount;
    }
  }
  r = d.runRows(0, split, false);
  if (helperRunning) {
    if (r != Result::Ok) d.abort.store(true);
    hooks.joinHelper();
    // The helper's own error first; its Cancelled may only echo ours.
    if (job.result != Result::Ok && (r == Result::Ok || job.result != Result::Cancelled)) r = job.result;
  }

  if (stats) {
    for (int i = 0; i < d.runCount; i++) {
      const ScanRun& run = d.runs[i];
      const Scan& s = run.s;
      (s.ss == 0 ? stats->dcUs : s.ah == 0 ? stats->acFirstUs : stats->acRefineUs) += run.us;
      if (stats->timedScans >= Stats::kMaxTimedScans) continue;
      Stats::ScanTime& t = stats->scanTimes[stats->timedScans++];
      t.ss = s.ss;
      t.se = s.se;
      t.ah = s.ah;
      t.al = s.al;
      t.components = s.count;
      t.us = run.us;
      t.bytes = static_cast<size_t>(run.end - run.start);
    }
    stats->helperFrom = helperRunning ? split : -1;
    stats->helperWaitUs = d.helperWaitUs;
  }
  if (r != Result::Ok) return r;

  const uint32_t t0 = d.now();
  d.writePixels(out, stride, (f.width + scale - 1) / scale, (f.height + scale - 1) / scale);
  if (stats) stats->pixelsUs = d.now() - t0;
  return d.cancelled() ? Result::Cancelled : Result::Ok;
}

}  // namespace progressive_jpeg
