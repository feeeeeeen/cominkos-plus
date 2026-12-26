/**
 * @file folder_cover.h
 * @brief Books chosen as folder covers (docs/shelf-ja.md): a
 *        book's long press on the bookshelf, "フォルダのサムネイルに使用",
 *        makes it the cover of the folder it is in.
 *
 * READER_DATA_DIR/folder_covers.txt: a line a folder, "<folder path>\t<book
 * file name>\n" (UTF-8), the newest last. Nothing is written into the books'
 * folders. Not removed by clearing the reading cache. Lines whose book is
 * gone are dropped when the file is written next; at most kMaxRows lines
 * (the oldest go). Read once and kept (Invalidate() after the card may have
 * changed). Main task only.
 */

#pragma once

#include <string>

namespace shelf::folder_cover {

constexpr int kMaxRows = 500;

/** @brief The book chosen for `folder` (full path), or "" when none. Does not check that it exists. */
std::string Get(const std::string& folder);

/**
 * @brief Make `book` the cover of the folder it is in (replaces that
 *        folder's choice).
 * @return False when the file could not be written
 */
bool Set(const std::string& book);

/** @brief Back to the automatic cover for `folder`. False when the file could not be written. */
bool Clear(const std::string& folder);

/** @brief Whether `book` is the cover chosen for the folder it is in. */
bool IsChosen(const std::string& book);

/** @brief Read the file again at the next call (after the USB disk). */
void Invalidate();

/** @brief The folder a book is in ("/a/b/c.cbz" -> "/a/b"). */
std::string FolderOf(const std::string& book);

} // namespace shelf::folder_cover
