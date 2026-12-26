#include "PageImage.h"

#include <JPEGDEC.h>
#include <PNGdec.h>
#include <ProgressiveJpeg.h>

#include "page_image_port.h"
#include "simd.h"

#include "PageImageWebp.h"
#include <esp_heap_caps.h>
#ifdef ESP_PLATFORM
#include <esp_memory_utils.h>
#endif
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

namespace page_image {

// Time of the last Lanczos resize's first and second pass, us (the bench reads it).
uint32_t g_lanczosPassUs[2] = {};
void (*g_rowChunkBegin)() = nullptr;
void (*g_rowChunkEnd)() = nullptr;
ResizeDebug g_resizeDebug;
volatile uint32_t g_helperRows = 0;

namespace {

// Caps the decoded 8-bit image (PNG has no scaled decode): 6 MP is 6 MB of
// PSRAM, enough for a 2000x3000 page.
constexpr size_t kMaxDecodedPixels = 6 * 1000 * 1000;
// Either side of any image buffer; with kMaxDecodedPixels it also keeps
// width * height far from 32-bit overflow.
constexpr int kMaxImageSide = 16384;

}  // namespace

// Checked in 64 bits: size_t is 32-bit here.
bool fitsDecodeLimits(const int width, const int height) {
  return width > 0 && height > 0 && width <= kMaxImageSide && height <= kMaxImageSide &&
         static_cast<uint64_t>(width) * static_cast<uint64_t>(height) <= kMaxDecodedPixels;
}

namespace {

// ComInkOS Plus: image buffers start on a cache line and have 64 bytes of
// slack after them, for the SIMD kernels (simd.h: 16-byte loads that may run
// up to 31 bytes past a row's end).
uint8_t* allocPsram(const size_t bytes) {
#ifdef ESP_PLATFORM
  const size_t padded = (bytes + 63) / 64 * 64 + 64;
  return static_cast<uint8_t*>(heap_caps_aligned_alloc(64, padded, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#else
  return static_cast<uint8_t*>(malloc(bytes + 64));
#endif
}

// A 16-byte aligned work line for simd_area_rows() / simd_lanczos_rows()
// (internal RAM when there is room); free with free().
uint8_t* allocLine(const size_t bytes) {
  const size_t padded = (bytes + 15) / 16 * 16 + 16;
#ifdef ESP_PLATFORM
  // Main RAM only (see allocWork()): the PIE kernels write here.
  void* p = heap_caps_aligned_alloc(16, padded, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT | MALLOC_CAP_DMA);
  if (!p) p = heap_caps_aligned_alloc(16, padded, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return static_cast<uint8_t*>(p);
#else
  return static_cast<uint8_t*>(malloc(padded));
#endif
}

// Decoder objects (JPEGDEC ~26 KB of tables, PNG ~70 KB of buffers): internal
// RAM when there is room to spare, since their inner loops read them for
// every pixel; PSRAM otherwise. (new would put anything over 4 KB in PSRAM.)
template <typename T>
T* newPreferInternal() {
  constexpr size_t kSpare = 48 * 1024;  // left for Wi-Fi, tasks, the rest
  void* memory = nullptr;
  // Main RAM only (MALLOC_CAP_DMA; see allocWork()).
  if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT | MALLOC_CAP_DMA) >= sizeof(T) + kSpare) {
    memory = heap_caps_malloc(sizeof(T), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT | MALLOC_CAP_DMA);
  }
  if (!memory) memory = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return memory ? new (memory) T() : nullptr;
}

template <typename T>
void deleteObject(T* object) {
  if (!object) return;
  object->~T();
  free(object);
}

// Small work tables and row buffers: internal RAM when a block is free (faster),
// else PSRAM. Internal RAM gets fragmented over a long session and a missing
// 10-20 KB block must not fail the page.
// ComInkOS Plus: MALLOC_CAP_DMA keeps it to the main RAM. Without it, the
// ESP32-S31's LP RAM (0x2E000000, slow) also counts as internal: the Lanczos
// weights landed there once the main RAM had no block of their size, the
// pass took 15-30 times as long, and the PIE read wrong weights from it (a
// striped page). PSRAM is far better than that.
void* allocWork(const size_t bytes) {
  void* p = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT | MALLOC_CAP_DMA);
  return p ? p : heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

inline bool cancelled(const volatile bool* cancel) { return cancel && *cancel; }

// Long decodes run on the main task; give the idle task (and its watchdog) a
// tick now and then.
void yieldSometimes(uint32_t& lastYieldMs) {
  const uint32_t now = millis();
  if (now - lastYieldMs >= 200) {
    delay(1);
    lastYieldMs = millis();
  }
}

// ---- JPEG ------------------------------------------------------------------

struct JpegContext {
  GrayImage* out;
  uint32_t lastYieldMs;
  const volatile bool* cancel;
};

int jpegDraw(JPEGDRAW* draw) {
  auto* ctx = static_cast<JpegContext*>(draw->pUser);
  if (ctx->cancel && *ctx->cancel) return 0;  // stops JPEGDEC
  GrayImage& image = *ctx->out;
  yieldSometimes(ctx->lastYieldMs);
  // EIGHT_BIT_GRAYSCALE: one byte per pixel, stride iWidth, iWidthUsed valid.
  const auto* pixels = reinterpret_cast<const uint8_t*>(draw->pPixels);
  const int count = std::min(draw->iWidthUsed, image.width() - draw->x);
  if (count <= 0) return 1;
  for (int r = 0; r < draw->iHeight; r++) {
    const int y = draw->y + r;
    if (y >= image.height()) break;
    memcpy(image.row(y) + draw->x, pixels + static_cast<size_t>(r) * draw->iWidth, count);
  }
  return 1;
}

// The smallest built-in 1/2^n (up to maxScale) whose output still covers the
// size the image is shown at inside the box.
int jpegScaleFor(const int width, const int height, const int boxWidth, const int boxHeight, const int maxScale) {
  int shownWidth, shownHeight;
  fitSize(width, height, boxWidth, boxHeight, &shownWidth, &shownHeight);
  for (const int candidate : {8, 4, 2}) {
    if (candidate > maxScale) continue;
    if ((width + candidate - 1) / candidate >= shownWidth && (height + candidate - 1) / candidate >= shownHeight) {
      return candidate;
    }
  }
  return 1;
}

// ---- Progressive JPEG (lib/ProgressiveJpeg) ---------------------------------

// Coefficient store above this is not tried (1/2 of a 2267x3153 page would be
// 4.5 MB): a smaller scale is, so reading ahead keeps its PSRAM.
// ComInkOS Plus: 3 MB was sized for the 480 px wide X4 panel and an 8 MB
// PSRAM. The 684 px page needs 1/2 for a 2267 px wide page (4.5 MB), so with
// 16 MB of PSRAM or more the limit is 6 MB.
size_t maxProgressiveWork() {
  static const size_t limit =
      heap_caps_get_total_size(MALLOC_CAP_SPIRAM) >= 16u * 1024 * 1024 ? 6u * 1024 * 1024 : 3u * 1024 * 1024;
  return limit;
}
#define kMaxProgressiveWork (maxProgressiveWork())

// Internal RAM left for the rest of the firmware when a scan's tables go
// there (Y3): the same rule as WebP's reconstruction rows.
constexpr size_t kProgressiveInternalReserve = 64 * 1024;

// The coefficient store's block (reserveProgressiveArena()); `arenaBusy` while
// a decode holds it.
uint8_t* arena = nullptr;
std::atomic<bool> arenaBusy{false};
// Allocations above this go to the arena (the store); the tables and run
// records are far smaller.
constexpr size_t kArenaMinBytes = 64 * 1024;

void* progressiveAlloc(const size_t bytes) {
  if (arena && bytes >= kArenaMinBytes && bytes <= kMaxProgressiveWork) {
    bool expected = false;
    if (arenaBusy.compare_exchange_strong(expected, true)) return arena;
  }
  // The scans' Huffman tables (about 3.6 KB each) and run records in
  // internal RAM when that leaves enough; coefficients in PSRAM.
  if (bytes <= 16 * 1024 &&
      heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= bytes &&
      heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= bytes + kProgressiveInternalReserve) {
    if (void* p = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)) return p;
  }
  return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void progressiveRelease(void* p) {
  if (p && p == arena) {
    arenaBusy = false;
    return;
  }
  free(p);
}

void progressivePoll(void* user) { yieldSometimes(*static_cast<uint32_t*>(user)); }

uint32_t progressiveMicros() { return static_cast<uint32_t>(micros()); }

uint16_t toMs(const uint32_t us) { return static_cast<uint16_t>(std::min<uint32_t>(us / 1000, UINT16_MAX)); }

// lib/ProgressiveJpeg's helper (Hooks::startHelper): the later scans of a
// progressive JPEG run here, on whichever core is free. A task of its own,
// started on first use and kept for the session; one decode at a time uses
// it (another one meanwhile runs on its own task alone). At the main loop's
// priority with no core affinity, like WebP's worker: at the idle priority
// it would get almost no time on core 1, where the main loop keeps running.
// It shares core 1 with the render task while it runs (see RowHelper's
// note); it touches no source bytes or SD card, so reading ahead is as
// before.
class ScanHelper {
 public:
  static bool start(void (*fn)(void*), void* arg) {
    ScanHelper* helper = instance();
    if (!helper || xSemaphoreTake(helper->busy, 0) != pdTRUE) return false;
    helper->fn = fn;
    helper->arg = arg;
    xSemaphoreGive(helper->go);
    return true;
  }

  // Only after a start() that returned true.
  static void join() {
    ScanHelper* helper = instance();
    xSemaphoreTake(helper->done, portMAX_DELAY);
    xSemaphoreGive(helper->busy);
  }

  // The task's unused stack at its deepest so far (bytes, Y2); 0 when there
  // is no task.
  static uint32_t stackFree() {
    ScanHelper* helper = instance();
    return helper && helper->task ? uxTaskGetStackHighWaterMark(helper->task) : 0;
  }

 private:
  static constexpr UBaseType_t kPriority = 1;
  static constexpr uint32_t kStackBytes = 6 * 1024;

  static ScanHelper* instance() {
    static ScanHelper helper;
    static const bool started = helper.begin();
    return started ? &helper : nullptr;
  }

  bool begin() {
    busy = xSemaphoreCreateMutex();
    go = xSemaphoreCreateBinary();
    done = xSemaphoreCreateBinary();
    if (busy && go && done &&
        xTaskCreatePinnedToCore(&ScanHelper::taskEntry, "JpegScans", kStackBytes, this, kPriority, &task,
                                tskNO_AFFINITY) == pdPASS) {
      return true;
    }
    LOG_ERR("PGI", "Cannot start the progressive JPEG helper; scans on one task");
    if (busy) vSemaphoreDelete(busy);
    if (go) vSemaphoreDelete(go);
    if (done) vSemaphoreDelete(done);
    busy = go = done = nullptr;
    return false;
  }

  static void taskEntry(void* self) {
    auto* helper = static_cast<ScanHelper*>(self);
    for (;;) {
      xSemaphoreTake(helper->go, portMAX_DELAY);
      helper->fn(helper->arg);
      xSemaphoreGive(helper->done);
    }
  }

  TaskHandle_t task = nullptr;
  SemaphoreHandle_t busy = nullptr;  // one decode at a time
  SemaphoreHandle_t go = nullptr;
  SemaphoreHandle_t done = nullptr;
  void (*fn)(void*) = nullptr;
  void* arg = nullptr;
};

// While one task waits for the other's rows: a tick.
void progressivePause() { vTaskDelay(1); }

// "band/ah al:ms:KB" per scan; " | " before the ones the helper ran, and at
// the end its wait for the caller's rows and its unused stack.
void formatScanTimes(const progressive_jpeg::Stats& stats, char* buf, const size_t size, const uint32_t stackFree) {
  size_t used = 0;
  buf[0] = '\0';
  for (int i = 0; i < stats.timedScans && used + 1 < size; i++) {
    const progressive_jpeg::Stats::ScanTime& t = stats.scanTimes[i];
    const char* sep = i == 0 ? "" : i == stats.helperFrom ? " | " : " ";
    const int n = snprintf(buf + used, size - used, "%s%u-%u/%u%u:%lu:%lu", sep, t.ss, t.se, t.ah, t.al,
                           static_cast<unsigned long>(t.us / 1000), static_cast<unsigned long>(t.bytes / 1024));
    if (n < 0 || static_cast<size_t>(n) >= size - used) {
      buf[used] = 0;  // full: this scan and the rest are left out
      return;
    }
    used += static_cast<size_t>(n);
  }
  if (stats.helperFrom >= 0 && used < size) {
    const int n = snprintf(buf + used, size - used, " helper_wait=%lu stack_free=%lu",
                           static_cast<unsigned long>(stats.helperWaitUs / 1000),
                           static_cast<unsigned long>(stackFree));
    if (n < 0 || static_cast<size_t>(n) >= size - used) buf[used] = 0;
  }
}

enum class ProgressiveOutcome : uint8_t { Done, Fallback, Cancelled, OutOfMemory };

// The box's scale (one step larger first when asked), then smaller steps when
// the coefficients or the image do not fit. Fallback when the file is not one
// this decoder takes, is broken, or no scale fits: JPEGDEC's 1/8 then.
// Without `allowCoarse`, running out of memory at the box's scale gives
// OutOfMemory instead of a smaller scale or JPEGDEC's 1/8, so the caller can
// free memory and try again.
ProgressiveOutcome decodeProgressive(const uint8_t* data, const size_t size, const int boxWidth, const int boxHeight,
                                     GrayImage& out, DecodeInfo& info, const volatile bool* cancel, const int maxScale,
                                     const bool oneStepLarger, const bool allowCoarse) {
  progressive_jpeg::Header header;
  const progressive_jpeg::Result headerResult = progressive_jpeg::readHeader(data, size, &header);
  if (headerResult != progressive_jpeg::Result::Ok) {
    if (headerResult != progressive_jpeg::Result::NotProgressive) {
      LOG_ERR("PGI", "Progressive JPEG not decodable here (%s)", progressive_jpeg::resultName(headerResult));
    }
    return ProgressiveOutcome::Fallback;
  }
  info.sourceWidth = header.width;
  info.sourceHeight = header.height;
  info.progressive = true;
  const int boxScale = jpegScaleFor(header.width, header.height, boxWidth, boxHeight, maxScale);
  const int first = oneStepLarger && boxScale > 1 ? boxScale / 2 : boxScale;
  bool memoryShort = false;  // the box's scale did not get its memory
  for (int scale = first; scale <= 8; scale *= 2) {
    if (memoryShort && scale > boxScale && !allowCoarse) break;
    const int width = (header.width + scale - 1) / scale;
    const int height = (header.height + scale - 1) / scale;
    if (!fitsDecodeLimits(width, height) || progressive_jpeg::workBytes(header, scale) > kMaxProgressiveWork) continue;
    if (!out.allocate(width, height)) {
      memoryShort = memoryShort || scale == boxScale;
      continue;
    }
    uint32_t lastYieldMs = millis();
    progressive_jpeg::Hooks hooks;
    hooks.alloc = progressiveAlloc;
    hooks.release = progressiveRelease;
    hooks.poll = progressivePoll;
    hooks.user = &lastYieldMs;
    hooks.cancel = cancel;
    hooks.micros = progressiveMicros;
    uint32_t helperLastYieldMs = millis();
    hooks.startHelper = &ScanHelper::start;
    hooks.joinHelper = &ScanHelper::join;
    hooks.helperUser = &helperLastYieldMs;
    hooks.pause = progressivePause;
    progressive_jpeg::Stats stats;
    const progressive_jpeg::Result r = progressive_jpeg::decode(data, size, scale, out.pixels(), width, hooks, &stats);
    if (r == progressive_jpeg::Result::Ok) {
      info.jpegScale = scale;
      info.enlarged = scale < boxScale;
      info.coarse = scale > boxScale;
      info.progressiveScans = static_cast<uint8_t>(stats.scans);
      info.progressiveSkipped = static_cast<uint8_t>(stats.skippedScans);
      info.progressiveDcMs = toMs(stats.dcUs);
      info.progressiveAcFirstMs = toMs(stats.acFirstUs);
      info.progressiveAcRefineMs = toMs(stats.acRefineUs);
      info.progressivePixelsMs = toMs(stats.pixelsUs);
      info.progressiveHelperStackFree = stats.helperFrom >= 0 ? ScanHelper::stackFree() : 0;
      formatScanTimes(stats, info.progressiveScanTimes, sizeof(info.progressiveScanTimes),
                      info.progressiveHelperStackFree);
      return ProgressiveOutcome::Done;
    }
    out.release();
    if (r == progressive_jpeg::Result::Cancelled) {
      info.error = "cancelled";
      return ProgressiveOutcome::Cancelled;
    }
    if (r != progressive_jpeg::Result::OutOfMemory) {
      LOG_ERR("PGI", "Progressive JPEG decode failed (%s)", progressive_jpeg::resultName(r));
      return ProgressiveOutcome::Fallback;
    }
    LOG_INF("PGI", "Progressive JPEG 1/%d: out of memory", scale);
    memoryShort = memoryShort || scale == boxScale;
  }
  if (memoryShort && !allowCoarse) {
    info.error = "memory";
    return ProgressiveOutcome::OutOfMemory;
  }
  return ProgressiveOutcome::Fallback;
}

}  // namespace

bool progressiveFits(const uint8_t* data, const size_t size, const int scale) {
  progressive_jpeg::Header header;
  if (progressive_jpeg::readHeader(data, size, &header) != progressive_jpeg::Result::Ok) return false;
  const int width = (header.width + scale - 1) / scale;
  const int height = (header.height + scale - 1) / scale;
  return fitsDecodeLimits(width, height) && progressive_jpeg::workBytes(header, scale) <= kMaxProgressiveWork;
}

bool reserveProgressiveArena() {
  if (arena) return true;
  // Every store decodeProgressive() tries fits: larger ones are not tried.
  arena = static_cast<uint8_t*>(heap_caps_malloc(kMaxProgressiveWork, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  arenaBusy = false;
  if (!arena) LOG_ERR("PGI", "Progressive arena: no %u-byte block", static_cast<unsigned>(kMaxProgressiveWork));
  return arena != nullptr;
}

void releaseProgressiveArena() {
  if (arenaBusy) {
    // A decode still holds it (not expected: callers stop decoding first).
    LOG_ERR("PGI", "Progressive arena released while in use; kept");
    return;
  }
  free(arena);
  arena = nullptr;
}

bool progressiveArenaReserved() { return arena != nullptr; }

namespace {

// ---- Baseline JPEG (JPEGDEC) -------------------------------------------------

bool decodeJpeg(const uint8_t* data, const size_t size, const int boxWidth, const int boxHeight, GrayImage& out,
                DecodeInfo& info, const volatile bool* cancel, const int maxScale, const bool oneStepLarger,
                const bool allowCoarse) {
  switch (decodeProgressive(data, size, boxWidth, boxHeight, out, info, cancel, maxScale, oneStepLarger, allowCoarse)) {
    case ProgressiveOutcome::Done:
      return true;
    case ProgressiveOutcome::Cancelled:
    case ProgressiveOutcome::OutOfMemory:
      return false;
    case ProgressiveOutcome::Fallback:
      break;
  }
  // JPEGDEC refuses a file under 256 bytes ("probably bad"), but a valid
  // tiny JPEG (an EPUB's gaiji, a 1 x 1 picture) is that small: it goes in
  // padded with zeros after its end, which the parser never reaches.
  constexpr size_t kJpegMinBytes = 256;
  uint8_t padded[kJpegMinBytes];
  if (size < kJpegMinBytes) {
    memset(padded, 0, sizeof(padded));
    memcpy(padded, data, size);
    data = padded;
  }
  const size_t open_size = std::max(size, kJpegMinBytes);
  JPEGDEC* jpeg = newPreferInternal<JPEGDEC>();
  if (!jpeg) {
    LOG_ERR("PGI", "OOM: JPEG decoder");
    info.error = "jpeg-oom";
    return false;
  }
  bool ok = false;
  if (!jpeg->openRAM(const_cast<uint8_t*>(data), static_cast<int>(open_size), jpegDraw)) {
    LOG_ERR("PGI", "JPEG open failed (error %d)", jpeg->getLastError());
    info.error = "jpeg-open";
    info.errorCode = jpeg->getLastError();
  } else {
    info.sourceWidth = jpeg->getWidth();
    info.sourceHeight = jpeg->getHeight();
    info.progressive = jpeg->getJPEGType() == JPEG_MODE_PROGRESSIVE;

    const int boxScale = jpegScaleFor(info.sourceWidth, info.sourceHeight, boxWidth, boxHeight, maxScale);
    // Progressive files that lib/ProgressiveJpeg could not take: JPEGDEC
    // decodes them from their DC coefficients only.
    int scale = info.progressive ? 8 : boxScale;
    info.coarse = scale > boxScale;
    // One step larger when asked and it fits; the box's scale when that
    // buffer is over the limits or cannot be had.
    bool allocated = false;
    if (oneStepLarger && !info.progressive && scale > 1) {
      const int larger = scale / 2;
      const int largerWidth = (info.sourceWidth + larger - 1) / larger;
      const int largerHeight = (info.sourceHeight + larger - 1) / larger;
      if (fitsDecodeLimits(largerWidth, largerHeight) && out.allocate(largerWidth, largerHeight)) {
        scale = larger;
        info.enlarged = true;
        allocated = true;
      }
    }
    info.jpegScale = scale;
    const int width = (info.sourceWidth + scale - 1) / scale;
    const int height = (info.sourceHeight + scale - 1) / scale;
    if (!allocated && (!fitsDecodeLimits(width, height) || !out.allocate(width, height))) {
      LOG_ERR("PGI", "Cannot hold %dx%d decoded JPEG", width, height);
      info.error = "jpeg-buffer";
    } else {
      memset(out.pixels(), 0xFF, static_cast<size_t>(width) * height);
      JpegContext ctx{&out, millis(), cancel};
      jpeg->setPixelType(EIGHT_BIT_GRAYSCALE);
      jpeg->setUserPointer(&ctx);
      const int option = scale == 8 ? JPEG_SCALE_EIGHTH : scale == 4 ? JPEG_SCALE_QUARTER : scale == 2 ? JPEG_SCALE_HALF : 0;
      ok = jpeg->decode(0, 0, option) == 1;
      if (!ok && cancel && *cancel) {
        info.error = "cancelled";
      } else if (!ok) {
        LOG_ERR("PGI", "JPEG decode failed (error %d)", jpeg->getLastError());
        info.error = "jpeg-decode";
        info.errorCode = jpeg->getLastError();
      }
    }
    jpeg->close();
  }
  deleteObject(jpeg);
  if (!ok) out.release();
  return ok;
}

// ---- PNG -------------------------------------------------------------------

// Samples per pixel of a PNG colour type.
int pngChannels(const int pixelType) {
  switch (pixelType) {
    case PNG_PIXEL_TRUECOLOR:
      return 3;
    case PNG_PIXEL_GRAY_ALPHA:
      return 2;
    case PNG_PIXEL_TRUECOLOR_ALPHA:
      return 4;
    default:  // grayscale, indexed
      return 1;
  }
}

uint8_t readPackedSample(const uint8_t* pixels, const int x, const int bits) {
  if (bits == 8) return pixels[x];
  const int bitOffset = x * bits;
  const int shift = 8 - bits - (bitOffset & 7);
  return static_cast<uint8_t>((pixels[bitOffset >> 3] >> shift) & ((1u << bits) - 1));
}

uint8_t expandSample(const uint8_t sample, const int bits) {
  return bits == 8 ? sample : static_cast<uint8_t>(sample * 255u / ((1u << bits) - 1));
}

inline uint8_t luma(const uint8_t r, const uint8_t g, const uint8_t b) {
  return static_cast<uint8_t>((r * 77 + g * 150 + b * 29) >> 8);
}

inline uint8_t onWhite(const uint8_t gray, const uint8_t alpha) {
  return static_cast<uint8_t>((gray * alpha + 255u * (255u - alpha)) / 255u);
}

// 8-bit samples (1/2/4-bit for gray and palette) straight to 8-bit luma,
// transparency composited onto white. 16-bit samples go through RGB565.
bool pngDirectFormat(const int pixelType, const int bits) {
  if (bits == 8) return true;
  return (bits == 1 || bits == 2 || bits == 4) && (pixelType == PNG_PIXEL_GRAYSCALE || pixelType == PNG_PIXEL_INDEXED);
}

void pngRowToGray(const PNGDRAW* draw, const uint32_t transparent, uint8_t* gray) {
  const uint8_t* px = draw->pPixels;
  const int width = draw->iWidth;
  const int bits = draw->iBpp;
  const bool alpha = draw->iHasAlpha != 0;
  switch (draw->iPixelType) {
    case PNG_PIXEL_GRAYSCALE:
      if (bits == 8 && !alpha) {
        memcpy(gray, px, width);
      } else {
        for (int x = 0; x < width; x++) {
          const uint8_t sample = readPackedSample(px, x, bits);
          gray[x] = alpha && sample == static_cast<uint8_t>(transparent) ? 255 : expandSample(sample, bits);
        }
      }
      break;
    case PNG_PIXEL_TRUECOLOR:
      for (int x = 0; x < width; x++) {
        const uint8_t* p = px + x * 3;
        const uint32_t color = (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | p[2];
        gray[x] = alpha && color == transparent ? 255 : luma(p[0], p[1], p[2]);
      }
      break;
    case PNG_PIXEL_INDEXED: {
      const uint8_t* palette = draw->pPalette;
      for (int x = 0; x < width; x++) {
        const uint8_t index = readPackedSample(px, x, bits);
        if (!palette) {
          gray[x] = expandSample(index, bits);
          continue;
        }
        const uint8_t* c = palette + index * 3;
        // tRNS alpha follows the 256 RGB entries.
        gray[x] = onWhite(luma(c[0], c[1], c[2]), alpha ? palette[768 + index] : 255);
      }
      break;
    }
    case PNG_PIXEL_GRAY_ALPHA:
      for (int x = 0; x < width; x++) gray[x] = onWhite(px[x * 2], px[x * 2 + 1]);
      break;
    case PNG_PIXEL_TRUECOLOR_ALPHA:
      for (int x = 0; x < width; x++) {
        const uint8_t* p = px + x * 4;
        gray[x] = onWhite(luma(p[0], p[1], p[2]), p[3]);
      }
      break;
    default:
      memset(gray, 255, width);
      break;
  }
}

// PNG has no scaled decode, so it is shrunk while decoding, like JPEG's
// built-in 1/2^n: each output pixel averages scale x scale source pixels.
// The full-size image is never held (a 2000x3000 page was 6 MB).
struct PngContext {
  PNG* png;
  GrayImage* out;
  uint8_t* gray;      // one source row, 8-bit
  uint16_t* rgb565;   // one source row, for 16-bit samples
  uint32_t* sums;     // per output column, the rows of one output row
  int scale;          // 1, 2, 4 or 8
  int sourceHeight;
  bool direct;        // pngRowToGray() handles the format
  uint32_t transparent;
  uint32_t lastYieldMs;
  const volatile bool* cancel;
};

int pngDraw(PNGDRAW* draw) {
  auto* ctx = static_cast<PngContext*>(draw->pUser);
  if (ctx->cancel && *ctx->cancel) return 0;  // stops PNGdec
  GrayImage& image = *ctx->out;
  yieldSometimes(ctx->lastYieldMs);
  const int width = draw->iWidth;
  uint8_t* gray = ctx->gray;
  // tRNS is parsed by decode(), before the first row: read it here, not
  // after openRAM() (where it is still 0 and black would turn white).
  if (draw->y == 0) ctx->transparent = ctx->png->getTransparentColor();
  if (ctx->direct) {
    pngRowToGray(draw, ctx->transparent, gray);
  } else {
    ctx->png->getLineAsRGB565(draw, ctx->rgb565, PNG_RGB565_LITTLE_ENDIAN, 0xFFFFFFFF);
    for (int x = 0; x < width; x++) {
      const uint16_t c = ctx->rgb565[x];
      gray[x] = luma(static_cast<uint8_t>(((c >> 11) & 0x1F) * 255 / 31), static_cast<uint8_t>(((c >> 5) & 0x3F) * 255 / 63),
                     static_cast<uint8_t>((c & 0x1F) * 255 / 31));
    }
  }

  const int scale = ctx->scale;
  if (scale == 1) {
    if (draw->y < image.height()) memcpy(image.row(draw->y), gray, std::min(width, image.width()));
    return 1;
  }
  uint32_t* sums = ctx->sums;
  for (int x = 0; x < width; x++) sums[x / scale] += gray[x];
  const int y = draw->y;
  if ((y + 1) % scale != 0 && y + 1 != ctx->sourceHeight) return 1;
  const int outY = y / scale;
  const int rows = y % scale + 1;
  if (outY < image.height()) {
    uint8_t* row = image.row(outY);
    for (int ox = 0; ox < image.width(); ox++) {
      const int cols = std::min(scale, width - ox * scale);
      const uint32_t count = static_cast<uint32_t>(rows * cols);
      row[ox] = static_cast<uint8_t>((sums[ox] + count / 2) / count);
    }
  }
  memset(sums, 0, static_cast<size_t>(image.width()) * sizeof(uint32_t));
  return 1;
}

bool decodePng(const uint8_t* data, const size_t size, const int boxWidth, const int boxHeight, GrayImage& out,
               DecodeInfo& info, const volatile bool* cancel, const int maxScale) {
  PNG* png = newPreferInternal<PNG>();
  if (!png) {
    LOG_ERR("PGI", "OOM: PNG decoder");
    info.error = "png-oom";
    return false;
  }
  bool ok = false;
  uint8_t* gray = nullptr;
  uint16_t* rgb565 = nullptr;
  uint32_t* sums = nullptr;
  if (png->openRAM(const_cast<uint8_t*>(data), static_cast<int>(size), pngDraw) != PNG_SUCCESS) {
    LOG_ERR("PGI", "PNG open failed (error %d)", png->getLastError());
    info.error = "png-open";
    info.errorCode = png->getLastError();
  } else {
    info.sourceWidth = png->getWidth();
    info.sourceHeight = png->getHeight();
    const int width = info.sourceWidth;
    const int height = info.sourceHeight;
    const int pixelType = png->getPixelType();
    const int bits = png->getBpp();
    // PNGdec keeps the current and previous row (plus a filter byte each) in
    // its fixed ucPixels[PNG_MAX_BUFFERED_PIXELS] but only checks one row:
    // wider images would overrun it.
    const uint64_t pitch = (static_cast<uint64_t>(width) * pngChannels(pixelType) * bits + 7) / 8;
    const uint64_t rowBuffers = (pitch + 1) * 2 + 32;
    // Smallest 1/2^n that still covers the size the page is shown at.
    int scale = 1;
    if (width > 0 && height > 0) {
      int shownWidth, shownHeight;
      fitSize(width, height, boxWidth, boxHeight, &shownWidth, &shownHeight);
      for (const int candidate : {8, 4, 2}) {
        if (candidate > maxScale) continue;
        if ((width + candidate - 1) / candidate >= shownWidth && (height + candidate - 1) / candidate >= shownHeight) {
          scale = candidate;
          break;
        }
      }
    }
    info.jpegScale = scale;  // logged as the decode scale
    const int outWidth = (width + scale - 1) / scale;
    const int outHeight = (height + scale - 1) / scale;
    if (width <= 0 || height <= 0 || width > kMaxImageSide || height > kMaxImageSide ||
        rowBuffers > PNG_MAX_BUFFERED_PIXELS) {
      LOG_ERR("PGI", "PNG not supported: %dx%d (type %d, %d bpp)", width, height, pixelType, bits);
      info.error = "png-too-wide";
    } else if (!fitsDecodeLimits(outWidth, outHeight) ||
               !(gray = static_cast<uint8_t*>(allocWork(static_cast<size_t>(width)))) ||
               // The RGB565 row only for formats pngRowToGray() does not read.
               (!pngDirectFormat(pixelType, bits) &&
                !(rgb565 = static_cast<uint16_t*>(allocWork(static_cast<size_t>(width) * sizeof(uint16_t))))) ||
               !(sums = static_cast<uint32_t*>(allocWork(static_cast<size_t>(outWidth) * sizeof(uint32_t)))) ||
               !out.allocate(outWidth, outHeight)) {
      LOG_ERR("PGI", "Cannot hold %dx%d decoded PNG", outWidth, outHeight);
      info.error = "png-buffer";
    } else {
      memset(sums, 0, static_cast<size_t>(outWidth) * sizeof(uint32_t));
      PngContext ctx{png,    &out,   gray, rgb565, sums, scale, height, pngDirectFormat(pixelType, bits),
                     0, millis(), cancel};
      ok = png->decode(&ctx, 0) == PNG_SUCCESS;
      if (!ok && cancel && *cancel) {
        info.error = "cancelled";
      } else if (!ok) {
        LOG_ERR("PGI", "PNG decode failed (error %d)", png->getLastError());
        info.error = "png-decode";
        info.errorCode = png->getLastError();
      }
    }
    png->close();
  }
  free(gray);
  free(rgb565);
  free(sums);
  deleteObject(png);
  if (!ok) out.release();
  return ok;
}

// ---- Area-average resize ---------------------------------------------------

// Box-filter taps for one axis, computed once per resize: destination pixel i
// averages source pixels first[i] .. first[i] + count[i] - 1 with weights that
// add up to 256. Destination pixel i covers source span [i*srcLen,
// (i+1)*srcLen) and source pixel j covers [j*dstLen, (j+1)*dstLen), in units
// of 1/(srcLen*dstLen); a weight is the overlap. With the weights precomputed, the per-pixel work is a few
// multiply-adds and a shift (64-bit division per pixel was ~700 ms for a
// 676x960 page).
class AxisTaps {
 public:
  ~AxisTaps() {
    free(first_);
    free(count_);
    free(weights_);
  }

  bool build(const int srcLen, const int dstLen) {
    taps_ = (srcLen + dstLen - 1) / dstLen + 1;
    first_ = static_cast<int32_t*>(allocWork(static_cast<size_t>(dstLen) * sizeof(int32_t)));
    count_ = static_cast<uint16_t*>(allocWork(static_cast<size_t>(dstLen) * sizeof(uint16_t)));
    weights_ = static_cast<uint16_t*>(allocWork(static_cast<size_t>(dstLen) * taps_ * sizeof(uint16_t)));
    if (!first_ || !count_ || !weights_) return false;
    for (int i = 0; i < dstLen; i++) {
      const int64_t start = static_cast<int64_t>(i) * srcLen;
      const int64_t end = start + srcLen;
      const int jFirst = static_cast<int>(start / dstLen);
      const int jLast = static_cast<int>((end - 1) / dstLen);
      first_[i] = jFirst;
      count_[i] = static_cast<uint16_t>(jLast - jFirst + 1);
      uint16_t* w = weights_ + static_cast<size_t>(i) * taps_;
      int total = 0;
      int largest = 0;
      for (int k = 0; k < taps_; k++) {
        const int j = jFirst + k;
        if (j > jLast) {
          w[k] = 0;
          continue;
        }
        const int64_t segStart = std::max<int64_t>(start, static_cast<int64_t>(j) * dstLen);
        const int64_t segEnd = std::min<int64_t>(end, static_cast<int64_t>(j + 1) * dstLen);
        w[k] = static_cast<uint16_t>(((segEnd - segStart) * 256 + srcLen / 2) / srcLen);
        total += w[k];
        if (w[k] > w[largest]) largest = k;
      }
      // Rounding may leave the sum off by one or two; put it on the largest tap.
      w[largest] = static_cast<uint16_t>(w[largest] + 256 - total);
    }
    return true;
  }

  int taps() const { return taps_; }
  int first(const int i) const { return first_[i]; }
  int count(const int i) const { return count_[i]; }
  const uint16_t* weights(const int i) const { return weights_ + static_cast<size_t>(i) * taps_; }

 private:
  int taps_ = 0;
  int32_t* first_ = nullptr;
  uint16_t* count_ = nullptr;
  uint16_t* weights_ = nullptr;
};


// ---- Enlarge (trimmed pages) -----------------------------------------------

// Bilinear enlargement to dstWidth x dstHeight. Source positions in 1/256
// pixel, centres aligned.
bool enlargeBilinear(GrayImage& image, const int dstWidth, const int dstHeight, const volatile bool* cancel) {
  const int srcWidth = image.width();
  const int srcHeight = image.height();
  int32_t* xIndex = static_cast<int32_t*>(
      allocWork(static_cast<size_t>(dstWidth) * sizeof(int32_t)));
  uint8_t* xFrac = static_cast<uint8_t*>(allocWork(static_cast<size_t>(dstWidth)));
  GrayImage result;
  if (!xIndex || !xFrac || !result.allocate(dstWidth, dstHeight)) {
    free(xIndex);
    free(xFrac);
    return false;
  }
  auto position = [](const int i, const int src, const int dst, int* index, int* frac) {
    int p = static_cast<int>(((2 * static_cast<int64_t>(i) + 1) * src * 256) / (2 * dst)) - 128;
    p = std::max(0, std::min(p, (src - 1) * 256));
    *index = std::min(p >> 8, src - 2 < 0 ? 0 : src - 2);
    *frac = p - *index * 256;
    if (*frac > 255) *frac = 255;
  };
  for (int x = 0; x < dstWidth; x++) {
    int index, frac;
    position(x, srcWidth, dstWidth, &index, &frac);
    xIndex[x] = index;
    xFrac[x] = static_cast<uint8_t>(srcWidth > 1 ? frac : 0);
  }
  for (int y = 0; y < dstHeight; y++) {
    if (cancelled(cancel)) {
      free(xIndex);
      free(xFrac);
      return false;
    }
    int yi, yf;
    position(y, srcHeight, dstHeight, &yi, &yf);
    if (srcHeight == 1) yf = 0;
    const uint8_t* r0 = image.row(yi);
    const uint8_t* r1 = image.row(std::min(yi + 1, srcHeight - 1));
    uint8_t* dst = result.row(y);
    for (int x = 0; x < dstWidth; x++) {
      const int i = xIndex[x];
      const int i1 = std::min(i + 1, srcWidth - 1);
      const int f = xFrac[x];
      const int top = r0[i] * (256 - f) + r0[i1] * f;
      const int bottom = r1[i] * (256 - f) + r1[i1] * f;
      dst[x] = static_cast<uint8_t>((top * (256 - yf) + bottom * yf + (1 << 15)) >> 16);
    }
  }
  free(xIndex);
  free(xFrac);
  image = std::move(result);
  return true;
}

// ---- Margin trim -----------------------------------------------------------

// Content span along one axis from per-line ink counts. False when nothing
// counts as content.
bool contentSpan(const uint32_t* counts, const int length, const int lineLength, int* first, int* last) {
  // A line needs this many ink pixels (fewer is dust).
  const uint32_t minInk = static_cast<uint32_t>(std::max(2, lineLength / 200));
  // Blocks of ink lines; gaps shorter than mergeGap join two blocks. Blocks
  // shorter than minBlock (page numbers, smudges) are left out of the span,
  // except between two kept blocks.
  const int mergeGap = std::max(4, length / 50);
  const int minBlock = std::max(6, length * 4 / 100);
  int keptFirst = -1;
  int keptLast = -1;
  int y = 0;
  while (y < length) {
    while (y < length && counts[y] < minInk) y++;
    if (y == length) break;
    const int blockStart = y;
    int blockEnd = y;
    int gap = 0;
    while (y < length && gap < mergeGap) {
      if (counts[y] >= minInk) {
        blockEnd = y;
        gap = 0;
      } else {
        gap++;
      }
      y++;
    }
    if (blockEnd - blockStart + 1 >= minBlock) {
      if (keptFirst < 0) keptFirst = blockStart;
      keptLast = blockEnd;
    }
  }
  if (keptFirst < 0) return false;
  *first = keptFirst;
  *last = keptLast;
  return true;
}

// Ink counts per row of [x0, x1] (rows) or per column of [y0, y1] (columns),
// on a grid of every step-th row and column: counts[i] is line i * step, read
// at every step-th pixel along it.
void countRows(const GrayView& view, const bool* ink, const int x0, const int x1, const int step, uint32_t* counts) {
  const size_t advance = static_cast<size_t>(step) * view.pixelBytes;
  for (int i = 0, y = 0; y < view.height; i++, y += step) {
    const uint8_t* p = view.base + static_cast<size_t>(y) * view.rowBytes + static_cast<size_t>(x0) * view.pixelBytes;
    uint32_t n = 0;
    for (int x = x0; x <= x1; x += step, p += advance) n += ink[*p];
    counts[i] = n;
  }
}

void countColumns(const GrayView& view, const bool* ink, const int y0, const int y1, const int step,
                  uint32_t* counts) {
  const int width = view.width;
  const size_t advance = static_cast<size_t>(step) * view.pixelBytes;
  memset(counts, 0, static_cast<size_t>((width + step - 1) / step) * sizeof(uint32_t));
  for (int y = y0; y <= y1; y += step) {
    const uint8_t* p = view.base + static_cast<size_t>(y) * view.rowBytes;
    for (int i = 0, x = 0; x < width; i++, x += step, p += advance) counts[i] += ink[*p];
  }
}

// Pixels read along [first, last] at every step-th pixel.
inline int sampleCount(const int first, const int last, const int step) { return (last - first) / step + 1; }

// contentSpan() over sampled counts of a `length`-pixel axis, mapped back to
// pixels. The true edge may lie up to step - 1 pixels beyond a sampled line,
// so the span is widened by that much.
bool sampledSpan(const uint32_t* counts, const int length, const int step, const int lineSamples, int* first,
                 int* last) {
  int f, l;
  if (!contentSpan(counts, (length + step - 1) / step, lineSamples, &f, &l)) return false;
  *first = std::max(0, f * step - (step - 1));
  *last = std::min(length - 1, l * step + (step - 1));
  return true;
}

inline int bitCount(uint32_t v) {
  v = v - ((v >> 1) & 0x55555555u);
  v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
  return static_cast<int>((((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24);
}

// The kept area from the content span [left, right] x [top, bottom]: a small
// white border around it, and no page cut down to a sliver.
void keptArea(const int width, const int height, int left, int right, int top, int bottom, TrimInfo& out) {
  const int padX = std::max(2, width / 100);
  const int padY = std::max(2, height / 100);
  left = std::max(0, left - padX);
  right = std::min(width - 1, right + padX);
  top = std::max(0, top - padY);
  bottom = std::min(height - 1, bottom + padY);
  int keptWidth = right - left + 1;
  int keptHeight = bottom - top + 1;
  if (keptWidth * 10 < width * 4) {
    left = 0;
    keptWidth = width;
  }
  if (keptHeight * 10 < height * 4) {
    top = 0;
    keptHeight = height;
  }
  if (keptWidth == width && keptHeight == height) return;
  out.trimmed = true;
  out.x = left;
  out.y = top;
  out.width = keptWidth;
  out.height = keptHeight;
}

// ---- Lanczos ---------------------------------------------------------------

// Lanczos-3 taps for one axis: destination pixel i is the sum of source
// pixels first[i] .. first[i] + taps - 1 (clamped to the edge) times signed
// weights that add up to 1 << 14. When shrinking, the kernel is widened by
// the scale factor so it also averages (no aliasing).
class LanczosAxis {
 public:
  static constexpr int kShift = 14;
  ~LanczosAxis() {
    free(first_);
    free(weights_);
  }

  bool build(const int srcLen, const int dstLen) {
    // float throughout: the S3 has a single-precision FPU only, and double
    // sin() per tap cost hundreds of ms per page.
    const float scale = static_cast<float>(dstLen) / srcLen;
    const float support = 3.0f / std::min(1.0f, scale);  // in source pixels
    taps_ = static_cast<int>(std::ceil(support * 2)) + 1;
    if (taps_ > kMaxTaps) return false;  // shrinking more than ~10x: use area average
    first_ = static_cast<int32_t*>(allocWork(static_cast<size_t>(dstLen) * sizeof(int32_t)));
    weights_ = static_cast<int16_t*>(allocWork(static_cast<size_t>(dstLen) * taps_ * sizeof(int16_t)));
    if (!first_ || !weights_) return false;
    const float stretch = std::min(1.0f, scale);
    float w[kMaxTaps];
    for (int i = 0; i < dstLen; i++) {
      const float centre = (i + 0.5f) / scale - 0.5f;
      const int start = static_cast<int>(std::floor(centre - support)) + 1;
      first_[i] = start;
      float total = 0;
      for (int k = 0; k < taps_; k++) {
        const float x = (start + k - centre) * stretch;
        w[k] = lanczos3(x);
        total += w[k];
      }
      int16_t* out = weights_ + static_cast<size_t>(i) * taps_;
      int sum = 0;
      int largest = 0;
      for (int k = 0; k < taps_; k++) {
        out[k] = static_cast<int16_t>(std::lroundf(w[k] / total * (1 << kShift)));
        sum += out[k];
        if (out[k] > out[largest]) largest = k;
      }
      out[largest] = static_cast<int16_t>(out[largest] + (1 << kShift) - sum);
    }
    return true;
  }

  int taps() const { return taps_; }
  int first(const int i) const { return first_[i]; }
  const int16_t* weights(const int i) const { return weights_ + static_cast<size_t>(i) * taps_; }

 private:
  static constexpr int kMaxTaps = 64;
  // Lanczos-3 sampled at 1/256 pixel over [0, 3], built once.
  static constexpr int kTableSteps = 256;
  struct Table {
    float v[3 * kTableSteps + 1];
    Table() {
      for (int i = 0; i <= 3 * kTableSteps; i++) {
        const float t = static_cast<float>(i) / kTableSteps;
        const float pt = static_cast<float>(M_PI) * t;
        v[i] = i == 0 ? 1.0f : 3.0f * sinf(pt) * sinf(pt / 3.0f) / (pt * pt);
      }
    }
  };
  static float lanczos3(const float x) {
    // Built on first use; C++ guards the initialisation across tasks.
    static const Table tableData;
    const float* table = tableData.v;
    const float ax = std::fabs(x) * kTableSteps;
    if (ax >= 3 * kTableSteps) return 0.0f;
    const int i = static_cast<int>(ax);
    const float f = ax - i;
    return table[i] + (table[i + 1] - table[i]) * f;
  }

  int taps_ = 0;
  int32_t* first_ = nullptr;
  int16_t* weights_ = nullptr;
};

inline uint8_t clampByte(const int32_t v) { return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v); }

// ---- Rows on both cores ----------------------------------------------------

// Rows [begin, end) of one pass; `worker` (0 = the caller, 1 = the helper)
// picks that worker's own scratch buffers.
using RowsFn = void (*)(void* context, int worker, int begin, int end);

// Runs a pass over rows [0, count) with a helper task taking rows alongside
// the caller (J2), on whichever core is idle: the page build task runs on
// core 0, the image viewer on core 1. Both take kChunkRows at a time from a
// shared counter, so when the helper cannot run (its core busy, or another
// pass already using it) the caller just does every row itself. A row comes
// out the same whoever computes it, so the result never depends on the split.
class RowHelper {
 public:
  static constexpr int kWorkers = 2;

  // Starts the task now (startHelpers()).
  static void prepare() { instance(); }

  // False when *cancel was set (rows are missing).
  static bool run(RowsFn fn, void* context, int count, const volatile bool* cancel);

 private:
  static constexpr int kChunkRows = 8;
  static constexpr uint32_t kStackBytes = 4 * 1024;
  // ComInkOS used the idle priority (N2): at its main loop's priority (1)
  // it shared core 1 with the render task and doubled a page's plane
  // drawing. ComInkOS Plus: pages are prepared by the page cache worker
  // (priority 3) and the main loop sleeps between inputs, so at priority 1
  // the helper takes the other core's spare time; at the idle priority it
  // got little of it (two-core area average 205 -> 152 ms, Lanczos 425 ->
  // 318 ms; panel updates during it unchanged, measured 2026-11-21).
  // (ComInkOS Plus's main task is at 2 since 2026-11-22: the helper gets
  // core 0 while the main task waits, and no longer delays it.)
  static constexpr UBaseType_t kPriority = 1;

  static RowHelper* instance();
  bool begin();
  void work(int worker);
  static void taskEntry(void* arg);

  SemaphoreHandle_t busy = nullptr;   // one pass at a time uses the helper
  SemaphoreHandle_t start = nullptr;  // given by the caller; taken by the helper, or back by the caller
  SemaphoreHandle_t done = nullptr;   // the helper took no more rows
  RowsFn fn = nullptr;
  void* context = nullptr;
  int count = 0;
  const volatile bool* cancel = nullptr;
  // In the static instance, so in internal RAM (where the S3's compare-and-
  // swap is meant to run, not PSRAM).
  std::atomic<int> next{0};
};

RowHelper* RowHelper::instance() {
  // Started on first use and kept for the session; C++ guards the
  // initialisation across tasks.
  static RowHelper helper;
  static const bool started = helper.begin();
  return started ? &helper : nullptr;
}

bool RowHelper::begin() {
  busy = xSemaphoreCreateMutex();
  start = xSemaphoreCreateBinary();
  done = xSemaphoreCreateBinary();
  TaskHandle_t task = nullptr;
  if (busy && start && done &&
      xTaskCreatePinnedToCore(&RowHelper::taskEntry, "ImageRows", kStackBytes, this, kPriority, &task,
                              tskNO_AFFINITY) == pdPASS) {
    return true;
  }
  LOG_ERR("PGI", "Cannot start the resize helper; resizing on one core");
  if (busy) vSemaphoreDelete(busy);
  if (start) vSemaphoreDelete(start);
  if (done) vSemaphoreDelete(done);
  busy = start = done = nullptr;
  return false;
}

void RowHelper::taskEntry(void* arg) {
  auto* self = static_cast<RowHelper*>(arg);
  for (;;) {
    xSemaphoreTake(self->start, portMAX_DELAY);
    self->work(1);
    xSemaphoreGive(self->done);
  }
}

void RowHelper::work(const int worker) {
  for (;;) {
    if (cancelled(cancel)) return;
    const int first = next.fetch_add(kChunkRows);
    if (first >= count) return;
    if (g_rowChunkBegin) g_rowChunkBegin();
    fn(context, worker, first, std::min(count, first + kChunkRows));
    if (g_rowChunkEnd) g_rowChunkEnd();
    if (worker == 1) g_helperRows = g_helperRows + static_cast<uint32_t>(std::min(count, first + kChunkRows) - first);
  }
}

bool RowHelper::run(const RowsFn fn, void* const context, const int count, const volatile bool* const cancel) {
  RowHelper* helper = instance();
  if (!helper || xSemaphoreTake(helper->busy, 0) != pdTRUE) {
    for (int first = 0; first < count && !cancelled(cancel); first += kChunkRows) {
      if (g_rowChunkBegin) g_rowChunkBegin();
      fn(context, 0, first, std::min(count, first + kChunkRows));
      if (g_rowChunkEnd) g_rowChunkEnd();
    }
    return !cancelled(cancel);
  }
  helper->fn = fn;
  helper->context = context;
  helper->count = count;
  helper->cancel = cancel;
  helper->next.store(0);
  xSemaphoreGive(helper->start);
  helper->work(0);
  // Taking the start back means the helper never woke for this pass;
  // otherwise it may still be on its last rows.
  if (xSemaphoreTake(helper->start, 0) != pdTRUE) xSemaphoreTake(helper->done, portMAX_DELAY);
  xSemaphoreGive(helper->busy);
  return !cancelled(cancel);
}

// ---- Lanczos passes --------------------------------------------------------

constexpr int kLanczosShift = LanczosAxis::kShift;
constexpr int32_t kLanczosHalf = 1 << (kLanczosShift - 1);

// One pass of resizeLanczos(), with each worker's scratch buffers.
struct LanczosPass {
  const GrayImage* src = nullptr;
  GrayImage* dst = nullptr;
  const LanczosAxis* axis = nullptr;
  // Horizontal: a source row with the outer pixel repeated on either side.
  int leftPad = 0;
  int rightPad = 0;
  uint8_t* line[RowHelper::kWorkers] = {};
  // Vertical: simd_lanczos_rows() line per worker.
  uint8_t* vline[RowHelper::kWorkers] = {};

  ~LanczosPass() {
    for (int i = 0; i < RowHelper::kWorkers; i++) {
      free(line[i]);
      free(vline[i]);
    }
  }
};

// `padded` holds the source row at [0, width) and copies of its outer
// pixels before and after, so no tap needs a bounds check (J2 ①). Taps is
// the tap count when known at compile time (0: columns.taps()).
template <int Taps>
void filterRow(const uint8_t* padded, const LanczosAxis& columns, uint8_t* dst, const int dstWidth) {
  const int taps = Taps > 0 ? Taps : columns.taps();
  for (int x = 0; x < dstWidth; x++) {
    const uint8_t* p = padded + columns.first(x);
    const int16_t* w = columns.weights(x);
    int32_t sum = kLanczosHalf;
    for (int k = 0; k < taps; k++) sum += p[k] * w[k];
    dst[x] = clampByte(sum >> kLanczosShift);
  }
}

void horizontalRows(void* context, const int worker, const int begin, const int end) {
  const auto& pass = *static_cast<const LanczosPass*>(context);
  const LanczosAxis& columns = *pass.axis;
  const int srcWidth = pass.src->width();
  const int dstWidth = pass.dst->width();
  uint8_t* line = pass.line[worker];
  uint8_t* padded = line + pass.leftPad;
  for (int y = begin; y < end; y++) {
    const uint8_t* src = pass.src->row(y);
    memset(line, src[0], pass.leftPad);
    memcpy(padded, src, srcWidth);
    memset(padded + srcWidth, src[srcWidth - 1], pass.rightPad);
    uint8_t* dst = pass.dst->row(y);
    // Shrinking by 1/2..1 takes 8-13 taps, enlarging 7.
    switch (columns.taps()) {
      case 7:
        filterRow<7>(padded, columns, dst, dstWidth);
        break;
      case 8:
        filterRow<8>(padded, columns, dst, dstWidth);
        break;
      case 9:
        filterRow<9>(padded, columns, dst, dstWidth);
        break;
      case 10:
        filterRow<10>(padded, columns, dst, dstWidth);
        break;
      case 11:
        filterRow<11>(padded, columns, dst, dstWidth);
        break;
      case 12:
        filterRow<12>(padded, columns, dst, dstWidth);
        break;
      case 13:
        filterRow<13>(padded, columns, dst, dstWidth);
        break;
      default:
        filterRow<0>(padded, columns, dst, dstWidth);
        break;
    }
  }
}

// ComInkOS Plus: the vertical passes use the SIMD kernels (components/simd).
// The PIE versions run on the SIMD task only, so the calling worker hands
// each chunk of rows to it with simd_run(); the helper task (worker 1) runs
// the C versions next to it, which give the same bytes. The chunk's gate
// (g_rowChunkBegin) is taken by RowHelper before this, never on the SIMD
// task: the panel update's difference pass uses that task too.
constexpr int kMaxSimdTaps = 64;

struct RowsJob {
  void (*body)(void*, int, int, int);
  void* context;
  int worker;
  int begin;
  int end;
};

void runRowsJob(void* arg) {
  const auto* job = static_cast<const RowsJob*>(arg);
  job->body(job->context, job->worker, job->begin, job->end);
}

void runVerticalRows(void (*body)(void*, int, int, int), void* context, const int worker, const int begin,
                     const int end) {
  if (worker != 0) {
    body(context, worker, begin, end);
    return;
  }
  RowsJob job{body, context, worker, begin, end};
  simd_run(&runRowsJob, &job);  // on the caller when there is no SIMD task
}

static_assert(kLanczosShift == 14 && kLanczosHalf == 8192, "simd_lanczos_rows() has these built in");

// Each output row is simd_lanczos_rows(): the same 32-bit sums as the
// four-taps-a-sweep loop it replaced.
void verticalRowsBody(void* context, const int worker, const int begin, const int end) {
  const auto& pass = *static_cast<const LanczosPass*>(context);
  const LanczosAxis& rows = *pass.axis;
  const int srcHeight = pass.src->height();
  const int width = pass.dst->width();
  const int taps = rows.taps();
  const uint8_t* src[kMaxSimdTaps];
  for (int i = begin; i < end; i++) {
    const int start = rows.first(i);
    const int16_t* w = rows.weights(i);
    const auto source = [&](const int k) { return pass.src->row(std::max(0, std::min(srcHeight - 1, start + k))); };
    uint8_t* dst = pass.dst->row(i);
    if (taps > kMaxSimdTaps) {
      // More rows than the kernels' list holds (a shrink to under a tenth):
      // plain sums, the same result.
      for (int x = 0; x < width; x++) {
        int32_t acc = kLanczosHalf;
        for (int k = 0; k < taps; k++) acc += source(k)[x] * w[k];
        dst[x] = clampByte(acc >> kLanczosShift);
      }
      continue;
    }
    for (int k = 0; k < taps; k++) src[k] = source(k);
    simd_lanczos_rows(src, w, taps, dst, width, pass.vline[worker]);
  }
}

void verticalRows(void* context, const int worker, const int begin, const int end) {
  runVerticalRows(&verticalRowsBody, context, worker, begin, end);
}

bool resizeLanczos(GrayImage& image, const int dstWidth, const int dstHeight, const volatile bool* cancel) {
  const int srcWidth = image.width();
  const int srcHeight = image.height();
  LanczosAxis columns;
  LanczosAxis rows;
  GrayImage narrow;
  GrayImage result;
  LanczosPass pass;
  // Everything is allocated before the source is released, so a failure
  // leaves the image untouched for the area-average fallback.
  // ComInkOS Plus: when shrinking, the vertical pass goes first. Its rows
  // are contiguous sweeps (four taps at a time), while the horizontal pass
  // gathers taps pixel by pixel; going second, the horizontal pass has
  // dstHeight rows instead of srcHeight (about half when a 1280x1800 page
  // fits the 684x1216 screen). The intermediate rounding differs slightly
  // from the other order; the filter is the same.
  const bool verticalFirst = dstHeight < srcHeight;
  if (!columns.build(srcWidth, dstWidth) || !rows.build(srcHeight, dstHeight) ||
      !(verticalFirst ? narrow.allocate(srcWidth, dstHeight) : narrow.allocate(dstWidth, srcHeight)) ||
      !result.allocate(dstWidth, dstHeight)) {
    return false;
  }
  g_resizeDebug = ResizeDebug{};
  g_resizeDebug.srcWidth = srcWidth;
  g_resizeDebug.srcHeight = srcHeight;
  g_resizeDebug.dstWidth = dstWidth;
  g_resizeDebug.dstHeight = dstHeight;
  g_resizeDebug.tapsColumns = columns.taps();
  g_resizeDebug.tapsRows = rows.taps();
  g_resizeDebug.src = image.pixels();
  g_resizeDebug.narrow = narrow.pixels();
  g_resizeDebug.result = result.pixels();
  g_resizeDebug.weights = rows.weights(0);
  // Taps past the edges repeat the outer pixel. first() only grows along the
  // row, so the first and the last column need the widest margins.
  pass.leftPad = std::max(0, -columns.first(0));
  pass.rightPad = std::max(0, columns.first(dstWidth - 1) + columns.taps() - srcWidth);
  const size_t lineBytes = static_cast<size_t>(pass.leftPad) + srcWidth + pass.rightPad;
  const int accWidth = verticalFirst ? srcWidth : dstWidth;
  for (int i = 0; i < RowHelper::kWorkers; i++) {
    pass.line[i] = static_cast<uint8_t*>(allocWork(lineBytes));
    pass.vline[i] = allocLine(static_cast<size_t>(accWidth));
    if (!pass.line[i] || !pass.vline[i]) return false;
  }
#ifdef ESP_PLATFORM
  g_resizeDebug.linesInternal = esp_ptr_internal(pass.line[0]) && esp_ptr_internal(pass.vline[0]);
  g_resizeDebug.line = pass.vline[0];
#endif

  if (verticalFirst) {
    pass.src = &image;
    pass.dst = &narrow;
    pass.axis = &rows;
    const uint32_t tV = micros();
    if (!RowHelper::run(&verticalRows, &pass, dstHeight, cancel)) return false;
    g_lanczosPassUs[0] = micros() - tV;
    g_resizeDebug.passUs[0] = g_lanczosPassUs[0];
    image.release();

    pass.src = &narrow;
    pass.dst = &result;
    pass.axis = &columns;
    const uint32_t tH = micros();
    if (!RowHelper::run(&horizontalRows, &pass, dstHeight, cancel)) return false;
    g_lanczosPassUs[1] = micros() - tH;
    g_resizeDebug.passUs[1] = g_lanczosPassUs[1];
    image = std::move(result);
    return true;
  }

  // Horizontal pass, then vertical, each split between the two cores.
  pass.src = &image;
  pass.dst = &narrow;
  pass.axis = &columns;
  if (!RowHelper::run(&horizontalRows, &pass, srcHeight, cancel)) return false;
  image.release();

  pass.src = &narrow;
  pass.dst = &result;
  pass.axis = &rows;
  if (!RowHelper::run(&verticalRows, &pass, dstHeight, cancel)) return false;
  image = std::move(result);
  return true;
}

}  // namespace

// ---- GrayImage -------------------------------------------------------------

GrayImage::GrayImage(GrayImage&& other) noexcept
    : width_(other.width_), height_(other.height_), pixels_(other.pixels_) {
  other.width_ = other.height_ = 0;
  other.pixels_ = nullptr;
}

GrayImage& GrayImage::operator=(GrayImage&& other) noexcept {
  if (this != &other) {
    release();
    width_ = other.width_;
    height_ = other.height_;
    pixels_ = other.pixels_;
    other.width_ = other.height_ = 0;
    other.pixels_ = nullptr;
  }
  return *this;
}

bool GrayImage::allocate(const int width, const int height) {
  release();
  if (width <= 0 || height <= 0 || static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > SIZE_MAX / 2) {
    return false;
  }
  pixels_ = allocPsram(static_cast<size_t>(width) * height);
  if (!pixels_) return false;
  width_ = width;
  height_ = height;
  return true;
}

void GrayImage::release() {
  free(pixels_);
  pixels_ = nullptr;
  width_ = height_ = 0;
}

// ---- Public API ------------------------------------------------------------

Format detectFormat(const uint8_t* data, const size_t size) {
  if (size >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) return Format::Jpeg;
  if (size >= 8 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0) return Format::Png;
  if (size >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WEBP", 4) == 0) return Format::Webp;
  return Format::Unknown;
}

JpegKind probeJpeg(const uint8_t* data, const size_t size) {
  if (size < 4 || data[0] != 0xFF || data[1] != 0xD8) return JpegKind::Unknown;
  size_t i = 2;
  while (i + 4 <= size) {
    if (data[i] != 0xFF) return JpegKind::Unknown;
    const uint8_t marker = data[i + 1];
    if (marker == 0xFF) {  // fill byte
      i++;
      continue;
    }
    if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) {  // no length field
      i += 2;
      continue;
    }
    // SOF0..SOF15 except DHT (C4), JPG (C8) and DAC (CC). Progressive frames
    // are SOF2, SOF6, SOF10 and SOF14.
    if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
      const bool progressive = marker == 0xC2 || marker == 0xC6 || marker == 0xCA || marker == 0xCE;
      return progressive ? JpegKind::Progressive : JpegKind::Baseline;
    }
    if (marker == 0xDA || marker == 0xD9) return JpegKind::Unknown;  // scan / end before any frame
    i += 2 + ((static_cast<size_t>(data[i + 2]) << 8) | data[i + 3]);
  }
  return JpegKind::Truncated;
}

bool decode(const uint8_t* data, const size_t size, const int boxWidth, const int boxHeight, GrayImage& out,
            DecodeInfo* info, const volatile bool* cancel, const int maxScale, const bool oneStepLarger,
            const bool allowCoarse) {
  DecodeInfo fallbackInfo;
  DecodeInfo& decodeInfo = info ? *info : fallbackInfo;
  decodeInfo = DecodeInfo{};
  decodeInfo.format = detectFormat(data, size);
  switch (decodeInfo.format) {
    case Format::Jpeg:
      return decodeJpeg(data, size, boxWidth, boxHeight, out, decodeInfo, cancel, maxScale, oneStepLarger,
                        allowCoarse);
    case Format::Png:
      return decodePng(data, size, boxWidth, boxHeight, out, decodeInfo, cancel, maxScale);
    case Format::Webp:
      return decodeWebp(data, size, boxWidth, boxHeight, out, decodeInfo, cancel, maxScale);
    default:
      LOG_ERR("PGI", "Unknown image format");
      decodeInfo.error = "format";
      return false;
  }
}

void fitSize(const int width, const int height, const int boxWidth, const int boxHeight, int* outWidth,
             int* outHeight, const bool upscale) {
  if (!upscale && width <= boxWidth && height <= boxHeight) {
    *outWidth = width;
    *outHeight = height;
    return;
  }
  // Compare width/boxWidth with height/boxHeight without floating point.
  if (static_cast<int64_t>(width) * boxHeight >= static_cast<int64_t>(height) * boxWidth) {
    *outWidth = boxWidth;
    *outHeight = std::max(1, static_cast<int>((static_cast<int64_t>(height) * boxWidth + width / 2) / width));
  } else {
    *outHeight = boxHeight;
    *outWidth = std::max(1, static_cast<int>((static_cast<int64_t>(width) * boxHeight + height / 2) / height));
  }
}

// ---- Area average on both cores (ComInkOS Plus) ----------------------------

// The two passes of the area average below (fitToBox), each split over rows
// with RowHelper. Same taps and rounding, so the same pixels as one core.
struct AreaPass {
  const GrayImage* src = nullptr;
  GrayImage* dst = nullptr;
  const AxisTaps* taps = nullptr;
  uint8_t* line[RowHelper::kWorkers] = {};  // vertical pass: simd_area_rows() line per worker
};

// One row of the horizontal pass: dst[x] = (128 + sum of the taps) >> 8.
// ComInkOS Plus: with two to four taps a pixel (shrinking to no
// less than a third: every page) the sum is written out, without the loop
// over the taps. The weights past a pixel's count are 0 (AxisTaps::build()),
// so the extra products add nothing; the pixels they read are the row's next
// ones (or the slack after the image, allocPsram()). The same bytes; the
// two-core area average 129 -> 91 ms for a 1280x1808 page, 76 -> 56 ms for
// what the PPA shrink leaves (727x1011).
void areaHorizontalRow(const uint8_t* src, uint8_t* dst, const AxisTaps& columns, const int dstWidth) {
  switch (columns.taps()) {
    case 2:
      for (int x = 0; x < dstWidth; x++) {
        const uint8_t* p = src + columns.first(x);
        const uint16_t* w = columns.weights(x);
        dst[x] = static_cast<uint8_t>((128u + p[0] * w[0] + p[1] * w[1]) >> 8);
      }
      return;
    case 3:
      for (int x = 0; x < dstWidth; x++) {
        const uint8_t* p = src + columns.first(x);
        const uint16_t* w = columns.weights(x);
        dst[x] = static_cast<uint8_t>((128u + p[0] * w[0] + p[1] * w[1] + p[2] * w[2]) >> 8);
      }
      return;
    case 4:
      for (int x = 0; x < dstWidth; x++) {
        const uint8_t* p = src + columns.first(x);
        const uint16_t* w = columns.weights(x);
        dst[x] = static_cast<uint8_t>((128u + p[0] * w[0] + p[1] * w[1] + p[2] * w[2] + p[3] * w[3]) >> 8);
      }
      return;
    default:
      break;
  }
  for (int x = 0; x < dstWidth; x++) {
    const uint8_t* p = src + columns.first(x);
    const uint16_t* w = columns.weights(x);
    const int n = columns.count(x);
    uint32_t sum = 128;
    for (int k = 0; k < n; k++) sum += p[k] * w[k];
    dst[x] = static_cast<uint8_t>(sum >> 8);
  }
}

void areaHorizontalRows(void* context, const int /*worker*/, const int begin, const int end) {
  auto* pass = static_cast<AreaPass*>(context);
  const AxisTaps& columns = *pass->taps;
  const int dstWidth = pass->dst->width();
  for (int y = begin; y < end; y++) {
    areaHorizontalRow(pass->src->row(y), pass->dst->row(y), columns, dstWidth);
  }
}

// Each output row is simd_area_rows(): the same 16-bit sums as the loop it
// replaced (see verticalRows() for who runs the PIE version).
void areaVerticalRowsBody(void* context, const int worker, const int begin, const int end) {
  auto* pass = static_cast<AreaPass*>(context);
  const AxisTaps& rows = *pass->taps;
  const int dstWidth = pass->dst->width();
  const uint8_t* src[kMaxSimdTaps];
  for (int i = begin; i < end; i++) {
    const int jFirst = rows.first(i);
    const uint16_t* w = rows.weights(i);
    const int n = rows.count(i);
    uint8_t* dst = pass->dst->row(i);
    if (n > kMaxSimdTaps) {
      // More rows than the kernels' list holds (a shrink to under 1/64).
      for (int x = 0; x < dstWidth; x++) {
        uint16_t acc = 128;
        for (int k = 0; k < n; k++) acc = static_cast<uint16_t>(acc + pass->src->row(jFirst + k)[x] * w[k]);
        dst[x] = static_cast<uint8_t>(acc >> 8);
      }
      continue;
    }
    for (int k = 0; k < n; k++) src[k] = pass->src->row(jFirst + k);
    simd_area_rows(src, w, n, dst, dstWidth, pass->line[worker]);
  }
}

void areaVerticalRows(void* context, const int worker, const int begin, const int end) {
  runVerticalRows(&areaVerticalRowsBody, context, worker, begin, end);
}

bool shrinkAreaParallel(GrayImage& image, const int dstWidth, const int dstHeight, const volatile bool* cancel) {
  AxisTaps columns;
  AxisTaps rows;
  GrayImage narrow;
  GrayImage result;
  if (!columns.build(image.width(), dstWidth) || !rows.build(image.height(), dstHeight) ||
      !narrow.allocate(dstWidth, image.height())) {
    return false;
  }
  AreaPass pass;
  pass.src = &image;
  pass.dst = &narrow;
  pass.taps = &columns;
  if (!RowHelper::run(&areaHorizontalRows, &pass, image.height(), cancel)) return false;
  image.release();

  bool ok = result.allocate(dstWidth, dstHeight);
  for (int i = 0; ok && i < RowHelper::kWorkers; i++) {
    pass.line[i] = allocLine(static_cast<size_t>(dstWidth));
    ok = pass.line[i] != nullptr;
  }
  if (ok) {
    pass.src = &narrow;
    pass.dst = &result;
    pass.taps = &rows;
    ok = RowHelper::run(&areaVerticalRows, &pass, dstHeight, cancel);
  }
  for (int i = 0; i < RowHelper::kWorkers; i++) free(pass.line[i]);
  if (!ok) return false;
  image = std::move(result);
  return true;
}

bool fitToBox(GrayImage& image, const int boxWidth, const int boxHeight, const bool upscale, const Resample method,
              const volatile bool* cancel) {
  int dstWidth, dstHeight;
  fitSize(image.width(), image.height(), boxWidth, boxHeight, &dstWidth, &dstHeight, upscale);
  if (dstWidth == image.width() && dstHeight == image.height()) return true;
  if (method == Resample::Lanczos) {
    if (resizeLanczos(image, dstWidth, dstHeight, cancel)) return true;
    if (cancelled(cancel)) return false;
    // Fails only before touching the image (allocation, or a very large
    // shrink): carry on with area average.
    LOG_ERR("PGI", "Lanczos resize failed; using area average");
  }
  // Both sides scale by the same factor, so one comparison tells the way.
  if (dstWidth > image.width()) return enlargeBilinear(image, dstWidth, dstHeight, cancel);
  if (method == Resample::AreaParallel) return shrinkAreaParallel(image, dstWidth, dstHeight, cancel);

  const int srcWidth = image.width();
  const int srcHeight = image.height();
  AxisTaps columns;
  AxisTaps rows;
  GrayImage narrow;
  GrayImage result;
  if (!columns.build(srcWidth, dstWidth) || !rows.build(srcHeight, dstHeight) ||
      !narrow.allocate(dstWidth, srcHeight)) {
    return false;
  }

  // Horizontal pass: every source row shrinks to dstWidth.
  for (int y = 0; y < srcHeight; y++) {
    if (cancelled(cancel)) return false;
    const uint8_t* src = image.row(y);
    uint8_t* dst = narrow.row(y);
    for (int x = 0; x < dstWidth; x++) {
      const uint8_t* p = src + columns.first(x);
      const uint16_t* w = columns.weights(x);
      const int n = columns.count(x);
      uint32_t sum = 128;
      for (int k = 0; k < n; k++) sum += p[k] * w[k];
      dst[x] = static_cast<uint8_t>(sum >> 8);
    }
  }
  image.release();

  // Vertical pass, row by row: weighted sum of the few source rows that cover
  // each output row. The weights add up to 256, so 128 + 255 * 256 fits the
  // 16-bit accumulator.
  uint16_t* acc = static_cast<uint16_t*>(
      allocWork(static_cast<size_t>(dstWidth) * sizeof(uint16_t)));
  if (!acc || !result.allocate(dstWidth, dstHeight)) {
    free(acc);
    return false;
  }
  for (int i = 0; i < dstHeight; i++) {
    if (cancelled(cancel)) {
      free(acc);
      return false;
    }
    const int jFirst = rows.first(i);
    const uint16_t* w = rows.weights(i);
    for (int x = 0; x < dstWidth; x++) acc[x] = 128;
    for (int k = 0; k < rows.count(i); k++) {
      const uint8_t* src = narrow.row(jFirst + k);
      const uint16_t weight = w[k];
      for (int x = 0; x < dstWidth; x++) acc[x] = static_cast<uint16_t>(acc[x] + src[x] * weight);
    }
    uint8_t* dst = result.row(i);
    for (int x = 0; x < dstWidth; x++) dst[x] = static_cast<uint8_t>(acc[x] >> 8);
  }
  free(acc);
  image = std::move(result);
  return true;
}

void measureLevels(const GrayImage& image, uint8_t* black, uint8_t* white) {
  uint32_t hist[256] = {};
  uint32_t total = 0;
  for (int y = 0; y < image.height(); y += 2) {
    const uint8_t* row = image.row(y);
    for (int x = 0; x < image.width(); x += 2) hist[row[x]]++;
    total += static_cast<uint32_t>((image.width() + 1) / 2);
  }
  // The peak of a range: the value that, counted twice, holds the most
  // pixels together with its two neighbours (so a single value wins over
  // the empty values next to it), and how many the 5 around it hold. Only
  // values inside the range count.
  auto peak = [&hist](const int from, const int to, uint32_t* mass) {
    int best = from;
    uint32_t bestSum = 0;
    for (int v = from; v <= to; v++) {
      const uint32_t sum = 2 * hist[v] + (v > from ? hist[v - 1] : 0) + (v < to ? hist[v + 1] : 0);
      if (sum > bestSum) {
        bestSum = sum;
        best = v;
      }
    }
    *mass = 0;
    for (int v = std::max(from, best - 2); v <= std::min(to, best + 2); v++) *mass += hist[v];
    return best;
  };
  uint32_t mass = 0;
  // Ink: at least 0.5% of the page around one dark value. 2 above it.
  // Without such a peak (line art on white, a scan whose black is spread
  // out): the value the darkest 1% of the page reach, 63 at most. A page of
  // thin lines would otherwise keep its ink gray.
  const int dark = peak(0, 63, &mass);
  if (total > 0 && mass >= total / 200) {
    *black = static_cast<uint8_t>(dark + 2);
  } else {
    uint32_t below = 0;
    int v = 0;
    while (v < 63 && below + hist[v] < total / 100) below += hist[v++];
    *black = static_cast<uint8_t>(v);
  }
  // Paper: at least 1% around one light value. 4 below it.
  const int light = peak(192, 255, &mass);
  *white = total > 0 && mass >= total / 100 ? static_cast<uint8_t>(std::max(200, light - 4)) : 255;
}

namespace {

// The curves of ToneSettings::autoTone 2..5 ("濃さ" 1..4), as points of
// (input, output) in 1/1000 between black and white. All keep the tones
// just above black apart (a straight line there or a little lighter) and
// darken from a quarter up; the first is the one chosen on the device from
// test pages (2026-11-23: "F", 0.5 -> 0.42). The others go as dark in the
// midtones as the black point lifts people used before (contrast 3: 0.31,
// contrast 4: 0.23), which crushed everything below them.
constexpr int kTonePoints = 7;
constexpr int kToneCurves[4][kTonePoints][2] = {
    {{0, 0}, {60, 100}, {130, 180}, {250, 270}, {500, 420}, {750, 680}, {1000, 1000}},
    {{0, 0}, {60, 100}, {130, 170}, {250, 250}, {500, 360}, {750, 610}, {1000, 1000}},
    {{0, 0}, {60, 90}, {130, 160}, {250, 230}, {500, 300}, {750, 540}, {1000, 1000}},
    {{0, 0}, {60, 90}, {130, 150}, {250, 210}, {500, 250}, {750, 470}, {1000, 1000}},
};

void buildAutoToneLut(const ToneSettings& settings, uint8_t lut[256]) {
  const int black = settings.blackValue;
  const int white = std::max<int>(settings.whiteValue, black + 16);
  // autoTone 1 = straight line, 2..5 = the curves.
  const int curveIndex = std::min<int>(settings.autoTone, 5) - 2;
  for (int v = 0; v < 256; v++) {
    if (v <= black) {
      lut[v] = 0;
      continue;
    }
    if (v >= white) {
      lut[v] = 255;
      continue;
    }
    const int t = ((v - black) * 1000 + (white - black) / 2) / (white - black);
    int y = t;
    if (curveIndex >= 0) {
      const int (*points)[2] = kToneCurves[curveIndex];
      int i = 1;
      while (t > points[i][0]) i++;
      const int x0 = points[i - 1][0], y0 = points[i - 1][1];
      const int x1 = points[i][0], y1 = points[i][1];
      y = y0 + ((y1 - y0) * (t - x0) + (x1 - x0) / 2) / (x1 - x0);
    }
    lut[v] = static_cast<uint8_t>(std::max(0, std::min(255, (y * 255 + 500) / 1000)));
  }
}

}  // namespace

// ToneSettings::darken on a finished curve.
void darkenLut(const ToneSettings& settings, uint8_t lut[256]) {
  static constexpr float kGamma[] = {1.0f, 1.15f, 1.3f, 1.5f, 1.75f, 2.0f, 2.3f};
  if (settings.darken == 0) return;
  const float gamma = kGamma[std::min<int>(settings.darken, 6)];
  uint8_t darker[256];
  for (int v = 0; v < 256; v++) {
    darker[v] = static_cast<uint8_t>(std::pow(static_cast<float>(v) / 255.0f, gamma) * 255.0f + 0.5f);
  }
  for (int v = 0; v < 256; v++) lut[v] = darker[lut[v]];
}

void buildToneLut(const ToneSettings& settings, uint8_t lut[256]) {
  if (settings.autoTone != 0) {
    buildAutoToneLut(settings, lut);
    darkenLut(settings, lut);
    return;
  }
  static constexpr int kBlackPoint[] = {0, 30, 50, 70, 90, 110, 130};
  static constexpr int kWhitePoint[] = {255, 235, 210};
  const int black = kBlackPoint[std::min<int>(settings.contrast, 6)];
  const int white = kWhitePoint[std::min<int>(settings.white, 2)];
  for (int v = 0; v < 256; v++) {
    if (v <= black) {
      lut[v] = 0;
    } else if (v >= white) {
      lut[v] = 255;
    } else {
      lut[v] = static_cast<uint8_t>(((v - black) * 255 + (white - black) / 2) / (white - black));
    }
  }
  darkenLut(settings, lut);
}

bool sharpen(GrayImage& image, const Sharpen amount, const volatile bool* cancel) {
  if (amount == Sharpen::None) return true;
  const int width = image.width();
  const int height = image.height();
  if (width < 3 || height < 3) return true;
  // Light adds half the detail, Strong all of it.
  const int detailShift = amount == Sharpen::Light ? 1 : 0;
  // Unsharpened copies of the previous, current and next rows (the image row
  // is overwritten as it goes).
  uint8_t* buffers = static_cast<uint8_t*>(
      allocWork(static_cast<size_t>(width) * 3));
  if (!buffers) {
    LOG_ERR("PGI", "OOM: sharpen rows");
    return false;
  }
  uint8_t* above = buffers;
  uint8_t* here = buffers + width;
  uint8_t* below = buffers + 2 * static_cast<size_t>(width);
  memcpy(here, image.row(0), width);
  memcpy(above, here, width);
  // [1 2 1] x [1 2 1] / 16 blur of one pixel, edges repeating the outer pixel.
  auto horizontal = [width](const uint8_t* r, const int x) {
    const int l = r[x > 0 ? x - 1 : x];
    const int rr = r[x + 1 < width ? x + 1 : x];
    return l + 2 * r[x] + rr;
  };
  for (int y = 0; y < height; y++) {
    if (cancelled(cancel)) {
      free(buffers);
      return false;
    }
    if (y + 1 < height) {
      memcpy(below, image.row(y + 1), width);
    } else {
      memcpy(below, here, width);
    }
    uint8_t* row = image.row(y);
    for (int x = 0; x < width; x++) {
      const int blurred = (horizontal(above, x) + 2 * horizontal(here, x) + horizontal(below, x) + 8) >> 4;
      const int detail = here[x] - blurred;
      row[x] = clampByte(here[x] + (detailShift ? detail / 2 : detail));
    }
    uint8_t* t = above;
    above = here;
    here = below;
    below = t;
  }
  free(buffers);
  return true;
}

bool crop(GrayImage& image, const int x, const int y, const int width, const int height) {
  if (x < 0 || y < 0 || width <= 0 || height <= 0 || x + width > image.width() || y + height > image.height()) {
    return false;
  }
  if (width == image.width() && height == image.height()) return true;
  GrayImage cropped;
  if (!cropped.allocate(width, height)) return false;
  for (int row = 0; row < height; row++) memcpy(cropped.row(row), image.row(y + row) + x, width);
  image = std::move(cropped);
  return true;
}

// ComInkOS Plus: the picture is read once. The first pass keeps
// whether each pixel of the grid (every step-th row and column) is ink, a
// bit each (320x445 bits for a 1280x1780 page: 18 KB); the columns and the
// second rows pass count those bits. Reading the picture three times
// (findMarginsThreePass()) took the hardware JPEG decoder's packed 4:4:4
// output from PSRAM three times: 43 ms of a page.
// The later passes of that version started their grid at the span the pass
// before found (not on this grid), so the two can differ by a few pixels.
bool findMargins(const GrayView& view, const uint8_t lut[256], TrimInfo* info, const volatile bool* cancel) {
  TrimInfo fallbackInfo;
  TrimInfo& out = info ? *info : fallbackInfo;
  out = TrimInfo{};
  const int width = view.width;
  const int height = view.height;
  out.width = width;
  out.height = height;
  if (width < 16 || height < 16) return true;

  // Ink: anything the tone curve does not turn into the white level.
  bool ink[256];
  for (int v = 0; v < 256; v++) ink[v] = (lut[v] * 3 + 127) / 255 < 3;

  // The margins only need finding to within the white border kept (1% of
  // the side), so only every step-th row and column is read: 2 on a small
  // page (a quarter of the pixels), up to 4 on larger ones, 1 below 400
  // pixels. step - 1 always stays under that border.
  const int step = std::max(1, std::min(4, std::min(width, height) / 200));
  const int gridWidth = (width + step - 1) / step;
  const int gridHeight = (height + step - 1) / step;
  const int rowWords = (gridWidth + 31) / 32;
  uint32_t* counts = static_cast<uint32_t*>(allocWork(
      static_cast<size_t>(std::max(gridWidth, gridHeight)) * sizeof(uint32_t)));
  uint32_t* bits = static_cast<uint32_t*>(allocWork(
      static_cast<size_t>(gridHeight) * rowWords * sizeof(uint32_t)));
  if (!counts || !bits) {
    LOG_ERR("PGI", "OOM: trim counts");
    free(counts);
    free(bits);
    return false;
  }

  // Rows over the full width: the one pass over the picture.
  const size_t advance = static_cast<size_t>(step) * view.pixelBytes;
  for (int j = 0; j < gridHeight; j++) {
    const uint8_t* p = view.base + static_cast<size_t>(j) * step * view.rowBytes;
    uint32_t* row = bits + static_cast<size_t>(j) * rowWords;
    uint32_t n = 0;
    int i = 0;
    for (int word = 0; word < rowWords; word++) {
      const int end = std::min(gridWidth, i + 32);
      uint32_t w = 0;
      for (int bit = 0; i < end; i++, bit++, p += advance) w |= static_cast<uint32_t>(ink[*p]) << bit;
      row[word] = w;
      n += bitCount(w);
    }
    counts[j] = n;
  }
  int top = 0, bottom = height - 1, left = 0, right = width - 1;
  bool found = sampledSpan(counts, height, step, gridWidth, &top, &bottom);

  // Columns within those rows, then rows again within those columns (a page
  // number beside the picture drops out): from the bits.
  if (found && !cancelled(cancel)) {
    const int j0 = (top + step - 1) / step;
    const int j1 = bottom / step;
    memset(counts, 0, static_cast<size_t>(gridWidth) * sizeof(uint32_t));
    for (int j = j0; j <= j1; j++) {
      const uint32_t* row = bits + static_cast<size_t>(j) * rowWords;
      for (int word = 0; word < rowWords; word++) {
        uint32_t w = row[word];
        for (int i = word * 32; w != 0; w >>= 1, i++) counts[i] += w & 1u;
      }
    }
    found = sampledSpan(counts, width, step, j1 - j0 + 1, &left, &right);
  }
  if (found) {
    const int i0 = (left + step - 1) / step;
    const int i1 = right / step;
    for (int j = 0; j < gridHeight; j++) {
      const uint32_t* row = bits + static_cast<size_t>(j) * rowWords;
      uint32_t n = 0;
      for (int word = i0 / 32; word <= i1 / 32; word++) {
        uint32_t w = row[word];
        if (word == i0 / 32) w &= ~0u << (i0 % 32);
        if (word == i1 / 32 && i1 % 32 != 31) w &= (1u << (i1 % 32 + 1)) - 1;
        n += bitCount(w);
      }
      counts[j] = n;
    }
    found = sampledSpan(counts, height, step, i1 - i0 + 1, &top, &bottom);
  }
  free(counts);
  free(bits);
  if (cancelled(cancel)) return false;
  if (!found) return true;  // blank page: leave it
  keptArea(width, height, left, right, top, bottom, out);
  return true;
}

// findMargins() as it was: three passes over the picture. Kept to compare
// the two (test/host/quantize_test.cpp, the bench).
bool findMarginsThreePass(const GrayView& view, const uint8_t lut[256], TrimInfo* info, const volatile bool* cancel) {
  TrimInfo fallbackInfo;
  TrimInfo& out = info ? *info : fallbackInfo;
  out = TrimInfo{};
  const int width = view.width;
  const int height = view.height;
  out.width = width;
  out.height = height;
  if (width < 16 || height < 16) return true;

  // Ink: anything the tone curve does not turn into the white level.
  bool ink[256];
  for (int v = 0; v < 256; v++) ink[v] = (lut[v] * 3 + 127) / 255 < 3;

  uint32_t* counts = static_cast<uint32_t*>(allocWork(
      static_cast<size_t>(std::max(width, height)) * sizeof(uint32_t)));
  if (!counts) {
    LOG_ERR("PGI", "OOM: trim counts");
    return false;
  }
  // Rows over the full width, then columns within those rows, then rows
  // again within those columns (a page number beside the picture drops out).
  int top = 0, bottom = height - 1, left = 0, right = width - 1;
  bool found = true;
  // The margins only need finding to within the white border kept below (1%
  // of the side), so the passes read every step-th row and column: 2 on a
  // page-sized image (a quarter of the pixels), up to 4 on larger ones, 1
  // below 400 pixels. step - 1 always stays under that border.
  const int step = std::max(1, std::min(4, std::min(width, height) / 200));
  // Each pass reads the picture once: the cancel flag is looked at between
  // them.
  countRows(view, ink, 0, width - 1, step, counts);
  found = sampledSpan(counts, height, step, sampleCount(0, width - 1, step), &top, &bottom);
  if (found && !cancelled(cancel)) {
    countColumns(view, ink, top, bottom, step, counts);
    found = sampledSpan(counts, width, step, sampleCount(top, bottom, step), &left, &right);
  }
  if (found && !cancelled(cancel)) {
    countRows(view, ink, left, right, step, counts);
    found = sampledSpan(counts, height, step, sampleCount(left, right, step), &top, &bottom);
  }
  free(counts);
  if (cancelled(cancel)) return false;
  if (!found) return true;  // blank page: leave it
  keptArea(width, height, left, right, top, bottom, out);
  return true;
}

bool trimMargins(GrayImage& image, const uint8_t lut[256], TrimInfo* info, const volatile bool* cancel) {
  TrimInfo fallbackInfo;
  TrimInfo& out = info ? *info : fallbackInfo;
  GrayView view;
  view.base = image.pixels();
  view.rowBytes = static_cast<size_t>(image.width());
  view.pixelBytes = 1;
  view.width = image.width();
  view.height = image.height();
  if (!findMargins(view, lut, &out, cancel)) return false;
  if (!out.trimmed) return true;
  if (!crop(image, out.x, out.y, out.width, out.height)) {
    LOG_ERR("PGI", "OOM: trimmed image");
    out = TrimInfo{};
    out.width = image.width();
    out.height = image.height();
    return false;
  }
  return true;
}

void buildLevelLut(const ToneSettings& settings, uint8_t levels[256]) {
  uint8_t lut[256];
  buildToneLut(settings, lut);
  const int maxLevel = (settings.levels >= 2 ? settings.levels : 4) - 1;
  for (int v = 0; v < 256; v++) levels[v] = static_cast<uint8_t>((lut[v] * maxLevel + 127) / 255);
}

bool quantize(GrayImage& image, const ToneSettings& settings, const volatile bool* cancel) {
  uint8_t lut[256];
  buildToneLut(settings, lut);
  const int width = image.width();
  const int height = image.height();
  // ComInkOS Plus: the number of output levels is a setting (4 on the 2-bit
  // panels, 16 on the E-INK 4 Plus, 8 for its 8-gray waveform). The error
  // is measured against each level's exact value (255 * level / maxLevel), so
  // counts that do not divide 255 (8) stay unbiased.
  const int levelCount = settings.levels >= 2 ? settings.levels : 4;
  const int maxLevel = levelCount - 1;
  auto levelOf = [maxLevel](const int value) { return (value * maxLevel + 127) / 255; };
  auto valueOf = [maxLevel](const int level) { return (level * 255 + maxLevel / 2) / maxLevel; };

  // ComInkOS Plus: the nearest level and its error per value (0..255) from
  // tables instead of three divisions per pixel; the same numbers.
  uint8_t levelTable[256];
  int16_t errorTable[256];
  for (int v = 0; v < 256; v++) {
    levelTable[v] = static_cast<uint8_t>(levelOf(v));
    errorTable[v] = static_cast<int16_t>(v - valueOf(levelTable[v]));
  }

  if (settings.dither == ToneSettings::Dither::None) {
    // Tone curve and nearest level folded into one table.
    uint8_t levels[256];
    for (int v = 0; v < 256; v++) levels[v] = levelTable[lut[v]];
    uint8_t* p = image.pixels();
    const size_t count = static_cast<size_t>(width) * height;
    for (size_t i = 0; i < count; i++) p[i] = levels[p[i]];
    return true;
  }

  if (settings.dither == ToneSettings::Dither::Atkinson) {
    // Atkinson onto the levels: 1/8 of the error to six neighbours (two
    // right, three below, one two rows down). Three error rows with two
    // pixels of padding on each side.
    const size_t len = static_cast<size_t>(width) + 4;
    int16_t* rows = static_cast<int16_t*>(allocWork(len * 3 * sizeof(int16_t)));
    if (!rows) {
      LOG_ERR("PGI", "OOM: dither rows; quantizing without dithering");
      ToneSettings plain = settings;
      plain.dither = ToneSettings::Dither::None;
      return quantize(image, plain, cancel);
    }
    memset(rows, 0, len * 3 * sizeof(int16_t));
    int16_t* row0 = rows + 2;
    int16_t* row1 = rows + len + 2;
    int16_t* row2 = rows + 2 * len + 2;
    for (int y = 0; y < height; y++) {
      if (cancelled(cancel)) {
        free(rows);
        return false;
      }
      uint8_t* row = image.row(y);
      for (int x = 0; x < width; x++) {
        const int value = std::max(0, std::min(255, lut[row[x]] + row0[x]));
        const int16_t e = static_cast<int16_t>(errorTable[value] / 8);
        row[x] = levelTable[value];
        row0[x + 1] += e;
        row0[x + 2] += e;
        row1[x - 1] += e;
        row1[x] += e;
        row1[x + 1] += e;
        row2[x] += e;
      }
      int16_t* t = row0;
      row0 = row1;
      row1 = row2;
      row2 = t;
      memset(row2 - 2, 0, len * sizeof(int16_t));
    }
    free(rows);
    return true;
  }

  // Floyd-Steinberg onto the levels: 7/16 of the error to the right, 3, 5
  // and 1 sixteenths below. One row of error sums (in sixteenths) for the
  // row below, with one entry of padding on each side.
  //
  // ComInkOS Plus: the same numbers as the loop this replaced
  // (two rows, four read-modify-writes per pixel, min / max per pixel), with
  // less work per pixel:
  // - the error to the right travels in a variable, not through the row;
  // - the three sums for the row below are kept in two variables and each
  //   entry is stored once (so the row needs no clearing either);
  // - clamping to 0..255 is folded into the level and error tables, which
  //   cover every value a pixel plus its error can take.
  const size_t rowLen = static_cast<size_t>(width) + 2;
  int16_t* errors = static_cast<int16_t*>(allocWork(rowLen * 2 * sizeof(int16_t)));
  if (!errors) {
    LOG_ERR("PGI", "OOM: dither rows; quantizing without dithering");
    ToneSettings plain = settings;
    plain.dither = ToneSettings::Dither::None;
    return quantize(image, plain, cancel);
  }
  // An error is at most half a level step (128 for two levels), so the sum
  // of the four shares that reach a pixel is at most 16 * 128 sixteenths:
  // value = 0..255 plus -128..128.
  constexpr int kSpan = 128;
  uint8_t levelClamped[256 + 2 * kSpan];
  int16_t errorClamped[256 + 2 * kSpan];
  for (int v = -kSpan; v < 256 + kSpan; v++) {
    const int clamped = std::max(0, std::min(255, v));
    levelClamped[v + kSpan] = levelTable[clamped];
    errorClamped[v + kSpan] = errorTable[clamped];
  }
  int16_t* current = errors;         // sums for this row: current[x + 1] is pixel x's
  int16_t* next = errors + rowLen;   // sums for the row below
  memset(errors, 0, rowLen * 2 * sizeof(int16_t));
  for (int y = 0; y < height; y++) {
    if (cancelled(cancel)) {
      free(errors);
      return false;
    }
    uint8_t* row = image.row(y);
    int right = 0;   // 7/16 of the previous pixel's error
    int below = 0;   // what next[x] has so far: 5 e(x-1) + e(x-2)
    int below1 = 0;  // what next[x + 1] has so far: e(x-1)
    for (int x = 0; x < width; x++) {
      const int value = lut[row[x]] + (current[x + 1] + right) / 16;
      const int error = errorClamped[value + kSpan];
      row[x] = levelClamped[value + kSpan];
      right = error * 7;
      next[x] = static_cast<int16_t>(below + error * 3);
      below = below1 + error * 5;
      below1 = error;
    }
    next[width] = static_cast<int16_t>(below);
    next[width + 1] = static_cast<int16_t>(below1);
    std::swap(current, next);
  }
  free(errors);
  return true;
}

bool packPlanes(const GrayImage& levels, const int canvasWidth, const int canvasHeight, const VerticalAlign align,
                uint8_t* plane1, uint8_t* plane2) {
  if (canvasHeight % 8 != 0 || levels.width() > canvasWidth || levels.height() > canvasHeight) {
    LOG_ERR("PGI", "Image %dx%d does not fit page %dx%d", levels.width(), levels.height(), canvasWidth, canvasHeight);
    return false;
  }
  const size_t colBytes = static_cast<size_t>(canvasHeight) / 8;
  const size_t planeSize = colBytes * canvasWidth;
  memset(plane1, 0, planeSize);
  memset(plane2, 0, planeSize);

  const int originX = (canvasWidth - levels.width()) / 2;
  const int spare = canvasHeight - levels.height();
  const int originY = align == VerticalAlign::Top ? 0 : align == VerticalAlign::Bottom ? spare : spare / 2;

  // Level (0 = black .. 3 = white) to the XTCH value's plane1 / plane2 bits
  // (value 3 = black, 1 = dark gray, 2 = light gray, 0 = white).
  static constexpr uint8_t kPlane1[4] = {1, 0, 1, 0};
  static constexpr uint8_t kPlane2[4] = {1, 1, 0, 0};
  // One output byte holds 8 rows of a column: build it from 8 image rows and
  // store it once, instead of a read-modify-write per pixel.
  const int height = levels.height();
  const int firstByte = originY / 8;
  const int lastByte = (originY + height - 1) / 8;
  for (int b = firstByte; b <= lastByte; b++) {
    const uint8_t* rows[8];
    for (int k = 0; k < 8; k++) {
      const int y = b * 8 + k - originY;
      rows[k] = y >= 0 && y < height ? levels.row(y) : nullptr;
    }
    for (int x = 0; x < levels.width(); x++) {
      uint8_t bits1 = 0;
      uint8_t bits2 = 0;
      for (int k = 0; k < 8; k++) {
        if (!rows[k]) continue;
        const uint8_t level = rows[k][x] & 3;
        const uint8_t bit = static_cast<uint8_t>(0x80 >> k);
        if (kPlane1[level]) bits1 |= bit;
        if (kPlane2[level]) bits2 |= bit;
      }
      const size_t index = static_cast<size_t>(canvasWidth - 1 - (originX + x)) * colBytes + static_cast<size_t>(b);
      plane1[index] = bits1;
      plane2[index] = bits2;
    }
  }
  return true;
}

void startHelpers() {
#ifdef ESP_PLATFORM
  (void)ScanHelper::stackFree();  // starts the task
  RowHelper::prepare();
#endif
}

}  // namespace page_image
