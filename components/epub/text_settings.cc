#include "text_settings.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace epub {

namespace {

struct Margins {
    int top, side;
};
constexpr Margins kMargins[] = {{40, 28}, {64, 48}, {96, 72}};  // 狭い, 普通 (stage E2), 広い
constexpr int kRubyPercent[] = {0, 50, 60};                     // なし (not drawn, nor spaced for), 小, 大

// 文字の濃さ: ink c (0..255) -> c + c (255 - c) / 255, once or twice:
// the middle tones darker, paper and full ink as they are. Integers only.
struct DarkTables {
    uint8_t t[2][256];
    DarkTables() {
        for (int c = 0; c < 256; ++c) {
            const int once = c + c * (255 - c) / 255;
            t[0][c] = static_cast<uint8_t>(once);
            t[1][c] = static_cast<uint8_t>(once + once * (255 - once) / 255);
        }
    }
};
const DarkTables& Dark() {
    static const DarkTables tables;
    return tables;
}

}  // namespace


int TextSettings::ValueCount(TextField f) {
    switch (f) {
        case TextField::Weight: return 3;
        case TextField::Size: return static_cast<int>(sizeof(kSizes) / sizeof(kSizes[0]));
        case TextField::LineGap: return static_cast<int>(sizeof(kLineGaps) / sizeof(kLineGaps[0]));
        case TextField::Margin: return 3;
        case TextField::Mode: return 3;
        case TextField::Ruby: return 3;
        case TextField::Darkness: return 3;
        default: return 0;
    }
}

const char* TextSettings::FieldLabel(TextField f) {
    switch (f) {
        case TextField::Font: return "書体";
        case TextField::Weight: return "太さ";
        case TextField::Size: return "文字の大きさ";
        case TextField::LineGap: return "行間";
        case TextField::Margin: return "余白";
        case TextField::Mode: return "組み方";
        case TextField::Ruby: return "ルビ";
        case TextField::Darkness: return "文字の濃さ";
        default: return "";
    }
}

const char* TextSettings::ValueLabel(TextField f, uint8_t v) {
    static const char* const kWeight[] = {"細め", "標準", "太め"};
    static const char* const kSize[] = {"24", "28", "31", "34", "37", "40", "44", "48"};
    static const char* const kGap[] = {"150%", "160%", "175%", "190%", "200%"};
    static const char* const kMargin[] = {"狭い", "普通", "広い"};
    static const char* const kMode[] = {"本の指定", "縦書き", "横書き"};
    static const char* const kRuby[] = {"なし", "小", "大"};
    static const char* const kDark[] = {"標準", "濃いめ", "濃い"};
    const int n = ValueCount(f);
    if (v >= n) return "";
    switch (f) {
        case TextField::Weight: return kWeight[v];
        case TextField::Size: return kSize[v];
        case TextField::LineGap: return kGap[v];
        case TextField::Margin: return kMargin[v];
        case TextField::Mode: return kMode[v];
        case TextField::Ruby: return kRuby[v];
        case TextField::Darkness: return kDark[v];
        default: return "";
    }
}

uint8_t TextSettings::Get(TextField f) const {
    switch (f) {
        case TextField::Weight: return weight;
        case TextField::Size: return size;
        case TextField::LineGap: return line_gap;
        case TextField::Margin: return margin;
        case TextField::Mode: return mode;
        case TextField::Ruby: return ruby;
        case TextField::Darkness: return darkness;
        default: return 0;
    }
}

void TextSettings::Set(TextField f, uint8_t v) {
    const int n = ValueCount(f);
    if (n == 0) return;
    if (v >= n) v = static_cast<uint8_t>(n - 1);
    switch (f) {
        case TextField::Weight: weight = v; break;
        case TextField::Size: size = v; break;
        case TextField::LineGap: line_gap = v; break;
        case TextField::Margin: margin = v; break;
        case TextField::Mode: mode = v; break;
        case TextField::Ruby: ruby = v; break;
        case TextField::Darkness: darkness = v; break;
        default: break;
    }
}

bool TextSettings::NeedsLayout(TextField f) {
    // Darkness only changes how a page is drawn. Ruby is laid out too: a
    // ruby longer than its base spaces the base out by the ruby's size
    // (docs/epub-ja.md).
    return f != TextField::Darkness;
}

LayoutParams TextSettings::Params(int page_width, int page_height, bool book_vertical, StatusPlace place) const {
    LayoutParams p;
    p.page_width = page_width;
    p.page_height = page_height;
    const Margins& m = kMargins[std::min<int>(margin, 2)];
    p.margin_top = p.margin_bottom = m.top;
    // The status bar's band and a gap clear of the text: the text area moves
    // away from the bar, its length the same (狭い: 30 / 50 instead of 40 / 40).
    const int clear = kStatusBand + kStatusGap;
    if (place == StatusPlace::Bottom && p.margin_bottom < clear) {
        p.margin_top -= clear - p.margin_bottom;
        p.margin_bottom = clear;
    } else if (place == StatusPlace::Top && p.margin_top < clear) {
        p.margin_bottom -= clear - p.margin_top;
        p.margin_top = clear;
    }
    // A hanging 、。 below a column: out of the band. Its ink is in the upper
    // part of its em (the hanging test asks for half the em of room), so it
    // keeps a gap of its own above the band.
    p.hang_reserve = place == StatusPlace::Bottom ? kStatusBand : kStatusGap;
    p.margin_left = p.margin_right = m.side;
    p.font_size = kSizes[std::min<int>(size, ValueCount(TextField::Size) - 1)];
    p.line_pitch_percent = kLineGaps[std::min<int>(line_gap, ValueCount(TextField::LineGap) - 1)];
    p.ruby_percent = kRubyPercent[std::min<int>(ruby, 2)];
    p.vertical = mode == 0 ? book_vertical : mode == 1;
    return p;
}

const uint8_t* TextSettings::DarknessTable() const {
    if (darkness == 0) return nullptr;
    return Dark().t[darkness >= 2 ? 1 : 0];
}

bool TextSettings::Load(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    // Save() removes the file and then renames its ".tmp" into place (FAT
    // does not rename over a file). Cut between the two, only the ".tmp" is
    // left: taken when it is whole (it ends with "\n"), and moved into place.
    if (!f) {
        const std::string tmp = path + ".tmp";
        f = std::fopen(tmp.c_str(), "rb");
        if (!f) return false;
        const bool whole = std::fseek(f, -1, SEEK_END) == 0 && std::fgetc(f) == '\n';
        std::fclose(f);
        if (!whole) return false;
        const bool moved = std::rename(tmp.c_str(), path.c_str()) == 0;
        f = std::fopen(moved ? path.c_str() : tmp.c_str(), "rb");
        if (!f) return false;
    }
    char line[160];
    while (std::fgets(line, sizeof(line), f)) {
        char* nl = std::strpbrk(line, "\r\n");
        if (nl) *nl = '\0';
        char* eq = std::strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char* key = line;
        const char* value = eq + 1;
        const int n = std::atoi(value);
        const uint8_t v = static_cast<uint8_t>(std::max(0, std::min(255, n)));
        if (std::strcmp(key, "font") == 0) {
            if (*value) family = value;
        } else if (std::strcmp(key, "weight") == 0) {
            Set(TextField::Weight, v);
        } else if (std::strcmp(key, "size") == 0) {
            Set(TextField::Size, v);
        } else if (std::strcmp(key, "lineGap") == 0) {
            Set(TextField::LineGap, v);
        } else if (std::strcmp(key, "margin") == 0) {
            Set(TextField::Margin, v);
        } else if (std::strcmp(key, "mode") == 0) {
            Set(TextField::Mode, v);
        } else if (std::strcmp(key, "ruby") == 0) {
            Set(TextField::Ruby, v);
        } else if (std::strcmp(key, "darkness") == 0) {
            Set(TextField::Darkness, v);
        }
    }
    std::fclose(f);
    return true;
}

bool TextSettings::Save(const std::string& path) const {
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fprintf(f,
                                 "# EPUB text settings (index values; docs/epub-ja.md)\n"
                                 "font=%s\nweight=%d\nsize=%d\nlineGap=%d\nmargin=%d\nmode=%d\nruby=%d\ndarkness=%d\n",
                                 family.c_str(), weight, size, line_gap, margin, mode, ruby, darkness) > 0;
    if (std::fclose(f) != 0 || !ok) {
        std::remove(tmp.c_str());
        return false;
    }
    std::remove(path.c_str());
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

}  // namespace epub
