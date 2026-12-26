#include "layout.h"

#include "utf8.h"

namespace epub {

namespace {

// `s` cut to 255 bytes at most, at a character's start.
size_t Fit255(const std::string& s) {
    if (s.size() <= 255) return s.size();
    size_t n = 255;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return n;
}

}  // namespace

void Page::AddLine(const LineOut& line, int block_pos) {
    Line l;
    l.first_word = static_cast<uint32_t>(words.size());
    l.first_ruby = static_cast<uint32_t>(rubies.size());
    l.word_count = static_cast<uint16_t>(line.words.size());
    l.ruby_count = static_cast<uint16_t>(line.rubies.size());
    l.block_pos = static_cast<int16_t>(block_pos);
    l.inline_start = static_cast<int16_t>(line.inline_start);
    l.em = line.em;
    l.thickness = line.thickness;
    l.heading = line.heading;
    for (const WordOut& w : line.words) {
        const size_t len = Fit255(w.text);
        PlacedWord p;
        p.text = static_cast<uint16_t>(text.size());
        p.len = static_cast<uint8_t>(len);
        const uint8_t low = w.image ? static_cast<uint8_t>(w.image_chars & 3) : static_cast<uint8_t>(w.behavior);
        p.flags = static_cast<uint8_t>((w.bold ? PlacedWord::kBold : 0) | (low << 1) |
                                       (static_cast<uint8_t>(w.emphasis) << 3) |
                                       (static_cast<uint8_t>(w.script) << 5) | (w.image ? PlacedWord::kImage : 0));
        p.pos = w.pos;
        p.size = w.size;
        text.append(w.text, 0, len);
        words.push_back(p);
    }
    for (const RubyOut& r : line.rubies) {
        const size_t len = Fit255(r.text);
        PlacedRuby p;
        p.text = static_cast<uint16_t>(text.size());
        p.len = static_cast<uint8_t>(len);
        p.pos = r.pos;
        p.size = r.size;
        text.append(r.text, 0, len);
        rubies.push_back(p);
    }
    lines.push_back(l);
}

void Page::Shrink() {
    lines.shrink_to_fit();
    words.shrink_to_fit();
    rubies.shrink_to_fit();
    text.shrink_to_fit();
}

size_t Page::Bytes() const {
    return sizeof(Page) + lines.capacity() * sizeof(Line) + words.capacity() * sizeof(PlacedWord) +
           rubies.capacity() * sizeof(PlacedRuby) + (text.capacity() > 15 ? text.capacity() + 1 : 0) +
           (image.capacity() > 15 ? image.capacity() + 1 : 0);
}

int Page::Chars(const PlacedWord& w) const {
    return w.Image() ? w.ImageChars() : Utf8Count(Text(w));
}

int Page::EndChar() const {
    int n = first_char;
    for (const PlacedWord& w : words) n += Chars(w);
    return n;
}

int WordChars(const WordOut& w) {
    return w.image ? w.image_chars : Utf8Count(w.text);
}

}  // namespace epub
