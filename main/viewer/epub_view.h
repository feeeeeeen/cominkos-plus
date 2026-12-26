/**
 * @file epub_view.h
 * @brief EPUB reading on the device (docs/epub-ja.md 7., 8.):
 *        the book's pages.
 *
 * One task of its own does all the work with the book and the fonts (its
 * stack in PSRAM; FreeType is called from it alone): opening, laying out
 * the chapters (components/epub), drawing pages into frames in PSRAM
 * (FreeType through components/text_font), the next and previous pages
 * ahead. The main task asks for a page, waits until its frame is ready
 * (usually already drawn ahead), copies it into the panel's framebuffer
 * and updates the panel; the task goes on drawing ahead meanwhile (its
 * drawing passes through the PSRAM gate).
 *
 * A long chapter is laid out page by page; the page asked for is drawn as
 * soon as it is laid out, the rest of the chapter after.
 *
 * Where each book was left: READER_DATA_DIR/epub_positions.txt (spine item
 * and the character there: the same place at any font size).
 *
 * The UI is temporary (the user: refined later). Called from the main task
 * only.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "page_view.h"
#include "text_panel.h"
#include "text_settings.h"
#include "toc_list.h"

namespace epub_view {

// The temporary list of SD:/books went in stage E4: the EPUB bookshelf
// (shelf/epub_shelf_view.h) took its place.

/** @brief A message over the whole screen, into `frame`. */
void MessageDraw(uint8_t* frame, const char* title, const char* detail);

// ---- Reading -----------------------------------------------------------------

/** @brief The values of a page for the status bar (docs/epub-ja.md). */
struct PageStatus {
    int page = 0;           // in the chapter, 0-based
    int page_count = -1;    // the chapter's pages; -1 while it is laid out
    int chapter = 0;        // the table of contents' entry, 1-based (0: before the first)
    int chapter_count = 0;
    int permille = 0;       // the share of the book before the page
    const char* title = ""; // the book's own title
    bool vertical = true;
};
/** @brief The app draws its status bar from these. */
using StatusDrawer = void (*)(uint8_t* frame, const PageStatus& status, const char* book_path);
void SetStatusDrawer(StatusDrawer drawer);
/** @brief Drawn over each page after the status bar (an open panel or slider); nullptr = none. */
using Overlay = void (*)(uint8_t* frame);
void SetOverlay(Overlay overlay);
/** @brief The page on screen (with the status bar and the overlay) into the framebuffer, no update. */
bool ComposeCurrent();
/**
 * @brief Takes the worker's notice that the page on screen has its chapter
 *        laid out now (docs/epub-ja.md).
 * @return true while the status bar on screen is out of date (shown before
 *         the page count, or a provisional chapter number): DrawStatus()
 *         and update the bar's band when nothing covers it. A full redraw of
 *         the page clears it.
 */
bool PollStatus();
/** @brief The status bar's values of the page on screen. */
PageStatus ShownStatus();
/** @brief The status bar alone into the framebuffer (the page under it kept), no update. */
bool DrawStatus();

// NoPage: no chapter of the book gives a page (unreadable, or copy-protected).
enum class OpenResult { Ok, NoFont, BadBook, NoMemory, NoTask, NoPage };

/**
 * @brief Open the book (the worker task started), lay out where it was
 *        left and show that page (GC16).
 * @param message gets a line for the screen when it fails
 */
/**
 * @brief A light sleep's wake (stage E4): the book opened under the page
 *        kept before the sleep. `page_crc`: that page's frame (no status
 *        bar, ShownPageCrc()); when the first page is the same, it goes into
 *        the framebuffer without a panel update (`*same` true; the caller
 *        updates the status bar's band), else it is shown as usual.
 */
struct QuietOpen {
    uint32_t page_crc = 0;
    bool* same = nullptr;
};
OpenResult Open(const std::string& path, std::string* message, const QuietOpen* quiet = nullptr);
/** @brief The CRC of the page on screen's frame (without the status bar); 0 when none. */
uint32_t ShownPageCrc();
/** @brief The file of the places read (READER_DATA_DIR/epub_positions.txt; the bookshelf reads it). */
const char* PositionsFile();
bool IsOpen();
const std::string& BookPath();
/** @brief Set in columns (right to left): the left is the next page. */
bool Vertical();

/** @brief The next (+1) or previous (-1) page, across chapters; false at the book's ends. */
bool Turn(int delta);
/** @brief The page on screen again (`refresh`). */
bool Redraw(viewer::Refresh refresh);
/** @brief Save the place, close the book, stop the task (memory freed). */
void Close();
/** @brief Save the place (the book stays open). */
bool SavePosition();

// ---- Stage E3: the text settings, the slider, the table of contents ----------

const epub::TextSettings& Settings();
/** @brief The text panel's values now (the fonts on the card, the weights of the chosen one). */
ui::TextPanel::Model PanelModel();
/**
 * @brief Change a text setting (TextField::Font: the index in PanelModel().fonts),
 *        save it, lay out again (or draw again) and show the same place (GL16,
 *        the overlay drawn).
 */
bool ApplySetting(epub::TextField field, uint8_t value);

/**
 * @brief Where the status bar is (the device settings): its band is kept
 *        free of text (TextSettings::Params()). Before Open() and after the
 *        settings close; with a book open and a new place, the chapter is
 *        laid out again at the same place (true; show it with Redraw()).
 */
bool SetStatusPlace(epub::TextSettings::StatusPlace place);
/** @brief The share of the book before the page on screen (0..1000). */
int Permille();
/** @brief The table of contents' title at a share (the slider's caption). */
std::string TitleAtPermille(int permille);
/** @brief Jump to a share of the book (the slider). */
bool GotoPermille(int permille);
/** @brief The table of contents (or the chapters by number), and the current entry (-1: none). */
void TocEntries(std::vector<ui::TocList::Entry>* entries, int* current);
/** @brief Jump to an entry of TocEntries(). */
bool GotoToc(int index);
/** @brief The book's pages are set in columns now (the settings' 組み方 or the book's own). */
bool BookVertical();

}  // namespace epub_view
