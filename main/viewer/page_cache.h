/**
 * @file page_cache.h
 * @brief Read-ahead of CBZ pages into finished panel frames.
 *
 * Follows PaperS3BookReader's comic/page_loader idea (a window of decoded
 * pages around the reader, current page first, out-of-window pages
 * evicted), reduced to one worker task: it extracts, decodes, resizes,
 * quantizes and lays out each page into one of kSlots PSRAM frames that
 * are allocated once when the book opens. A page turn then only copies a
 * frame and updates the panel.
 *
 * Once started, only the worker touches the CbzBook; stop the cache
 * before closing the book.
 *
 * 見開きの分割 (ViewSettings::split): a page (an image of the
 * book) may make two screens, its halves. The worker then holds two slots
 * for the page it prepares (the second freed when the image is not wide);
 * the window still counts pages, so with many split images it holds fewer
 * pages ahead (a page nearer the reader may take the slot of one farther
 * inside the window). Without split nothing changes.
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "page_view.h"

namespace viewer {

class CbzBook;

namespace page_cache {

constexpr int kAhead = 4;   // Pages kept ready after the current one
constexpr int kBehind = 4;  // Pages kept ready before it
constexpr int kSlots = kAhead + kBehind + 1;

/** @brief What the worker recorded about a prepared page, for the log. */
struct PageInfo {
    char name[128] = {};
    size_t bytes = 0;     // Compressed image size
    int extract_ms = 0;
    bool deflated = false; // the ZIP entry was compressed (inflated in extract_ms)
    ViewStats stats;      // Decode / resize / quantize / layout times (update_ms unused)
    bool stored = false;  // read back from the page store (page_store.h): nothing was decoded
    int store_ms = 0;     // that read's time
    bool split = false;   // the image was split: half 1 is the second screen of this page
    // How it was made: "stored" (page store), "full" (from the book),
    // "decoded" / "shaped" (from the kept pictures, SetMemoPage()).
    const char* made = "full";
};

/**
 * @brief Allocate the frames and start the worker around page `first`.
 * @param book Open book; must stay open until Stop()
 */
bool Start(CbzBook* book, int page_count, const ViewSettings& settings, int first);

/**
 * @brief Stop the worker (cancelling its page) and free the frames.
 * @return False when the worker did not end in time (10 s): it still uses
 *         the frames, the page store and the book, so the caller must keep
 *         those open. It ends after its page; call Stop() again to wait for
 *         it again. Start() fails while it runs.
 */
bool Stop();

/**
 * @brief Use new image settings: drops every prepared page (and the one in
 *        progress) so they are prepared again with `settings`.
 */
void SetSettings(const ViewSettings& settings);

/** @brief The reader moved to `page`: refocus the window, cancel out-of-window work. */
void SetCurrent(int page);

/**
 * @brief Prepare only the current page, not the window around it (the page
 *        slider: ComInkOS PageLoader::setFocusOnly). Work on any other page
 *        is cancelled; turning it off fills the window again.
 */
void SetFocusOnly(bool on);

/**
 * @brief Wait until `page` is prepared and copy its frame into `dest`.
 * @param dest FrameBytes() bytes (e.g. the EPDiy framebuffer)
 * @param was_ready Optional; true when the page was already prepared
 * @param half 1: the second screen of a split image (false at once when
 *             the page turned out not to be split)
 * @return False when the page failed to load, or on timeout
 */
bool Take(int page, uint8_t* dest, PageInfo* info, bool* was_ready, int timeout_ms, int half = 0);

/** @brief Where a page stands: prepared, failed (kept so until Retry()), or not there yet. */
enum class PageState : uint8_t { Ready, Failed, Pending };
PageState Look(int page, int half = 0);

/**
 * @brief Prepare a page that failed once more (the worker never does so by
 *        itself: a broken page would be tried forever).
 * @return False when the page is not in the failed state
 */
bool Retry(int page);

/** @brief Pages prepared now (for the log). */
int ReadyCount();

/**
 * @brief Keep page `page`'s pictures between its renders (page_render.h,
 *        2026-11-26: while the image quality panel is open), and prepare no
 *        other page meanwhile (they are made again after each change: not
 *        while the user is still choosing; and the kept pictures need the
 *        PSRAM). -1: keep nothing, the window as before. The worker frees
 *        what it kept when this changes.
 */
void SetMemoPage(int page);

} // namespace page_cache
} // namespace viewer
