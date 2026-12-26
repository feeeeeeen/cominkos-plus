// sleep_screen_sample: looks for the sleep and power-off screens
// (docs/ui-ja.md), drawn with the real ui::Canvas and
// UI fonts on 684 x 1216 screens, for the user to choose from.
//
//   sleep_screen_sample OUT_DIR [LIGHT_COVER.pgm DARK_COVER.pgm]
//
// The covers: 684 x 1216 8-bit PGMs (sleep_look_png.py makes them from
// image/sample/free/); a gray pattern when none is given. Writes, into OUT_DIR:
//   badge_<look>_<light|dark>_<sleep|off>.pgm  the mark over a cover
//   picture_<look>_<dark|light>_<center|top>_<sleep|off>.pgm  the picture screens
// and checks that every mark and line is on the screen, off the picture, and
// that a look's sleep and power-off marks have the same rectangle
// (ui::RelabelSleepBadge() swaps one for the other in place).

#include "canvas.h"
#include "logo_screen.h"
#include "sleep_badge.h"
#include "sleep_images.h"
#include "ui_font.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace {

constexpr int kW = 684;
constexpr int kH = 1216;
constexpr uint8_t kBlack = 0;
constexpr uint8_t kWhite = 15;
constexpr const char* kVersion = "1.0.0"; // esp_app_get_description()->version, as built now
int g_failures = 0;

void Check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

struct Frame {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(static_cast<size_t>(kH) / 2 * kW);
    ui::Canvas canvas{bytes.data(), kH, kW};
};

void WritePgm(const ui::Canvas& c, const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) {
        Check(false, "write " + path);
        return;
    }
    std::fprintf(f, "P5\n%d %d\n255\n", kW, kH);
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) std::fputc(c.GetPixel(x, y) * 17, f);
    std::fclose(f);
}

// ---- Covers ----------------------------------------------------------------

// A 684 x 1216 PGM in 16 levels (nearest), or empty.
std::vector<uint8_t> ReadCover(const char* path) {
    std::vector<uint8_t> levels;
    std::FILE* f = std::fopen(path, "rb");
    if (f == nullptr) return levels;
    int w = 0, h = 0, max = 0;
    if (std::fscanf(f, "P5 %d %d %d", &w, &h, &max) == 3 && w == kW && h == kH && max == 255) {
        std::fgetc(f); // the one white space after the header
        std::vector<uint8_t> gray(static_cast<size_t>(w) * h);
        if (std::fread(gray.data(), 1, gray.size(), f) == gray.size()) {
            levels.resize(gray.size());
            for (size_t i = 0; i < gray.size(); ++i) levels[i] = static_cast<uint8_t>((gray[i] + 8) / 17);
        }
    }
    std::fclose(f);
    return levels;
}

// A stand-in cover: diagonal gray stripes, light or dark.
std::vector<uint8_t> PatternCover(bool dark) {
    std::vector<uint8_t> levels(static_cast<size_t>(kW) * kH);
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const int band = ((x + y) / 48) % 4;
            levels[static_cast<size_t>(y) * kW + x] = static_cast<uint8_t>(dark ? 1 + band * 2 : 8 + band * 2);
        }
    return levels;
}

void DrawCover(ui::Canvas& c, const std::vector<uint8_t>& levels) {
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) c.SetPixel(x, y, levels[static_cast<size_t>(y) * kW + x]);
}

// ---- Symbols (1-bit masks, as main/ui/icons.h) -----------------------------

struct Mask {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> bits; // rows of (w + 7) / 8 bytes, leftmost pixel in the top bit
};

Mask MakeMask(int size, const std::function<bool(double, double)>& inside) {
    Mask m;
    m.w = m.h = size;
    const int row = (size + 7) / 8;
    m.bits.assign(static_cast<size_t>(row) * size, 0);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            // In units of the size: (0, 0) top-left .. (1, 1), sampled at the pixel's centre.
            if (inside((x + 0.5) / size, (y + 0.5) / size)) m.bits[y * row + x / 8] |= 0x80 >> (x % 8);
        }
    return m;
}

// A crescent moon, open to the upper right.
Mask MoonMask(int size) {
    return MakeMask(size, [](double x, double y) {
        const double r = 0.46;
        const bool in_disc = std::hypot(x - 0.5, y - 0.5) <= r;
        const bool in_bite = std::hypot(x - 0.70, y - 0.32) <= r * 0.80;
        return in_disc && !in_bite;
    });
}

// The power symbol: a ring open at the top, a bar down into it.
Mask PowerMask(int size) {
    return MakeMask(size, [](double x, double y) {
        const double cx = 0.5, cy = 0.54, outer = 0.44, stroke = 0.13;
        const double d = std::hypot(x - cx, y - cy);
        const double angle = std::atan2(x - cx, cy - y); // 0 straight up
        const bool ring = d <= outer && d >= outer - stroke && std::fabs(angle) > 0.70;
        const bool bar = std::fabs(x - cx) <= stroke / 2 && y >= 0.04 && y <= cy - 0.02;
        return ring || bar;
    });
}

void DrawSymbol(ui::Canvas& c, const Mask& m, int x, int y, uint8_t level) {
    c.DrawMask(x, y, m.w, m.h, m.bits.data(), level);
}

// ---- Marks over the cover --------------------------------------------------
//
// Chosen 2026-11-28 (docs/ui-ja.md): B over the cover,
// P2 for the picture screens. Those two are drawn here with the firmware's
// own parts (ui::DrawSleepBadge(), ui::DrawLogoScreen()); the others stay
// as they were drawn for the choice ("current" is the label before it, drawn
// here: its words are no longer in the firmware, so the large font may show
// them with the small one's glyphs).

enum class Look { Current, A1, A2, B, C, D };
const char* const kLookNames[] = {"current", "a1", "a2", "b", "c", "d"};
constexpr Look kLooks[] = {Look::Current, Look::A1, Look::A2, Look::B, Look::C, Look::D};

constexpr int kMargin = 28; // from the screen's edges (as the current label's bottom)
constexpr ui_font::Size kSmall = ui_font::Size::Small;

const char* Word(Look look, bool off) {
    switch (look) {
        case Look::Current: return off ? "電源オフ" : "スリープ中";
        case Look::C: return off ? "電源オフ" : "スリープ";
        default: return off ? "Power off" : "Sleep";
    }
}

// B, C: a small rounded label, symbol and word; sized by the wider word.
constexpr int kTagH = 44;
constexpr int kTagPad = 16;
constexpr int kTagSymbol = 24;
constexpr int kTagGap = 10;

int TagWidth(Look look) {
    const int words = std::max(ui_font::TextWidth(Word(look, false), kSmall), ui_font::TextWidth(Word(look, true), kSmall));
    return 2 * kTagPad + kTagSymbol + kTagGap + words;
}

// The mark's rectangle (the same for sleep and power off).
ui::Rect MarkRect(const ui::Canvas& c, Look look) {
    switch (look) {
        case Look::Current: {
            // The label before 2026-11-28: centred near the bottom, as wide as the sleep's word.
            const int w = ui_font::TextWidth("スリープ中", ui_font::Size::Large) + 56;
            return {(kW - w) / 2, kH - 28 - 60, w, 60};
        }
        case Look::A1: return {kW - kMargin - 56, kH - kMargin - 56, 56, 56};
        case Look::A2: return {(kW - 56) / 2, kH - kMargin - 56, 56, 56};
        case Look::B: return ui::SleepBadgeRect(c); // the firmware's
        case Look::C: {
            const int w = TagWidth(look);
            return {kW - kMargin - w, kH - kMargin - kTagH, w, kTagH};
        }
        case Look::D: return {0, kH - 40, kW, 40};
    }
    return {};
}

void DrawMark(ui::Canvas& c, Look look, bool off) {
    const ui::Rect r = MarkRect(c, look);
    switch (look) {
        case Look::Current:
            c.FillRoundRect(r, 14, kWhite);
            c.StrokeRoundRect(r, 14, 3, kBlack);
            c.DrawTextIn(r, Word(look, off), kBlack, ui::Align::Center);
            return;
        case Look::A1:
        case Look::A2: {
            c.FillCircle(r.x, r.y, r.w, kWhite);
            c.StrokeCircle(r.x, r.y, r.w, 3, kBlack);
            const Mask m = off ? PowerMask(30) : MoonMask(30);
            DrawSymbol(c, m, r.x + (r.w - m.w) / 2, r.y + (r.h - m.h) / 2, kBlack);
            return;
        }
        case Look::B:
            ui::DrawSleepBadgeIn(c, r, off ? ui::SleepMark::PowerOff : ui::SleepMark::Sleep); // the firmware's
            return;
        case Look::C: {
            c.FillRoundRect(r, 12, kWhite);
            c.StrokeRoundRect(r, 12, 3, kBlack);
            const Mask m = off ? PowerMask(kTagSymbol) : MoonMask(kTagSymbol);
            // Symbol and word centred together in the label.
            const int content = kTagSymbol + kTagGap + ui_font::TextWidth(Word(look, off), kSmall);
            const int x0 = r.x + (r.w - content) / 2;
            DrawSymbol(c, m, x0, r.y + (r.h - m.h) / 2, kBlack);
            c.DrawTextIn({x0 + kTagSymbol + kTagGap, r.y, r.w, r.h}, Word(look, off), kBlack, ui::Align::Left, kSmall);
            return;
        }
        case Look::D: {
            c.FillRect(r, kBlack);
            const Mask m = off ? PowerMask(22) : MoonMask(22);
            const int content = 22 + kTagGap + ui_font::TextWidth(Word(look, off), kSmall);
            const int x0 = (kW - content) / 2;
            DrawSymbol(c, m, x0, r.y + (r.h - m.h) / 2, kWhite);
            c.DrawTextIn({x0 + 22 + kTagGap, r.y, kW, r.h}, Word(look, off), kWhite, ui::Align::Left, kSmall);
            return;
        }
    }
}

bool OnScreen(const ui::Rect& r) {
    return r.x >= 0 && r.y >= 0 && r.x + r.w <= kW && r.y + r.h <= kH;
}

// ---- Picture screens -------------------------------------------------------

enum class PictureLook { P0, P1, P2, P3 };
const char* const kPictureNames[] = {"p0", "p1", "p2", "p3"};
constexpr PictureLook kPictureLooks[] = {PictureLook::P0, PictureLook::P1, PictureLook::P2, PictureLook::P3};
constexpr Look kP3Mark = Look::B; // P3's corner mark (A1 or B: B, which says what it is)

// The lines under the picture, as rectangles (for the checks), drawn when `c`.
struct Lines {
    std::vector<ui::Rect> rects;
};

Lines DrawPictureScreen(ui::Canvas* c, PictureLook look, bool dark, bool top, bool off) {
    const uint8_t ink = dark ? kWhite : kBlack;
    const uint8_t muted = dark ? 10 : 6;
    const uint8_t faint = dark ? 6 : 10;
    const int size = ui::kSleepImageSize;
    const int image_y = top ? 0 : (kH - size) / 2;
    // The lines go under the picture; with the picture at the top, in the
    // middle of the space below it.
    const int below = kH - (image_y + size);
    Lines lines;
    auto add = [&](const ui::Rect& r) { lines.rects.push_back(r); };
    if (c != nullptr) {
        c->Fill(dark ? kBlack : kWhite);
        const uint8_t* picture = off ? (dark ? ui::kPowerOffDark : ui::kPowerOffLight)
                                     : (dark ? ui::kSleepDark : ui::kSleepLight);
        c->DrawPacked((kW - size) / 2, image_y, size, size, picture);
    }
    switch (look) {
        case PictureLook::P0: {
            // As ShowLogoScreen() now: the name and the state, the version at the bottom.
            const int text_y = top ? image_y + size + (below - 112 - 96) / 2 : image_y + size + 24;
            const ui::Rect name{0, text_y, kW, 56}, state{0, text_y + 56, kW, 56}, version{0, kH - 96, kW, 56};
            add(name), add(state), add(version);
            if (c != nullptr) {
                c->DrawTextIn(name, "ComInkOS Plus", ink);
                c->DrawTextIn(state, off ? "電源を切りました" : "スリープ中", muted);
                c->DrawTextIn(version, kVersion, muted);
            }
            break;
        }
        case PictureLook::P1: {
            const int text_y = top ? image_y + size + (below - 56) / 2 : image_y + size + 40;
            const ui::Rect name{0, text_y, kW, 56}, version{0, kH - 72, kW, 32};
            add(name), add(version);
            if (c != nullptr) {
                c->DrawTextIn(name, "ComInkOS Plus", ink);
                c->DrawTextIn(version, kVersion, faint, ui::Align::Center, kSmall);
            }
            break;
        }
        case PictureLook::P2: {
            if (!top) {
                // The firmware's (ShowLogoScreen()); "top" stays drawn here.
                const ui::SleepMark mark = off ? ui::SleepMark::PowerOff : ui::SleepMark::Sleep;
                Frame probe;
                const ui::LogoLayout l = ui::LogoScreenLayout(probe.canvas, mark);
                add(l.state), add(l.name);
                if (c != nullptr) ui::DrawLogoScreen(*c, mark, dark, kVersion);
                break;
            }
            const int block = 40 + 12 + 32; // the state line, a gap, the name and version line
            const int text_y = top ? image_y + size + (below - block) / 2 : image_y + size + 40;
            const char* word = off ? "Power off" : "Sleep";
            const int content = 26 + kTagGap + ui_font::TextWidth(word, kSmall);
            const int x0 = (kW - content) / 2;
            const ui::Rect state{x0, text_y, content, 40}, name{0, text_y + 52, kW, 32};
            add(state), add(name);
            if (c != nullptr) {
                const Mask m = off ? PowerMask(26) : MoonMask(26);
                DrawSymbol(*c, m, x0, text_y + (40 - m.h) / 2, ink);
                c->DrawTextIn({x0 + 26 + kTagGap, text_y, kW, 40}, word, ink, ui::Align::Left, kSmall);
                const std::string line = std::string("ComInkOS Plus  ") + kVersion;
                c->DrawTextIn(name, line.c_str(), muted, ui::Align::Center, kSmall);
            }
            break;
        }
        case PictureLook::P3: {
            if (c != nullptr) {
                const ui::Rect r = MarkRect(*c, kP3Mark);
                add(r);
                DrawMark(*c, kP3Mark, off);
            } else {
                Frame f;
                add(MarkRect(f.canvas, kP3Mark));
            }
            break;
        }
    }
    return lines;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2 && argc != 4) {
        std::fprintf(stderr, "usage: sleep_screen_sample OUT_DIR [LIGHT_COVER.pgm DARK_COVER.pgm]\n");
        return 2;
    }
    const std::string out = std::string(argv[1]) + "/";
    std::vector<uint8_t> covers[2];
    for (int dark = 0; dark < 2; ++dark) {
        if (argc == 4) covers[dark] = ReadCover(argv[2 + dark]);
        if (covers[dark].empty()) {
            std::printf("     %s cover: the gray pattern\n", dark ? "dark" : "light");
            covers[dark] = PatternCover(dark != 0);
        }
    }

    // ---- Marks over the covers.
    int written = 0;
    for (Look look : kLooks) {
        const char* name = kLookNames[static_cast<int>(look)];
        Frame probe;
        const ui::Rect r = MarkRect(probe.canvas, look);
        Check(OnScreen(r), std::string(name) + ": the mark is on the screen");
        if (look == Look::B || look == Look::C || look == Look::D) {
            // Both words fit the one rectangle (the wider one sets it).
            for (int off = 0; off < 2; ++off) {
                const int symbol = look == Look::D ? 22 : kTagSymbol;
                const int content = symbol + kTagGap + ui_font::TextWidth(Word(look, off != 0), kSmall);
                Check(content <= r.w - (look == Look::D ? 0 : 2 * kTagPad),
                      std::string(name) + (off ? ": power off" : ": sleep") + " fits the shared rectangle");
            }
        }
        for (int dark = 0; dark < 2; ++dark) {
            for (int off = 0; off < 2; ++off) {
                Frame f;
                DrawCover(f.canvas, covers[dark]);
                DrawMark(f.canvas, look, off != 0);
                WritePgm(f.canvas, out + "badge_" + name + (dark ? "_dark" : "_light") + (off ? "_off" : "_sleep") +
                                       ".pgm");
                ++written;
            }
        }
    }

    // ---- Picture screens.
    const int size = ui::kSleepImageSize;
    Check(size == kW, "the pictures are the screen's width (684)");
    for (PictureLook look : kPictureLooks) {
        const char* name = kPictureNames[static_cast<int>(look)];
        for (int top = 0; top < 2; ++top) {
            const int image_y = top ? 0 : (kH - size) / 2;
            const Lines lines = DrawPictureScreen(nullptr, look, false, top != 0, false);
            bool on = true, clear = true;
            for (const ui::Rect& r : lines.rects) {
                on = on && OnScreen(r);
                clear = clear && (r.y >= image_y + size || r.y + r.h <= image_y);
            }
            const std::string where = std::string(name) + (top ? " top" : " centre");
            Check(on, where + ": every line on the screen");
            Check(clear, where + ": no line over the picture");
            for (size_t i = 0; i + 1 < lines.rects.size(); ++i) {
                Check(lines.rects[i].y + lines.rects[i].h <= lines.rects[i + 1].y,
                      where + ": the lines do not overlap");
            }
            for (int dark = 0; dark < 2; ++dark) {
                for (int off = 0; off < 2; ++off) {
                    Frame f;
                    DrawPictureScreen(&f.canvas, look, dark != 0, top != 0, off != 0);
                    WritePgm(f.canvas, out + "picture_" + name + (dark ? "_dark" : "_light") +
                                           (top ? "_top" : "_center") + (off ? "_off" : "_sleep") + ".pgm");
                    ++written;
                }
            }
        }
    }
    std::printf("     %d screens written to %s\n", written, argv[1]);
    std::printf(g_failures == 0 ? "ALL OK\n" : "%d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
