/**
 * @file kept_screen.h
 * @brief The screen kept for a light sleep's wake (docs/power-ja.md
 *        stage 3a): what was kept before the sleep, and the decisions at the
 *        wake. No ESP-IDF here (the host tests build it).
 *
 * Before the sleep the page on screen (without the status bar) or the
 * bookshelf goes into a PSRAM frame of its own; at the wake it is shown
 * first, and only then is the book opened again, without a panel update.
 * The framebuffer is not touched for it before the sleep (the cover sleep
 * screen's CRC check, the power-off timer's relabel, stays as it was).
 */

#pragma once

#include <cstdint>
#include <string>

namespace kept_screen {

enum class Kind : uint8_t {
    None,  // nothing kept: the wake opens the book (or draws the bookshelf) as before
    Book,  // a book's page, without the status bar
    Shelf, // the bookshelf, header and all (redrawn at the wake)
    Home,  // the home screen, header and all (redrawn at the wake)
    // Stage E4 (docs/power-ja.md 3.3):
    EpubPage, // an EPUB's page with its status bar as it was (the book opened under it)
    Books,    // the EPUB bookshelf "書籍", header and all (redrawn at the wake)
};

struct Meta {
    Kind kind = Kind::None;
    std::string book; // Book: the open book's path
    int page = 0;     // Book: 0-based
    int half = 0;     // Book: 1 = the second half of a split image
    bool split = false;
    int page_count = 0;
    uint8_t waveforms = 0; // Book: viewer::WaveformSet of the book (its own settings)
    uint32_t crc = 0;      // of the kept frame
    uint32_t page_crc = 0; // EpubPage: of the page's frame without the status bar (epub_view::ShownPageCrc())
};

/** @brief Why the kept frame is not used at the wake ("" when it is). */
const char* WhyNotShown(const Meta& meta, bool frame_there, uint32_t crc_now, const std::string& wake_book);

/**
 * @brief After the book was opened again without a panel update: whether
 *        the panel (the kept page) shows what the reader now holds for the
 *        current screen. False means a redraw.
 * @param open_page / open_half The place the book opened at (its saved progress)
 * @param taken The page (and half) came from the read-ahead
 * @param taken_crc Its frame's CRC (as the kept one's: no status bar)
 */
bool SameScreen(const Meta& meta, int open_page, int open_half, bool taken, uint32_t taken_crc);

} // namespace kept_screen
