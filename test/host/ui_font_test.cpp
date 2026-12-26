// ui_font_test.exe: components/ui_font with the tables gen_ui_font.py makes
// (build.cmd generates them into build\ui_font\ from the firmware's sources).
// Checks the table layout, the sizes and weights, the per-glyph advances and
// ink boxes (LINE Seed JP is proportional), the characters filled from BIZ
// UDGothic, the large size's fallback to the small one, and TextWidth.
//
// ui_font_test.exe [large.txt [largeBold.txt]]: also checks that every
// character gen_ui_font.py listed is in that font.
#include "reading_settings.h"
#include "ui_font.h"
#include "ui_font_tables.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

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

void CheckEq(int got, int want, const char* what) {
    ++g_checks;
    if (got != want) {
        ++g_failures;
        std::printf("FAIL: %s: got %d, want %d\n", what, got, want);
    }
}

uint32_t Cp(const char* utf8) {
    uint32_t cp = 0;
    ui_font::NextCodepoint(utf8, &cp);
    return cp;
}

using ui_font::Size;
using ui_font::Weight;

void CheckTables(const ui_font_data::Font& f, Size size, Weight weight, const char* name) {
    size_t bytes = 0;
    int outside = 0;
    int wide = 0;
    for (int i = 0; i < f.count; ++i) {
        const uint32_t cp = f.codepoints[i];
        if (i > 0) Check(f.codepoints[i - 1] < cp, "codepoints sorted");
        const size_t glyph_bytes = static_cast<size_t>((f.width[i] + 3) / 4) * f.height[i];
        CheckEq(static_cast<int>(f.offsets[i]), static_cast<int>(bytes), "glyphs packed in order");
        bytes += glyph_bytes;
        Check(f.width[i] <= 2 * f.cell && f.height[i] <= 2 * f.cell, "glyph box within two lines");
        Check(f.top[i] >= -f.cell / 2 && f.top[i] + f.height[i] <= f.cell + f.cell / 2, "glyph near its line");
        if (f.height[i] > 0 && (f.top[i] < 0 || f.top[i] + f.height[i] > f.cell)) ++outside;
        if (f.width[i] > 0 && f.left[i] + f.width[i] > f.cell) ++wide;
        CheckEq(ui_font::Advance(cp, size, weight), f.advances[i], "Advance() matches the table");
        const ui_font::Glyph g = ui_font::Lookup(cp, size, weight);
        CheckEq(g.width, f.width[i], "Lookup() width");
        CheckEq(g.top, f.top[i], "Lookup() top");
    }
    std::printf("%s: %d glyphs, %dpx line, baseline %d, %zu bytes of glyph bits, %d reach outside the line, "
                "%d wider than the line\n",
                name, f.count, f.cell, f.baseline, bytes, outside, wide);
}

// The ink of these characters fits inside the line (the point size was
// chosen for them).
void CheckCoreInk(Size size, Weight weight, const char* name) {
    for (const char* s : {"あ", "本", "棚", "g", "j", "y", "W", "0", "|", "（", "）"}) {
        const ui_font::Glyph g = ui_font::Lookup(Cp(s), size, weight);
        char what[96];
        std::snprintf(what, sizeof(what), "%s: ink of %s inside the line", name, s);
        Check(g.bits != nullptr && g.top >= 0 && g.top + g.height <= ui_font::Cell(size), what);
    }
}

} // namespace

int main(int argc, char** argv) {
    CheckEq(ui_font::Cell(Size::Large), 32, "large line");
    CheckEq(ui_font::Cell(Size::Small), 24, "small line");
    CheckEq(ui_font_data::kLargeBold.cell, 32, "bold line");
    CheckEq(ui_font_data::kLargeBold.baseline, ui_font_data::kLarge.baseline, "bold on the regular's baseline");

    CheckTables(ui_font_data::kLarge, Size::Large, Weight::Regular, "large");
    CheckTables(ui_font_data::kLargeBold, Size::Large, Weight::Bold, "largeBold");
    CheckTables(ui_font_data::kSmall, Size::Small, Weight::Regular, "small");
    CheckCoreInk(Size::Large, Weight::Regular, "large");
    CheckCoreInk(Size::Large, Weight::Bold, "largeBold");
    CheckCoreInk(Size::Small, Weight::Regular, "small");

    // Proportional Latin letters; kana and kanji one em wide.
    Check(ui_font::Advance('i', Size::Large) < ui_font::Advance('W', Size::Large), "i narrower than W");
    CheckEq(ui_font::Advance(Cp("あ"), Size::Large), ui_font::Advance(Cp("本"), Size::Large), "kana = kanji");
    Check(ui_font::Advance(Cp("本"), Size::Large) <= 32, "kanji within the line");
    Check(ui_font::Advance(Cp("本"), Size::Small) <= 24, "small kanji within the line");
    Check(ui_font::Advance('0', Size::Large) > 32 / 2, "digits wider than BIZ UDGothic's half cell");
    // Bold: the same characters, same em; the strokes, not the size, differ.
    CheckEq(ui_font::Advance(Cp("本"), Size::Large, Weight::Bold), ui_font::Advance(Cp("本"), Size::Large),
            "bold kanji advance");
    CheckEq(ui_font_data::kLargeBold.count, ui_font_data::kLarge.count, "bold has the large set");
    // Small has no bold: Weight::Bold falls back to regular.
    CheckEq(ui_font::TextWidth("本棚 123", Size::Small, Weight::Bold), ui_font::TextWidth("本棚 123", Size::Small),
            "no small bold");

    // TextWidth is the sum of advances; a newline adds nothing.
    {
        int sum = 0;
        for (const char* s = "ComInkOS 100%"; *s; ++s) sum += ui_font::Advance(static_cast<uint8_t>(*s), Size::Large);
        CheckEq(ui_font::TextWidth("ComInkOS 100%", Size::Large), sum, "TextWidth sums advances");
        CheckEq(ui_font::TextWidth("a\nb", Size::Large),
                ui_font::Advance('a', Size::Large) + ui_font::Advance('b', Size::Large), "newline has no width");
    }

    // The quality panel's values (main/ui/quality_panel.cc): a tile is 126 px
    // wide, and the five chips of 見開き分割 (with 横表示) are as
    // wide in one row, each keeping 10 px from its edges.
    {
        using reading_settings::Field;
        const Field split = Field::ImageSplit;
        for (int v = 0; v < reading_settings::ValueCount(split); ++v) {
            const char* label = reading_settings::ValueLabel(split, static_cast<uint8_t>(v));
            const int w = ui_font::TextWidth(label, Size::Small);
            std::printf("split value %d %s: %d px\n", v, label, w);
            Check(w + 2 * 10 <= 126, "見開き分割 value fits a tile / chip");
        }
        Check(ui_font::TextWidth(reading_settings::FieldLabel(split), Size::Small) <= 126, "見開き分割 label fits a tile");
    }

    // Characters LINE Seed JP lacks come from BIZ UDGothic.
    for (const char* s : {"▶", "◀"}) {
        Check(ui_font::HasGlyph(Cp(s), Size::Large), "shape filled from BIZ UDGothic (large)");
        Check(ui_font::HasGlyph(Cp(s), Size::Small), "shape filled from BIZ UDGothic (small)");
    }

    // Fixed UI text is in the large size; a kanji no source uses is not.
    Check(ui_font::HasGlyph(Cp("棚"), Size::Large), "棚 (本棚) in large");
    Check(ui_font::HasGlyph(Cp("棚"), Size::Large, Weight::Bold), "棚 (本棚) in large bold");
    Check(ui_font::HasGlyph(Cp("←"), Size::Large), "← in large");
    Check(ui_font::HasGlyph(Cp("…"), Size::Large), "… in large");
    Check(!ui_font::HasGlyph(Cp("鬱"), Size::Large), "鬱 not in large");
    Check(ui_font::HasGlyph(Cp("鬱"), Size::Small), "鬱 in small (JIS level 2)");
    Check(ui_font::HasGlyph(Cp("亜"), Size::Small), "亜 in small (JIS level 1)");

    // Fallback: the small glyph, on the large baseline.
    for (Weight weight : {Weight::Regular, Weight::Bold}) {
        const ui_font::Glyph g = ui_font::Lookup(Cp("鬱"), Size::Large, weight);
        const ui_font::Glyph s = ui_font::Lookup(Cp("鬱"), Size::Small);
        Check(g.bits != nullptr && g.bits == s.bits, "fallback is the small glyph");
        CheckEq(g.top, s.top + ui_font_data::kLarge.baseline - ui_font_data::kSmall.baseline,
                "fallback on the large baseline");
        Check(g.top >= 0 && g.top + g.height <= 32, "fallback inside the large line");
        CheckEq(g.advance, s.advance, "fallback advance");
        CheckEq(ui_font::Advance(Cp("鬱"), Size::Large, weight), s.advance, "fallback Advance()");
    }
    {
        const ui_font::Glyph g = ui_font::Lookup(Cp("鬱"), Size::Small);
        int ink = 0;
        for (int y = 0; y < g.height; ++y)
            for (int x = 0; x < g.width; ++x) ink += g.Coverage(x, y);
        Check(ink > 0, "glyph has ink");
    }

    // In neither font: nothing drawn, half a line (Latin range) or a line.
    {
        const ui_font::Glyph g = ui_font::Lookup(0xFFA1, Size::Small); // half-width Hangul
        Check(g.bits == nullptr, "missing glyph draws nothing");
        CheckEq(g.advance, 24, "missing glyph advance");
        CheckEq(ui_font::Advance(0x1F600, Size::Large), 32, "emoji advance");
        const ui_font::Glyph space = ui_font::Lookup(' ', Size::Large);
        Check(space.bits == nullptr && space.advance > 0, "space: no ink, an advance");
    }

    // Every character gen_ui_font.py listed is there.
    const Weight weights[] = {Weight::Regular, Weight::Bold};
    for (int a = 1; a < argc && a <= 2; ++a) {
        std::ifstream in(argv[a], std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        const std::string text = ss.str();
        Check(!text.empty(), "character list read");
        uint32_t cp = 0;
        const char* s = text.c_str();
        int listed = 0;
        while ((s = ui_font::NextCodepoint(s, &cp)) != nullptr) {
            if (cp == '\n') continue;
            ++listed;
            Check(ui_font::HasGlyph(cp, Size::Large, weights[a - 1]), "listed character present");
        }
        std::printf("%s: %d listed non-ASCII characters present\n", argv[a], listed);
    }

    std::printf("ui_font_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
