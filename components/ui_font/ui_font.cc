/**
 * @file ui_font.cc
 * @brief Glyph lookup over the generated tables (ui_font_large.cc,
 *        ui_font_largeBold.cc, ui_font_small.cc; layout in ui_font_tables.h).
 */

#include "ui_font.h"

#include "ui_font_tables.h"

#include "esp_log.h"

#include <algorithm>
#include <atomic>

namespace ui_font {

namespace {

constexpr const char* kTag = "ui_font";

const ui_font_data::Font& FontOf(Size size, Weight weight) {
    if (size == Size::Small) return ui_font_data::kSmall; // no small bold
    return weight == Weight::Bold ? ui_font_data::kLargeBold : ui_font_data::kLarge;
}

// Index of `cp` in the font's sorted codepoint table, or -1.
int Find(const ui_font_data::Font& font, uint32_t cp) {
    if (cp > 0xFFFF) return -1;
    const uint16_t* begin = font.codepoints;
    const uint16_t* end = begin + font.count;
    const uint16_t* it = std::lower_bound(begin, end, static_cast<uint16_t>(cp));
    return (it != end && *it == cp) ? static_cast<int>(it - begin) : -1;
}

Glyph Make(const ui_font_data::Font& font, int index, int dy) {
    Glyph g;
    g.width = font.width[index];
    g.height = font.height[index];
    g.bits = g.width > 0 && g.height > 0 ? font.glyphs + font.offsets[index] : nullptr;
    g.left = font.left[index];
    g.top = font.top[index] + dy;
    g.advance = font.advances[index];
    return g;
}

// Characters already logged as drawn from the small size. A few slots are
// enough: each one is a string literal the build did not collect.
constexpr int kLoggedSlots = 32;
std::atomic<uint32_t> g_logged[kLoggedSlots];
std::atomic<int> g_logged_count{0};

}  // namespace

int LargeFallbackCount() {
    return g_logged_count.load(std::memory_order_relaxed);
}

namespace {

void LogFallbackOnce(uint32_t cp) {
    const int count = std::min(g_logged_count.load(std::memory_order_relaxed), kLoggedSlots);
    for (int i = 0; i < count; ++i) {
        if (g_logged[i].load(std::memory_order_relaxed) == cp) return;
    }
    const int slot = g_logged_count.fetch_add(1, std::memory_order_relaxed);
    if (slot < kLoggedSlots) {
        g_logged[slot].store(cp, std::memory_order_relaxed);
        ESP_LOGW(kTag, "U+%04X not in the large font: drawn from the small one", static_cast<unsigned>(cp));
    } else if (slot == kLoggedSlots) {
        ESP_LOGW(kTag, "more characters not in the large font (not logged)");
    }
}

// Advance of a character no font has: half a line in the ASCII and Latin-1
// range, a whole line otherwise.
int MissingAdvance(uint32_t cp, const ui_font_data::Font& font) {
    return cp < 0x0100 ? font.cell / 2 : font.cell;
}

} // namespace

int Cell(Size size) {
    return FontOf(size, Weight::Regular).cell;
}

Glyph Lookup(uint32_t cp, Size size, Weight weight) {
    const ui_font_data::Font& font = FontOf(size, weight);
    int index = Find(font, cp);
    if (index >= 0) return Make(font, index, 0);
    if (size == Size::Large) {
        const ui_font_data::Font& small = ui_font_data::kSmall;
        index = Find(small, cp);
        if (index >= 0) {
            LogFallbackOnce(cp);
            return Make(small, index, font.baseline - small.baseline);
        }
    }
    Glyph none;
    none.advance = MissingAdvance(cp, font);
    return none;
}

int Advance(uint32_t cp, Size size, Weight weight) {
    const ui_font_data::Font& font = FontOf(size, weight);
    const int index = Find(font, cp);
    if (index >= 0) return font.advances[index];
    if (size == Size::Large) {
        const int small = Find(ui_font_data::kSmall, cp);
        if (small >= 0) return ui_font_data::kSmall.advances[small];
    }
    return MissingAdvance(cp, font);
}

bool HasGlyph(uint32_t cp, Size size, Weight weight) {
    return Find(FontOf(size, weight), cp) >= 0;
}

const char* NextCodepoint(const char* s, uint32_t* cp) {
    const auto* p = reinterpret_cast<const unsigned char*>(s);
    if (p == nullptr || *p == 0) return nullptr;
    uint32_t c = *p++;
    int extra = 0;
    if (c >= 0xF0) {
        c &= 0x07;
        extra = 3;
    } else if (c >= 0xE0) {
        c &= 0x0F;
        extra = 2;
    } else if (c >= 0xC0) {
        c &= 0x1F;
        extra = 1;
    } else if (c >= 0x80) {
        c = 0xFFFD; // stray continuation byte
    }
    for (int i = 0; i < extra; ++i) {
        if ((*p & 0xC0) != 0x80) {
            c = 0xFFFD; // truncated sequence; do not consume the next character
            break;
        }
        c = (c << 6) | (*p++ & 0x3F);
    }
    *cp = c;
    return reinterpret_cast<const char*>(p);
}

int TextWidth(const char* utf8, Size size, Weight weight) {
    int width = 0;
    uint32_t cp = 0;
    const char* s = utf8;
    while ((s = NextCodepoint(s, &cp)) != nullptr) {
        if (cp != '\n') width += Advance(cp, size, weight);
    }
    return width;
}

} // namespace ui_font
