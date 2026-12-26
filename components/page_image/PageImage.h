#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// Turns a JPEG / PNG image into a 2-bit page for the 4-level panel:
//
//   decode (8-bit gray) -> [trimMargins] -> fitToBox (area average or
//   Lanczos) -> [sharpen] -> tone LUT -> quantize (4 levels, optional
//   dithering) -> packPlanes (XTCH layout)
//
// Every step that is not needed is skipped: no resize when the image already
// fits, an identity LUT when no adjustment is set, and no dithering unless
// asked for. The image is decoded once into PSRAM and processed there.
namespace page_image {

// 8-bit grayscale image in PSRAM, one byte per pixel (0 = black, 255 = white).
// After quantize() the pixels hold levels 0..3 instead (0 = black, 3 = white).
class GrayImage {
 public:
  GrayImage() = default;
  ~GrayImage() { release(); }
  GrayImage(const GrayImage&) = delete;
  GrayImage& operator=(const GrayImage&) = delete;
  GrayImage(GrayImage&& other) noexcept;
  GrayImage& operator=(GrayImage&& other) noexcept;

  bool allocate(int width, int height);
  void release();

  int width() const { return width_; }
  int height() const { return height_; }
  uint8_t* pixels() { return pixels_; }
  const uint8_t* pixels() const { return pixels_; }
  uint8_t* row(int y) { return pixels_ + static_cast<size_t>(y) * width_; }
  const uint8_t* row(int y) const { return pixels_ + static_cast<size_t>(y) * width_; }

 private:
  int width_ = 0;
  int height_ = 0;
  uint8_t* pixels_ = nullptr;
};

enum class Format : uint8_t { Unknown, Jpeg, Png, Webp };
Format detectFormat(const uint8_t* data, size_t size);

// Baseline or progressive, from the SOF marker in the first bytes of a JPEG
// (`size` may be just a prefix of the file). Truncated when the markers
// before the frame header (EXIF, ICC, Photoshop data) run past the data;
// Unknown when it is not a JPEG.
enum class JpegKind : uint8_t { Unknown, Truncated, Baseline, Progressive };
JpegKind probeJpeg(const uint8_t* data, size_t size);

struct DecodeInfo {
  Format format = Format::Unknown;
  int sourceWidth = 0;
  int sourceHeight = 0;
  int jpegScale = 1;         // JPEG's built-in 1/n decode (1, 2, 4 or 8)
  bool progressive = false;  // progressive JPEG (lib/ProgressiveJpeg, or JPEGDEC's 1/8 when that cannot)
  // Decoded smaller than the box asks for (a progressive JPEG at JPEGDEC's
  // 1/8, or at a smaller scale for lack of memory): enlarged to the page.
  bool coarse = false;
  uint8_t progressiveScans = 0;    // scans in the file (lib/ProgressiveJpeg)
  uint8_t progressiveSkipped = 0;  // of those, not needed at this scale
  // Its time (ms): DC scans, first AC scans, AC refinement scans, pixels.
  uint16_t progressiveDcMs = 0;
  uint16_t progressiveAcFirstMs = 0;
  uint16_t progressiveAcRefineMs = 0;
  uint16_t progressivePixelsMs = 0;
  // Each decoded scan, for the perf log: "band/ah al:ms:KB" in file order,
  // e.g. "0-0/01:120:68 1-5/02:90:74 .. 1-63/10:800:396" (empty for other
  // images).
  char progressiveScanTimes[160] = {};
  uint32_t progressiveHelperStackFree = 0;  // the helper task's unused stack (bytes; 0: not used)
  bool enlarged = false;     // one 1/2^n step larger than the box asks for (oneStepLarger)
  bool webpLossless = false;  // VP8L: decoded only when the whole image fits in memory
  bool webpAlpha = false;     // composited onto white
  bool webpTwoCores = false;  // lossy: libwebp's worker ran as a task of its own
  uint32_t webpStackFree = 0;  // that task's unused stack at its deepest (bytes)
  int64_t webpWorkUs = 0;  // time the worker task spent on bands
  int64_t webpWaitUs = 0;  // time the decoding task waited for the worker
  uint8_t webpInternalRows = 0;  // reconstruction rows that got internal RAM
  // On failure: the step that failed and the decoder's error code, for logs.
  const char* error = nullptr;
  int errorCode = 0;
};

// Decode a JPEG, PNG or WebP held in memory into 8-bit gray. WebP is shrunk
// while decoding to the same 1/2^n size a PNG would get. Lossless WebP is
// decoded only when its whole image fits in memory; animated WebP is not. For JPEG the built-in
// 1/2^n scale is the smallest one whose output is still at least the size the
// image will be shown at inside boxWidth x boxHeight, so the area-average
// resize that follows only has to do the rest. `maxScale` (8, 4, 2 or 1) caps
// that 1/n, for a larger decode than the box asks for. Progressive JPEGs go
// through lib/ProgressiveJpeg, which keeps only the coefficients that size
// needs; when it cannot take one (memory, unsupported or broken file) JPEGDEC
// decodes it at 1/8 (info->coarse). `oneStepLarger` (JPEG only) decodes one
// step larger than the box's scale when that is within fitsDecodeLimits() and
// memory allows, and at the
// box's scale otherwise (info->enlarged tells which). Colour is reduced to
// luma and transparency is composited onto white.
// If `cancel` is set while decoding, the decode stops and fails ("cancelled").
// Without `allowCoarse`, a progressive JPEG whose coefficients do not get
// their memory at the box's scale fails ("memory") instead of being decoded
// smaller (info->coarse), so the caller can free memory and try again.
bool decode(const uint8_t* data, size_t size, int boxWidth, int boxHeight, GrayImage& out, DecodeInfo* info = nullptr,
            const volatile bool* cancel = nullptr, int maxScale = 8, bool oneStepLarger = false,
            bool allowCoarse = true);

// Whether a width x height image is within the decode limits (6 MP, at most
// 16384 px a side).
bool fitsDecodeLimits(int width, int height);

// Whether lib/ProgressiveJpeg would try this progressive JPEG at 1/scale (its
// coefficient store within the limit decode() keeps to). False for any other
// file.
bool progressiveFits(const uint8_t* data, size_t size, int scale);

// One PSRAM block kept for the coefficient store of progressive JPEGs, the
// largest single allocation of a decode (about 2.7 MB for 2800x3894 at 1/4).
// Taken when a book with progressive pages opens, before reading pages breaks
// the PSRAM into pieces too small for it (a coarse page, R1). One decode uses
// it at a time; a store that does not fit in it, or a second decode meanwhile,
// takes heap memory as before. reserve: false when the block cannot be had
// (decodes then use the heap); a second call keeps the block. release: only
// while nothing decodes (the page loader stopped).
bool reserveProgressiveArena();
void releaseProgressiveArena();
bool progressiveArenaReserved();

// Starts the two helper tasks (progressive JPEG scans, resize rows) now
// instead of at their first use. They stay for the session; started at boot,
// their stacks sit in internal RAM before the ones that come and go
// (docs/overview-ja.md 2.2). Nothing on a PC.
void startHelpers();

// Size that keeps the aspect ratio and fits inside the box. Images that
// already fit keep their size unless `upscale` is set.
void fitSize(int width, int height, int boxWidth, int boxHeight, int* outWidth, int* outHeight, bool upscale = false);

// How fitToBox() resamples. Area: area average (box filter) to shrink,
// bilinear to enlarge; soft, no artefacts. Lanczos: Lanczos-3 both ways;
// sharper lines, may leave a faint halo next to strong edges.
// ComInkOS Plus: AreaParallel is Area with its two passes split across both
// cores (RowHelper, as Lanczos does); the result is the same as Area's.
enum class Resample : uint8_t { Area, Lanczos, AreaParallel };

// Time of the last Lanczos resize's first and second pass, us (for measuring).
extern uint32_t g_lanczosPassUs[2];
// ComInkOS Plus: called around each chunk of rows of the resize passes (on
// both workers), so the app can keep them out of panel updates (they stream
// PSRAM; main/app/psram_gate.h). Null = nothing.
extern void (*g_rowChunkBegin)();
extern void (*g_rowChunkEnd)();
// What the last resizeLanczos() worked on (for the check builds' log).
struct ResizeDebug {
  int srcWidth = 0, srcHeight = 0, dstWidth = 0, dstHeight = 0;
  int tapsColumns = 0, tapsRows = 0;
  bool linesInternal = false;  // the work lines came from internal RAM
  const void* src = nullptr;      // where the buffers were
  const void* narrow = nullptr;
  const void* result = nullptr;
  const void* weights = nullptr;  // the rows axis'
  const void* line = nullptr;
  uint32_t passUs[2] = {};
};
extern ResizeDebug g_resizeDebug;
// Rows done by the helper task (the second worker of the two-core passes) since boot.
extern volatile uint32_t g_helperRows;

// Resize `image` so it fits the box. With `upscale`, a smaller image is
// enlarged to fill the box. Returns false only on allocation failure; when the
// size is already right the image is left untouched.
// Setting *cancel while fitToBox, sharpen, trimMargins or quantize runs stops
// it within a row or so: it returns false and the image is no longer usable
// (the build it belongs to is abandoned).
bool fitToBox(GrayImage& image, int boxWidth, int boxHeight, bool upscale = false, Resample method = Resample::Area,
              const volatile bool* cancel = nullptr);

// Unsharp mask after resizing: pixel + amount * (pixel - 3x3 blur), amount
// 1/2 (Light) or 1 (Strong). False on allocation failure (image unchanged).
enum class Sharpen : uint8_t { None, Light, Strong };
bool sharpen(GrayImage& image, Sharpen amount, const volatile bool* cancel = nullptr);

struct ToneSettings {
  uint8_t contrast = 0;  // 0 = none, 1..6 = black point lift (PaperS3BookReader's levels)
  uint8_t white = 0;     // 0 = none, 1 = light, 2 = strong white point
  // Atkinson passes on 3/4 of the error (Floyd-Steinberg all of it): fewer
  // stray dots near white and black, flatter midtone gradients.
  enum class Dither : uint8_t { None, FloydSteinberg, Atkinson } dither = Dither::None;
  // ComInkOS Plus: output levels of quantize() (4 = 2-bit panel, 16 = E-INK 4 Plus).
  uint8_t levels = 4;
  // ComInkOS Plus (docs/page-pipeline-ja.md): 0 = the curve above
  // (contrast / white). 1..5 = the page's own black and white (`blackValue`,
  // `whiteValue`, from measureLevels()) mapped to the ends, and a curve that
  // darkens the midtones while the tones just above black keep their steps:
  // 1 = straight line, 2..5 = four curves, each darker in the midtones.
  // contrast and white are then not used.
  uint8_t autoTone = 0;
  // ComInkOS Plus: 0 = none, 1..6 = the whole page darker: a gamma on the
  // curve's output (1.15, 1.3, 1.5, 1.75, 2.0, 2.3). Black and white stay;
  // everything between gets darker, the dark tones closer together. For
  // pages of thin lines and light tones, which have no dark areas to lose.
  uint8_t darken = 0;
  uint8_t blackValue = 0;    // value shown as black (autoTone only)
  uint8_t whiteValue = 255;  // value shown as white (autoTone only)
};

// ComInkOS Plus: the black and the white of a page, for ToneSettings::blackValue
// and whiteValue: the most common dark value (ink) and the most common light
// value (paper), each with a small margin so that its noise falls outside
// too. Without a clear dark peak the black is the value the darkest 1% of
// the page reach (63 at most); without a light peak the white is 255. Reads
// every other pixel of every other row.
void measureLevels(const GrayImage& image, uint8_t* black, uint8_t* white);

// 8-bit -> 8-bit tone curve for the contrast / white settings.
void buildToneLut(const ToneSettings& settings, uint8_t lut[256]);

// ComInkOS Plus: tone curve and nearest level in one table (value -> level
// 0..levels-1): what quantize() does per pixel without dithering, for a
// caller that applies it in its own pass (viewer::ComposePage()).
void buildLevelLut(const ToneSettings& settings, uint8_t levels[256]);

// Cut the white margins around the picture. Ink is a pixel that `lut` (the
// tone curve) does not map to white. Rows / columns with only a few ink
// pixels (dust) count as white, and so do small isolated blocks near the
// edges (page numbers, smudges). The result keeps a small white border.
// Nothing is cut when the page looks blank or the picture would shrink below
// 40% of the page in either direction. False only on allocation failure (the
// image is then unchanged).
struct TrimInfo {
  bool trimmed = false;
  int x = 0, y = 0, width = 0, height = 0;  // kept area in the decoded image
};
bool trimMargins(GrayImage& image, const uint8_t lut[256], TrimInfo* info = nullptr,
                 const volatile bool* cancel = nullptr);

// ComInkOS Plus: a gray picture inside other data: pixel (x, y) is the byte at
// base + y * rowBytes + x * pixelBytes (the hardware JPEG decoder's packed
// 4:4:4 output is pixelBytes = 3 from its Y byte; a GrayImage is 1).
struct GrayView {
  const uint8_t* base = nullptr;
  size_t rowBytes = 0;
  int pixelBytes = 1;
  int width = 0;
  int height = 0;
};
// The area trimMargins() would keep, without touching the picture: lets the
// caller take only that area out of `view` (no full image, no crop copy).
// info->trimmed is false when everything stays. False on allocation failure
// or cancel.
bool findMargins(const GrayView& view, const uint8_t lut[256], TrimInfo* info,
                 const volatile bool* cancel = nullptr);
// findMargins() before it read the picture only once (three passes over it):
// to compare the two. The areas can differ by a few pixels.
bool findMarginsThreePass(const GrayView& view, const uint8_t lut[256], TrimInfo* info,
                          const volatile bool* cancel = nullptr);

// Keep only the given area of `image`. False when the area is not inside the
// image or on allocation failure (the image is then unchanged).
bool crop(GrayImage& image, int x, int y, int width, int height);

// Apply the tone curve and reduce to settings.levels levels in place (pixels
// become 0..levels-1, 0 = black).
// False only when cancelled.
bool quantize(GrayImage& image, const ToneSettings& settings, const volatile bool* cancel = nullptr);

enum class VerticalAlign : uint8_t { Center, Top, Bottom };

// Place a quantized image on a white canvasWidth x canvasHeight portrait page
// and write it as XTCH-style bit planes: pixel value 0 = white, 1 = dark gray,
// 2 = light gray, 3 = black, value = plane1 bit << 1 | plane2 bit, stored
// column-major from the right edge, MSB first along y. Each plane is
// canvasWidth * canvasHeight / 8 bytes. For a 480x800 page this is exactly the
// panel framebuffer layout in portrait (see GrayPageDisplay).
bool packPlanes(const GrayImage& levels, int canvasWidth, int canvasHeight, VerticalAlign align, uint8_t* plane1,
                uint8_t* plane2);

}  // namespace page_image
