/**
 * @file library.h
 * @brief Book folder listing for the bookshelf (docs/shelf-ja.md).
 *
 * Folders first, then books, each in natural order (volume 2 before 10);
 * the comics' books by their titles, the EPUB books by file name.
 * Books are .cbz / .zip; names starting with "." (hidden files, this
 * project's data folder) are skipped.
 */

#pragma once

#include <string>
#include <vector>

namespace shelf {

/** @brief The bookshelf folder before the device settings are read (device_settings::ShelfFolder()). */
constexpr const char* kRoot = "/sdcard/comics";

struct Entry {
    std::string name; // File or folder name
    std::string path; // Full path
    bool dir = false;
};

/** @brief Whether `name` is a book this firmware opens. */
bool IsBookName(const char* name);

/**
 * @brief List `dir` for the comics' bookshelf. False when it cannot be read.
 *        Folders first, by name; then books by their title (BookTitle(), the
 *        name the bookshelf shows), books of the same title by file name
 *       . Names compare with ShelfNameLess().
 */
bool ListFolder(const std::string& dir, std::vector<Entry>* out);

/**
 * @brief The bookshelf's name order: as viewer::NaturalLess() (numbers by
 *        value, ASCII letters without case), and full-width digits (０-９)
 *        are numbers too, mixed with ASCII ones ("２巻" before "１０巻").
 *        Other characters by their UTF-8 bytes (no reading order).
 */
bool ShelfNameLess(const char* a, const char* b);

/** @brief Whether `name` is an EPUB (".epub"; the EPUB bookshelf, stage E4). */
bool IsEpubName(const char* name);
/**
 * @brief List `dir` for the EPUB bookshelf: its folders and .epub books,
 *        folders first, each by file name in viewer::NaturalLess() order.
 */
bool ListEpubFolder(const std::string& dir, std::vector<Entry>* out);
/**
 * @brief Whether `dir` holds an EPUB, in it or in a folder below (4 levels
 *        at most; the first one found ends the walk). False when it cannot
 *        be read (no folder): the role ホーム leaves the EPUB bookshelf out.
 */
bool HasEpubBooks(const std::string& dir, int depth = 0);

/**
 * @brief The book whose cover stands for a folder: the first book in
 *        listing order, looking into subfolders (at most `max_books` books
 *        are offered to `usable`, which picks the first one that has or can
 *        get a thumbnail).
 * @param chosen Optional: the book chosen for a folder ("" = none;
 *        folder_cover.h). Every folder of the walk offers its chosen book
 *        first, when it is there: a choice in a subfolder carries up to the
 *        folders above it (docs/shelf-ja.md).
 */
bool FindFolderCover(const std::string& dir, std::string* book, bool (*usable)(const std::string&),
                     int max_books = 8, std::string (*chosen)(const std::string& dir) = nullptr);

/**
 * @brief Display name: a folder's name as it is; a book's BookTitle().
 *        The comics' listing is in this order (ListFolder()); saved data
 *        keeps using the path.
 */
std::string DisplayName(const Entry& entry);

/**
 * @brief A book's title from its file name or path (docs/shelf-ja.md 3.):
 *        the folders and the extension removed, then from the front, again and
 *        again, spaces (half- and full-width) and a bracketed part ([...],
 *        ［...］, (...), （...）, closed by its own kind of bracket). An
 *        unclosed bracket stops it. When nothing is left, the name without
 *        its extension.
 */
std::string BookTitle(const std::string& name_or_path);

} // namespace shelf
