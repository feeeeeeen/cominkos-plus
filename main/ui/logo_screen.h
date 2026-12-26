/**
 * @file logo_screen.h
 * @brief The picture sleep and power-off screens (ComInkOS's LogoScreen;
 *        device setting "スリープ画面" ダーク / ライト, and every power off
 *        without the cover). Layout (docs/ui-ja.md): the picture (ui/sleep_images.h, the
 *        screen's width) in the middle; under it the mark's symbol and word
 *        on one line (ui/sleep_badge.h), and under that, small, the name and
 *        the firmware version. No status text: the picture says it too.
 */

#pragma once

#include "canvas.h"
#include "sleep_badge.h"

namespace ui {

/** @brief Draw the whole screen (black page for `dark`, else white). */
void DrawLogoScreen(Canvas& canvas, SleepMark mark, bool dark, const char* version);

/** @brief Where the picture and the two lines go (for the checks). */
struct LogoLayout {
    Rect picture;
    Rect state;   // the symbol and the word
    Rect name;    // "ComInkOS Plus  <version>"
};
LogoLayout LogoScreenLayout(const Canvas& canvas, SleepMark mark);

} // namespace ui
