/**
 * @file status_bar.h
 * @brief Reading status bar: a white band over the top or bottom of the page
 *        with the page number, the read share, the book's name and the
 *        battery (and the clock), and a progress bar along the screen edge (ComInkOS's comic
 *        status bar items, without chapters).
 *
 * Drawn over the page in the frame before each update (the page itself keeps
 * its size, so stored pages stay valid); most comic pages leave a white
 * margin of 100 px or more above and below where it fits.
 */

#pragma once

#include <string>

#include "canvas.h"

namespace ui {

struct ReadingStatus {
    int page = 0;        // 0-based
    int page_count = 0;
    std::string title;   // the book's name
    int battery = -1;    // 0..100, -1 = unknown
    bool charging = false;
    int hour = -1;       // the clock; -1 = not set (not shown)
    int minute = -1;
    // EPUB (docs/epub-ja.md); the
    // defaults draw the comic's bar as before.
    bool page_count_known = true;  // false: "12" alone (the chapter is still being laid out)
    int chapter = 0;               // 1-based; 0: none ("章 3/33" before the page)
    int chapter_count = 0;
    int permille = -1;             // the share read (0..1000) for the percent and the bar; -1: page / page_count
    bool right_to_left = true;     // the bar's read part grows from the right
};

struct StatusBarStyle {
    enum class Position : uint8_t { Hidden, Bottom, Top } position = Position::Bottom;
    bool page_count = true;
    bool percent = true;
    bool progress = true;
    int thickness = 1; // progress bar: 0 thin, 1 medium, 2 thick
    bool title = false;
    bool battery = true;
    bool clock = false;  // "21:05", left of the battery
};

/** @brief The band the bar covers (empty when hidden). */
Rect StatusBarRect(const StatusBarStyle& style);

/** @brief Draw the bar into `canvas` (a portrait canvas over the frame). */
void DrawStatusBar(Canvas& canvas, const ReadingStatus& status, const StatusBarStyle& style);

} // namespace ui
