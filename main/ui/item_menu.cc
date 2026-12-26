/**
 * @file item_menu.cc
 * @brief A small menu over a screen (see item_menu.h).
 */

#include "item_menu.h"

namespace ui {

namespace {

// As the settings screen's pop-ups (settings_screen.cc): 620 wide, rows of 76,
// radius 16, a 3 px outline and a shadow.
constexpr int kW = 684;
constexpr int kH = 1216;
constexpr int kBoxW = 620;
constexpr int kTitleH = 76;
constexpr int kRowH = 76;
constexpr int kBottom = 16;
constexpr int kPad = 24;
constexpr int kRadius = 16;

constexpr uint8_t kBlack = 0;
constexpr uint8_t kLine = 11;
constexpr uint8_t kShadow = 9;
constexpr uint8_t kWhite = 15;

constexpr ui_font::Size kSmall = ui_font::Size::Small;

} // namespace

bool ItemMenu::Open(const std::string& title, const std::vector<Item>& items) {
    open_ = !items.empty();
    title_ = title;
    items_ = items;
    return open_;
}

Rect ItemMenu::BoxRect() const {
    const int h = kTitleH + static_cast<int>(items_.size()) * kRowH + kBottom;
    return {(kW - kBoxW) / 2, (kH - h) / 2, kBoxW, h};
}

int ItemMenu::HandleTap(int x, int y) {
    if (!open_) return kClosed;
    const Rect box = BoxRect();
    if (!box.Contains(x, y)) {
        open_ = false;
        return kClosed;
    }
    const int first = box.y + kTitleH;
    if (y < first) return kNothing;
    const int index = (y - first) / kRowH;
    if (index < 0 || index >= static_cast<int>(items_.size())) return kNothing;
    open_ = false;
    return items_[index].id;
}

void ItemMenu::Draw(Canvas& canvas) const {
    if (!open_) return;
    const Rect box = BoxRect();
    canvas.FillRoundRect({box.x + 6, box.y + 6, box.w, box.h}, kRadius, kShadow);
    canvas.FillRoundRect(box, kRadius, kWhite);
    canvas.StrokeRoundRect(box, kRadius, 3, kBlack);
    // The title: a book's name from the card, small font, cut in the middle.
    const int text_w = box.w - 2 * kPad;
    const std::string title = FitTextMiddle(title_, text_w, kSmall);
    canvas.DrawTextIn({box.x + kPad, box.y, text_w, kTitleH}, title.c_str(), kBlack, Align::Left, kSmall);
    canvas.FillRect({box.x + kPad, box.y + kTitleH - 2, text_w, 2}, kBlack);
    int y = box.y + kTitleH;
    for (size_t i = 0; i < items_.size(); ++i, y += kRowH) {
        canvas.DrawTextIn({box.x + kPad, y, text_w, kRowH}, items_[i].label, kBlack, Align::Left);
        if (i + 1 < items_.size()) canvas.FillRect({box.x + kPad, y + kRowH - 1, text_w, 1}, kLine);
    }
}

} // namespace ui
