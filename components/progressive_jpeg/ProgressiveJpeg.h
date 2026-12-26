#pragma once

#include <cstddef>
#include <cstdint>

// Progressive JPEG (SOF2, 8-bit, Huffman) to 8-bit gray at 1/1, 1/2, 1/4 or
// 1/8 size, holding only the coefficients that size needs.
//
// A progressive file has to be held as DCT coefficients until its last scan,
// which is 2 bytes a pixel in full. For an output of n x n pixels per 8x8
// block (n = 8 / scale) only the top-left n x n coefficients matter, plus one
// "already nonzero" bit for each of the 64 (the refinement scans are parsed
// by it). That is 16 bytes a block at 1/4 instead of 128. Only luma is kept:
// chroma-only scans are skipped, and so are luma AC scans that cannot touch
// the kept coefficients. The kept block is then turned into pixels by an
// n-point IDCT (the 8-point basis sampled at the centres of the n pixels).
//
// No platform code: memory comes from the caller's hooks, so the same file
// builds on the device and on a PC (test/progressive_jpeg).
// See docs/page-pipeline-ja.md.
namespace progressive_jpeg {

struct Header {
  int width = 0;
  int height = 0;
  int components = 0;
  // Luma blocks, padded to whole MCUs (what the coefficient store holds).
  int blocksWide = 0;
  int blocksHigh = 0;
};

enum class Result : uint8_t {
  Ok,
  NotProgressive,  // baseline, lossless, arithmetic or hierarchical
  Unsupported,     // 12-bit, CMYK, luma not at the full sampling rate, ...
  BadData,
  OutOfMemory,
  Cancelled,
};

const char* resultName(Result result);

struct Hooks {
  // Large buffers (coefficients); null when out of memory.
  void* (*alloc)(size_t bytes) = nullptr;
  void (*release)(void* p) = nullptr;
  // Called every few block rows (yield to other tasks).
  void (*poll)(void* user) = nullptr;
  void* user = nullptr;
  const volatile bool* cancel = nullptr;
  // Microsecond clock for Stats' times; null leaves them at 0.
  uint32_t (*micros)() = nullptr;
  // A second task for the later scans (decode()): startHelper() runs fn(arg)
  // there and returns at once, false when there is none; joinHelper() waits
  // until fn has returned. Without them everything runs on the calling task.
  bool (*startHelper)(void (*fn)(void*), void* arg) = nullptr;
  void (*joinHelper)() = nullptr;
  // What the helper passes to poll() (its own yield state).
  void* helperUser = nullptr;
  // A short sleep, while one task waits for the other's rows; null spins.
  void (*pause)() = nullptr;
};

// Reads the frame header. NotProgressive / Unsupported / BadData when this
// decoder cannot take the file.
Result readHeader(const uint8_t* data, size_t size, Header* header);

// Bytes of coefficient storage decode() allocates at this scale.
size_t workBytes(const Header& header, int scale);

struct Stats {
  int scans = 0;         // scans in the file
  int skippedScans = 0;  // not needed for luma at this scale
  // Time spent (with Hooks::micros): DC scans, first AC scans, AC refinement
  // scans, and turning the coefficients into pixels.
  uint32_t dcUs = 0;
  uint32_t acFirstUs = 0;
  uint32_t acRefineUs = 0;
  uint32_t pixelsUs = 0;
  // Each decoded scan in file order (the first kMaxTimedScans): its band,
  // successive approximation bits, component count and time (its own work,
  // not the waits).
  struct ScanTime {
    uint8_t ss = 0;
    uint8_t se = 0;
    uint8_t ah = 0;
    uint8_t al = 0;
    uint8_t components = 0;
    uint32_t us = 0;
    size_t bytes = 0;  // entropy-coded data of the scan
  };
  static constexpr int kMaxTimedScans = 12;
  ScanTime scanTimes[kMaxTimedScans];
  int timedScans = 0;
  // The scans from this index on ran on the helper task (-1: one task).
  int helperFrom = -1;
  uint32_t helperWaitUs = 0;  // the helper's time waiting for the caller's rows
};

// Decode at 1/scale (1, 2, 4 or 8) into `out`, which holds
// ceil(width / scale) x ceil(height / scale) pixels with `stride` bytes a row.
// Colour files give their first component (luma).
//
// The scans are read one MCU row at a time, each with its own bit reader, so
// they can be split in two: the earlier ones on the calling task and the
// later ones on Hooks' helper, which follows a row behind (a scan's row needs
// the previous scan's row done; no two tasks write the same block at once).
// The split point balances the expected work (each scan's data size weighted
// by its kind). The coefficients are shared: the helper costs no memory
// beyond its scans' Huffman tables.
Result decode(const uint8_t* data, size_t size, int scale, uint8_t* out, int stride, const Hooks& hooks,
              Stats* stats = nullptr);

}  // namespace progressive_jpeg
