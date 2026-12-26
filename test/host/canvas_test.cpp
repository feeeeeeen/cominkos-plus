// canvas_test.exe [OUT.pgm]: the shapes of main/ui/canvas (rounded
// rectangles, circles, polygons, 1-bit masks) on a 16-level frame. Checks
// their pixels, then (with OUT.pgm) draws a sheet of them to look at:
// switches, buttons, a pop-up, radio dots, page dots, a bookmark, a folder
// tab and the chevron of main/ui/icons.h, at 1x and enlarged.
#include "canvas.h"
#include "icons.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL: %s\n", what);
    }
}

constexpr int kW = 684;   // portrait width of the panel
constexpr int kH = 1216;  // portrait height

struct Frame {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(static_cast<size_t>(kH) / 2 * kW);
    ui::Canvas canvas{bytes.data(), kH, kW};
    Frame() { canvas.Fill(15); }
};

// Ink of a region: sum of (15 - level), so a black pixel counts 15.
long Ink(const ui::Canvas& c, const ui::Rect& r) {
    long ink = 0;
    for (int y = r.y; y < r.y + r.h; ++y)
        for (int x = r.x; x < r.x + r.w; ++x) ink += 15 - c.GetPixel(x, y);
    return ink;
}

bool Partial(const ui::Canvas& c, const ui::Rect& r) {
    for (int y = r.y; y < r.y + r.h; ++y)
        for (int x = r.x; x < r.x + r.w; ++x)
            if (c.GetPixel(x, y) != 0 && c.GetPixel(x, y) != 15) return true;
    return false;
}

bool MirrorSymmetric(const ui::Canvas& c, const ui::Rect& r) {
    for (int y = r.y; y < r.y + r.h; ++y)
        for (int x = r.x; x < r.x + r.w; ++x) {
            const int mx = r.x + r.w - 1 - (x - r.x);
            const int my = r.y + r.h - 1 - (y - r.y);
            if (c.GetPixel(x, y) != c.GetPixel(mx, y) || c.GetPixel(x, y) != c.GetPixel(x, my)) return false;
        }
    return true;
}

void Tests() {
    {
        Frame a, b;
        a.canvas.FillRoundRect({10, 10, 50, 30}, 0, 0);
        b.canvas.FillRect({10, 10, 50, 30}, 0);
        Check(a.bytes == b.bytes, "radius 0 is FillRect");
    }
    {
        Frame f;
        const ui::Rect r{20, 20, 120, 60};
        f.canvas.FillRoundRect(r, 16, 0);
        Check(f.canvas.GetPixel(20, 20) == 15, "rounded corner pixel left white");
        Check(f.canvas.GetPixel(80, 50) == 0, "centre filled");
        Check(f.canvas.GetPixel(20, 50) == 0 && f.canvas.GetPixel(80, 20) == 0, "straight edges filled");
        Check(f.canvas.GetPixel(19, 50) == 15 && f.canvas.GetPixel(140, 50) == 15, "nothing outside the box");
        Check(Partial(f.canvas, {20, 20, 16, 16}), "corner edge has blended levels");
        Check(MirrorSymmetric(f.canvas, r), "rounded rectangle symmetric");
        const double area = 120.0 * 60 - (4 - M_PI) * 16 * 16;
        const double ink = Ink(f.canvas, r) / 15.0;
        Check(std::fabs(ink - area) < area * 0.01, "rounded rectangle area");
        Frame g;
        g.canvas.FillRoundRect({20, 20, 40, 20}, 99, 0); // clamped to 10: a pill
        Check(g.canvas.GetPixel(20, 20) == 15 && g.canvas.GetPixel(40, 30) == 0, "radius clamped to a pill");
    }
    {
        Frame f;
        const ui::Rect r{20, 20, 120, 60};
        f.canvas.FillRect({60, 40, 40, 20}, 9); // something inside stays
        f.canvas.StrokeRoundRect(r, 16, 3, 0);
        Check(f.canvas.GetPixel(80, 20) == 0 && f.canvas.GetPixel(80, 22) == 0, "top band 3 px");
        Check(f.canvas.GetPixel(80, 23) == 15, "inside the band untouched");
        Check(f.canvas.GetPixel(70, 50) == 9, "inside left as it was");
        Check(f.canvas.GetPixel(20, 50) == 0 && f.canvas.GetPixel(22, 50) == 0 && f.canvas.GetPixel(23, 50) == 15,
              "left band 3 px");
        Check(f.canvas.GetPixel(20, 20) == 15, "outline corner rounded");
        Check(Partial(f.canvas, {20, 20, 16, 16}), "outline corner blended");
        Frame g;
        g.canvas.StrokeRoundRect(r, 0, 2, 0);
        Frame h;
        h.canvas.StrokeRect(r, 2, 0);
        Check(g.bytes == h.bytes, "outline radius 0 is StrokeRect");
    }
    {
        Frame f;
        f.canvas.FillCircle(100, 100, 41, 0);
        const double area = M_PI * 20.5 * 20.5;
        const double ink = Ink(f.canvas, {100, 100, 41, 41}) / 15.0;
        Check(std::fabs(ink - area) < area * 0.01, "circle area");
        Check(f.canvas.GetPixel(120, 120) == 0 && f.canvas.GetPixel(100, 100) == 15, "circle centre and corner");
        Check(MirrorSymmetric(f.canvas, {100, 100, 41, 41}), "circle symmetric");
        Frame g;
        g.canvas.StrokeCircle(100, 100, 40, 4, 0);
        Check(g.canvas.GetPixel(120, 120) == 15 && g.canvas.GetPixel(120, 101) == 0, "ring: hole and band");
        const double ring = M_PI * (20.0 * 20.0 - 16.0 * 16.0);
        Check(std::fabs(Ink(g.canvas, {100, 100, 40, 40}) / 15.0 - ring) < ring * 0.02, "ring area");
    }
    {
        Frame f;
        f.canvas.FillTriangle({10, 10}, {110, 10}, {10, 110}, 0);
        const double ink = Ink(f.canvas, {0, 0, 120, 120}) / 15.0;
        Check(std::fabs(ink - 5000.0) < 50.0, "triangle area");
        Check(f.canvas.GetPixel(20, 20) == 0 && f.canvas.GetPixel(100, 100) == 15, "triangle inside and outside");
        Check(Partial(f.canvas, {10, 10, 100, 100}), "slanted edge blended");
        // A bookmark: rectangle with a V cut at the bottom (concave polygon).
        Frame g;
        const ui::Point mark[5] = {{200, 0}, {240, 0}, {240, 60}, {220, 46}, {200, 60}};
        g.canvas.FillPolygon(mark, 5, 0);
        Check(g.canvas.GetPixel(220, 50) == 15, "bookmark notch left white");
        Check(g.canvas.GetPixel(205, 55) == 0 && g.canvas.GetPixel(220, 30) == 0, "bookmark filled");
        Frame h;
        h.canvas.FillPolygon(mark, 2, 0);
        Check(Ink(h.canvas, {0, 0, kW, 100}) == 0, "fewer than 3 points: nothing");
    }
    {
        Frame f;
        f.canvas.DrawMask(30, 40, ui::icons::kChevronRightW, ui::icons::kChevronRightH, ui::icons::kChevronRight, 0);
        Check(f.canvas.GetPixel(30, 40) == 0 && f.canvas.GetPixel(34, 40) == 15, "mask first row");
        Check(f.canvas.GetPixel(41, 49) == 0 && f.canvas.GetPixel(30, 49) == 15, "mask apex");
        long count = 0;
        for (const uint8_t b : ui::icons::kChevronRight)
            for (int i = 0; i < 8; ++i) count += (b >> i) & 1;
        Check(Ink(f.canvas, {30, 40, 12, 20}) == count * 15, "mask: set bits drawn, clear bits left");
    }
}

void Sheet(const char* path) {
    Frame f;
    ui::Canvas& c = f.canvas;
    int y = 16;
    c.DrawText(16, y, "描画の部品（実寸）", 0, ui_font::Size::Large, ui_font::Weight::Bold);
    y += 48;
    // Switches: off and on.
    c.StrokeRoundRect({16, y, 88, 48}, 24, 3, 0);
    c.FillCircle(22, y + 6, 36, 0);
    c.FillRoundRect({128, y, 88, 48}, 24, 0);
    c.FillCircle(174, y + 6, 36, 15);
    // Radio dots.
    c.StrokeCircle(248, y + 6, 36, 3, 0);
    c.StrokeCircle(304, y + 6, 36, 3, 0);
    c.FillCircle(314, y + 16, 16, 0);
    // Page dots.
    for (int i = 0; i < 5; ++i) {
        if (i == 1) c.FillCircle(372 + i * 28, y + 16, 16, 0);
        else c.StrokeCircle(372 + i * 28, y + 16, 16, 2, 0);
    }
    // Chevron.
    c.DrawMask(530, y + 14, ui::icons::kChevronRightW, ui::icons::kChevronRightH, ui::icons::kChevronRight, 0);
    y += 72;
    // Buttons.
    c.StrokeRoundRect({16, y, 200, 64}, 14, 2, 0);
    c.DrawTextIn({16, y, 200, 64}, "やめる", 0);
    c.FillRoundRect({232, y, 200, 64}, 14, 0);
    c.DrawTextIn({232, y, 200, 64}, "削除する", 15);
    c.FillRoundRect({448, y, 200, 64}, 32, 12);
    c.DrawTextIn({448, y, 200, 64}, "閉じる", 0);
    y += 88;
    // A pop-up with a shadow.
    c.FillRoundRect({28, y + 8, 400, 160}, 18, 10);
    c.FillRoundRect({20, y, 400, 160}, 18, 15);
    c.StrokeRoundRect({20, y, 400, 160}, 18, 3, 0);
    c.DrawTextIn({40, y, 360, 64}, "本棚のフォルダ", 0, ui::Align::Left, ui_font::Size::Large, ui_font::Weight::Bold);
    c.FillRect({40, y + 62, 360, 2}, 0);
    c.DrawTextIn({40, y + 72, 360, 64}, "/comics", 0, ui::Align::Left, ui_font::Size::Small);
    // A bookmark (V cut) and a folder with a slanted tab.
    const ui::Point mark[5] = {{470, y}, {510, y}, {510, y + 64}, {490, y + 50}, {470, y + 64}};
    c.FillPolygon(mark, 5, 0);
    const ui::Point tab[4] = {{540, y + 20}, {580, y + 20}, {592, y + 36}, {540, y + 36}};
    c.FillPolygon(tab, 4, 0);
    c.StrokeRoundRect({540, y + 34, 120, 90}, 6, 3, 0);
    c.FillTriangle({560, y + 140}, {600, y + 140}, {580, y + 156}, 0);
    y += 192;

    // Enlarged 5x: the corners and slants pixel by pixel.
    c.DrawText(16, y, "5 倍に拡大", 0, ui_font::Size::Large, ui_font::Weight::Bold);
    y += 44;
    Frame small;
    ui::Canvas& s = small.canvas;
    s.FillRoundRect({2, 2, 30, 20}, 8, 0);
    s.StrokeRoundRect({36, 2, 30, 20}, 8, 2, 0);
    s.FillCircle(70, 2, 20, 0);
    s.StrokeCircle(94, 2, 20, 2, 0);
    const ui::Point mark2[5] = {{2, 26}, {14, 26}, {14, 46}, {8, 41}, {2, 46}};
    s.FillPolygon(mark2, 5, 0);
    s.FillTriangle({20, 46}, {44, 26}, {44, 46}, 0);
    s.DrawMask(50, 26, ui::icons::kChevronRightW, ui::icons::kChevronRightH, ui::icons::kChevronRight, 0);
    constexpr int kScale = 5;
    for (int sy = 0; sy < 50; ++sy)
        for (int sx = 0; sx < 116; ++sx)
            c.FillRect({16 + sx * kScale, y + sy * kScale, kScale, kScale}, s.GetPixel(sx, sy));

    std::FILE* out = std::fopen(path, "wb");
    if (out == nullptr) {
        Check(false, "write the sheet");
        return;
    }
    std::fprintf(out, "P5\n%d %d\n255\n", kW, kH);
    for (int py = 0; py < kH; ++py)
        for (int px = 0; px < kW; ++px) std::fputc(c.GetPixel(px, py) * 17, out);
    std::fclose(out);
    std::printf("canvas_test: wrote %s\n", path);
}

} // namespace

int main(int argc, char** argv) {
    Tests();
    if (argc > 1) Sheet(argv[1]);
    std::printf("canvas_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
