/**
 * @file canvas.cc
 * @brief Portrait drawing on the native landscape 4 bpp frame.
 */

#include "canvas.h"

#include "ui_font.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace ui {

Canvas::Canvas(uint8_t* frame, int native_w, int native_h)
    : frame_(frame), native_w_(native_w), native_h_(native_h) {}

// Portrait (x, y) -> native (y, native_h - 1 - x); two pixels per byte,
// even native x in the low nibble (EPDiy's epd_draw_pixel()).
void Canvas::SetPixel(int x, int y, uint8_t level) {
    if (x < 0 || y < 0 || x >= Width() || y >= Height()) return;
    const int nx = y;
    const int ny = native_h_ - 1 - x;
    uint8_t* byte = frame_ + ny * (native_w_ / 2) + (nx >> 1);
    level &= 0x0F;
    *byte = (nx & 1) ? static_cast<uint8_t>((*byte & 0x0F) | (level << 4))
                     : static_cast<uint8_t>((*byte & 0xF0) | level);
}

uint8_t Canvas::GetPixel(int x, int y) const {
    if (x < 0 || y < 0 || x >= Width() || y >= Height()) return 15;
    const int nx = y;
    const int ny = native_h_ - 1 - x;
    const uint8_t byte = frame_[ny * (native_w_ / 2) + (nx >> 1)];
    return (nx & 1) ? (byte >> 4) : (byte & 0x0F);
}

void Canvas::Fill(uint8_t level) {
    level &= 0x0F;
    const uint8_t byte = static_cast<uint8_t>(level | (level << 4));
    std::fill(frame_, frame_ + static_cast<size_t>(native_w_) / 2 * native_h_, byte);
}

// A portrait column x is native row (native_h - 1 - x) and portrait y its
// native x: each column of the rectangle is a run of nibbles in one native
// row, filled two pixels a byte (2026-11-26: the frontlight panel's sheet
// took about 230k SetPixel() calls; the pixels are the same).
void Canvas::FillRect(const Rect& r, uint8_t level) {
    const int x0 = std::max(0, r.x);
    const int y0 = std::max(0, r.y);
    const int x1 = std::min(Width(), r.x + r.w);
    const int y1 = std::min(Height(), r.y + r.h);
    if (x0 >= x1 || y0 >= y1) return;
    level &= 0x0F;
    const uint8_t both = static_cast<uint8_t>(level | (level << 4));
    const int row_bytes = native_w_ / 2;
    for (int x = x0; x < x1; ++x) {
        uint8_t* row = frame_ + static_cast<size_t>(native_h_ - 1 - x) * row_bytes;
        int nx = y0;
        if (nx & 1) { // an odd start: the high nibble of its byte
            row[nx >> 1] = static_cast<uint8_t>((row[nx >> 1] & 0x0F) | (level << 4));
            ++nx;
        }
        const int full_end = y1 & ~1; // whole bytes up to here
        if (full_end > nx) {
            std::fill(row + (nx >> 1), row + (full_end >> 1), both);
            nx = full_end;
        }
        if (nx < y1) { // an odd end: the low nibble of the last byte
            row[nx >> 1] = static_cast<uint8_t>((row[nx >> 1] & 0xF0) | level);
        }
    }
}

void Canvas::StrokeRect(const Rect& r, int t, uint8_t level) {
    FillRect({r.x, r.y, r.w, t}, level);
    FillRect({r.x, r.y + r.h - t, r.w, t}, level);
    FillRect({r.x, r.y, t, r.h}, level);
    FillRect({r.x + r.w - t, r.y, t, r.h}, level);
}

// ---------------------------------------------------------------------------
// Shapes with smooth edges

namespace {

constexpr int kSub = 4;                       // samples per pixel side (16 per pixel)
constexpr int kFull = kSub * kSub;

// Sample position inside a pixel: 1/8, 3/8, 5/8, 7/8.
inline float Sample(int i) {
    return (2 * i + 1) / (2.0f * kSub);
}

// Inside test of a rectangle with rounded corners, in pixel-edge coordinates.
struct RoundBox {
    float x0, y0, x1, y1, r;
    bool Inside(float px, float py) const {
        if (px < x0 || px >= x1 || py < y0 || py >= y1) return false;
        const float cx = std::clamp(px, x0 + r, x1 - r);
        const float cy = std::clamp(py, y0 + r, y1 - r);
        const float dx = px - cx;
        const float dy = py - cy;
        return dx * dx + dy * dy <= r * r;
    }
};

// A pixel's samples lie within this of its centre (0.375 * sqrt(2) = 0.53;
// kept wider): a pixel whose centre is this far inside or outside an edge
// has all its samples on that side.
constexpr float kHalfDiagonal = 0.7072f;

// The coverage of pixel (x, y) by a disc (centre ax, ay, radius r) when all
// its samples fall on one side of the circle; -1 when they may not.
int DiscQuick(int x, int y, float ax, float ay, float r) {
    const float dx = x + 0.5f - ax;
    const float dy = y + 0.5f - ay;
    const float d = std::sqrt(dx * dx + dy * dy);
    if (d + kHalfDiagonal <= r) return kSub * kSub;
    if (d - kHalfDiagonal > r) return 0;
    return -1;
}

// Number of the 16 samples of pixel (x, y) for which `inside` holds.
template <typename Inside>
int Cover(int x, int y, const Inside& inside) {
    int n = 0;
    for (int sy = 0; sy < kSub; ++sy) {
        for (int sx = 0; sx < kSub; ++sx) {
            if (inside(x + Sample(sx), y + Sample(sy))) ++n;
        }
    }
    return n;
}

} // namespace

void Canvas::Blend(int x, int y, uint8_t level, int coverage) {
    if (coverage <= 0) return;
    if (coverage >= kFull) {
        SetPixel(x, y, level);
        return;
    }
    const int bg = GetPixel(x, y);
    SetPixel(x, y, static_cast<uint8_t>((bg * (kFull - coverage) + level * coverage + kFull / 2) / kFull));
}

void Canvas::FillRoundRect(const Rect& r, int radius, uint8_t level) {
    if (r.w <= 0 || r.h <= 0) return;
    radius = std::clamp(radius, 0, std::min(r.w, r.h) / 2);
    if (radius == 0) {
        FillRect(r, level);
        return;
    }
    // The cross of straight parts, then the four corner squares sampled.
    FillRect({r.x + radius, r.y, r.w - 2 * radius, r.h}, level);
    FillRect({r.x, r.y + radius, radius, r.h - 2 * radius}, level);
    FillRect({r.x + r.w - radius, r.y + radius, radius, r.h - 2 * radius}, level);
    const RoundBox box{static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.x + r.w),
                       static_cast<float>(r.y + r.h), static_cast<float>(radius)};
    const auto inside = [&box](float px, float py) { return box.Inside(px, py); };
    const int xs[2] = {r.x, r.x + r.w - radius};
    const int ys[2] = {r.y, r.y + r.h - radius};
    // In a corner square every sample's nearest point of the straight parts
    // is the corner's arc centre: a disc test there, and only the pixels on
    // the arc sampled (the same pixels).
    const float ax[2] = {static_cast<float>(r.x + radius), static_cast<float>(r.x + r.w - radius)};
    const float ay[2] = {static_cast<float>(r.y + radius), static_cast<float>(r.y + r.h - radius)};
    const float rad = static_cast<float>(radius);
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < 2; ++i) {
            for (int y = ys[j]; y < ys[j] + radius; ++y) {
                for (int x = xs[i]; x < xs[i] + radius; ++x) {
                    const int quick = DiscQuick(x, y, ax[i], ay[j], rad);
                    Blend(x, y, level, quick >= 0 ? quick : Cover(x, y, inside));
                }
            }
        }
    }
}

void Canvas::StrokeRoundRect(const Rect& r, int radius, int thickness, uint8_t level) {
    if (r.w <= 0 || r.h <= 0 || thickness <= 0) return;
    radius = std::clamp(radius, 0, std::min(r.w, r.h) / 2);
    if (thickness * 2 >= std::min(r.w, r.h)) {
        FillRoundRect(r, radius, level);
        return;
    }
    if (radius == 0) {
        StrokeRect(r, thickness, level);
        return;
    }
    const int t = thickness;
    // Straight bands between the corner squares.
    FillRect({r.x + radius, r.y, r.w - 2 * radius, t}, level);
    FillRect({r.x + radius, r.y + r.h - t, r.w - 2 * radius, t}, level);
    FillRect({r.x, r.y + radius, t, r.h - 2 * radius}, level);
    FillRect({r.x + r.w - t, r.y + radius, t, r.h - 2 * radius}, level);
    // Corner squares: inside the outer shape and outside the inner one (the
    // inner corners lie within the outer corner squares).
    const RoundBox outer{static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.x + r.w),
                         static_cast<float>(r.y + r.h), static_cast<float>(radius)};
    const RoundBox inner{static_cast<float>(r.x + t), static_cast<float>(r.y + t), static_cast<float>(r.x + r.w - t),
                         static_cast<float>(r.y + r.h - t), static_cast<float>(std::max(0, radius - t))};
    const auto ring = [&outer, &inner](float px, float py) { return outer.Inside(px, py) && !inner.Inside(px, py); };
    const int xs[2] = {r.x, r.x + r.w - radius};
    const int ys[2] = {r.y, r.y + r.h - radius};
    // With radius >= t the inner arc has the outer one's centre: a pixel
    // wholly inside the outer circle and wholly outside the inner one is in
    // the ring; one wholly outside the outer or inside the inner is not (in a
    // corner square, a sample left of the inner box is farther from the
    // centre than the inner radius). Only the rest is sampled.
    const bool same_centre = radius >= t;
    const float ax[2] = {static_cast<float>(r.x + radius), static_cast<float>(r.x + r.w - radius)};
    const float ay[2] = {static_cast<float>(r.y + radius), static_cast<float>(r.y + r.h - radius)};
    const float ro = static_cast<float>(radius);
    const float ri = static_cast<float>(radius - t);
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < 2; ++i) {
            for (int y = ys[j]; y < ys[j] + radius; ++y) {
                for (int x = xs[i]; x < xs[i] + radius; ++x) {
                    int coverage = -1;
                    if (same_centre) {
                        const float dx = x + 0.5f - ax[i];
                        const float dy = y + 0.5f - ay[j];
                        const float d = std::sqrt(dx * dx + dy * dy);
                        if (d - kHalfDiagonal > ro || d + kHalfDiagonal <= ri) {
                            coverage = 0;
                        } else if (d + kHalfDiagonal <= ro && d - kHalfDiagonal > ri) {
                            coverage = kFull;
                        }
                    }
                    Blend(x, y, level, coverage >= 0 ? coverage : Cover(x, y, ring));
                }
            }
        }
    }
}

void Canvas::FillCircle(int x, int y, int d, uint8_t level) {
    StrokeCircle(x, y, d, d, level);
}

void Canvas::StrokeCircle(int x, int y, int d, int thickness, uint8_t level) {
    if (d <= 0 || thickness <= 0) return;
    const float ro = d / 2.0f;
    const float ri = thickness * 2 >= d ? -1.0f : ro - thickness; // < 0: a disc
    const float cx = x + ro;
    const float cy = y + ro;
    const auto ring = [=](float px, float py) {
        const float d2 = (px - cx) * (px - cx) + (py - cy) * (py - cy);
        return d2 <= ro * ro && (ri < 0 || d2 > ri * ri);
    };
    for (int py = y; py < y + d; ++py) {
        for (int px = x; px < x + d; ++px) {
            const float dx = px + 0.5f - cx;
            const float dy = py + 0.5f - cy;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist - kHalfDiagonal > ro) continue;                     // outside
            if (ri >= 0 && dist + kHalfDiagonal < ri) continue;          // in the hole
            if (dist + kHalfDiagonal <= ro && (ri < 0 || dist - kHalfDiagonal >= ri)) {
                SetPixel(px, py, level);                                 // wholly in the ring
            } else {
                Blend(px, py, level, Cover(px, py, ring));
            }
        }
    }
}

void Canvas::FillPolygon(const Point* points, int count, uint8_t level) {
    if (points == nullptr || count < 3) return;
    int x0 = points[0].x;
    int x1 = points[0].x;
    int y0 = points[0].y;
    int y1 = points[0].y;
    for (int i = 1; i < count; ++i) {
        x0 = std::min(x0, points[i].x);
        x1 = std::max(x1, points[i].x);
        y0 = std::min(y0, points[i].y);
        y1 = std::max(y1, points[i].y);
    }
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, Width());
    y1 = std::min(y1, Height());
    // Even-odd rule: a sample is inside when a ray to its right crosses an
    // odd number of edges.
    const auto inside = [points, count](float px, float py) {
        bool in = false;
        for (int i = 0, j = count - 1; i < count; j = i++) {
            const float xi = static_cast<float>(points[i].x);
            const float yi = static_cast<float>(points[i].y);
            const float xj = static_cast<float>(points[j].x);
            const float yj = static_cast<float>(points[j].y);
            if ((yi > py) != (yj > py) && px < xi + (py - yi) * (xj - xi) / (yj - yi)) in = !in;
        }
        return in;
    };
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) Blend(x, y, level, Cover(x, y, inside));
    }
}

void Canvas::StrokeLine(float x0, float y0, float x1, float y1, float width, uint8_t level) {
    const float half = width / 2.0f;
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float len2 = dx * dx + dy * dy;
    const Rect box{static_cast<int>(std::floor(std::min(x0, x1) - half)),
                   static_cast<int>(std::floor(std::min(y0, y1) - half)),
                   static_cast<int>(std::ceil(std::fabs(dx) + width)) + 2,
                   static_cast<int>(std::ceil(std::fabs(dy) + width)) + 2};
    // Inside: within half the width of the segment (round ends).
    FillCovered(box, level, [=](float px, float py) {
        float t = len2 > 0 ? ((px - x0) * dx + (py - y0) * dy) / len2 : 0.0f;
        t = std::clamp(t, 0.0f, 1.0f);
        const float ex = px - (x0 + t * dx);
        const float ey = py - (y0 + t * dy);
        return ex * ex + ey * ey <= half * half;
    });
}

void Canvas::DrawMask(int x, int y, int w, int h, const uint8_t* bits, uint8_t level) {
    if (bits == nullptr) return;
    const int row_bytes = (w + 7) / 8;
    for (int my = 0; my < h; ++my) {
        for (int mx = 0; mx < w; ++mx) {
            if ((bits[my * row_bytes + (mx >> 3)] >> (7 - (mx & 7))) & 1) SetPixel(x + mx, y + my, level);
        }
    }
}

int Canvas::DrawText(int x, int y, const char* utf8, uint8_t level, ui_font::Size size, ui_font::Weight weight) {
    uint32_t cp = 0;
    const char* s = utf8;
    while ((s = ui_font::NextCodepoint(s, &cp)) != nullptr) {
        if (cp == '\n') continue;
        const ui_font::Glyph glyph = ui_font::Lookup(cp, size, weight);
        if (glyph.bits != nullptr) {
            for (int gy = 0; gy < glyph.height; ++gy) {
                for (int gx = 0; gx < glyph.width; ++gx) {
                    const int coverage = glyph.Coverage(gx, gy);
                    if (coverage == 0) continue;
                    const int px = x + glyph.left + gx;
                    const int py = y + glyph.top + gy;
                    const int bg = GetPixel(px, py);
                    // Blend toward the text level by coverage (1/3 .. 3/3).
                    const int value = bg + (static_cast<int>(level) - bg) * coverage / 3;
                    SetPixel(px, py, static_cast<uint8_t>(std::clamp(value, 0, 15)));
                }
            }
        }
        x += glyph.advance;
    }
    return x;
}

void Canvas::DrawTextIn(const Rect& r, const char* utf8, uint8_t level, Align align, ui_font::Size size,
                        ui_font::Weight weight) {
    const int width = ui_font::TextWidth(utf8, size, weight);
    int x = r.x;
    if (align == Align::Center) x = r.x + (r.w - width) / 2;
    if (align == Align::Right) x = r.x + r.w - width;
    const int y = r.y + (r.h - ui_font::LineHeight(size)) / 2;
    DrawText(x, y, utf8, level, size, weight);
}

void Canvas::DrawTextWrapped(const Rect& r, const char* utf8, uint8_t level, ui_font::Size size,
                             ui_font::Weight weight) {
    const int line_h = ui_font::LineHeight(size);
    const int max_lines = std::max(1, r.h / line_h);
    constexpr uint32_t kEllipsis = 0x2026;
    const int ellipsis_w = ui_font::Advance(kEllipsis, size, weight);

    std::vector<std::string> lines;
    std::string line;
    int line_w = 0;
    uint32_t cp = 0;
    const char* prev = utf8;
    const char* next = nullptr;
    bool truncated = false;
    while ((next = ui_font::NextCodepoint(prev, &cp)) != nullptr) {
        const int advance = ui_font::Advance(cp, size, weight);
        if (line_w + advance > r.w && !line.empty()) {
            if (static_cast<int>(lines.size()) + 1 == max_lines) {
                truncated = true;
                break;
            }
            lines.push_back(line);
            line.clear();
            line_w = 0;
        }
        line.append(prev, next - prev);
        line_w += advance;
        prev = next;
    }
    if (truncated) {
        // Make room for the ellipsis on the last line.
        while (!line.empty() && ui_font::TextWidth(line.c_str(), size, weight) + ellipsis_w > r.w) {
            size_t cut = line.size() - 1;
            while (cut > 0 && (static_cast<uint8_t>(line[cut]) & 0xC0) == 0x80) --cut;
            line.erase(cut);
        }
        line += "…";
    }
    if (!line.empty()) lines.push_back(line);

    const int total_h = static_cast<int>(lines.size()) * line_h;
    int y = r.y + (r.h - total_h) / 2;
    for (const std::string& l : lines) {
        DrawTextIn({r.x, y, r.w, line_h}, l.c_str(), level, Align::Center, size, weight);
        y += line_h;
    }
}

void Canvas::DrawPacked(int x, int y, int w, int h, const uint8_t* packed) {
    for (int py = 0; py < h; ++py) {
        for (int px = 0; px < w; ++px) {
            const int i = py * w + px;
            const uint8_t byte = packed[i / 2];
            SetPixel(x + px, y + py, (i & 1) ? (byte & 0x0F) : (byte >> 4));
        }
    }
}

// `text` cut to `max_w` pixels in `size` with "…" in the middle, so
// the end (a book's volume number) stays: half the room for the end, the
// rest for the start. Spaces next to the "…" are dropped.
std::string FitTextMiddle(const std::string& text, int max_w, ui_font::Size size) {
    if (ui_font::TextWidth(text.c_str(), size) <= max_w) return text;
    struct Char {
        const char* at;
        int len;
        int advance;
        bool space;
    };
    std::vector<Char> chars;
    uint32_t cp = 0;
    const char* prev = text.c_str();
    const char* next = nullptr;
    while ((next = ui_font::NextCodepoint(prev, &cp)) != nullptr) {
        chars.push_back({prev, static_cast<int>(next - prev), ui_font::Advance(cp, size), cp == ' ' || cp == 0x3000});
        prev = next;
    }
    const int room = max_w - ui_font::Advance(0x2026, size);
    const int count = static_cast<int>(chars.size());
    int tail = count; // index of the first character kept at the end
    int tail_w = 0;
    while (tail > 0 && tail_w + chars[tail - 1].advance <= room / 2) tail_w += chars[--tail].advance;
    while (tail < count && chars[tail].space) tail_w -= chars[tail++].advance;
    int head = 0; // number of characters kept at the start
    int head_w = 0;
    while (head < tail && head_w + chars[head].advance <= room - tail_w) head_w += chars[head++].advance;
    while (head > 0 && chars[head - 1].space) --head;
    std::string line;
    for (int i = 0; i < head; ++i) line.append(chars[i].at, chars[i].len);
    line += "…";
    for (int i = tail; i < count; ++i) line.append(chars[i].at, chars[i].len);
    return line;
}

} // namespace ui
