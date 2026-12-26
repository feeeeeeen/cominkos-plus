// Host test of the frame layout (main/viewer/fb_blit) and, later, its
// faster variants: every case must give exactly the same frame as the
// straightforward version kept in blit_reference.inc.
//
// Usage: blit_test

#include <algorithm>
#include <cstdio>
#include <utility>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "fb_blit.h"

#include "blit_reference.inc"

namespace {

constexpr int kNativeW = 1216;
constexpr int kNativeH = 684;

int g_failures = 0;

}  // namespace

int main() {
  std::mt19937 rng(1234);
  const page_image::VerticalAlign aligns[] = {page_image::VerticalAlign::Center, page_image::VerticalAlign::Top,
                                              page_image::VerticalAlign::Bottom};
  // Widths and heights: full page, odd sizes (odd origins), small, one row.
  const int sizes[][2] = {{684, 1216}, {684, 1215}, {683, 1214}, {601, 1213}, {684, 963},
                          {500, 1}, {1, 1216}, {17, 3}, {684, 2}, {300, 129}};
  const size_t bytes = kNativeW / 2 * kNativeH;
  std::vector<uint8_t> a(bytes), b(bytes);
  int cases = 0;
  for (const auto& size : sizes) {
    page_image::GrayImage levels;
    if (!levels.allocate(size[0], size[1])) return 2;
    for (int i = 0; i < size[0] * size[1]; ++i) levels.pixels()[i] = static_cast<uint8_t>(rng());
    for (const auto align : aligns) {
      for (const uint8_t* codes : {static_cast<const uint8_t*>(nullptr), viewer::kGray8Codes}) {
        for (size_t i = 0; i < bytes; ++i) a[i] = b[i] = static_cast<uint8_t>(rng());
        const bool ok_a = viewer::BlitLevelsOld(levels, a.data(), kNativeW, kNativeH, codes, align);
        const bool ok_b = viewer::BlitLevels(levels, b.data(), kNativeW, kNativeH, codes, align);
        ++cases;
        if (ok_a != ok_b || a != b) {
          ++g_failures;
          std::printf("FAIL %dx%d align %d codes %d\n", size[0], size[1], static_cast<int>(align), codes != nullptr);
        }
        // ComposePage(): white + quantize (no dither) + layout in one pass,
        // against memset + page_image::quantize() + the plain layout.
        for (int contrast : {0, 3}) {
          page_image::ToneSettings tone;
          tone.contrast = static_cast<uint8_t>(contrast);
          tone.levels = codes != nullptr ? 8 : 16;
          page_image::GrayImage q;
          q.allocate(levels.width(), levels.height());
          std::memcpy(q.pixels(), levels.pixels(), static_cast<size_t>(q.width()) * q.height());
          page_image::quantize(q, tone, nullptr);
          std::memset(a.data(), 0xFF, bytes);
          viewer::BlitLevelsOld(q, a.data(), kNativeW, kNativeH, codes, align);
          for (size_t i = 0; i < bytes; ++i) b[i] = static_cast<uint8_t>(rng());
          uint8_t table[256];
          page_image::buildLevelLut(tone, table);
          viewer::ComposePage(levels, table, b.data(), kNativeW, kNativeH, codes, align);
          ++cases;
          if (a != b) {
            ++g_failures;
            std::printf("FAIL compose %dx%d align %d codes %d contrast %d\n", size[0], size[1],
                        static_cast<int>(align), codes != nullptr, contrast);
          }
          // Already quantized (the dithered path): value_levels = nullptr.
          for (size_t i = 0; i < bytes; ++i) b[i] = static_cast<uint8_t>(rng());
          viewer::ComposePage(q, nullptr, b.data(), kNativeW, kNativeH, codes, align);
          ++cases;
          if (a != b) {
            ++g_failures;
            std::printf("FAIL compose (levels) %dx%d align %d codes %d\n", size[0], size[1],
                        static_cast<int>(align), codes != nullptr);
          }
        }
      }
    }
  }
  // 横表示 (ComposeLandscape()): against a plain loop. Native
  // (x, y) = picture (x - ox, y - oy) centered both ways, or turned half
  // round with `flipped`; white around; the level table and the 8-gray codes.
  {
    const int wide[][2] = {{1216, 684}, {1216, 683}, {1215, 684}, {1215, 683}, {1201, 677}, {600, 341},
                           {1, 1}, {2, 1}, {3, 684}, {1216, 1}, {684, 684}, {385, 684}, {1214, 2}};
    for (const auto& size : wide) {
      page_image::GrayImage image;
      if (!image.allocate(size[0], size[1])) return 2;
      for (int i = 0; i < size[0] * size[1]; ++i) image.pixels()[i] = static_cast<uint8_t>(rng());
      for (const bool flipped : {false, true}) {
        for (const uint8_t* codes : {static_cast<const uint8_t*>(nullptr), viewer::kGray8Codes}) {
          for (const bool with_table : {false, true}) {
            page_image::ToneSettings tone;
            tone.levels = codes != nullptr ? 8 : 16;
            uint8_t table[256];
            page_image::buildLevelLut(tone, table);
            const uint8_t* value_levels = with_table ? table : nullptr;
            // Without the table the pixel values are levels already.
            page_image::GrayImage src;
            src.allocate(image.width(), image.height());
            for (int i = 0; i < size[0] * size[1]; ++i) {
              const uint8_t v = image.pixels()[i];
              src.pixels()[i] = with_table ? v : static_cast<uint8_t>(v % (codes != nullptr ? 8 : 16));
            }
            const int ox = (kNativeW - size[0]) / 2;
            const int oy = (kNativeH - size[1]) / 2;
            std::fill(a.begin(), a.end(), 0xFF);
            for (int y = 0; y < size[1]; ++y) {
              for (int x = 0; x < size[0]; ++x) {
                const uint8_t v = src.row(y)[x];
                int level = value_levels != nullptr ? value_levels[v] : v;
                level &= 0x0F;
                const int code = codes != nullptr ? (codes[level & 7] & 0x0F) : level;
                int nx = ox + x;
                int ny = oy + y;
                if (flipped) {
                  nx = kNativeW - 1 - nx;
                  ny = kNativeH - 1 - ny;
                }
                uint8_t& byte = a[static_cast<size_t>(ny) * (kNativeW / 2) + nx / 2];
                byte = (nx & 1) ? static_cast<uint8_t>((byte & 0x0F) | (code << 4))
                                : static_cast<uint8_t>((byte & 0xF0) | code);
              }
            }
            for (size_t i = 0; i < bytes; ++i) b[i] = static_cast<uint8_t>(rng());
            const bool ok = viewer::ComposeLandscape(src, value_levels, b.data(), kNativeW, kNativeH, codes, flipped);
            ++cases;
            if (!ok || a != b) {
              ++g_failures;
              std::printf("FAIL landscape %dx%d flipped %d codes %d table %d\n", size[0], size[1], flipped ? 1 : 0,
                          codes != nullptr, with_table ? 1 : 0);
            }
          }
        }
      }
    }
    // Too large either way: refused, nothing written.
    for (const auto& size : {std::pair<int, int>{1217, 10}, std::pair<int, int>{10, 685}}) {
      page_image::GrayImage over;
      over.allocate(size.first, size.second);
      std::memset(b.data(), 0x5A, bytes);
      ++cases;
      if (viewer::ComposeLandscape(over, nullptr, b.data(), kNativeW, kNativeH) || b[0] != 0x5A) {
        ++g_failures;
        std::printf("FAIL landscape too large %dx%d\n", size.first, size.second);
      }
    }
    // The firmware's way round (docs/page-pipeline-ja.md): not flipped.
    ++cases;
    if (viewer::kLandscapeFlipped) {
      ++g_failures;
      std::printf("FAIL kLandscapeFlipped is set\n");
    }
  }
  // Too large: refused, nothing written.
  page_image::GrayImage big;
  big.allocate(685, 10);
  std::memset(b.data(), 0x5A, bytes);
  if (viewer::BlitLevels(big, b.data(), kNativeW, kNativeH) || b[0] != 0x5A) ++g_failures;
  std::printf("%d cases\n", cases);
  std::printf(g_failures ? "FAILED: %d\n" : "ALL OK\n", g_failures);
  return g_failures ? 1 : 0;
}
