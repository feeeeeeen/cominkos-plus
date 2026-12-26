/**
 * @file quality_panel.h
 * @brief Image quality panel: a bottom sheet over the page.
 *
 * Port of ComInkOS src/components/QualityPanel to the 684 x 1216 touch
 * screen, kept small (docs/ui-ja.md): a header row with
 * the title, whose values these are, the two book buttons and the close
 * mark; then the fields as tiles in two rows (name above, value below); a
 * tile turns the tiles into chips of its values in the same space, the
 * current one filled; picking one applies it at once.
 *
 * With a book open, picks are the book's own settings (it then holds every
 * field); the header buttons put the book back on the common settings or
 * make the book's values the common ones (the default of every book).
 *
 * The panel only lays itself out and draws into a canvas; the caller
 * decides how to update the panel (see app_main).
 */

#pragma once

#include <cstdint>

#include "canvas.h"
#include "reading_settings.h"

namespace ui {

class QualityPanel {
public:
    enum class Action : uint8_t {
        None,         // nothing happened
        Redraw,       // panel state changed (list opened / closed): redraw the panel
        Close,        // panel closed: show the page again
        ValueChanged, // a value was picked (see ChangedField()): apply it, redraw
        Reset,        // "共通設定に戻す": drop this book's own values, apply, redraw
        ApplyCommon,  // "共通設定に適用": the book's values become the common ones, redraw
    };

    struct Options {
        bool per_book = false; // a book is open: picks are its own; the footer buttons
    };

    void Open(const Options& options);
    void Close() { open_ = false; }
    bool IsOpen() const { return open_; }

    /** @brief A tap at portrait (x, y). Taps outside the sheet close it. */
    Action HandleTap(int x, int y);

    reading_settings::Field ChangedField() const { return changed_; }
    uint8_t ChangedValue() const { return changed_value_; }

    /** @brief Whether picks are the book's own settings (else the common ones). */
    bool BookScope() const { return options_.per_book; }

    /** @brief The book's values were just made the common ones (the button says so). */
    void NoteApplied() { applied_ = true; }

    /** @brief The sheet's rectangle (the area to update on the panel). */
    Rect SheetRect() const;

    void Draw(Canvas& canvas) const;

private:
    enum class ItemKind : uint8_t { Close, Back, Tile, Value, Reset, ApplyCommon };
    struct Item {
        ItemKind kind;
        reading_settings::Field field;
        uint8_t value;
        Rect rect;
    };
    static constexpr int kMaxItems = 16; // close, back or 2 buttons, 9 tiles or up to 7 values
    struct Layout {
        Rect sheet;
        Rect header;
        Item items[kMaxItems];
        int item_count = 0;
    };

    friend struct QualityPanelTest; // test/host/reader_ui_sample.cpp

    void BuildLayout(Layout& layout) const;

    Options options_;
    bool open_ = false;
    bool list_mode_ = false;
    bool applied_ = false; // "共通設定に適用" done; cleared by the next tap
    reading_settings::Field list_field_ = reading_settings::Field::ImageTrim;
    reading_settings::Field changed_ = reading_settings::Field::ImageTrim;
    uint8_t changed_value_ = 0;
};

} // namespace ui
