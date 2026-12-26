#include "text_font.h"

#include "utf8.h"

namespace epub {

int32_t TextAdvance26_6(TextFont& font, const char* utf8, size_t bytes) {
    const auto* p = reinterpret_cast<const unsigned char*>(utf8);
    const auto* end = p + bytes;
    int32_t sum = 0;
    uint32_t prev = 0;
    while (p < end && *p) {
        const uint32_t cp = Utf8Next(&p);
        const uint32_t g = font.GlyphIndex(cp);
        if (prev != 0 && g != 0) sum += font.Kerning(prev, g);
        sum += font.Advance(g);
        prev = g;
    }
    return sum;
}

int TextAdvance(TextFont& font, std::string_view utf8) {
    return (TextAdvance26_6(font, utf8.data(), utf8.size()) + 32) >> 6;
}

}  // namespace epub
