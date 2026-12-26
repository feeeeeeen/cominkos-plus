/**
 * @file logo_screen.cc
 * @brief The picture sleep and power-off screens (see logo_screen.h).
 */

#include "logo_screen.h"

#include <string>

#include "sleep_images.h"

namespace ui {

namespace {

constexpr int kStateH = 40;  // the symbol and word line
constexpr int kLineGap = 12;
constexpr int kNameH = 32;   // the small font's line
constexpr int kBelow = 40;   // from the picture to the first line
constexpr uint8_t kBlack = 0;
constexpr uint8_t kWhite = 15;

} // namespace

LogoLayout LogoScreenLayout(const Canvas& canvas, SleepMark mark) {
    const int w = canvas.Width();
    const int size = kSleepImageSize;
    LogoLayout l;
    l.picture = {(w - size) / 2, (canvas.Height() - size) / 2, size, size};
    const int line_w = SleepMarkLineWidth(mark);
    const int y = l.picture.y + size + kBelow;
    l.state = {(w - line_w) / 2, y, line_w, kStateH};
    l.name = {0, y + kStateH + kLineGap, w, kNameH};
    return l;
}

void DrawLogoScreen(Canvas& canvas, SleepMark mark, bool dark, const char* version) {
    const bool off = mark == SleepMark::PowerOff;
    const uint8_t* picture = off ? (dark ? kPowerOffDark : kPowerOffLight) : (dark ? kSleepDark : kSleepLight);
    const uint8_t ink = dark ? kWhite : kBlack;
    const uint8_t muted = dark ? 10 : 6;
    const LogoLayout l = LogoScreenLayout(canvas, mark);
    canvas.Fill(dark ? kBlack : kWhite);
    canvas.DrawPacked(l.picture.x, l.picture.y, l.picture.w, l.picture.h, picture);
    DrawSleepMarkLine(canvas, l.state.x, l.state.y + l.state.h / 2, mark, ink);
    const std::string name = std::string("ComInkOS Plus  ") + version;
    canvas.DrawTextIn(l.name, name.c_str(), muted, Align::Center, ui_font::Size::Small);
}

} // namespace ui
