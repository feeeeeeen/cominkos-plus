/**
 * @file last_book.h
 * @brief The book opened last (docs/shelf-ja.md 7.), for the
 *        bookmark on the bookshelf.
 *
 * Since 2026-11-28 (docs/home-ja.md) the newest line of the
 * history (shelf/recent_books.h, READER_DATA_DIR/recent.txt) that is still
 * there; last_book.txt is taken over into it once. Not the book the device
 * reopens after sleep (main/app/resume_book.h), and not removed by clearing
 * the reading cache (system_info::ClearReadingCache()).
 */

#pragma once

#include <string>

namespace shelf::last_book {

/**
 * @brief Book `path` opened: to the top of the history. `when`: the time
 *        it was opened ("YYYY-MM-DD HH:MM"), "-" when the clock is not set;
 *        `max`: how many books the history keeps.
 * @return False when the path is refused or the file could not be written
 */
bool Record(const std::string& path, const std::string& when = "-", int max = 30);

/** @brief The book opened last that is still there, or "" when there is none. */
std::string Load();

/**
 * @brief Whether `folder` holds `book`, directly or in a subfolder
 *        ("/sdcard/comics" holds "/sdcard/comics/A/b.cbz"; a folder does not
 *        hold itself, and "/sdcard/com" does not hold it).
 */
bool FolderContains(const std::string& folder, const std::string& book);

} // namespace shelf::last_book
