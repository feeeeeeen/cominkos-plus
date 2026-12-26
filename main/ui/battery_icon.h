/**
 * @file battery_icon.h
 * @brief The battery as the screens show it: the bookshelf's and the
 *        frontlight panel's header status, and the small icon of the
 *        reading status bar.
 */

#pragma once

#include <cstdint>

#include "canvas.h"

namespace ui {

/**
 * @brief A battery outline (2 px, corners rounded to `radius`) with a nub on
 *        its right, filled to `level` percent `inset` px inside the outline.
 *        level < 0 (unknown) leaves it empty.
 */
void DrawBatteryIcon(Canvas& canvas, const Rect& body, int radius, int inset, int level, uint8_t ink);

/**
 * @brief A header's battery status ending at x = `right`, centered in the
 *        band {band_y, band_h}: "充電中" when charging, the level ("84%",
 *        "--%" when unknown) in the large font and a 44 x 22 battery. About
 *        150 px wide, 270 with "充電中". The bookshelf's header and the
 *        frontlight panel's.
 */
void DrawBatteryStatus(Canvas& canvas, int right, int band_y, int band_h, int level, bool charging);

/** @brief Width DrawBatteryStatus() takes. */
int BatteryStatusWidth(bool charging);

} // namespace ui
