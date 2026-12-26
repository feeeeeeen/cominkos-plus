/**
 * @file text_settings.h
 * @brief The text settings of the EPUB reader (stage E3,
 *        docs/epub-ja.md): one set for every book, kept
 *        on the card as "key=value" lines.
 *
 * Fields and values (default *):
 *   書体     a family from the card's /fonts/ (font_catalog.h; * Noto Sans JP)
 *   太さ     細め / *標準 / 太め (Light / Regular / Medium, as the family has them)
 *   文字の大きさ 24 / 28 / 31 / *34 / 37 / 40 / 44 / 48 px
 *   行間     150 / 160 / *175 / 190 / 200 %
 *   余白     狭い / *普通 / 広い
 *   組み方   *本の指定 / 縦書き / 横書き
 *   ルビ     なし / *小 (50%) / 大 (60%)
 *   文字の濃さ *標準 / 濃いめ / 濃い
 * The defaults give the pages of stage E2 (34 px, 175 %, margins 64 / 48,
 * ruby 50 %).
 */
#pragma once

#include <cstdint>
#include <string>

#include "layout.h"

namespace epub {

enum class TextField : uint8_t { Font, Weight, Size, LineGap, Margin, Mode, Ruby, Darkness, Count };
constexpr int kTextFieldCount = static_cast<int>(TextField::Count);

struct TextSettings {
    std::string family = "NotoSansJP";  // FontFamily::name (font_catalog.h)
    uint8_t weight = 1;    // 0 細め, 1 標準, 2 太め
    uint8_t size = 3;      // index in kSizes
    uint8_t line_gap = 2;  // index in kLineGaps
    uint8_t margin = 1;    // 0 狭い, 1 普通, 2 広い
    uint8_t mode = 0;      // 0 本の指定, 1 縦書き, 2 横書き
    uint8_t ruby = 1;      // 0 なし, 1 小, 2 大
    uint8_t darkness = 0;  // 0 標準, 1 濃いめ, 2 濃い

    static constexpr int kSizes[] = {24, 28, 31, 34, 37, 40, 44, 48};
    static constexpr int kLineGaps[] = {150, 160, 175, 190, 200};

    bool operator==(const TextSettings& o) const {
        return family == o.family && weight == o.weight && size == o.size && line_gap == o.line_gap &&
               margin == o.margin && mode == o.mode && ruby == o.ruby && darkness == o.darkness;
    }
    bool operator!=(const TextSettings& o) const { return !(*this == o); }

    /** @brief Values of a field other than the font (its count comes from the catalog). */
    static int ValueCount(TextField f);
    static const char* FieldLabel(TextField f);
    /** @brief A value's label (not for TextField::Font). */
    static const char* ValueLabel(TextField f, uint8_t v);
    uint8_t Get(TextField f) const;  // not for TextField::Font
    void Set(TextField f, uint8_t v);  // clamped; not for TextField::Font

    /** @brief Whether a change of `f` needs the chapter laid out again (else only drawn again). */
    static bool NeedsLayout(TextField f);

    /** @brief Where the reader's status bar is: its band is kept free of text. */
    enum class StatusPlace : uint8_t { Bottom, Top, None };
    /** @brief The status bar's tallest band (text line 32 px, the thickest progress bar 12 px). */
    static constexpr int kStatusBand = 44;
    /** @brief White kept between the text (its line ends, a hanging 、。) and that band. */
    static constexpr int kStatusGap = 6;

    /**
     * @brief The layout for these settings (screen size and margins, font
     *        size, line pitch, ruby size, direction); `book_vertical` is
     *        the book's own direction (mode 本の指定). The margin on the
     *        status bar's side is at least kStatusBand + kStatusGap: a
     *        smaller one (余白 狭い) takes the difference from the other
     *        side, so the line length (characters a column) stays.
     */
    LayoutParams Params(int page_width, int page_height, bool book_vertical,
                        StatusPlace place = StatusPlace::Bottom) const;
    /** @brief Draw ruby at all. */
    bool RubyShown() const { return ruby != 0; }
    /**
     * @brief The coverage table for 文字の濃さ (glyph ink 0..255 -> drawn);
     *        nullptr for 標準 (drawn as it is).
     */
    const uint8_t* DarknessTable() const;

    /** @brief Read the file; missing or bad lines keep the defaults. False when there is no file. */
    bool Load(const std::string& path);
    bool Save(const std::string& path) const;
};

}  // namespace epub
