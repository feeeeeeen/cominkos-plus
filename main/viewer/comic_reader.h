/**
 * @file comic_reader.h
 * @brief Minimal reader for the bring-up skeleton: the first CBZ found on the
 *        SD card, one page at a time.
 */

#pragma once

#include <cstdint>

#include "page_view.h"

namespace viewer {

/**
 * @brief Find the first CBZ in /sdcard/comics, then /sdcard (natural order).
 * @param out Buffer for the full path
 * @return True when one was found
 */
bool FindFirstCbz(char* out, int out_size);

/**
 * @brief Open a book at the page it was left on, with its own settings
 *        (READER_DATA_DIR/books/<hash>.bin), and show that page.
 * @return False when the archive cannot be opened, the page cache cannot
 *         start, the book before it could not be closed, or the panel update
 *         failed. A page that cannot be made does not fail the opening: it is
 *         shown as a plain "cannot be shown" page (see ReaderTurn()).
 */
bool ReaderOpen(const char* path);

/** @brief Where ReaderOpenQuiet() opened the book, and the frame it took there. */
struct QuietOpen {
    int page = 0;       // the saved place (0-based)
    int half = 0;       // 1: the second half of a split image
    bool split = false; // the page's image is split
    bool taken = false; // the page (and half) came from the read-ahead into `work`
    uint32_t crc = 0;   // of `work` (esp_rom_crc32_le) when taken
};

/**
 * @brief Open a book as ReaderOpen() does, but without a panel update (a
 *        light sleep's wake, docs/power-ja.md: the
 *        page kept before the sleep is on the panel already, a full GC16).
 *        The saved page's frame (no status bar) is taken into `work`
 *        (FrameBytes() bytes); the reader is left as after ShowPage() with
 *        a GC16 there. The caller compares, and calls ReaderRedraw() when
 *        the panel does not show that frame.
 * @return False as ReaderOpen() when the book cannot be opened
 */
bool ReaderOpenQuiet(const char* path, uint8_t* work, QuietOpen* result);

/**
 * @brief Copy the current screen's prepared frame (no status bar, no
 *        overlay) into `dest` (FrameBytes() bytes), waiting at most
 *        `timeout_ms`; the framebuffer is not touched. For the light sleep's
 *        kept page.
 * @return False with no book, on the "cannot be shown" page, or when the
 *         frame did not come in time
 */
bool ReaderKeepPage(uint8_t* dest, int timeout_ms);

/** @brief The half of the current page on screen (1: the second of a split image), and whether it is split. */
int ReaderHalf();
bool ReaderPageSplit();

/** @brief The waveforms the open book's pages are shown with (its own settings). */
WaveformSet ReaderWaveforms();

/** @brief Save the open book's page and its own settings. */
bool ReaderSaveProgress();

/**
 * @brief How the page last shown was made, as a few lines of text: book,
 *        page, the effective settings, source and decoded sizes (for a
 *        screenshot's note). Empty before the first page.
 */
const char* ReaderPageNote();

/**
 * @brief Read a book's saved place without opening it (for the bookshelf).
 * @return False when the book has never been opened
 */
bool ReaderReadProgress(const char* book_path, int* page, int* page_count);

/**
 * @brief Delete the reading places of before the 16 folders (books/<hash>.bin,
 *        2026-11-30, docs/storage-ja.md 2.3; not read any
 *        more), once: a mark then says it is done. The thumbnail task's
 *        clean-up does it, when idle.
 * @param cancel Optional; stops it (the rest next time)
 * @return True when done (now or before)
 */
bool ReaderPruneOldPlaces(const volatile bool* cancel);

/** @brief The open book's path ("" when none). */
const char* ReaderBookPath();

/**
 * @brief Close the book (releases its file on the SD card).
 * @return False when the page worker did not stop in time (10 s): it is
 *         still reading the book, so nothing was closed and the book stays
 *         open (ReaderIsOpen()); call again later. Before the card goes away
 *         regardless (sleep, power off) there is nothing more to do.
 */
bool ReaderClose();

/** @brief Whether a book is open. */
bool ReaderIsOpen();

/**
 * @brief Show the page `delta` pages away (clamped to the book).
 *
 * A page that cannot be made is shown as a plain page saying so; the reader
 * is on that page all the same (ReaderPage(), saved progress), so the next
 * turn moves on. It is made once more when the reader comes back to it (once
 * per opening of the book) and on ReaderRedraw().
 * @return True when the reader moved and the panel shows the page (or that
 *         plain page); false at either end of the book, with no book, or
 *         when the panel update failed.
 */
bool ReaderTurn(int delta);

/** @brief Show page `index` (clamped to the book); returns as ReaderTurn(), true when already there. */
bool ReaderJump(int index);

/**
 * @brief Start preparing page `index` without showing it (the page slider's
 *        knob rests there); the next ReaderJump() there finds it ready.
 */
void ReaderPrefetch(int index);

/** @brief Prepare only the page asked for, not its neighbours (page_cache::SetFocusOnly). */
void ReaderSetFocusOnly(bool on);

/** @brief The page on screen (0-based) and the book's page count. */
int ReaderPage();
int ReaderPageCount();

/**
 * @brief Something drawn over every page shown from now on (the page
 *        slider), into the framebuffer before the panel update; nullptr = none.
 */
using ReaderOverlay = void (*)(uint8_t* frame);
void ReaderSetOverlay(ReaderOverlay overlay);

/**
 * @brief Drawn over every page of every book before the panel update (and
 *        when the page is composed under a panel), before the overlay above:
 *        the reading status bar. `page` is 0-based. Set once; nullptr = none.
 */
using ReaderStatusDrawer = void (*)(uint8_t* frame, int page, int page_count, const char* book_path);
void ReaderSetStatusDrawer(ReaderStatusDrawer drawer);

/** @brief Show the current page again. */
bool ReaderRedraw();

/**
 * @brief Copy the current page's prepared frame into the EPDiy framebuffer
 *        without updating the panel (to draw something over it).
 * @return False when no book is open or the page is not available
 */
bool ReaderComposeCurrent(int timeout_ms = 30000);

/**
 * @brief Copy page `index`'s prepared frame (made as for reading: the book's
 *        image settings, from the page store when it is there) into the
 *        EPDiy framebuffer, without the status bar or the overlay and
 *        without updating the panel; the current page stays. For the sleep
 *        screen's cover (the book is closed next). The read-ahead moves to
 *        `index`. A split image (見開きの分割) gives its first half: with
 *        "右から", the right one, the cover's side.
 * @return False when no book is open, or the page failed or did not come in time
 */
bool ReaderComposePage(int index, int timeout_ms);

/**
 * @brief While the image quality panel is open (*        docs/ui-ja.md): keep the current page's
 *        decoded and shrunk pictures between its renders, so a changed value
 *        is applied from the step it changes; no other page is prepared
 *        meanwhile. Off frees them. Cheap to call every loop.
 */
void ReaderSetQualityMemo(bool on);

/** @brief How the page last composed or shown was made ("stored", "full", "decoded", "shaped"; for the log). */
const char* ReaderLastMade();

/**
 * @brief Like ReaderApplySettings(), but only rebuilds the prepared pages
 *        when image settings changed; does not update the panel.
 */
void ReaderUpdateSettings();

/** @brief This project's folder on the SD card (settings, per-book data). */
#ifndef READER_DATA_DIR // the host tests use a folder of their own
#define READER_DATA_DIR "/sdcard/.cominkos-plus"
#endif

/** @brief Create READER_DATA_DIR if missing; false when the card is not usable. */
bool ReaderEnsureDataDir();

/** @brief Load the global reading settings from READER_DATA_DIR (defaults if absent). */
void ReaderLoadSettings();

/** @brief Save the global reading settings to READER_DATA_DIR. */
bool ReaderSaveSettings();

/**
 * @brief Apply the current reading settings to the open book: image settings
 *        rebuild the prepared pages; the current page is shown again.
 */
void ReaderApplySettings();

} // namespace viewer
