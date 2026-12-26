/**
 * @file quality_panel.cc
 * @brief Layout, drawing and taps of the image quality panel
 *        (docs/ui-ja.md).
 */

#include "quality_panel.h"

#include "ui_font.h"

#include <algorithm>
#include <iterator>

namespace ui {

namespace {

using reading_settings::Field;

// Portrait 684 x 1216. The sheet (218 px) along the bottom edge:
//   2   line over the page
//   52  header: "画質" and whose values; the two book buttons; "×"
//   72  tiles, row 1 (5 tiles)
//   8
//   72  tiles, row 2 (5 tiles; all tiles the same size)
//   12
// Picking a value shows chips of the values in the same 152 px.
constexpr int kScreenW = 684;
constexpr int kScreenH = 1216;
constexpr int kMargin = 10;
constexpr int kGap = 8;
constexpr int kRule = 2;
constexpr int kHeaderH = 52;
constexpr int kTileH = 72;
constexpr int kTileColumns = 5; // tiles per row, all the same width (126 px)
constexpr int kBottom = 12;
constexpr int kAreaH = 2 * kTileH + kGap;                     // tiles / chips: 152
constexpr int kSheetH = kRule + kHeaderH + kAreaH + kBottom;  // 218
constexpr int kRadius = 10;     // tiles, chips, buttons
constexpr int kThick = 3;       // tile border: this book's value differs from the common one
constexpr int kCloseW = 56;
constexpr int kButtonH = 36;
constexpr int kButtonPad = 12;  // text -> button edge
constexpr int kChipPad = 10;    // a chip's text keeps this from its edges

// Levels (0 black .. 15 white).
constexpr uint8_t kInk = 0;
constexpr uint8_t kSheet = 15;
constexpr uint8_t kMuted = 4;     // field names, whose values
constexpr uint8_t kDisabled = 9;  // book buttons while the book has no own values

constexpr ui_font::Size kSmall = ui_font::Size::Small;
constexpr ui_font::Size kLarge = ui_font::Size::Large;
constexpr ui_font::Weight kBold = ui_font::Weight::Bold;

// The fields offered, in the processing order (reading_settings.h).
using reading_settings::kImageFields;
using reading_settings::kScreenFields;
using reading_settings::kPageFields;

constexpr const char* kResetText = "共通に戻す";
constexpr const char* kApplyText = "共通に適用";
constexpr const char* kAppliedText = "適用しました";

int ButtonW() {
    const int w = std::max({ui_font::TextWidth(kResetText, kSmall), ui_font::TextWidth(kApplyText, kSmall),
                            ui_font::TextWidth(kAppliedText, kSmall)});
    return w + 2 * kButtonPad;
}

// `count` boxes in a row across the sheet, the leftover pixels split to
// both sides.
Rect RowBox(int index, int count, int y, int h) {
    const int w = (kScreenW - 2 * kMargin - (count - 1) * kGap) / count;
    const int left = kMargin + (kScreenW - 2 * kMargin - (count * w + (count - 1) * kGap)) / 2;
    return {left + index * (w + kGap), y, w, h};
}

} // namespace

void QualityPanel::Open(const Options& options) {
    options_ = options;
    open_ = true;
    list_mode_ = false;
    applied_ = false;
}

Rect QualityPanel::SheetRect() const {
    return {0, kScreenH - kSheetH, kScreenW, kSheetH};
}

void QualityPanel::BuildLayout(Layout& layout) const {
    layout = Layout{};
    auto add = [&layout](ItemKind kind, Field field, uint8_t value, const Rect& rect) {
        if (layout.item_count < kMaxItems) layout.items[layout.item_count++] = Item{kind, field, value, rect};
    };
    layout.sheet = SheetRect();
    const int top = layout.sheet.y + kRule;
    layout.header = Rect{kMargin, top, kScreenW - 2 * kMargin - kCloseW, kHeaderH};
    const Rect close{kScreenW - kMargin - kCloseW, top, kCloseW, kHeaderH};
    add(ItemKind::Close, Field::Count, 0, close);
    const int area_y = top + kHeaderH;

    if (list_mode_) {
        add(ItemKind::Back, Field::Count, 0, Rect{0, top, close.x, kHeaderH});
        // Chips of the values: one row when every value fits, else two.
        const int count = reading_settings::ValueCount(list_field_);
        bool one_row = true;
        const int one_w = RowBox(0, count, 0, 0).w;
        for (int v = 0; v < count; ++v) {
            const char* text = reading_settings::ValueLabel(list_field_, static_cast<uint8_t>(v));
            if (ui_font::TextWidth(text, kSmall) + 2 * kChipPad > one_w) one_row = false;
        }
        const int first = one_row ? count : (count + 1) / 2;
        for (int v = 0; v < count; ++v) {
            const bool row1 = v < first;
            const int in_row = row1 ? first : count - first;
            const int index = row1 ? v : v - first;
            const int y = one_row ? area_y + (kAreaH - kTileH) / 2 : area_y + (row1 ? 0 : kTileH + kGap);
            add(ItemKind::Value, list_field_, static_cast<uint8_t>(v), RowBox(index, in_row, y, kTileH));
        }
        return;
    }

    // Book buttons left of "×" (with a book open).
    if (options_.per_book) {
        const int bw = ButtonW();
        const int by = top + (kHeaderH - kButtonH) / 2;
        const Rect apply{close.x - kGap - bw, by, bw, kButtonH};
        const Rect reset{apply.x - kGap - bw, by, bw, kButtonH};
        add(ItemKind::Reset, Field::Count, 0, reset);
        add(ItemKind::ApplyCommon, Field::Count, 0, apply);
        layout.header.w = reset.x - kGap - layout.header.x;
    }

    // Tiles: image fields, then screen fields, then 見開きの分割 in the
    // place that was left, all the same size in a grid of
    // kTileColumns x 2, filled row by row (10 fields).
    Field fields[std::size(kImageFields) + std::size(kScreenFields) + std::size(kPageFields)];
    int count = 0;
    for (Field f : kImageFields) fields[count++] = f;
    for (Field f : kScreenFields) fields[count++] = f;
    for (Field f : kPageFields) fields[count++] = f;
    for (int i = 0; i < count && i < 2 * kTileColumns; ++i) {
        const int row = i / kTileColumns;
        add(ItemKind::Tile, fields[i], 0,
            RowBox(i % kTileColumns, kTileColumns, area_y + row * (kTileH + kGap), kTileH));
    }
}

QualityPanel::Action QualityPanel::HandleTap(int x, int y) {
    if (!open_) return Action::None;
    Layout layout;
    BuildLayout(layout);
    if (!layout.sheet.Contains(x, y)) {
        open_ = false;
        return Action::Close;
    }
    const bool was_applied = applied_;
    applied_ = false;
    for (int i = 0; i < layout.item_count; ++i) {
        const Item& item = layout.items[i];
        if (!item.rect.Contains(x, y)) continue;
        switch (item.kind) {
            case ItemKind::Close:
                open_ = false;
                return Action::Close;
            case ItemKind::Back:
                list_mode_ = false;
                return Action::Redraw;
            case ItemKind::Tile:
                list_mode_ = true;
                list_field_ = item.field;
                return Action::Redraw;
            case ItemKind::Value:
                // Picking the value already set goes back to the tiles; any
                // other value is applied and the chips stay (ComInkOS).
                if (reading_settings::Get(list_field_) == item.value) {
                    list_mode_ = false;
                    return Action::Redraw;
                }
                changed_ = list_field_;
                changed_value_ = item.value;
                return Action::ValueChanged;
            case ItemKind::Reset:
                // Both buttons do nothing while the book has no own values.
                return reading_settings::HasOverrides() ? Action::Reset : Action::None;
            case ItemKind::ApplyCommon:
                if (!reading_settings::HasOverrides()) return Action::None;
                return Action::ApplyCommon;
        }
    }
    return was_applied ? Action::Redraw : Action::None;
}

void QualityPanel::Draw(Canvas& canvas) const {
    if (!open_) return;
    Layout layout;
    BuildLayout(layout);
    const Rect& sheet = layout.sheet;
    canvas.FillRect(sheet, kSheet);
    canvas.FillRect({sheet.x, sheet.y, sheet.w, kRule}, kInk); // top edge over the page

    // Header: the title and whose values these are; in the chips, the field.
    const Rect& h = layout.header;
    if (list_mode_) {
        canvas.DrawTextIn(h, "← ", kInk, Align::Left, kLarge, kBold);
        const int arrow_w = ui_font::TextWidth("← ", kLarge, kBold);
        canvas.DrawTextIn({h.x + arrow_w, h.y, h.w - arrow_w, h.h}, reading_settings::FieldLabel(list_field_), kInk,
                          Align::Left, kLarge, kBold);
    } else {
        const char* whose = !options_.per_book               ? "共通設定"
                            : reading_settings::HasOverrides() ? "この本の設定"
                                                               : "共通設定を使用中";
        canvas.DrawTextIn(h, "画質", kInk, Align::Left, kLarge, kBold);
        const int title_w = ui_font::TextWidth("画質", kLarge, kBold) + 12;
        canvas.DrawTextIn({h.x + title_w, h.y, h.w - title_w, h.h}, whose, kMuted, Align::Left, kSmall);
    }

    for (int i = 0; i < layout.item_count; ++i) {
        const Item& item = layout.items[i];
        const Rect& r = item.rect;
        switch (item.kind) {
            case ItemKind::Close:
                canvas.DrawTextIn(r, "×", kInk, Align::Center, kLarge, kBold);
                break;
            case ItemKind::Back:
                break; // drawn with the header
            case ItemKind::Tile: {
                // Thick: this book's value differs from the common one.
                const bool differs = reading_settings::DiffersFromGlobal(item.field);
                canvas.StrokeRoundRect(r, kRadius, differs ? kThick : 1, kInk);
                const int line = ui_font::LineHeight(kSmall);
                const int top = r.y + (r.h - 2 * line - 4) / 2;
                canvas.DrawTextIn({r.x, top, r.w, line}, reading_settings::FieldLabel(item.field), kMuted,
                                  Align::Center, kSmall);
                canvas.DrawTextIn({r.x, top + line + 4, r.w, line},
                                  reading_settings::ValueLabel(item.field, reading_settings::Get(item.field)), kInk,
                                  Align::Center, kSmall);
                break;
            }
            case ItemKind::Value: {
                const bool current = reading_settings::Get(item.field) == item.value;
                if (current) {
                    canvas.FillRoundRect(r, kRadius, kInk);
                } else {
                    canvas.StrokeRoundRect(r, kRadius, 1, kInk);
                }
                canvas.DrawTextIn(r, reading_settings::ValueLabel(item.field, item.value), current ? kSheet : kInk,
                                  Align::Center, kSmall);
                break;
            }
            case ItemKind::Reset:
            case ItemKind::ApplyCommon: {
                const bool on = reading_settings::HasOverrides();
                const bool done = item.kind == ItemKind::ApplyCommon && applied_;
                const uint8_t level = on ? kInk : kDisabled;
                canvas.StrokeRoundRect(r, kRadius, 2, level);
                const char* text = item.kind == ItemKind::Reset ? kResetText : done ? kAppliedText : kApplyText;
                canvas.DrawTextIn(r, text, level, Align::Center, kSmall);
                break;
            }
        }
    }
}

} // namespace ui
