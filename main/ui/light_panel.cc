/**
 * @file light_panel.cc
 * @brief Layout, drawing and touch of the frontlight panel
 *        (docs/ui-ja.md).
 */

#include "light_panel.h"

#include "battery_icon.h"
#include "light.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ui {

namespace {

// Portrait 684 x 1216. The sheet (340 px) hangs from the top edge:
//   64  header: "フロントライト" (large, bold); the battery as on the bookshelf
//   per slider row (2 rows, 16 px apart):
//     28  caption: the name (small, gray) left, the value (small, black) right
//      4
//     80  [-] [capsule] [+] [button]: finger-sized, as before
//   14 + 8 + 14  the grabber
//   (3 px edge line at the bottom, over the screen below)
constexpr int kScreenW = 684;
constexpr int kMargin = 24;
constexpr int kBandH = 64;        // header band at the top
constexpr int kCaptionH = 28;     // name and value above each row
constexpr int kCaptionGap = 4;
constexpr int kControlH = 80;     // the row of buttons and the capsule (finger-sized)
constexpr int kRowGap = 16;
constexpr int kRowPitch = kCaptionH + kCaptionGap + kControlH + kRowGap;
constexpr int kHitPad = 8;        // touch band: the control row and this much above and below (as before)
constexpr int kButtonW = 80;
constexpr int kGap = 12;
constexpr int kIconGap = 20;      // the on/off and refresh buttons stand a little apart
constexpr int kCapsuleH = 56;
constexpr int kButtonRadius = 18;
constexpr int kLine = 2;          // outlines
constexpr int kGrabberW = 96;
constexpr int kGrabberH = 8;
constexpr int kGrabberAir = 14;   // above and below the grabber
constexpr int kRule = 3;          // the bottom edge line over the screen below

constexpr int kRowsTop = kBandH;
constexpr int kRowsBottom = kRowsTop + 2 * kRowPitch - kRowGap;
constexpr int kGrabberY = kRowsBottom + kGrabberAir;
constexpr int kSheetH = kGrabberY + kGrabberH + kGrabberAir;  // 340

// - / + held: first repeat after kRepeatDelay, then every kRepeatEvery.
constexpr int64_t kRepeatDelayUs = 450 * 1000;
constexpr int64_t kRepeatEveryUs = 90 * 1000;

// Levels (0 black .. 15 white).
constexpr uint8_t kInk = 0;
constexpr uint8_t kSheet = 15;
constexpr uint8_t kMuted = 4;     // captions
constexpr uint8_t kGrabber = 6;
constexpr uint8_t kOffFill = 10;  // the brightness capsule while the light is off

constexpr ui_font::Size kSmall = ui_font::Size::Small;

constexpr int kCapsuleW = kScreenW - 2 * kMargin - (2 * kButtonW + 2 * kGap + kIconGap + kButtonW);

struct RowRects {
    Rect caption;
    Rect minus;
    Rect capsule;
    Rect plus;
    Rect button;
};

RowRects Row(int index) {
    RowRects r;
    const int top = kRowsTop + index * kRowPitch;
    const int controls = top + kCaptionH + kCaptionGap;
    r.caption = {kMargin, top, kScreenW - 2 * kMargin, kCaptionH};
    r.minus = {kMargin, controls, kButtonW, kControlH};
    r.capsule = {r.minus.x + kButtonW + kGap, controls + (kControlH - kCapsuleH) / 2, kCapsuleW, kCapsuleH};
    r.plus = {r.capsule.x + kCapsuleW + kGap, controls, kButtonW, kControlH};
    r.button = {r.plus.x + kButtonW + kIconGap, controls, kButtonW, kControlH};
    return r;
}

constexpr float kPi = 3.14159265f;

// Sun: a disc (filled = light on, a ring = off) with eight rays.
void SunIcon(Canvas& c, const Rect& r, bool filled) {
    const int cx = r.x + r.w / 2; // centre on a pixel corner: the icon is symmetric
    const int cy = r.y + r.h / 2;
    if (filled) {
        c.FillCircle(cx - 12, cy - 12, 24, kInk);
    } else {
        c.StrokeCircle(cx - 12, cy - 12, 24, 3, kInk);
    }
    for (int i = 0; i < 8; ++i) {
        const float a = static_cast<float>(i) * kPi / 4.0f;
        c.StrokeLine(cx + std::cos(a) * 18.5f, cy + std::sin(a) * 18.5f, cx + std::cos(a) * 25.5f,
                     cy + std::sin(a) * 25.5f, 3.0f, kInk);
    }
}

// Refresh: an open ring with an arrowhead at its upper end, pointing along
// the turn.
void RefreshIcon(Canvas& c, const Rect& r) {
    const float cx = r.x + r.w / 2.0f;
    const float cy = r.y + r.h / 2.0f;
    constexpr float kOuter = 19.0f;
    constexpr float kWidth = 3.5f;
    constexpr float kGapFrom = -1.31f; // -75 degrees (screen y points down: up)
    constexpr float kGapTo = -0.26f;   // -15 degrees
    const float a = kGapFrom;
    const float mid = kOuter - kWidth / 2;
    const float tx = cx + std::cos(a) * mid;
    const float ty = cy + std::sin(a) * mid;
    const float dir_x = -std::sin(a); // tangent (clockwise on screen)
    const float dir_y = std::cos(a);
    const float nx = std::cos(a);
    const float ny = std::sin(a);
    const float px[3] = {tx - dir_x * 9.0f, tx + nx * 9.0f + dir_x * 4.0f, tx - nx * 9.0f + dir_x * 4.0f};
    const float py[3] = {ty - dir_y * 9.0f, ty + ny * 9.0f + dir_y * 4.0f, ty - ny * 9.0f + dir_y * 4.0f};
    const auto in_arrow = [&](float x, float y) {
        bool in = false;
        for (int i = 0, j = 2; i < 3; j = i++) {
            if ((py[i] > y) != (py[j] > y) && x < px[i] + (y - py[i]) * (px[j] - px[i]) / (py[j] - py[i])) in = !in;
        }
        return in;
    };
    const auto inside = [&](float x, float y) {
        const float dx = x - cx;
        const float dy = y - cy;
        const float d2 = dx * dx + dy * dy;
        if (d2 <= kOuter * kOuter && d2 >= (kOuter - kWidth) * (kOuter - kWidth)) {
            const float ang = std::atan2(dy, dx);
            if (!(ang > kGapFrom && ang < kGapTo)) return true;
        }
        return in_arrow(x, y);
    };
    c.FillCovered({static_cast<int>(cx) - 28, static_cast<int>(cy) - 28, 56, 56}, kInk, inside);
}

void StepButton(Canvas& c, const Rect& r, bool plus) {
    c.StrokeRoundRect(r, kButtonRadius, kLine, kInk);
    const int cx = r.x + r.w / 2;
    const int cy = r.y + r.h / 2;
    c.FillRect({cx - 14, cy - 2, 28, 4}, kInk);
    if (plus) c.FillRect({cx - 2, cy - 14, 4, 28}, kInk);
}

// Capsule x where a value (0..100) is drawn / read: 0 at its left end, 100
// at its right end, so the capsule is empty at 0 and filled to the end at
// 100. (The round ends used to hold 0 and 100, which left the right end
// white at 100.) A drag past either end still reads 0 or 100.
int ValueX(const Rect& capsule, int value) {
    return capsule.x + capsule.w * value / 100;
}

int ValueAt(const Rect& capsule, int x) {
    return std::clamp(((x - capsule.x) * 100 + capsule.w / 2) / capsule.w, 0, 100);
}

// The capsule: filled from its left end up to the value (black, or gray
// while the light is off), white after it, a 2 px outline. Only the round
// ends are sampled; between them every pixel left of the value is wholly
// inside (2026-11-26: sampling the whole filled part, 16 tests a pixel, was
// most of the panel's drawing time; the pixels are the same).
void Capsule(Canvas& c, const Rect& r, int percent, uint8_t left) {
    const int radius_px = r.h / 2;
    const float radius = r.h / 2.0f;
    const float y_mid = r.y + radius;
    const float x0 = r.x + radius;
    const float x1 = r.x + r.w - radius;
    const int split = ValueX(r, percent);
    c.FillRoundRect(r, radius_px, kSheet);
    const float split_f = static_cast<float>(split);
    const auto inside = [=](float x, float y) {
        if (x >= split_f) return false;
        const float ex = x - std::clamp(x, x0, x1);
        const float ey = y - y_mid;
        return ex * ex + ey * ey <= radius * radius;
    };
    // A pixel wholly left of the value in a round end: a disc test from its
    // centre; only the pixels on the arc (and at the value) are sampled.
    const auto quick = [=](int x, int y) {
        if (x + 1 > split) return -1;
        const float cx = x + 0.5f;
        const float ax = std::clamp(cx, x0, x1);
        const float dx = cx - ax;
        const float dy = y + 0.5f - y_mid;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d + 0.7072f <= radius) return 16;
        if (d - 0.7072f > radius) return 0;
        return -1;
    };
    const int fill_end = split + 1; // the sampled box ended here (exclusive)
    const int left_end = std::min(r.x + radius_px, fill_end);
    const int right_start = r.x + r.w - radius_px;
    c.FillCoveredQuick({r.x, r.y, left_end - r.x, r.h}, left, inside, quick);
    const int middle_end = std::min(split, right_start); // pixels left of the value: wholly inside
    if (middle_end > left_end) c.FillRect({left_end, r.y, middle_end - left_end, r.h}, left);
    const int tail = std::max(middle_end, left_end); // the rest of the old box, sampled
    if (fill_end > tail) c.FillCoveredQuick({tail, r.y, fill_end - tail, r.h}, left, inside, quick);
    c.StrokeRoundRect(r, radius_px, kLine, kInk);
}

void SliderRow(Canvas& c, int index, const char* label, const char* value, int percent, bool lit) {
    const RowRects r = Row(index);
    c.DrawTextIn(r.caption, label, kMuted, Align::Left, kSmall);
    c.DrawTextIn(r.caption, value, kInk, Align::Right, kSmall);
    StepButton(c, r.minus, false);
    StepButton(c, r.plus, true);
    Capsule(c, r.capsule, percent, lit ? kInk : kOffFill);
}

// What changes as the values move, drawn again on the sheet's white: the
// caption (its value) and the capsule. The same pixels as SliderRow() there.
void SliderRowChanging(Canvas& c, int index, const char* label, const char* value, int percent, bool lit) {
    const RowRects r = Row(index);
    c.FillRect(r.caption, kSheet);
    c.DrawTextIn(r.caption, label, kMuted, Align::Left, kSmall);
    c.DrawTextIn(r.caption, value, kInk, Align::Right, kSmall);
    c.FillRect(r.capsule, kSheet);
    Capsule(c, r.capsule, percent, lit ? kInk : kOffFill);
}

// The brightness value's text: the percent, or "オフ".
void BrightnessText(char* value, size_t size) {
    if (light::IsOn()) {
        std::snprintf(value, size, "%d%%", light::Brightness());
    } else {
        std::snprintf(value, size, "オフ");
    }
}

} // namespace

void LightPanel::Open(const Options& options) {
    options_ = options;
    open_ = true;
    pressed_ = Target::None;
    changed_ = false;
}

Rect LightPanel::SheetRect() const {
    return {0, 0, kScreenW, kSheetH};
}

Rect LightPanel::ControlsRect() const {
    return {0, kRowsTop, kScreenW, kRowsBottom - kRowsTop};
}

LightPanel::Target LightPanel::HitTest(int x, int y) const {
    if (y >= kSheetH) return Target::Outside;
    // Rows: generous targets, the whole control band height.
    for (int i = 0; i < 2; ++i) {
        const RowRects r = Row(i);
        const Rect band{0, r.minus.y - kHitPad, kScreenW, kControlH + 2 * kHitPad};
        if (!band.Contains(x, y)) continue;
        if (x < r.minus.x + r.minus.w + kGap / 2) return i == 0 ? Target::BrightMinus : Target::WarmMinus;
        if (x < r.plus.x - kGap / 2) return i == 0 ? Target::BrightSlider : Target::WarmSlider;
        if (x < r.button.x - kIconGap / 2) return i == 0 ? Target::BrightPlus : Target::WarmPlus;
        return i == 0 ? Target::Toggle : Target::Refresh;
    }
    return Target::None;
}

bool LightPanel::Step(Target target) {
    switch (target) {
        case Target::BrightMinus:
        case Target::BrightPlus: {
            const int before = light::Brightness();
            const bool was_on = light::IsOn();
            light::SetBrightness(before + (target == Target::BrightPlus ? 1 : -1));
            return light::Brightness() != before || !was_on;
        }
        case Target::WarmMinus:
        case Target::WarmPlus: {
            const int before = light::Warmth();
            light::SetWarmth(before + (target == Target::WarmPlus ? 1 : -1));
            return light::Warmth() != before;
        }
        default:
            return false;
    }
}

bool LightPanel::Drag(Target slider, int x) {
    if (slider == Target::BrightSlider) {
        const int before = light::Brightness();
        const bool was_on = light::IsOn();
        light::SetBrightness(ValueAt(Row(0).capsule, x));
        return light::Brightness() != before || !was_on;
    }
    const int before = light::Warmth();
    light::SetWarmth(ValueAt(Row(1).capsule, x));
    return light::Warmth() != before;
}

LightPanel::Action LightPanel::TouchDown(int x, int y, int64_t now_us) {
    pressed_ = HitTest(x, y);
    changed_ = false;
    bool changed = false;
    switch (pressed_) {
        case Target::BrightSlider:
        case Target::WarmSlider:
            changed = Drag(pressed_, x);
            break;
        case Target::BrightMinus:
        case Target::BrightPlus:
        case Target::WarmMinus:
        case Target::WarmPlus:
            changed = Step(pressed_);
            next_repeat_us_ = now_us + kRepeatDelayUs;
            break;
        default:
            break;
    }
    changed_ = changed;
    return changed ? Action::Changed : Action::None;
}

LightPanel::Action LightPanel::TouchHeld(int x, int y, int64_t now_us) {
    (void)y;
    bool changed = false;
    switch (pressed_) {
        case Target::BrightSlider:
        case Target::WarmSlider:
            changed = Drag(pressed_, x);
            break;
        case Target::BrightMinus:
        case Target::BrightPlus:
        case Target::WarmMinus:
        case Target::WarmPlus:
            if (now_us >= next_repeat_us_) {
                changed = Step(pressed_);
                next_repeat_us_ = now_us + kRepeatEveryUs;
            }
            break;
        default:
            break;
    }
    changed_ = changed_ || changed;
    return changed ? Action::Changed : Action::None;
}

LightPanel::Action LightPanel::TouchUp(int x, int y, bool swipe_up) {
    const Target pressed = pressed_;
    pressed_ = Target::None;
    if (pressed == Target::BrightSlider || pressed == Target::WarmSlider) {
        return changed_ ? Action::Settled : Action::None;
    }
    if (changed_) return Action::Settled; // - / +
    if (swipe_up) return Action::Close;
    const Target released = HitTest(x, y);
    if (released != pressed) return Action::None;
    switch (pressed) {
        case Target::Toggle:
            light::SetOn(!light::IsOn());
            return Action::Settled;
        case Target::Refresh:
            return Action::Refresh;
        case Target::Outside:
            return Action::Close;
        default:
            return Action::None;
    }
}

void LightPanel::Draw(Canvas& canvas) const {
    canvas.FillRect(SheetRect(), kSheet);

    // Header: the title, and the battery as on the bookshelf.
    canvas.DrawTextIn({kMargin, 0, kScreenW - 2 * kMargin, kBandH}, "フロントライト", kInk, Align::Left,
                      ui_font::Size::Large, ui_font::Weight::Bold);
    DrawBatteryStatus(canvas, kScreenW - kMargin, 0, kBandH, options_.battery, options_.charging);

    char value[16];
    BrightnessText(value, sizeof(value));
    SliderRow(canvas, 0, "明るさ", value, light::Brightness(), light::IsOn());
    const RowRects bright = Row(0);
    canvas.StrokeRoundRect(bright.button, kButtonRadius, kLine, kInk);
    SunIcon(canvas, bright.button, light::IsOn());

    std::snprintf(value, sizeof(value), "%d%%", light::Warmth());
    SliderRow(canvas, 1, "暖かさ", value, light::Warmth(), true);
    const RowRects warm = Row(1);
    canvas.StrokeRoundRect(warm.button, kButtonRadius, kLine, kInk);
    RefreshIcon(canvas, warm.button);

    // Grabber on the edge the sheet is pulled by, and the edge itself.
    canvas.FillRoundRect({(kScreenW - kGrabberW) / 2, kGrabberY, kGrabberW, kGrabberH}, kGrabberH / 2, kGrabber);
    canvas.FillRect({0, kSheetH - kRule, kScreenW, kRule}, kInk);
    drawn_on_ = light::IsOn();
}

void LightPanel::DrawControls(Canvas& canvas) const {
    char value[16];
    BrightnessText(value, sizeof(value));
    SliderRowChanging(canvas, 0, "明るさ", value, light::Brightness(), light::IsOn());
    if (light::IsOn() != drawn_on_) {
        // A drag or a step turned the light on: the sun follows.
        const RowRects bright = Row(0);
        canvas.FillRect(bright.button, kSheet);
        canvas.StrokeRoundRect(bright.button, kButtonRadius, kLine, kInk);
        SunIcon(canvas, bright.button, light::IsOn());
        drawn_on_ = light::IsOn();
    }
    std::snprintf(value, sizeof(value), "%d%%", light::Warmth());
    SliderRowChanging(canvas, 1, "暖かさ", value, light::Warmth(), true);
}

} // namespace ui
