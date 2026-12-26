/**
 * @file text_cover.cc
 * @brief The text cover (see text_cover.h).
 */

#include "text_cover.h"

#include <algorithm>
#include <vector>

#include "ui_font.h"

namespace ui {

namespace {

constexpr uint8_t kPaper = 15;
constexpr uint8_t kInk = 0;
constexpr uint8_t kMuted = 5;
constexpr ui_font::Size kSmall = ui_font::Size::Small;

int Width(const std::string& s, int scale) {
    return ui_font::TextWidth(s.c_str(), kSmall) * scale;
}

// Lines of at most `w` px at `scale`, broken at any character (titles have no
// spaces to break at), at most `max_lines`; the last one ends in "…" when
// text is left over.
std::vector<std::string> Wrap(const std::string& text, int w, int scale, int max_lines) {
    std::vector<std::string> lines;
    std::string line;
    uint32_t cp = 0;
    const char* p = text.c_str();
    const char* next = nullptr;
    bool cut = false;
    while ((next = ui_font::NextCodepoint(p, &cp)) != nullptr) {
        const std::string piece(p, static_cast<size_t>(next - p));
        if (!line.empty() && Width(line + piece, scale) > w) {
            lines.push_back(line);
            line.clear();
            if (static_cast<int>(lines.size()) == max_lines) {
                cut = true;
                break;
            }
        }
        line += piece;
        p = next;
    }
    if (!cut && !line.empty()) lines.push_back(line);
    if (cut && !lines.empty()) {
        std::string& last = lines.back();
        while (!last.empty() && Width(last + "…", scale) > w) {
            // One UTF-8 character less.
            size_t n = last.size() - 1;
            while (n > 0 && (static_cast<unsigned char>(last[n]) & 0xC0) == 0x80) --n;
            last.resize(n);
        }
        last += "…";
    }
    return lines;
}

// The outline (inside `r`, `t` thick) of a rectangle whose corners are scooped
// out by quarter circles of radius `rad` about the corners. The straight
// parts are plain rectangles; only the four corner boxes are sampled (4 x 4
// a pixel, integers in eighths of a pixel).
void StrokeScooped(Canvas& c, const Rect& r, int rad, int t, uint8_t level) {
    const int box = rad + t;
    if (r.w < 2 * box + 1 || r.h < 2 * box + 1) {
        c.StrokeRect(r, t, level);
        return;
    }
    c.FillRect({r.x + box, r.y, r.w - 2 * box, t}, level);
    c.FillRect({r.x + box, r.y + r.h - t, r.w - 2 * box, t}, level);
    c.FillRect({r.x, r.y + box, t, r.h - 2 * box}, level);
    c.FillRect({r.x + r.w - t, r.y + box, t, r.h - 2 * box}, level);
    const int32_t in2 = static_cast<int32_t>(8 * rad) * (8 * rad);
    const int32_t out2 = static_cast<int32_t>(8 * box) * (8 * box);
    for (int ly = 0; ly < box; ++ly) {
        for (int lx = 0; lx < box; ++lx) {
            // (lx, ly): the pixel's offset from the corner, the same in all four.
            int n = 0;
            for (int sy = 0; sy < 4; ++sy) {
                const int32_t y8 = 8 * ly + 1 + 2 * sy;
                for (int sx = 0; sx < 4; ++sx) {
                    const int32_t x8 = 8 * lx + 1 + 2 * sx;
                    const int32_t d2 = x8 * x8 + y8 * y8;
                    if (d2 >= in2 && (d2 < out2 || x8 < 8 * t || y8 < 8 * t)) ++n;
                }
            }
            if (n == 0) continue;
            const int xs[2] = {r.x + lx, r.x + r.w - 1 - lx};
            const int ys[2] = {r.y + ly, r.y + r.h - 1 - ly};
            for (int x : xs) {
                for (int y : ys) {
                    const int old = c.GetPixel(x, y);
                    c.SetPixel(x, y, static_cast<uint8_t>(old + (level - old) * n / 16));
                }
            }
        }
    }
}

// A disc of diameter `d` in the box at (x, y): the same pixels as
// Canvas::FillCircle() (4 x 4 samples a pixel, its rounding), in integers
// (eighths of a pixel) instead of its floats.
void FillDot(Canvas& c, int x, int y, int d, uint8_t level) {
    if (d <= 0) return;
    const int32_t r8 = 4 * d;  // the radius and the centre's offset, in eighths
    const int32_t r2 = r8 * r8;
    for (int py = 0; py < d; ++py) {
        for (int px = 0; px < d; ++px) {
            int n = 0;
            for (int sy = 0; sy < 4; ++sy) {
                const int32_t y8 = 8 * py + 1 + 2 * sy - r8;
                for (int sx = 0; sx < 4; ++sx) {
                    const int32_t x8 = 8 * px + 1 + 2 * sx - r8;
                    if (x8 * x8 + y8 * y8 <= r2) ++n;
                }
            }
            if (n == 0) continue;
            const int bg = c.GetPixel(x + px, y + py);
            c.SetPixel(x + px, y + py, static_cast<uint8_t>((bg * (16 - n) + level * n + 8) / 16));
        }
    }
}

}  // namespace

void DrawTextScaled(Canvas& c, int x, int y, const std::string& text, uint8_t level, int scale) {
    if (scale <= 1) {
        c.DrawText(x, y, text.c_str(), level, kSmall);
        return;
    }
    uint32_t cp = 0;
    const char* p = text.c_str();
    while ((p = ui_font::NextCodepoint(p, &cp)) != nullptr) {
        const ui_font::Glyph g = ui_font::Lookup(cp, kSmall);
        if (g.bits != nullptr) {
            for (int gy = 0; gy < g.height; ++gy) {
                for (int gx = 0; gx < g.width; ++gx) {
                    const int cov = g.Coverage(gx, gy);
                    if (cov == 0) continue;
                    const int px = x + (g.left + gx) * scale;
                    const int py = y + (g.top + gy) * scale;
                    for (int dy = 0; dy < scale; ++dy) {
                        for (int dx = 0; dx < scale; ++dx) {
                            const int old = c.GetPixel(px + dx, py + dy);
                            c.SetPixel(px + dx, py + dy, static_cast<uint8_t>(old + (level - old) * cov / 3));
                        }
                    }
                }
            }
        }
        x += g.advance * scale;
    }
}

int TextCoverScale(int w) {
    return w >= 480 ? 2 : 1;
}

void DrawTextCover(Canvas& c, const Rect& r, const std::string& title, const std::string& author) {
    c.FillRect(r, kPaper);
    if (r.w < 40 || r.h < 40) return;
    // The frame (chosen from samples: test/host/text_cover_sample.cpp
    // "B"): a thick line and a thin one inside it, their corners scooped
    // out, a dot in each scoop.
    const int u = std::max(1, r.w / 150);
    const int margin = std::max(5, r.w / 13);
    const int outer_t = std::max(2, 2 * u);
    const int rad = std::max(6, r.w / 9);
    const Rect outer{r.x + margin, r.y + margin, r.w - 2 * margin, r.h - 2 * margin};
    StrokeScooped(c, outer, rad, outer_t, kInk);
    const int gap = 2 * u + outer_t;
    StrokeScooped(c, {outer.x + gap, outer.y + gap, outer.w - 2 * gap, outer.h - 2 * gap}, rad,
                  std::max(1, u / 2), kInk);
    const int dot = std::max(3, rad / 3);
    for (int dx : {outer.x + rad / 3, outer.x + outer.w - rad / 3}) {
        for (int dy : {outer.y + rad / 3, outer.y + outer.h - rad / 3}) {
            FillDot(c, dx - dot / 2, dy - dot / 2, dot, kInk);
        }
    }
    // The text area: inside the thin line, clear of the scoops above and below.
    const int inset = gap + std::max(4, r.w / 16);
    const Rect inner{outer.x + inset, outer.y + inset + rad / 2, outer.w - 2 * inset, outer.h - 2 * inset - rad};
    const int scale = TextCoverScale(r.w);
    const int pad = 0;
    const int text_w = inner.w - 2 * pad;
    if (text_w <= 0) return;
    const int line_h = ui_font::LineHeight(kSmall) * scale;
    const bool small_cover = r.w < 200;
    // The author: one line under the title (none on a small cover).
    const bool with_author = !author.empty() && !small_cover;
    const int author_h = with_author ? ui_font::LineHeight(kSmall) + line_h / 2 : 0;
    const int room = inner.h - 2 * pad - author_h;
    const int max_lines = std::max(1, room / line_h);
    const std::vector<std::string> lines = Wrap(title, text_w, scale, std::min(max_lines, small_cover ? 4 : 6));
    const int block_h = static_cast<int>(lines.size()) * line_h + author_h;
    // A little above the middle, as a printed title.
    int y = inner.y + pad + std::max(0, (inner.h - 2 * pad - block_h) * 2 / 5);
    for (const std::string& line : lines) {
        DrawTextScaled(c, inner.x + pad + (text_w - Width(line, scale)) / 2, y, line, kInk, scale);
        y += line_h;
    }
    if (with_author) {
        y += line_h / 2;
        const std::string a = FitTextMiddle(author, text_w, kSmall);
        c.DrawText(inner.x + pad + (text_w - ui_font::TextWidth(a.c_str(), kSmall)) / 2, y, a.c_str(), kMuted, kSmall);
    }
}

}  // namespace ui
