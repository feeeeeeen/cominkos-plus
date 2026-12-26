/**
 * @file text_panel.cc
 * @brief Layout, drawing and taps of the EPUB text settings panel (the
 *        image quality panel's form, quality_panel.cc; 4 tiles a row).
 */

#include "text_panel.h"

#include "popup_pages.h"
#include "ui_font.h"

#include <algorithm>
#include <cstdio>

namespace ui {

namespace {

using epub::TextField;
using epub::TextSettings;

// Portrait 684 x 1216. The sheet (218 px) along the bottom edge, as the
// image quality panel: a 2 px line, a 52 px header, two 72 px rows of
// tiles (8 px apart), 12 px below. Chips of a field's values in the same 152 px.
constexpr int kScreenW = 684;
constexpr int kScreenH = 1216;
constexpr int kMargin = 10;
constexpr int kGap = 8;
constexpr int kRule = 2;
constexpr int kHeaderH = 52;
constexpr int kTileH = 72;
constexpr int kTileColumns = 4;  // 8 fields
constexpr int kBottom = 12;
constexpr int kAreaH = 2 * kTileH + kGap;
constexpr int kSheetH = kRule + kHeaderH + kAreaH + kBottom;
constexpr int kRadius = 10;
constexpr int kCloseW = 56;
constexpr int kChipPad = 10;
// The 書体 list's page turners at the header's right, before the close mark.
constexpr int kTurnW = 56;
constexpr int kTurnH = 40;
constexpr int kPageNoW = 76;

constexpr uint8_t kInk = 0;
constexpr uint8_t kSheet = 15;
constexpr uint8_t kMuted = 4;
constexpr uint8_t kDisabled = 11;

constexpr ui_font::Size kSmall = ui_font::Size::Small;
constexpr ui_font::Size kLarge = ui_font::Size::Large;
constexpr ui_font::Weight kBold = ui_font::Weight::Bold;

constexpr TextField kFields[] = {TextField::Font,   TextField::Weight, TextField::Size, TextField::LineGap,
                                 TextField::Margin, TextField::Mode,   TextField::Ruby, TextField::Darkness};

Rect RowBox(int index, int count, int y, int h) {
    const int w = (kScreenW - 2 * kMargin - (count - 1) * kGap) / count;
    const int left = kMargin + (kScreenW - 2 * kMargin - (count * w + (count - 1) * kGap)) / 2;
    return {left + index * (w + kGap), y, w, h};
}

// A field's values as pages: only 書体 is cut (TextPanel::kFontFit); the
// others keep at most kMaxItems - 2 values on one page, as ever.
ListPages PagesOf(TextField f, int offered) {
    if (f == TextField::Font) return ListPages::Split(offered, TextPanel::kFontFit);
    const int count = std::min(offered, TextPanel::kMaxItems - 2);
    return ListPages::Split(count, std::max(count, 2));
}

}  // namespace

void TextPanel::Open(const Model& model) {
    model_ = model;
    open_ = true;
    list_mode_ = false;
}

Rect TextPanel::SheetRect() const {
    return {0, kScreenH - kSheetH, kScreenW, kSheetH};
}

int TextPanel::ValueCount(TextField f) const {
    if (f == TextField::Font) return std::min(static_cast<int>(model_.fonts.size()), kMaxFonts);
    return TextSettings::ValueCount(f);
}

int TextPanel::OfferedCount(TextField f) const {
    int n = 0;
    for (int v = 0; v < ValueCount(f); ++v) n += Offered(f, static_cast<uint8_t>(v));
    return n;
}

// The chips of field `f`; 書体 opens on the page of the current family.
void TextPanel::EnterList(TextField f) {
    list_mode_ = true;
    list_field_ = f;
    font_page_ = 0;
    if (f == TextField::Font) font_page_ = PagesOf(f, OfferedCount(f)).PageOf(model_.font);
}

std::string TextPanel::ValueLabel(TextField f, uint8_t v) const {
    if (f == TextField::Font) {
        return v < model_.fonts.size() ? model_.fonts[v] : std::string("（なし）");
    }
    return TextSettings::ValueLabel(f, v);
}

uint8_t TextPanel::Current(TextField f) const {
    if (f == TextField::Font) return static_cast<uint8_t>(std::max(0, model_.font));
    return model_.settings.Get(f);
}

// The weights the family has; every other value is offered.
bool TextPanel::Offered(TextField f, uint8_t v) const {
    if (f == TextField::Weight) return v < 3 && model_.weights[v];
    return true;
}

void TextPanel::BuildLayout(Layout& layout) const {
    layout = Layout{};
    auto add = [&layout](ItemKind kind, TextField field, uint8_t value, const Rect& rect) {
        if (layout.item_count < kMaxItems) layout.items[layout.item_count++] = Item{kind, field, value, rect};
    };
    layout.sheet = SheetRect();
    const int top = layout.sheet.y + kRule;
    layout.header = Rect{kMargin, top, kScreenW - 2 * kMargin - kCloseW, kHeaderH};
    const Rect close{kScreenW - kMargin - kCloseW, top, kCloseW, kHeaderH};
    add(ItemKind::Close, TextField::Count, 0, close);
    const int area_y = top + kHeaderH;

    if (list_mode_) {
        const ListPages pages = PagesOf(list_field_, OfferedCount(list_field_));
        const int page = list_field_ == TextField::Font ? pages.Clamp(font_page_) : 0;
        Rect back{0, top, close.x, kHeaderH};
        if (pages.paged) {
            const int turn_y = top + (kHeaderH - kTurnH) / 2;
            const Rect next{close.x - kTurnW, turn_y, kTurnW, kTurnH};
            const Rect prev{next.x - kPageNoW - kTurnW, turn_y, kTurnW, kTurnH};
            add(ItemKind::Prev, list_field_, 0, prev);
            add(ItemKind::Next, list_field_, 0, next);
            back.w = prev.x - kGap;
        }
        add(ItemKind::Back, TextField::Count, 0, back);
        uint8_t values[kMaxItems];
        int count = 0;
        const int first = pages.First(page);
        const int size = pages.Size(page);
        for (int v = 0, k = 0; v < ValueCount(list_field_) && count < size && count < kMaxItems; ++v) {
            if (!Offered(list_field_, static_cast<uint8_t>(v))) continue;
            if (k++ >= first) values[count++] = static_cast<uint8_t>(v);
        }
        if (pages.paged) {
            // A page: kFontColumns chips a row, two rows, the same width on every page.
            for (int i = 0; i < count; ++i) {
                const int row = i / kFontColumns;
                add(ItemKind::Value, list_field_, values[i],
                    RowBox(i % kFontColumns, kFontColumns, area_y + row * (kTileH + kGap), kTileH));
            }
            return;
        }
        // One row when every value fits, else two.
        bool one_row = count > 0;
        if (count > 0) {
            const int one_w = RowBox(0, count, 0, 0).w;
            for (int i = 0; i < count; ++i) {
                const std::string text = ValueLabel(list_field_, values[i]);
                if (ui_font::TextWidth(text.c_str(), kSmall) + 2 * kChipPad > one_w) one_row = false;
            }
        }
        const int row1_count = one_row ? count : (count + 1) / 2;
        for (int i = 0; i < count; ++i) {
            const bool row1 = i < row1_count;
            const int in_row = row1 ? row1_count : count - row1_count;
            const int index = row1 ? i : i - row1_count;
            const int y = one_row ? area_y + (kAreaH - kTileH) / 2 : area_y + (row1 ? 0 : kTileH + kGap);
            add(ItemKind::Value, list_field_, values[i], RowBox(index, in_row, y, kTileH));
        }
        return;
    }
    for (int i = 0; i < static_cast<int>(sizeof(kFields) / sizeof(kFields[0])); ++i) {
        const int row = i / kTileColumns;
        add(ItemKind::Tile, kFields[i], 0, RowBox(i % kTileColumns, kTileColumns, area_y + row * (kTileH + kGap), kTileH));
    }
}

TextPanel::Action TextPanel::HandleTap(int x, int y) {
    if (!open_) return Action::None;
    Layout layout;
    BuildLayout(layout);
    if (!layout.sheet.Contains(x, y)) {
        open_ = false;
        return Action::Close;
    }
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
                EnterList(item.field);
                return Action::Redraw;
            case ItemKind::Prev:
            case ItemKind::Next: {
                const ListPages pages = PagesOf(list_field_, OfferedCount(list_field_));
                const int page = pages.Clamp(font_page_ + (item.kind == ItemKind::Next ? 1 : -1));
                if (page == pages.Clamp(font_page_)) return Action::None;
                font_page_ = page;
                return Action::Redraw;
            }
            case ItemKind::Value:
                // The value already set goes back to the tiles; another one is
                // applied and the chips stay (as the image quality panel).
                if (Current(list_field_) == item.value && !(list_field_ == TextField::Font && model_.font < 0)) {
                    list_mode_ = false;
                    return Action::Redraw;
                }
                changed_ = list_field_;
                changed_value_ = item.value;
                return Action::Changed;
        }
    }
    return Action::None;
}

void TextPanel::Draw(Canvas& canvas) const {
    if (!open_) return;
    Layout layout;
    BuildLayout(layout);
    const Rect& sheet = layout.sheet;
    canvas.FillRect(sheet, kSheet);
    canvas.FillRect({sheet.x, sheet.y, sheet.w, kRule}, kInk);
    const Rect& h = layout.header;
    if (list_mode_) {
        canvas.DrawTextIn(h, "← ", kInk, Align::Left, kLarge, kBold);
        const int arrow_w = ui_font::TextWidth("← ", kLarge, kBold);
        canvas.DrawTextIn({h.x + arrow_w, h.y, h.w - arrow_w, h.h}, TextSettings::FieldLabel(list_field_), kInk,
                          Align::Left, kLarge, kBold);
    } else {
        canvas.DrawTextIn(h, "文字", kInk, Align::Left, kLarge, kBold);
        const int title_w = ui_font::TextWidth("文字", kLarge, kBold) + 12;
        canvas.DrawTextIn({h.x + title_w, h.y, h.w - title_w, h.h}, "すべての本に共通", kMuted, Align::Left, kSmall);
    }
    for (int i = 0; i < layout.item_count; ++i) {
        const Item& item = layout.items[i];
        const Rect& r = item.rect;
        switch (item.kind) {
            case ItemKind::Close:
                canvas.DrawTextIn(r, "×", kInk, Align::Center, kLarge, kBold);
                break;
            case ItemKind::Back:
                break;
            case ItemKind::Prev:
            case ItemKind::Next: {
                const ListPages pages = PagesOf(list_field_, OfferedCount(list_field_));
                const int page = pages.Clamp(font_page_);
                const bool next = item.kind == ItemKind::Next;
                const bool can = next ? page + 1 < pages.PageCount() : page > 0;
                const uint8_t level = can ? kInk : kDisabled;
                canvas.StrokeRoundRect(r, kRadius, 1, level);
                const int cx = r.x + r.w / 2;
                const int cy = r.y + r.h / 2;
                constexpr int kHalfH = 9;
                constexpr int kArrowW = 10;
                if (next) {
                    canvas.FillTriangle({cx - kArrowW / 2, cy - kHalfH}, {cx - kArrowW / 2, cy + kHalfH},
                                        {cx + kArrowW / 2, cy}, level);
                } else {
                    canvas.FillTriangle({cx + kArrowW / 2, cy - kHalfH}, {cx + kArrowW / 2, cy + kHalfH},
                                        {cx - kArrowW / 2, cy}, level);
                }
                if (next) {
                    char text[32];
                    std::snprintf(text, sizeof(text), "%d/%d", page + 1, pages.PageCount());
                    canvas.DrawTextIn({r.x - kPageNoW, layout.header.y, kPageNoW, kHeaderH}, text, kInk, Align::Center,
                                      kSmall);
                }
                break;
            }
            case ItemKind::Tile: {
                canvas.StrokeRoundRect(r, kRadius, 1, kInk);
                const int line = ui_font::LineHeight(kSmall);
                const int top = r.y + (r.h - 2 * line - 4) / 2;
                canvas.DrawTextIn({r.x, top, r.w, line}, TextSettings::FieldLabel(item.field), kMuted, Align::Center,
                                  kSmall);
                const std::string value = item.field == TextField::Font && model_.font < 0
                                              ? std::string("（なし）")
                                              : ValueLabel(item.field, Current(item.field));
                canvas.DrawTextIn({r.x + 4, top + line + 4, r.w - 8, line},
                                  FitTextMiddle(value, r.w - 8, kSmall).c_str(), kInk, Align::Center, kSmall);
                break;
            }
            case ItemKind::Value: {
                const bool current = Current(item.field) == item.value &&
                                     !(item.field == TextField::Font && model_.font < 0);
                if (current) {
                    canvas.FillRoundRect(r, kRadius, kInk);
                } else {
                    canvas.StrokeRoundRect(r, kRadius, 1, kInk);
                }
                const std::string text = FitTextMiddle(ValueLabel(item.field, item.value), r.w - 2 * kChipPad, kSmall);
                canvas.DrawTextIn(r, text.c_str(), current ? kSheet : kInk, Align::Center, kSmall);
                break;
            }
        }
    }
}

}  // namespace ui
