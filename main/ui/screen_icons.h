/**
 * @file screen_icons.h
 * @brief The headers' ways to the other screens (stage E4,
 *        docs/ui-ja.md 3.): the house (the home screen,
 *        icons.h), the comics' bookshelf (covers in a grid) and the books
 *        (EPUB: a page of lines), each kIconSize square.
 */
#pragma once

#include "canvas.h"

namespace ui {

constexpr int kScreenIconSize = 28;
/** @brief The tap area a header gives an icon (its height the header's). */
constexpr int kScreenIconTapW = kScreenIconSize + 28;

/** @brief The home screen's house with its top-left at (x, y). */
void DrawHomeIcon(Canvas& canvas, int x, int y, uint8_t level);
/** @brief The comics' bookshelf: four covers in a 2 x 2 grid. */
void DrawComicsIcon(Canvas& canvas, int x, int y, uint8_t level);
/** @brief The books (EPUB): a page with lines of text, its corner folded. */
void DrawBooksIcon(Canvas& canvas, int x, int y, uint8_t level);

}  // namespace ui
