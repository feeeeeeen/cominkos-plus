// PC check of the page pipeline (MSVC, see build.cmd / README.md):
//
//   page_view_cli BOOK.cbz OUTDIR [dither]
//
// For every page of the CBZ: extract (miniz, viewer::CbzBook) -> decode to
// 8-bit gray -> fit to 684x1216 -> 16 levels -> 1216x684 4 bpp framebuffer
// (viewer::BlitLevels), the same code the firmware runs. Checks:
//   - pages come out in natural order,
//   - the shown size fits the page and keeps the aspect ratio,
//   - every level is 0..15,
//   - reading the framebuffer back through the portrait mapping gives the
//     quantized image exactly, and the margin stays white.
// Writes OUTDIR/page_NNN.pgm (portrait, what the reader should see) and
// OUTDIR/page_NNN_native.pgm (the framebuffer as the panel scans it).
// dither: none (default), fs, atkinson.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "PageImage.h"
#include "cbz_book.h"
#include "fb_blit.h"

namespace {

constexpr int kNativeW = 1216;
constexpr int kNativeH = 684;
constexpr int kPageW = kNativeH;
constexpr int kPageH = kNativeW;

bool WritePgm(const std::string& path, int w, int h, const std::vector<uint8_t>& gray) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  std::fprintf(f, "P5\n%d %d\n255\n", w, h);
  const bool ok = std::fwrite(gray.data(), 1, gray.size(), f) == gray.size();
  return std::fclose(f) == 0 && ok;
}

uint8_t FbLevel(const std::vector<uint8_t>& fb, int nx, int ny) {
  const uint8_t b = fb[static_cast<size_t>(ny) * (kNativeW / 2) + nx / 2];
  return (nx & 1) ? (b >> 4) : (b & 0x0F);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: page_view_cli BOOK.cbz OUTDIR [none|fs|atkinson]\n");
    return 2;
  }
  const std::string outdir = argv[2];
  page_image::ToneSettings tone;
  tone.levels = 16;
  if (argc > 3 && std::strcmp(argv[3], "fs") == 0) tone.dither = page_image::ToneSettings::Dither::FloydSteinberg;
  if (argc > 3 && std::strcmp(argv[3], "atkinson") == 0) tone.dither = page_image::ToneSettings::Dither::Atkinson;

  viewer::CbzBook book;
  if (!book.Open(argv[1])) return 1;
  int failures = 0;
  std::string previous;
  for (int i = 0; i < book.PageCount(); ++i) {
    uint8_t* data = nullptr;
    size_t size = 0;
    char name[256];
    if (!book.Extract(i, &data, &size, name, sizeof(name))) {
      std::printf("FAIL page %d: extract\n", i + 1);
      ++failures;
      continue;
    }
    if (!previous.empty() && viewer::NaturalLess(name, previous.c_str())) {
      std::printf("FAIL page %d: %s sorts before %s\n", i + 1, name, previous.c_str());
      ++failures;
    }
    previous = name;

    page_image::GrayImage image;
    page_image::DecodeInfo info;
    const bool decoded = page_image::decode(data, size, kPageW, kPageH, image, &info);
    std::free(data);
    if (!decoded) {
      std::printf("page %d %s: not decoded (%s)\n", i + 1, name, info.error ? info.error : "?");
      ++failures;
      continue;
    }
    const int decoded_w = image.width();
    const int decoded_h = image.height();
    // The two-core area average must give the same pixels as one core.
    page_image::GrayImage parallel;
    if (!parallel.allocate(decoded_w, decoded_h)) return 1;
    std::memcpy(parallel.pixels(), image.pixels(), static_cast<size_t>(decoded_w) * decoded_h);
    if (!page_image::fitToBox(image, kPageW, kPageH, true, page_image::Resample::Area) ||
        !page_image::fitToBox(parallel, kPageW, kPageH, true, page_image::Resample::AreaParallel)) {
      std::printf("FAIL page %d: resize\n", i + 1);
      ++failures;
      continue;
    }
    if (parallel.width() != image.width() || parallel.height() != image.height() ||
        std::memcmp(parallel.pixels(), image.pixels(), static_cast<size_t>(image.width()) * image.height()) != 0) {
      std::printf("FAIL page %d: two-core area average differs from one core\n", i + 1);
      ++failures;
    }
    const int w = image.width();
    const int h = image.height();
    // Fits, and touches the page on one side (upscale on).
    const bool fits = w <= kPageW && h <= kPageH && (w == kPageW || h == kPageH);
    // Aspect within a pixel of the source.
    const double src_aspect = static_cast<double>(info.sourceWidth) / info.sourceHeight;
    const double aspect_err = std::abs(w - src_aspect * h);
    page_image::quantize(image, tone);
    int max_level = 0;
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) max_level = std::max<int>(max_level, image.row(y)[x]);

    std::vector<uint8_t> fb(static_cast<size_t>(kNativeW) * kNativeH / 2, 0xFF);
    const bool blitted = viewer::BlitLevels(image, fb.data(), kNativeW, kNativeH);
    // Read back through the portrait mapping.
    const int ox = (kPageW - w) / 2;
    const int oy = (kPageH - h) / 2;
    int mismatches = 0;
    int dirty_margin = 0;
    std::vector<uint8_t> portrait(static_cast<size_t>(kPageW) * kPageH);
    for (int y = 0; y < kPageH; ++y) {
      for (int x = 0; x < kPageW; ++x) {
        const int nx = y;
        const int ny = kPageW - 1 - x;
        const uint8_t level = FbLevel(fb, nx, ny);
        portrait[static_cast<size_t>(y) * kPageW + x] = static_cast<uint8_t>(level * 17);
        const bool inside = x >= ox && x < ox + w && y >= oy && y < oy + h;
        if (inside) {
          if (level != image.row(y - oy)[x - ox]) ++mismatches;
        } else if (level != 15) {
          ++dirty_margin;
        }
      }
    }
    std::vector<uint8_t> native(static_cast<size_t>(kNativeW) * kNativeH);
    for (int ny = 0; ny < kNativeH; ++ny)
      for (int nx = 0; nx < kNativeW; ++nx)
        native[static_cast<size_t>(ny) * kNativeW + nx] = static_cast<uint8_t>(FbLevel(fb, nx, ny) * 17);

    char file[64];
    std::snprintf(file, sizeof(file), "/page_%03d.pgm", i + 1);
    WritePgm(outdir + file, kPageW, kPageH, portrait);
    std::snprintf(file, sizeof(file), "/page_%03d_native.pgm", i + 1);
    WritePgm(outdir + file, kNativeW, kNativeH, native);

    const bool ok = fits && aspect_err <= 1.5 && max_level <= 15 && blitted && mismatches == 0 && dirty_margin == 0;
    if (!ok) ++failures;
    std::printf("%s page %d %s: src %dx%d%s 1/%d -> %dx%d -> %dx%d max_level=%d aspect_err=%.2f mismatch=%d margin=%d\n",
                ok ? "ok  " : "FAIL", i + 1, name, info.sourceWidth, info.sourceHeight,
                info.progressive ? " prog" : "", info.jpegScale, decoded_w, decoded_h, w, h, max_level, aspect_err,
                mismatches, dirty_margin);
  }
  // 8-step pages for the 8-gray waveform: levels 0..7 land on kGray8Codes.
  {
    page_image::GrayImage ramp;
    ramp.allocate(256, 64);
    for (int y = 0; y < 64; ++y)
      for (int x = 0; x < 256; ++x) ramp.row(y)[x] = static_cast<uint8_t>(x);
    page_image::ToneSettings t8;
    t8.levels = 8;
    page_image::quantize(ramp, t8);
    std::vector<uint8_t> fb(static_cast<size_t>(kNativeW) * kNativeH / 2, 0xFF);
    viewer::BlitLevels(ramp, fb.data(), kNativeW, kNativeH, viewer::kGray8Codes);
    bool seen[16] = {};
    const int ox = (kPageW - 256) / 2, oy = (kPageH - 64) / 2;
    for (int x = 0; x < 256; ++x) seen[FbLevel(fb, oy, kPageW - 1 - (ox + x))] = true;
    int distinct = 0;
    bool only_codes = true;
    for (int v = 0; v < 16; ++v) {
      if (!seen[v]) continue;
      ++distinct;
      bool is_code = false;
      for (uint8_t c : viewer::kGray8Codes) is_code = is_code || c == v;
      only_codes = only_codes && is_code;
    }
    const bool ok = distinct == 8 && only_codes;
    if (!ok) ++failures;
    std::printf("%s gray8: ramp -> %d panel codes, all from kGray8Codes=%d\n", ok ? "ok  " : "FAIL", distinct,
                only_codes ? 1 : 0);
  }
  std::printf(failures ? "FAILED: %d\n" : "ALL OK\n", failures);
  return failures ? 1 : 0;
}
