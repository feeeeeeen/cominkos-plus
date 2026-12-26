/**
 * @file sleep_badge.h
 * @brief The mark over the cover sleep screen (docs/power-ja.md):
 *        a cover alone does not tell a sleeping device from a stuck one; and
 *        over the cover power-off screen (docs/power-ja.md).
 *        (docs/ui-ja.md 7.): a small rounded label in the bottom right corner, a
 *        symbol and a word: the moon and "Sleep", the power symbol and
 *        "Power off". Both in one rectangle (the wider word's), so the
 *        power-off timer swaps one for the other in place.
 */

#pragma once

#include "canvas.h"

namespace ui {

/** @brief Which mark: the sleep's or the power off's. */
enum class SleepMark : uint8_t { Sleep, PowerOff };

/** @brief The mark's word ("Sleep" / "Power off"; the small font). */
const char* SleepMarkWord(SleepMark mark);

/** @brief The symbol and the word on one line (the mark, and the picture screen's line): its width. */
int SleepMarkLineWidth(SleepMark mark);

/** @brief Draw the symbol and the word on one line, left at x, centred on y_mid, in `level`. */
void DrawSleepMarkLine(Canvas& canvas, int x, int y_mid, SleepMark mark, uint8_t level);

/** @brief Where the mark goes: the bottom right corner (the same for both marks). */
Rect SleepBadgeRect(const Canvas& canvas);

/** @brief Draw it: white, a black outline, the symbol and the word in black, rounded. */
void DrawSleepBadge(Canvas& canvas, SleepMark mark = SleepMark::Sleep);

/** @brief The same in a given rectangle (symbol and word centred together). */
void DrawSleepBadgeIn(Canvas& canvas, const Rect& r, SleepMark mark);

/**
 * @brief The panel shows the sleep mark: show `mark` there instead, in the
 *        same rectangle, changing only the pixels where the two marks differ
 *        (the symbol and the word). `front` / `back`: the EPDiy framebuffers
 *        (next / what the panel shows); `scratch`: a frame of the same size,
 *        overwritten. Outside those pixels front is set to back, so an area
 *        update drives nothing else; there back is set to the sleep mark
 *        (right also when back no longer knows the panel: after a deep
 *        sleep, a new white framebuffer; the cover around the mark stays).
 * @return The rectangle to update.
 */
Rect RelabelSleepBadge(Canvas& front, Canvas& back, Canvas& scratch, SleepMark mark = SleepMark::PowerOff);

} // namespace ui
