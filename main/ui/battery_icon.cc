/**
 * @file battery_icon.cc
 * @brief The battery icon and the header battery status (battery_icon.h).
 */

#include "battery_icon.h"

#include <algorithm>
#include <cstdio>

namespace ui {

namespace {

constexpr uint8_t kBlack = 0;

// The header status (the bookshelf's since 2026-11-22).
constexpr int kBodyW = 44;
constexpr int kBodyH = 22;
constexpr int kNubW = 4;
constexpr int kTextW = 90;     // "100%"
constexpr int kChargeW = 110;  // "充電中"
constexpr int kSpace = 8;

} // namespace

void DrawBatteryIcon(Canvas& canvas, const Rect& body, int radius, int inset, int level, uint8_t ink) {
    // Nub: a third of the body's height (at least 6 px), half the inset wide.
    const int nub_h = std::max(6, (body.h * 5 / 11) & ~1);
    const int nub_w = std::max(2, body.h / 5);
    canvas.StrokeRoundRect(body, radius, 2, ink);
    canvas.FillRect({body.x + body.w, body.y + (body.h - nub_h) / 2, nub_w, nub_h}, ink);
    if (level < 0) return;
    const int inner = body.w - 2 * inset;
    const int fill = level <= 0 ? 0 : std::max(2, inner * std::min(level, 100) / 100);
    canvas.FillRect({body.x + inset, body.y + inset, fill, body.h - 2 * inset}, ink);
}

void DrawBatteryStatus(Canvas& canvas, int right, int band_y, int band_h, int level, bool charging) {
    const int body_x = right - kNubW - kBodyW;
    const int body_y = band_y + (band_h - kBodyH) / 2 - 1;
    DrawBatteryIcon(canvas, {body_x, body_y, kBodyW, kBodyH}, 0, 4, level < 0 ? -1 : std::clamp(level, 0, 100),
                    kBlack);
    char text[16] = "--%";
    if (level >= 0) std::snprintf(text, sizeof(text), "%d%%", std::clamp(level, 0, 100));
    canvas.DrawTextIn({body_x - kSpace - kTextW, band_y, kTextW, band_h}, text, kBlack, Align::Right);
    if (charging) {
        canvas.DrawTextIn({body_x - kSpace - kTextW - kSpace - kChargeW, band_y, kChargeW, band_h}, "充電中", kBlack,
                          Align::Right);
    }
}

int BatteryStatusWidth(bool charging) {
    return charging ? 270 : 150;
}

} // namespace ui
