/**
 * @file sleep_badge.cc
 * @brief The cover sleep and power-off screens' mark (see sleep_badge.h).
 */

#include "sleep_badge.h"

#include <algorithm>

#include "icons.h"

namespace ui {

namespace {

constexpr int kH = 44;       // the small font's 24 px line with air
constexpr int kPadX = 16;    // symbol / word to the outline
constexpr int kGap = 10;     // symbol to word
constexpr int kMargin = 28;  // from the screen's right and bottom edges
constexpr int kRadius = 12;
constexpr int kOutline = 3;  // black: shows on a white page and on a dark one
constexpr uint8_t kBlack = 0;
constexpr uint8_t kWhite = 15;
constexpr ui_font::Size kSmall = ui_font::Size::Small;

static_assert(icons::kMoonW == icons::kPowerW && icons::kMoonH == icons::kPowerH, "one symbol size");
constexpr int kSymbol = icons::kMoonW;

} // namespace

const char* SleepMarkWord(SleepMark mark) {
    return mark == SleepMark::Sleep ? "Sleep" : "Power off";
}

int SleepMarkLineWidth(SleepMark mark) {
    return kSymbol + kGap + ui_font::TextWidth(SleepMarkWord(mark), kSmall);
}

void DrawSleepMarkLine(Canvas& canvas, int x, int y_mid, SleepMark mark, uint8_t level) {
    const uint8_t* bits = mark == SleepMark::Sleep ? icons::kMoon : icons::kPower;
    canvas.DrawMask(x, y_mid - kSymbol / 2, kSymbol, kSymbol, bits, level);
    const int line = ui_font::LineHeight(kSmall);
    canvas.DrawTextIn({x + kSymbol + kGap, y_mid - line / 2, SleepMarkLineWidth(mark), line}, SleepMarkWord(mark),
                      level, Align::Left, kSmall);
}

Rect SleepBadgeRect(const Canvas& canvas) {
    const int w =
        2 * kPadX + std::max(SleepMarkLineWidth(SleepMark::Sleep), SleepMarkLineWidth(SleepMark::PowerOff));
    return {canvas.Width() - kMargin - w, canvas.Height() - kMargin - kH, w, kH};
}

void DrawSleepBadge(Canvas& canvas, SleepMark mark) {
    DrawSleepBadgeIn(canvas, SleepBadgeRect(canvas), mark);
}

void DrawSleepBadgeIn(Canvas& canvas, const Rect& r, SleepMark mark) {
    canvas.FillRoundRect(r, kRadius, kWhite);
    canvas.StrokeRoundRect(r, kRadius, kOutline, kBlack);
    DrawSleepMarkLine(canvas, r.x + (r.w - SleepMarkLineWidth(mark)) / 2, r.y + r.h / 2, mark, kBlack);
}

Rect RelabelSleepBadge(Canvas& front, Canvas& back, Canvas& scratch, SleepMark mark) {
    const Rect r = SleepBadgeRect(front); // the sleep mark's place and size
    // Both marks on white, compared there: the outline's blended edge
    // pixels depend on what is under them, the symbols' and words' do not.
    scratch.FillRect(r, kWhite);
    DrawSleepBadgeIn(scratch, r, SleepMark::Sleep);
    front.FillRect(r, kWhite);
    DrawSleepBadgeIn(front, r, mark);
    for (int y = r.y; y < r.y + r.h; ++y) {
        for (int x = r.x; x < r.x + r.w; ++x) {
            if (front.GetPixel(x, y) == scratch.GetPixel(x, y)) {
                front.SetPixel(x, y, back.GetPixel(x, y)); // as the panel is: not driven
            } else {
                back.SetPixel(x, y, scratch.GetPixel(x, y)); // the sleep mark's pixel there
            }
        }
    }
    return r;
}

} // namespace ui
