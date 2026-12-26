/**
 * @file packed_scale.cc
 * @brief 16-level packed pictures shrunk and enlarged (see packed_scale.h;
 *        moved out of home_view.cc for the EPUB bookshelf, stage E4).
 */

#include "packed_scale.h"

#include <algorithm>
#include <vector>

namespace shelf {

namespace {

uint8_t LevelAt(const uint8_t* p, int w, int x, int y) {
    const int i = y * w + x;
    return (i & 1) ? (p[i / 2] & 0x0F) : (p[i / 2] >> 4);
}

void PutLevel(uint8_t* p, int w, int x, int y, uint8_t v) {
    const int i = y * w + x;
    p[i / 2] = (i & 1) ? static_cast<uint8_t>((p[i / 2] & 0xF0) | v) : static_cast<uint8_t>((p[i / 2] & 0x0F) | (v << 4));
}

// The overlaps of source pixels with each destination pixel along one axis,
// in units of 1/dst (source pixel p covers [p * dst, (p + 1) * dst),
// destination pixel d covers [d * src, (d + 1) * src)): they sum to src.
struct Taps {
    std::vector<uint16_t> first; // first source pixel of each destination pixel
    std::vector<uint8_t> count;  // how many
    std::vector<uint16_t> weight;
};

Taps MakeTaps(int src, int dst) {
    Taps t;
    t.first.resize(dst);
    t.count.resize(dst);
    for (int d = 0; d < dst; ++d) {
        const int lo = d * src;
        const int hi = (d + 1) * src;
        const int p0 = lo / dst;
        const int p1 = (hi - 1) / dst;
        t.first[d] = static_cast<uint16_t>(p0);
        t.count[d] = static_cast<uint8_t>(p1 - p0 + 1);
        for (int p = p0; p <= p1; ++p) {
            t.weight.push_back(static_cast<uint16_t>(std::min(hi, (p + 1) * dst) - std::max(lo, p * dst)));
        }
    }
    return t;
}

} // namespace

void ShrinkPacked(const uint8_t* src, int sw, int sh, uint8_t* dst, int dw, int dh) {
    // Separable: each source row reduced horizontally (sums of level * the
    // x overlap, <= 15 * sw), then the rows of each destination row added
    // with the y overlap; the total weight is sw * sh. Integers only (the
    // double version took about 0.5 s a 120 x 168 cover on the device).
    const Taps xs = MakeTaps(sw, dw);
    const Taps ys = MakeTaps(sh, dh);
    std::vector<uint32_t> acc(static_cast<size_t>(dw));
    std::vector<uint32_t> row(static_cast<size_t>(dw));
    std::vector<uint8_t> levels(static_cast<size_t>(sw));
    const uint32_t total = static_cast<uint32_t>(sw) * static_cast<uint32_t>(sh);
    size_t yw = 0;
    for (int y = 0; y < dh; ++y) {
        std::fill(acc.begin(), acc.end(), 0u);
        for (int k = 0; k < ys.count[y]; ++k) {
            const int py = ys.first[y] + k;
            const uint32_t wy = ys.weight[yw + k];
            const uint8_t* line = src + static_cast<size_t>(py) * sw / 2; // sw even: rows start on a byte
            for (int x = 0; x < sw; x += 2) {
                levels[x] = line[x / 2] >> 4;
                levels[x + 1] = line[x / 2] & 0x0F;
            }
            size_t xw = 0;
            for (int x = 0; x < dw; ++x) {
                uint32_t sum = 0;
                const uint8_t* l = &levels[xs.first[x]];
                for (int j = 0; j < xs.count[x]; ++j) sum += l[j] * static_cast<uint32_t>(xs.weight[xw + j]);
                xw += xs.count[x];
                row[x] = sum;
            }
            for (int x = 0; x < dw; ++x) acc[x] += row[x] * wy;
        }
        yw += ys.count[y];
        for (int x = 0; x < dw; ++x) PutLevel(dst, dw, x, y, static_cast<uint8_t>((acc[x] + total / 2) / total));
    }
}

void StretchPacked(const uint8_t* src, int sw, int sh, uint8_t* dst, int dw, int dh) {
    // Bilinear in 1/256 steps: the source position of a destination pixel's
    // centre, (d + 0.5) * src / dst - 0.5, clamped to the picture.
    auto position = [](int d, int src_n, int dst_n) {
        const int v = ((2 * d + 1) * src_n * 256) / (2 * dst_n) - 128;
        return std::clamp(v, 0, (src_n - 1) * 256);
    };
    std::vector<int> xpos(static_cast<size_t>(dw));
    for (int x = 0; x < dw; ++x) xpos[x] = position(x, sw, dw);
    for (int y = 0; y < dh; ++y) {
        const int fy = position(y, sh, dh);
        const int y0 = fy >> 8;
        const int y1 = std::min(y0 + 1, sh - 1);
        const int ty = fy & 255;
        for (int x = 0; x < dw; ++x) {
            const int fx = xpos[x];
            const int x0 = fx >> 8;
            const int x1 = std::min(x0 + 1, sw - 1);
            const int tx = fx & 255;
            const int top = LevelAt(src, sw, x0, y0) * (256 - tx) + LevelAt(src, sw, x1, y0) * tx;
            const int bottom = LevelAt(src, sw, x0, y1) * (256 - tx) + LevelAt(src, sw, x1, y1) * tx;
            PutLevel(dst, dw, x, y, static_cast<uint8_t>((top * (256 - ty) + bottom * ty + 32768) >> 16));
        }
    }
}

} // namespace shelf
