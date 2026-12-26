/**
 * @file page_slider.cc
 * @brief Layout, drawing and touch of the page slider.
 */

#include "page_slider.h"

#include <algorithm>
#include <cstdio>

namespace ui {

namespace {

// Portrait 684 x 1216 (docs/ui-ja.md). The band (144 px)
// along the bottom edge:
//   3   line over the page
//   45  "N / total" (large, bold) in the middle, "最後" / "最初" (small, gray) at the ends
//   96  touch band: a 6 px rounded line, the read part (from the right to the
//       knob) black, the rest gray; a 40 px black knob with a 3 px white rim
constexpr int kScreenW = 684;
constexpr int kScreenH = 1216;
constexpr int kMargin = 28;
constexpr int kLabelH = 48;
constexpr int kTrackH = 96;     // touch band of the slider (as before)
constexpr int kLineH = 6;
constexpr int kKnob = 40;       // knob diameter
constexpr int kKnobRim = 3;     // white rim around it
constexpr int kRule = 3;        // top edge over the page
constexpr int kOpenStripH = 126;
// The pages map onto the line between these, as before the knob was round
// (it was 24 px wide), so a drag moves through the pages as it did.
constexpr int kOldKnobHalf = 12;

constexpr int kPanelH = kLabelH + kTrackH;
constexpr int kPanelY = kScreenH - kPanelH;

constexpr uint8_t kInk = 0;
constexpr uint8_t kSheet = 15;
constexpr uint8_t kMuted = 4;   // "最後" / "最初"
constexpr uint8_t kRest = 11;   // the line not yet read

constexpr int kTrackLeft = kMargin + kOldKnobHalf;
constexpr int kTrackRight = kScreenW - kMargin - kOldKnobHalf;

const Rect kTrack{0, kPanelY + kLabelH - 12, kScreenW, kTrackH + 12};

} // namespace

bool PageSlider::IsOpenStrip(int y) {
    return y >= kScreenH - kOpenStripH;
}

void PageSlider::Open(int page, int page_count) {
    open_ = true;
    dragging_ = false;
    moved_ = false;
    page_count_ = std::max(1, page_count);
    shown_ = target_ = std::clamp(page, 0, page_count_ - 1);
}

Rect PageSlider::PanelRect() const {
    return {0, kPanelY, kScreenW, kPanelH};
}

// Right end = page 1, left end = the last page (the reader); mirrored with
// SetFirstOnLeft() (the bookshelf).
int PageSlider::PageAt(int x) const {
    if (page_count_ <= 1) return 0;
    const int clamped = std::clamp(x, kTrackLeft, kTrackRight);
    const int span = kTrackRight - kTrackLeft;
    const int from_first = first_on_left_ ? clamped - kTrackLeft : kTrackRight - clamped;
    return static_cast<int>((static_cast<int64_t>(from_first) * (page_count_ - 1) + span / 2) / span);
}

int PageSlider::KnobX() const {
    const int first_x = first_on_left_ ? kTrackLeft : kTrackRight;
    if (page_count_ <= 1) return first_x;
    const int offset =
        static_cast<int>(static_cast<int64_t>(target_) * (kTrackRight - kTrackLeft) / (page_count_ - 1));
    return first_on_left_ ? first_x + offset : first_x - offset;
}

Rect PageSlider::ButtonRect() const {
    if (button_ == nullptr) return {0, 0, 0, 0};
    const int w = ui_font::TextWidth(button_, ui_font::Size::Small) + 32;
    return {kMargin - 8, kPanelY + kRule + 4, w, kLabelH - kRule - 16}; // above the touch band (kTrack)
}

PageSlider::Action PageSlider::TouchDown(int x, int y) {
    moved_ = false;
    dragging_ = kTrack.Contains(x, y);
    if (!dragging_) return Action::None;
    const int page = PageAt(x);
    if (page == target_) return Action::None;
    target_ = page;
    moved_ = true;
    return Action::Moved;
}

PageSlider::Action PageSlider::TouchHeld(int x, int y) {
    (void)y;
    if (!dragging_) return Action::None;
    const int page = PageAt(x);
    if (page == target_) return Action::None;
    target_ = page;
    moved_ = true;
    return Action::Moved;
}

PageSlider::Action PageSlider::TouchUp(int x, int y, bool swipe_down) {
    if (dragging_) {
        dragging_ = false;
        if (target_ != shown_) {
            shown_ = target_;
            return Action::Jump;
        }
        return moved_ ? Action::Settled : Action::None;
    }
    if (swipe_down) {
        Close();
        return Action::Close;
    }
    if (button_ != nullptr && ButtonRect().Contains(x, y)) return Action::Button;
    if (!PanelRect().Contains(x, y)) {
        Close();
        return Action::Close;
    }
    return Action::None;
}

void PageSlider::Draw(Canvas& canvas) const {
    const Rect panel = PanelRect();
    canvas.FillRect(panel, kSheet);
    canvas.FillRect({panel.x, panel.y, panel.w, kRule}, kInk);

    char label[32];
    if (label_ != nullptr) {
        std::snprintf(label, sizeof(label), "%s", label_(target_).c_str());
    } else {
        std::snprintf(label, sizeof(label), "%d / %d", target_ + 1, page_count_);
    }
    const Rect label_row{0, panel.y + kRule, kScreenW, kLabelH - kRule};
    const std::string caption = caption_ != nullptr ? caption_(target_) : std::string();
    if (caption.empty()) {
        canvas.DrawTextIn(label_row, label, kInk, Align::Center, ui_font::Size::Large, ui_font::Weight::Bold);
    } else {
        // "3 / 20  name": the number and the page's first name, centred
        // together between the end labels; the name cut in the middle.
        constexpr int kEndW = 120;
        constexpr int kGap = 16;
        const int number_w = ui_font::TextWidth(label, ui_font::Size::Large, ui_font::Weight::Bold);
        const int room = kScreenW - 2 * (kMargin + kEndW) - number_w - kGap;
        const std::string name = FitTextMiddle(caption, std::max(room, 0), ui_font::Size::Small);
        const int name_w = ui_font::TextWidth(name.c_str(), ui_font::Size::Small);
        const int x = (kScreenW - (number_w + kGap + name_w)) / 2;
        canvas.DrawTextIn({x, label_row.y, number_w, label_row.h}, label, kInk, Align::Left, ui_font::Size::Large,
                          ui_font::Weight::Bold);
        canvas.DrawTextIn({x + number_w + kGap, label_row.y, name_w, label_row.h}, name.c_str(), kInk, Align::Left,
                          ui_font::Size::Small);
    }

    // The ends: the first page on the right (right-to-left books), or on the
    // left; the button (EPUB: "目次") instead of the left one.
    if (button_ != nullptr) {
        const Rect b = ButtonRect();
        canvas.StrokeRoundRect(b, 8, 2, kInk);
        canvas.DrawTextIn(b, button_, kInk, Align::Center, ui_font::Size::Small);
    } else {
        canvas.DrawTextIn({kMargin, label_row.y, 120, label_row.h}, first_on_left_ ? "最初" : "最後", kMuted,
                          Align::Left, ui_font::Size::Small);
    }
    canvas.DrawTextIn({kScreenW - kMargin - 120, label_row.y, 120, label_row.h}, first_on_left_ ? "最後" : "最初",
                      kMuted, Align::Right, ui_font::Size::Small);

    // The line: gray, then the read part from the first page's end to the
    // knob in black; the knob on top.
    const int line_y = panel.y + kLabelH + kTrackH / 2;
    const Rect line{kMargin, line_y - kLineH / 2, kScreenW - 2 * kMargin, kLineH};
    const int kx = KnobX();
    canvas.FillRoundRect(line, kLineH / 2, kRest);
    if (first_on_left_) {
        canvas.FillRoundRect({line.x, line.y, kx - line.x, kLineH}, kLineH / 2, kInk);
    } else {
        canvas.FillRoundRect({kx, line.y, line.x + line.w - kx, kLineH}, kLineH / 2, kInk);
    }
    const int rim = kKnob + 2 * kKnobRim;
    canvas.FillCircle(kx - rim / 2, line_y - rim / 2, rim, kSheet);
    canvas.FillCircle(kx - kKnob / 2, line_y - kKnob / 2, kKnob, kInk);
}

} // namespace ui
