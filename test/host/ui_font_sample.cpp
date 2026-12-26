// ui_font_sample.exe OUT.pgm: the UI font as the firmware draws it (main/ui/
// canvas.cc on a 16-level frame), to look at before writing to the device.
// Main UI words, digits and book titles in large, large bold and small, each
// line on a light band that marks the line box (LineHeight), with a grey
// tick at the baseline.
#include "canvas.h"
#include "ui_font.h"
#include "ui_font_tables.h"

#include <cstdio>
#include <vector>

namespace {

constexpr int kW = 684;   // portrait width of the panel
constexpr int kH = 1216;  // portrait height

struct Line {
    const char* text;
    ui_font::Size size;
    ui_font::Weight weight;
};

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: ui_font_sample OUT.pgm\n");
        return 2;
    }
    // Native landscape frame, 4 bpp (ui::Canvas: portrait width = native height).
    std::vector<uint8_t> frame(static_cast<size_t>(kH) / 2 * kW);
    ui::Canvas canvas(frame.data(), kH, kW);
    canvas.Fill(15);

    using S = ui_font::Size;
    using W = ui_font::Weight;
    const Line lines[] = {
        {"本棚　設定　画質の共通設定", S::Large, W::Bold},
        {"本棚　設定　画質の共通設定", S::Large, W::Regular},
        {"本棚　設定　画質の共通設定", S::Small, W::Regular},
        {"← 設定　フロントライト　充電中 100%", S::Large, W::Bold},
        {"← 設定　フロントライト　充電中 100%", S::Large, W::Regular},
        {"0123456789  12 / 345  1/3  --%", S::Large, W::Bold},
        {"0123456789  12 / 345  1/3  --%", S::Large, W::Regular},
        {"0123456789  12 / 345  1/3  --%", S::Small, W::Regular},
        {"ComInkOS Plus  GC16  JPEG展開  Lanczos", S::Large, W::Regular},
        {"自動レベル　全体の濃さ　余白カット", S::Large, W::Regular},
        {"このページは表示できません", S::Large, W::Regular},
        {"▶ ◀ ● ○ ■ □ × ＞ …", S::Large, W::Regular},
        {"[作者名] 鋼の錬金術師 第12巻 (完)", S::Small, W::Regular},
        {"ワンダーランドの冒険 Vol.3 - Ägypten", S::Small, W::Regular},
        {"gjpqy Wij ÅÉÎ ¿¡ 鬱 驫", S::Small, W::Regular},
        {"gjpqy Wij ÅÉÎ 鬱（大に無い字は小）", S::Large, W::Regular},
    };
    int y = 16;
    for (const Line& line : lines) {
        const int h = ui_font::LineHeight(line.size);
        const int baseline = (line.size == S::Small ? ui_font_data::kSmall : ui_font_data::kLarge).baseline;
        canvas.FillRect({0, y, kW, h}, 14);
        canvas.FillRect({0, y + baseline, 6, 1}, 8);
        canvas.DrawText(12, y, line.text, 0, line.size, line.weight);
        y += h + 14;
    }
    // A wrapped title in the small size, as on a shelf tile without a cover.
    canvas.StrokeRect({12, y, 200, 280}, 2, 0);
    canvas.DrawTextWrapped({22, y + 10, 180, 260}, "とても長い題名の本の例 第1巻 〜はじまりの物語〜 特装版", 0,
                           S::Small);
    canvas.StrokeRect({230, y, 200, 280}, 2, 0);
    canvas.DrawTextWrapped({240, y + 10, 180, 260}, "Long English Title Example Volume 12", 0, S::Small);

    std::FILE* f = std::fopen(argv[1], "wb");
    if (f == nullptr) return 1;
    std::fprintf(f, "P5\n%d %d\n255\n", kW, kH);
    for (int py = 0; py < kH; ++py) {
        for (int px = 0; px < kW; ++px) std::fputc(canvas.GetPixel(px, py) * 17, f);
    }
    std::fclose(f);
    std::printf("ui_font_sample: wrote %s (%dx%d)\n", argv[1], kW, kH);
    return 0;
}
