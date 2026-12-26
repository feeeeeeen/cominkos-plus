/**
 * @file text_panel.h
 * @brief The EPUB reader's text settings panel (
 *        docs/epub-ja.md): a bottom sheet over the page,
 *        in the image quality panel's form (quality_panel.h): a header with
 *        the title and the close mark, the fields as tiles (4 x 2, name above,
 *        value below); a tile turns into chips of its values, the current
 *        one filled; a pick is applied at once (the page under it is laid
 *        out again and shown).
 *
 * The values come from epub::TextSettings; the fonts from the card
 * (FontFamily labels), the weights the chosen family has. One set for
 * every book.
 *
 * The 書体 chips are cut into pages when there are more than kFontFit
 * families (ListPages, popup_pages.h): kFontColumns x 2 chips a page, the
 * header holds the page turners (two arrows, "n/m"); opening the list shows
 * the page of the current family. Up to kFontFit families are laid out as
 * every other field's values (one row when they fit, else two).
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "canvas.h"
#include "text_settings.h"

namespace ui {

class TextPanel {
public:
    enum class Action : uint8_t {
        None,
        Redraw,   // the panel changed (chips opened or closed): redraw it
        Close,    // closed: show the page again
        Changed,  // a value picked (ChangedField(), ChangedValue()): apply it, redraw
    };

    struct Model {
        epub::TextSettings settings;
        std::vector<std::string> fonts;  // family labels, in the order of the font values
        int font = 0;                    // the current family's index (-1: not on the card)
        bool weights[3] = {false, true, false};  // 細め / 標準 / 太め the family has
    };

    void Open(const Model& model);
    void SetModel(const Model& model) { model_ = model; }
    void Close() { open_ = false; }
    bool IsOpen() const { return open_; }

    /** @brief A tap at portrait (x, y); outside the sheet closes it. */
    Action HandleTap(int x, int y);
    epub::TextField ChangedField() const { return changed_; }
    /** @brief The value picked (for TextField::Font: the index in Model::fonts). */
    uint8_t ChangedValue() const { return changed_value_; }

    Rect SheetRect() const;
    void Draw(Canvas& canvas) const;

    // The layout (public for the layout checks, test/host/epub_ui_test.cpp).
    enum class ItemKind : uint8_t { Close, Back, Tile, Value, Prev, Next };
    struct Item {
        ItemKind kind;
        epub::TextField field;
        uint8_t value;
        Rect rect;
    };
    static constexpr int kMaxItems = 16;
    /** @brief Families the panel can offer (the value is a uint8_t); the caller drops the rest. */
    static constexpr int kMaxFonts = 255;
    /** @brief Families shown without pages; with more, kFontFit - 1 a page. */
    static constexpr int kFontFit = 7;
    static constexpr int kFontColumns = 3;
    struct Layout {
        Rect sheet;
        Rect header;
        Item items[kMaxItems];
        int item_count = 0;
    };

private:
    friend struct TextPanelTest;  // test/host/epub_ui_test.cpp

    void BuildLayout(Layout& layout) const;
    void EnterList(epub::TextField f);
    int OfferedCount(epub::TextField f) const;
    int ValueCount(epub::TextField f) const;
    std::string ValueLabel(epub::TextField f, uint8_t v) const;
    uint8_t Current(epub::TextField f) const;
    bool Offered(epub::TextField f, uint8_t v) const;

    Model model_;
    bool open_ = false;
    bool list_mode_ = false;
    epub::TextField list_field_ = epub::TextField::Font;
    int font_page_ = 0;  // the 書体 list's page
    epub::TextField changed_ = epub::TextField::Font;
    uint8_t changed_value_ = 0;
};

}  // namespace ui
