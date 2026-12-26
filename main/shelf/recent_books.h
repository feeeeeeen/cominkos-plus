/**
 * @file recent_books.h
 * @brief The books read lately (docs/home-ja.md):
 *        the history the home screen will show; its newest line is the book
 *        opened last (the bookshelf's bookmark, shelf/last_book.h).
 *
 * READER_DATA_DIR/recent.txt, UTF-8, one book a line, newest first, three
 * fields split by tabs: the kind ("comic"; "epub" later), when it was last
 * opened ("2026-11-28 21:05" when the clock is set, else "-"), the book's
 * full path. Written when a book is opened (it moves to the top; one line a
 * book); lines past the limit are dropped. Not on page turns. The place in
 * the book stays in the book's own progress file (not kept twice here).
 * Lines whose book is gone are not returned, and go at the next write.
 * Broken lines (no tabs, unknown kind, empty path) are skipped.
 *
 * Replaces last_book.txt: when recent.txt is not there and last_book.txt is,
 * its one book becomes the history (written to recent.txt, the old file
 * removed). Not removed by clearing the reading cache.
 *
 * No ESP-IDF here beyond logging (the host tests build it).
 */

#pragma once

#include <string>
#include <vector>

namespace shelf::recent_books {

/**
 * @brief How many books the history keeps at most: the device setting
 *        "最近読んだ本の冊数" (10 / 20 / 30) is passed to Touch();
 *        this is the default (the largest choice).
 */
constexpr int kMaxBooks = 30;

enum class Kind : unsigned char { Comic, Epub };

struct Entry {
    Kind kind = Kind::Comic;
    std::string when = "-"; // "YYYY-MM-DD HH:MM", or "-" when the clock was not set
    std::string path;
};

/** @brief The history, newest first, without books that are gone (and with last_book.txt taken over once). */
std::vector<Entry> Load();

/**
 * @brief Book `path` opened now: to the top (its older line goes), the list
 *        cut to `max`, books that are gone dropped. `when` as in Entry.
 * @return False when the path is refused (empty, a line break or a tab in
 *         it) or the file could not be written
 */
bool Touch(const std::string& path, const std::string& when, Kind kind = Kind::Comic, int max = kMaxBooks);

/** @brief Take one book out of the history (the book itself stays). False when it could not be written. */
bool Remove(const std::string& path);

/** @brief Empty the history (the file removed). */
bool Clear();

/** @brief The book opened last that is still there, or "". */
std::string Newest();
/** @brief The book of this kind opened last that is still there, or "" (each bookshelf's bookmark, stage E4). */
std::string NewestOf(Kind kind);

// ---- The parts, for the host tests ----

/** @brief Lines of recent.txt into entries (broken lines and repeated paths skipped). */
std::vector<Entry> Parse(const std::string& text);

/** @brief Entries into the file's text. */
std::string Format(const std::vector<Entry>& entries);

/** @brief `entry` to the top of `entries` (its older line goes), at most `max` kept. */
std::vector<Entry> MoveToFront(std::vector<Entry> entries, const Entry& entry, int max);

/** @brief Whether a book is there (default: stat()). The host tests set their own; nullptr: the default. */
using ExistsFn = bool (*)(const std::string& path);
void SetExistsForTest(ExistsFn exists);

} // namespace shelf::recent_books
