/**
 * @file thumb_worker.h
 * @brief Background thumbnail making for the visible bookshelf page
 *        (ComInkOS src/util/ShelfThumbWorker).
 *
 * One low-priority task makes the missing thumbnails of the books it is
 * given, one at a time. A new list replaces the old one and cancels a book
 * no longer wanted; nothing starts until a short delay after the list
 * changed (the screen's own SD reads come first). Books that failed are
 * remembered until Forget() (e.g. after the PC changed the card).
 */

#pragma once

#include <string>
#include <vector>

#include "epub_index.h"

namespace shelf {
namespace thumb_worker {

/** @brief Start the task (once). */
void Start();

/**
 * @brief Make thumbnails for these books (the visible page), then the large
 *        covers of `covers` (the home screen).
 */
void SetWanted(const std::vector<std::string>& books, const std::vector<std::string>& covers = {});

/**
 * @brief Stop making thumbnails and wait for the task to be idle (before
 *        opening a book, USB disk, sleep, power off). Nothing starts again,
 *        a requested clean-up included, until the next SetWanted() /
 *        RequestPrune().
 */
void Pause();

/** @brief Thumbnails made since the last call. */
int TakeMade();

/** @brief Large covers made since the last call. */
int TakeCoversMade();

/**
 * @brief A book was opened (it went into the history): make its large
 *        cover later. Kept through Pause(), so it is made when the task runs
 *        again (the reading over), not while the reader reads the card.
 */
void RequestCover(const std::string& book);

/** @brief When idle, delete the large covers of books not in `keep` (the history). */
void RequestCoverPrune(const std::vector<std::string>& keep);

/** @brief Whether it is making one now or has wanted books left. */
bool Busy();

/** @brief Whether making this book's thumbnail failed before. */
bool Failed(const std::string& book);

/** @brief Forget the failures (the card's contents may have changed). */
void Forget();

/**
 * @brief When idle, delete thumbnails no book under `root` uses (PruneThumbs());
 *        after boot and after the PC had the card. `epub_root`: the EPUB
 *        bookshelf's folder, its thumbnails too ("" = not).
 */
void RequestPrune(const std::string& root, const std::string& epub_root = {});

// ---- EPUB books (docs/epub-ja.md) ----
//
// An EPUB among the wanted books (the EPUB bookshelf's page, the home
// screen's) is first read for the index (epub_index.h: its title, author,
// cover picture) when the index has no line for it as it is now; then its
// thumbnail is made from the cover picture (none without one).

/** @brief Reads an EPUB's information (opens the book; set by the app). */
using EpubReader = bool (*)(const std::string& book, epub_index::Info* info);
void SetEpubReader(EpubReader reader);
/** @brief EPUBs read into the index since the last call. */
int TakeIndexed();

} // namespace thumb_worker
} // namespace shelf
