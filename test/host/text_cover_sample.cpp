// text_cover_sample: candidate frames for the text cover (the cover of a book
// without a cover picture; main/ui/text_cover, docs/epub-ja.md).
// Samples to choose from only: the firmware's DrawTextCover() is not changed.
//
//   text_cover_sample OUT_PREFIX
//
// Writes OUT_PREFIX_overview.pgm (every candidate at 300 x 420, and the cover
// as it is now) and OUT_PREFIX_<A..F>.pgm (one candidate at the sizes in use:
// 684 x 1216 sleep screen, 300 x 420 and 120 x 168 home, 84 x 118 list).
// The titles and authors are made up.

#include "canvas.h"
#include "text_cover.h"
#include "ui_font.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

using ui::Canvas;
using ui::Point;
using ui::Rect;

constexpr uint8_t kPaper = 15;
constexpr uint8_t kInk = 0;
constexpr uint8_t kMuted = 5;
constexpr ui_font::Size kSmall = ui_font::Size::Small;

struct Sheet {
    int w, h;
    std::vector<uint8_t> bytes;
    Canvas canvas;
    Sheet(int w_, int h_) : w(w_), h(h_), bytes(static_cast<size_t>(h_) / 2 * w_), canvas(bytes.data(), h_, w_) {}
    void Write(const std::string& path) const {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (f == nullptr) {
            std::printf("FAIL write %s\n", path.c_str());
            return;
        }
        std::fprintf(f, "P5\n%d %d\n255\n", w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) std::fputc(canvas.GetPixel(x, y) * 17, f);
        std::fclose(f);
        std::printf("wrote %s\n", path.c_str());
    }
};

// ---- the title and the author (as main/ui/text_cover.cc lays them out) --------

int Width(const std::string& s, int scale) { return ui_font::TextWidth(s.c_str(), kSmall) * scale; }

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
            size_t n = last.size() - 1;
            while (n > 0 && (static_cast<unsigned char>(last[n]) & 0xC0) == 0x80) --n;
            last.resize(n);
        }
        last += "…";
    }
    return lines;
}

void Diamond(Canvas& c, int cx, int cy, int half, uint8_t level) {
    const Point p[4] = {{cx, cy - half}, {cx + half, cy}, {cx, cy + half}, {cx - half, cy}};
    c.FillPolygon(p, 4, level);
}

enum class Sep { None, Diamond, Rules };

// The title (a little above the middle of `in`) and the author under it.
void DrawTitle(Canvas& c, const Rect& in, int cover_w, const std::string& title, const std::string& author,
               uint8_t ink, uint8_t muted, Sep sep) {
    const int scale = ui::TextCoverScale(cover_w);
    const int text_w = in.w;
    if (text_w <= 0) return;
    const int line_h = ui_font::LineHeight(kSmall) * scale;
    const bool small_cover = cover_w < 200;
    const bool with_author = !author.empty() && !small_cover;
    const int gap = (sep == Sep::None || small_cover) ? line_h / 2 : line_h;
    const int author_h = with_author ? ui_font::LineHeight(kSmall) + gap : 0;
    const int rules_h = (sep == Sep::Rules && !small_cover) ? line_h : 0;  // half a line above and below
    const int room = in.h - author_h - rules_h;
    const int max_lines = std::max(1, room / line_h);
    const std::vector<std::string> lines = Wrap(title, text_w, scale, std::min(max_lines, small_cover ? 4 : 6));
    const int block_h = static_cast<int>(lines.size()) * line_h + author_h + rules_h;
    int y = in.y + std::max(0, (in.h - block_h) * 2 / 5);
    const int cx = in.x + in.w / 2;
    const int t = std::max(1, cover_w / 200);
    int widest = 0;
    for (const std::string& line : lines) widest = std::max(widest, Width(line, scale));
    const int rule_w = std::min(text_w, widest + 2 * line_h / 2);
    if (rules_h > 0) {
        c.FillRect({cx - rule_w / 2, y + line_h / 4 - t / 2, rule_w, t}, ink);
        y += line_h / 2;
    }
    for (const std::string& line : lines) {
        ui::DrawTextScaled(c, in.x + (text_w - Width(line, scale)) / 2, y, line, ink, scale);
        y += line_h;
    }
    if (rules_h > 0) {
        c.FillRect({cx - rule_w / 2, y + line_h / 4 - t / 2, rule_w, t}, ink);
        y += line_h / 2;
    }
    if (sep == Sep::Diamond && !small_cover) {
        const int half = std::max(3, cover_w / 60);
        const int len = text_w / 5;
        const int my = y + gap / 2;
        c.FillRect({cx - half - 4 - len, my - t / 2, len, t}, ink);
        c.FillRect({cx + half + 4, my - t / 2, len, t}, ink);
        Diamond(c, cx, my, half, ink);
    }
    if (with_author) {
        y += gap;
        const std::string a = ui::FitTextMiddle(author, text_w, kSmall);
        c.DrawText(in.x + (text_w - ui_font::TextWidth(a.c_str(), kSmall)) / 2, y, a.c_str(), muted, kSmall);
    }
}

Rect Inset(const Rect& r, int d) { return {r.x + d, r.y + d, r.w - 2 * d, r.h - 2 * d}; }

// ---- the candidates: each paints the whole of `r` -------------------------------

// A: a thick and a thin rule (komochi-kei), a small square ornament on each corner.
void CoverA(Canvas& c, const Rect& r, const std::string& title, const std::string& author) {
    c.FillRect(r, kPaper);
    const int u = std::max(1, r.w / 150);
    const int m = std::max(5, r.w / 12);
    const Rect outer = Inset(r, m);
    c.StrokeRect(outer, 2 * u, kInk);
    const Rect inner = Inset(outer, 2 * u + 2 * u);
    c.StrokeRect(inner, std::max(1, u / 2), kInk);
    // Corner ornaments: a paper square with a ring and a dot, over the corner.
    const int s = std::max(7, r.w / 14);
    const int xs[2] = {outer.x - s / 2 + u, outer.x + outer.w - s / 2 - u};
    const int ys[2] = {outer.y - s / 2 + u, outer.y + outer.h - s / 2 - u};
    for (int yi = 0; yi < 2; ++yi) {
        for (int xi = 0; xi < 2; ++xi) {
            const Rect q{xs[xi] + (xi == 0 ? s / 2 : -s / 2), ys[yi] + (yi == 0 ? s / 2 : -s / 2), s, s};
            c.FillRect(Inset(q, -u), kPaper);
            c.StrokeRect(q, std::max(1, u), kInk);
            const int d = std::max(3, s / 3);
            Diamond(c, q.x + s / 2, q.y + s / 2, d, kInk);
        }
    }
    const int pad = std::max(4, r.w / 20) + (r.w >= 200 ? s / 2 : 0);
    DrawTitle(c, Inset(inner, pad), r.w, title, author, kInk, kMuted, Sep::None);
}

struct Fr {
    float x0, y0, x1, y1;
};

// In `r`, and not in a circle of radius `rad` about any corner of `corners`.
bool InNotched(float px, float py, const Fr& r, const Fr& corners, float rad) {
    if (px < r.x0 || px >= r.x1 || py < r.y0 || py >= r.y1) return false;
    const float cx[2] = {corners.x0, corners.x1}, cy[2] = {corners.y0, corners.y1};
    for (float x : cx)
        for (float y : cy)
            if ((px - x) * (px - x) + (py - y) * (py - y) < rad * rad) return false;
    return true;
}

// The outline (inside `r`) of a rectangle whose corners are scooped out.
void StrokeNotched(Canvas& c, const Rect& r, int rad, int t, uint8_t level) {
    const Fr o{float(r.x), float(r.y), float(r.x + r.w), float(r.y + r.h)};
    const Fr i{o.x0 + t, o.y0 + t, o.x1 - t, o.y1 - t};
    c.FillCovered(r, level, [&](float x, float y) {
        return InNotched(x, y, o, o, float(rad)) && !InNotched(x, y, i, o, float(rad + t));
    });
}

// B: a double frame with scooped corners, a dot in each scoop.
void CoverB(Canvas& c, const Rect& r, const std::string& title, const std::string& author) {
    c.FillRect(r, kPaper);
    const int u = std::max(1, r.w / 150);
    const int m = std::max(5, r.w / 13);
    const Rect outer = Inset(r, m);
    const int rad = std::max(6, r.w / 9);
    StrokeNotched(c, outer, rad, std::max(2, 2 * u), kInk);
    const int gap = 2 * u + std::max(2, 2 * u);
    StrokeNotched(c, Inset(outer, gap), rad, std::max(1, u / 2), kInk);
    const int d = std::max(3, rad / 3);
    const int ox[2] = {outer.x + rad / 3, outer.x + outer.w - rad / 3};
    const int oy[2] = {outer.y + rad / 3, outer.y + outer.h - rad / 3};
    for (int x : ox)
        for (int y : oy) c.FillCircle(x - d / 2, y - d / 2, d, kInk);
    const int pad = gap + std::max(4, r.w / 16);
    Rect in = Inset(outer, pad);
    in.y += rad / 2;
    in.h -= rad;
    DrawTitle(c, in, r.w, title, author, kInk, kMuted, Sep::None);
}

// C: a thin frame, two quarter arcs in each corner, a diamond on the top and
// bottom edges, a rule with a diamond between the title and the author.
void CoverC(Canvas& c, const Rect& r, const std::string& title, const std::string& author) {
    c.FillRect(r, kPaper);
    const int u = std::max(1, r.w / 150);
    const int m = std::max(5, r.w / 12);
    const Rect f = Inset(r, m);
    const int t = std::max(1, u);
    c.StrokeRect(f, t, kInk);
    const float r1 = float(std::max(8, r.w / 7)), r2 = r1 * 0.62f;
    const Fr in{float(f.x + t), float(f.y + t), float(f.x + f.w - t), float(f.y + f.h - t)};
    const float cxs[2] = {in.x0, in.x1}, cys[2] = {in.y0, in.y1};
    const float tt = float(std::max(1, u));
    c.FillCovered(f, kInk, [&](float x, float y) {
        if (x < in.x0 || x >= in.x1 || y < in.y0 || y >= in.y1) return false;
        for (float cx : cxs) {
            for (float cy : cys) {
                const float d2 = (x - cx) * (x - cx) + (y - cy) * (y - cy);
                if ((d2 < r1 * r1 && d2 >= (r1 - tt) * (r1 - tt)) || (d2 < r2 * r2 && d2 >= (r2 - tt) * (r2 - tt)))
                    return true;
            }
        }
        return false;
    });
    const int half = std::max(3, r.w / 40);
    for (int y : {f.y, f.y + f.h - 1}) {
        Diamond(c, f.x + f.w / 2, y, half + 2 * u, kPaper);
        Diamond(c, f.x + f.w / 2, y, half, kInk);
    }
    const int pad = std::max(4, r.w / 18);
    Rect inr = Inset(f, pad);
    inr.y += int(r2);
    inr.h -= 2 * int(r2);
    DrawTitle(c, inr, r.w, title, author, kInk, kMuted, Sep::Diamond);
}

// D: a band of diamonds at the top and at the bottom, no side rules.
void CoverD(Canvas& c, const Rect& r, const std::string& title, const std::string& author) {
    c.FillRect(r, kPaper);
    const int u = std::max(1, r.w / 150);
    const int m = std::max(5, r.w / 12);
    const int bh = std::max(8, r.w / 9) / 2 * 2;
    const int t = std::max(1, u);
    const int x0 = r.x + m, w = r.w - 2 * m;
    const int n = std::max(3, w / bh);
    auto band = [&](int y) {
        c.FillRect({x0, y, w, t}, kInk);
        c.FillRect({x0, y + bh + 3 * t, w, t}, kInk);
        for (int i = 0; i < n; ++i) {
            const int cx = x0 + (2 * i + 1) * w / (2 * n);
            const int cy = y + 2 * t + bh / 2;
            Diamond(c, cx, cy, bh / 2, kInk);
            if (bh >= 14) Diamond(c, cx, cy, bh / 2 - 2 * t - 1, kPaper);
            if (bh >= 24) Diamond(c, cx, cy, bh / 6, kInk);
        }
    };
    const int band_h = bh + 4 * t;
    band(r.y + m);
    band(r.y + r.h - m - band_h);
    const int pad = std::max(4, r.w / 20);
    const Rect in{x0 + pad, r.y + m + band_h + pad, w - 2 * pad, r.h - 2 * (m + band_h + pad)};
    DrawTitle(c, in, r.w, title, author, kInk, kMuted, Sep::None);
}

// E: a cloth ground (gray, a fine weave) with a paper label for the title.
void CoverE(Canvas& c, const Rect& r, const std::string& title, const std::string& author) {
    const int u = std::max(1, r.w / 150);
    c.FillRect(r, 11);
    const int pitch = std::max(3, 3 * u);
    for (int y = r.y + pitch / 2; y < r.y + r.h; y += pitch) c.FillRect({r.x, y, r.w, 1}, 9);
    for (int x = r.x + pitch / 2; x < r.x + r.w; x += pitch) c.FillRect({x, r.y, 1, r.h}, 10);
    const int m = std::max(3, r.w / 24);
    c.StrokeRect(Inset(r, m), std::max(1, u), 3);
    const bool small_cover = r.w < 200;
    const int lw = r.w * (small_cover ? 80 : 72) / 100;
    const int lh = r.h * (small_cover ? 62 : 44) / 100;
    const Rect label{r.x + (r.w - lw) / 2, r.y + r.h * (small_cover ? 16 : 17) / 100, lw, lh};
    c.FillRect(label, kPaper);
    c.StrokeRect(label, std::max(2, 2 * u), kInk);
    const int g = std::max(2, 2 * u) + 2 * u;
    c.StrokeRect(Inset(label, g), std::max(1, u / 2), kInk);
    const int pad = g + std::max(3, r.w / 30);
    DrawTitle(c, Inset(label, pad), r.w, title, "", kInk, kMuted, Sep::None);
    if (!author.empty() && !small_cover) {
        const int text_w = lw;
        const std::string a = ui::FitTextMiddle(author, text_w, kSmall);
        const int ay = label.y + label.h + (r.y + r.h - m - (label.y + label.h)) * 2 / 5;
        const int aw = ui_font::TextWidth(a.c_str(), kSmall);
        const int ax = r.x + (r.w - aw) / 2;
        // A paper slip under the author so the name reads on the cloth.
        const int lhh = ui_font::LineHeight(kSmall);
        c.FillRect({ax - lhh / 2, ay - lhh / 6, aw + lhh, lhh + lhh / 3}, kPaper);
        c.StrokeRect({ax - lhh / 2, ay - lhh / 6, aw + lhh, lhh + lhh / 3}, 1, kInk);
        c.DrawText(ax, ay, a.c_str(), kInk, kSmall);
    }
}

// F: a dark cloth spine on the left (quarter binding), rules above and below the title.
void CoverF(Canvas& c, const Rect& r, const std::string& title, const std::string& author) {
    c.FillRect(r, kPaper);
    const int u = std::max(1, r.w / 150);
    const int sw = std::max(8, r.w / 7);
    c.FillRect({r.x, r.y, sw, r.h}, 4);
    const int pitch = std::max(3, 3 * u);
    for (int y = r.y + pitch / 2; y < r.y + r.h; y += pitch) c.FillRect({r.x, y, sw, 1}, 3);
    c.FillRect({r.x + sw, r.y, std::max(1, u), r.h}, kInk);
    c.FillRect({r.x + sw + 3 * u, r.y, std::max(1, u / 2), r.h}, 7);
    const int m = std::max(5, r.w / 14);
    const Rect in{r.x + sw + 3 * u + m, r.y + m, r.w - sw - 3 * u - 2 * m, r.h - 2 * m};
    // A small emblem at the foot: a ring with a diamond.
    if (r.w >= 200) {
        const int d = std::max(16, r.w / 9);
        const int ex = in.x + in.w / 2 - d / 2, ey = r.y + r.h - m - d - m / 2;
        c.StrokeCircle(ex, ey, d, std::max(1, u), kInk);
        Diamond(c, ex + d / 2, ey + d / 2, d / 4, kInk);
    }
    Rect tin = in;
    if (r.w >= 200) tin.h -= std::max(16, r.w / 9) + m;
    DrawTitle(c, tin, r.w, title, author, kInk, kMuted, Sep::Rules);
}

using CoverFn = void (*)(Canvas&, const Rect&, const std::string&, const std::string&);

void CoverNow(Canvas& c, const Rect& r, const std::string& title, const std::string& author) {
    ui::DrawTextCover(c, r, title, author);
}

struct Candidate {
    const char* id;
    const char* name;
    CoverFn draw;
};

const Candidate kCandidates[] = {
    {"A", "A 子持ち罫と角の飾り", CoverA}, {"B", "B 角をえぐった二重の枠", CoverB},
    {"C", "C 角の弧と菱", CoverC},         {"D", "D 上下の菱の帯", CoverD},
    {"E", "E 布の地に題名の札", CoverE},   {"F", "F 背の布と上下の罫", CoverF},
};

// Made-up books.
const char* kTitle1 = "銀河の灯台守";
const char* kAuthor1 = "浜野 しずく";
const char* kTitle2 = "霧の港町と七つの古い時計の物語 上巻";
const char* kAuthor2 = "遠山 朔太郎";

constexpr uint8_t kBack = 13;

void Outline(Canvas& c, const Rect& r) { c.StrokeRect(Inset(r, -1), 1, 8); }

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: text_cover_sample OUT_PREFIX\n");
        return 2;
    }
    const std::string prefix = argv[1];
    constexpr int kGap = 24, kLabel = 34, kBigW = 300, kBigH = 420;

    // The overview: the cover as it is now and the six candidates, 300 x 420,
    // the short title above and the long one below.
    {
        const int n = 7;
        Sheet s(n * kBigW + (n + 1) * kGap, kGap + kLabel + 2 * (kBigH + kGap));
        s.canvas.Fill(kBack);
        for (int i = 0; i < n; ++i) {
            const int x = kGap + i * (kBigW + kGap);
            const char* name = i == 0 ? "今の表紙" : kCandidates[i - 1].name;
            const CoverFn fn = i == 0 ? CoverNow : kCandidates[i - 1].draw;
            s.canvas.DrawText(x, kGap, name, kInk, kSmall);
            const Rect a{x, kGap + kLabel, kBigW, kBigH};
            const Rect b{x, kGap + kLabel + kBigH + kGap, kBigW, kBigH};
            fn(s.canvas, a, kTitle1, kAuthor1);
            fn(s.canvas, b, kTitle2, kAuthor2);
            Outline(s.canvas, a);
            Outline(s.canvas, b);
        }
        s.Write(prefix + "_overview.pgm");
    }

    // The small covers: 120 x 168 (home) and 84 x 118 (list), every candidate in a row.
    {
        const int n = 7;
        const int cw = 2 * 120 + 2 * 84 + 3 * 12;
        Sheet s(n * cw + (n + 1) * kGap, kGap + kLabel + 168 + kGap);
        s.canvas.Fill(kBack);
        for (int i = 0; i < n; ++i) {
            int x = kGap + i * (cw + kGap);
            const char* name = i == 0 ? "今の表紙" : kCandidates[i - 1].name;
            const CoverFn fn = i == 0 ? CoverNow : kCandidates[i - 1].draw;
            s.canvas.DrawText(x, kGap, name, kInk, kSmall);
            const int y = kGap + kLabel;
            const Rect rs[4] = {{x, y, 120, 168}, {x + 132, y, 120, 168}, {x + 264, y, 84, 118}, {x + 360, y, 84, 118}};
            for (int k = 0; k < 4; ++k) {
                fn(s.canvas, rs[k], k % 2 == 0 ? kTitle1 : kTitle2, k % 2 == 0 ? kAuthor1 : kAuthor2);
                Outline(s.canvas, rs[k]);
            }
        }
        s.Write(prefix + "_small.pgm");
    }

    // Each candidate on the whole screen (the sleep and power-off screens).
    for (const Candidate& cand : kCandidates) {
        Sheet s(2 * 684 + 3 * kGap, 1216 + 2 * kGap);
        s.canvas.Fill(kBack);
        const Rect a{kGap, kGap, 684, 1216};
        const Rect b{684 + 2 * kGap, kGap, 684, 1216};
        cand.draw(s.canvas, a, kTitle1, kAuthor1);
        cand.draw(s.canvas, b, kTitle2, kAuthor2);
        Outline(s.canvas, a);
        Outline(s.canvas, b);
        s.Write(prefix + "_" + cand.id + ".pgm");
    }
    return 0;
}
