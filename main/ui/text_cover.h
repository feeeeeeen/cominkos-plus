/**
 * @file text_cover.h
 * @brief The cover of a book without a cover picture (stage E4,
 *        docs/epub-ja.md): its title and author in a frame,
 *        drawn wherever such a cover is shown (the home screen's covers, the
 *        sleep and power-off screens).
 *
 * The frame is the one chosen from samples: a double line with
 * scooped corners and a dot in each, as a novel's cover under its jacket;
 * the title is a little above the middle, the author below it. The frame is
 * this one function, whatever shows such a cover calls it.
 *
 * The title and the author come from the card (the small font has every
 * character; the large one only the fixed text): drawn in the small font,
 * twice its size on a large cover (each pixel of the glyph as 2 x 2).
 * Integers only.
 */
#pragma once

#include <string>

#include "canvas.h"

namespace ui {

/** @brief The text cover over `r` (the whole of it painted). `author` may be empty. */
void DrawTextCover(Canvas& canvas, const Rect& r, const std::string& title, const std::string& author);

/** @brief The scale DrawTextCover() draws the title at in a cover `w` wide (1 or 2; for the checks). */
int TextCoverScale(int w);

/**
 * @brief One line in the small font at `scale` (each glyph pixel a
 *        scale x scale block), its top-left at (x, y); its width is
 *        ui_font::TextWidth(text, Small) * scale.
 */
void DrawTextScaled(Canvas& canvas, int x, int y, const std::string& text, uint8_t level, int scale);

}  // namespace ui
