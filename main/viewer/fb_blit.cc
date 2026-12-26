/**
 * @file fb_blit.cc
 * @brief Portrait levels -> native landscape 4 bpp framebuffer.
 *
 * Two portrait rows make the two nibbles of one native byte, so rows are
 * taken in pairs and each byte is written once (no read-modify-write). The
 * page is walked in tiles (kTileRows portrait rows x kTileCols columns) so
 * that the native rows being written (one cache line each) and the portrait
 * rows being read stay in the data cache: walking whole rows touched a new
 * native row, 608 bytes apart, for every pixel.
 *
 * PSRAM moves about 100 MB/s each way (bench), so ComposePage()
 * also does the plain 16-level quantize (a table per pixel value) and the
 * white around the image in the same pass instead of separate passes over
 * the page.
 */

#include "fb_blit.h"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace viewer {

const uint8_t kGray8Codes[8] = {0, 2, 4, 7, 10, 13, 14, 15};

namespace {

// 128 portrait rows = 64 native bytes = one 64-byte cache line per native row.
constexpr int kTileRows = 128;
constexpr int kTileCols = 128;

struct Placement {
    int page_w;        // portrait width = native_h
    int bytes_per_row; // native row
    int origin_x;      // image's left edge on the portrait page
    int origin_y;      // image's top edge on the portrait page
};

bool Place(int width, int height, int native_w, int native_h, page_image::VerticalAlign align, Placement* p) {
    const int page_w = native_h;
    const int page_h = native_w;
    if (width > page_w || height > page_h) return false;
    const int spare = page_h - height;
    p->page_w = page_w;
    p->bytes_per_row = native_w / 2;
    p->origin_x = (page_w - width) / 2;
    p->origin_y = align == page_image::VerticalAlign::Top      ? 0
                  : align == page_image::VerticalAlign::Bottom ? spare
                                                               : spare / 2;
    return true;
}

// The 4-bit code of each pixel value: codes[] of the value's level, where
// the level is `value_levels[v]` or, without that table, the low nibble.
void BuildCodeMap(const uint8_t* value_levels, const uint8_t* level_codes, uint8_t map[256]) {
    uint8_t codes[16];
    for (int v = 0; v < 16; ++v) codes[v] = static_cast<uint8_t>(v);
    if (level_codes != nullptr) {
        for (int v = 0; v < 8; ++v) codes[v] = level_codes[v] & 0x0F;
    }
    for (int v = 0; v < 256; ++v) map[v] = codes[(value_levels != nullptr ? value_levels[v] : v) & 0x0F];
}

// Portrait (x, y) -> native column origin_y + y, row page_w - 1 - origin_x - x.
void Blit(const page_image::GrayImage& image, uint8_t* fb, const Placement& pl, const uint8_t map[256]) {
    const int width = image.width();
    const int height = image.height();
    const int bytes_per_row = pl.bytes_per_row;
    const int origin_y = pl.origin_y;
    uint8_t* const first_row = fb + static_cast<size_t>(pl.page_w - 1 - pl.origin_x) * bytes_per_row;

    // A portrait row alone in its native byte (odd start, or the last row).
    auto single = [&](int y) {
        const int nx = origin_y + y;
        const uint8_t* src = image.row(y);
        uint8_t* byte = first_row + (nx >> 1);
        if (nx & 1) {
            for (int x = 0; x < width; ++x, byte -= bytes_per_row) {
                *byte = static_cast<uint8_t>((*byte & 0x0F) | (map[src[x]] << 4));
            }
        } else {
            for (int x = 0; x < width; ++x, byte -= bytes_per_row) {
                *byte = static_cast<uint8_t>((*byte & 0xF0) | map[src[x]]);
            }
        }
    };

    int y_begin = 0;
    if ((origin_y & 1) != 0 && height > 0) {
        single(0);
        y_begin = 1;
    }
    const int y_pairs_end = y_begin + ((height - y_begin) & ~1);

    const uint8_t* rows[kTileRows];
    for (int ty = y_begin; ty < y_pairs_end; ty += kTileRows) {
        const int pairs = (std::min(ty + kTileRows, y_pairs_end) - ty) / 2;
        for (int i = 0; i < pairs * 2; ++i) rows[i] = image.row(ty + i);
        uint8_t* const tile_col = first_row + ((origin_y + ty) >> 1);
        for (int tx = 0; tx < width; tx += kTileCols) {
            const int x_end = std::min(tx + kTileCols, width);
            uint8_t* out = tile_col - static_cast<ptrdiff_t>(tx) * bytes_per_row;
            for (int x = tx; x < x_end; ++x, out -= bytes_per_row) {
                for (int p = 0; p < pairs; ++p) {
                    out[p] = static_cast<uint8_t>(map[rows[2 * p][x]] | (map[rows[2 * p + 1][x]] << 4));
                }
            }
        }
    }
    if (y_pairs_end < height) single(height - 1);
}

// White (0xFF) on the native bytes the image does not fill, including the
// half-filled bytes at an odd edge (Blit() keeps their other nibble).
void ClearAround(int width, int height, uint8_t* fb, int native_h, const Placement& pl) {
    const int bpr = pl.bytes_per_row;
    const int row_begin = pl.page_w - pl.origin_x - width; // first native row with image
    const int row_end = row_begin + width;
    if (row_begin > 0) std::memset(fb, 0xFF, static_cast<size_t>(row_begin) * bpr);
    if (row_end < native_h) std::memset(fb + static_cast<size_t>(row_end) * bpr, 0xFF, static_cast<size_t>(native_h - row_end) * bpr);
    const int lo_end = (pl.origin_y + 1) >> 1;
    const int hi_begin = (pl.origin_y + height) >> 1;
    if (lo_end == 0 && hi_begin >= bpr) return;
    for (int r = row_begin; r < row_end; ++r) {
        uint8_t* row = fb + static_cast<size_t>(r) * bpr;
        if (lo_end > 0) std::memset(row, 0xFF, lo_end);
        if (hi_begin < bpr) std::memset(row + hi_begin, 0xFF, bpr - hi_begin);
    }
}

} // namespace

bool BlitLevels(const page_image::GrayImage& levels, uint8_t* fb, int native_w, int native_h,
                const uint8_t* level_codes, page_image::VerticalAlign align) {
    Placement pl;
    if (!Place(levels.width(), levels.height(), native_w, native_h, align, &pl)) return false;
    uint8_t map[256];
    BuildCodeMap(nullptr, level_codes, map);
    Blit(levels, fb, pl, map);
    return true;
}

bool ComposePage(const page_image::GrayImage& image, const uint8_t* value_levels, uint8_t* fb, int native_w,
                 int native_h, const uint8_t* level_codes, page_image::VerticalAlign align) {
    Placement pl;
    if (!Place(image.width(), image.height(), native_w, native_h, align, &pl)) return false;
    uint8_t map[256];
    BuildCodeMap(value_levels, level_codes, map);
    ClearAround(image.width(), image.height(), fb, native_h, pl);
    Blit(image, fb, pl, map);
    return true;
}

// 横表示: one native row per picture row, packed in a row buffer on the
// stack (white around), then copied out in one go: no read-modify-write of
// the frame in PSRAM.
bool ComposeLandscape(const page_image::GrayImage& image, const uint8_t* value_levels, uint8_t* fb, int native_w,
                      int native_h, const uint8_t* level_codes, bool flipped) {
    const int width = image.width();
    const int height = image.height();
    constexpr int kMaxRowBytes = 1024;
    const int bpr = native_w / 2;
    if (width > native_w || height > native_h || bpr > kMaxRowBytes || (native_w & 1) != 0) return false;
    uint8_t map[256];
    BuildCodeMap(value_levels, level_codes, map);
    const int origin_x = (native_w - width) / 2;
    const int origin_y = (native_h - height) / 2;
    // Native rows of the picture: origin_y .. origin_y + height - 1, turned
    // half round with `flipped` (both ways: the centering is symmetric only
    // for an even spare).
    const int row_begin = flipped ? native_h - origin_y - height : origin_y;
    const int col_begin = flipped ? native_w - origin_x - width : origin_x; // first native column with picture
    if (row_begin > 0) std::memset(fb, 0xFF, static_cast<size_t>(row_begin) * bpr);
    const int row_end = row_begin + height;
    if (row_end < native_h) {
        std::memset(fb + static_cast<size_t>(row_end) * bpr, 0xFF, static_cast<size_t>(native_h - row_end) * bpr);
    }

    uint8_t row[kMaxRowBytes];
    std::memset(row, 0xFF, bpr); // the white left and right of the picture stays from row to row
    const int lead = col_begin & 1;          // a first pixel alone in the high nibble
    const int pairs = (width - lead) / 2;
    const int tail = (width - lead) & 1;     // a last pixel alone in the low nibble
    uint8_t* const out_first = row + (col_begin >> 1);
    for (int r = 0; r < height; ++r) {
        const int y = flipped ? height - 1 - r : r; // picture row on native row row_begin + r
        const uint8_t* src = image.row(y);
        uint8_t* out = out_first;
        if (!flipped) {
            const uint8_t* s = src;
            if (lead) {
                *out = static_cast<uint8_t>((*out & 0x0F) | (map[*s++] << 4));
                ++out;
            }
            for (int p = 0; p < pairs; ++p, s += 2) *out++ = static_cast<uint8_t>(map[s[0]] | (map[s[1]] << 4));
            if (tail) *out = static_cast<uint8_t>((*out & 0xF0) | map[*s]);
        } else {
            // Native columns left to right take the picture's from its right edge.
            const uint8_t* s = src + width - 1;
            if (lead) {
                *out = static_cast<uint8_t>((*out & 0x0F) | (map[*s--] << 4));
                ++out;
            }
            for (int p = 0; p < pairs; ++p, s -= 2) *out++ = static_cast<uint8_t>(map[s[0]] | (map[s[-1]] << 4));
            if (tail) *out = static_cast<uint8_t>((*out & 0xF0) | map[*s]);
        }
        std::memcpy(fb + static_cast<size_t>(row_begin + r) * bpr, row, bpr);
    }
    return true;
}

} // namespace viewer
