/**
 * @file progress_path.h
 * @brief Where a book's reading place is kept (*        docs/storage-ja.md 2.3).
 *
 * One file a book (its place and its own quality settings; the format is
 * comic_reader.cc's): <dir>/<first hex digit>/<FNV-1a 64 of the path, 16 hex>.bin,
 * in 16 folders as the thumbnails (a FAT folder is searched entry by
 * entry: one of hundreds of files took 10 to 30 ms to open a file).
 * The files of before, <dir>/<16 hex>.bin, are not read (those places
 * may go) and are deleted once (PruneFlatProgress()).
 * No ESP-IDF (the host tests build it).
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace viewer {
namespace progress_path {

/** @brief FNV-1a 64 of the book's path (the file's name). */
uint64_t PathHash(const char* book_path);

/** @brief `dir`/<x>/<hash>.bin for `book_path` (truncated to `size`). */
void PathFor(const char* dir, const char* book_path, char* out, size_t size);

/** @brief `dir`/<x>: the folder PathFor() puts `book_path`'s file in. */
void FolderFor(const char* dir, const char* book_path, char* out, size_t size);

/** @brief Whether `name` is one of the files of before (16 hex digits, ".bin", or ".bin.tmp"). */
bool IsFlatName(const char* name);

/** @brief Whether the files of before were deleted already (the mark file in `dir`). */
bool FlatPruned(const char* dir);

/**
 * @brief Delete the files of before right inside `dir` (IsFlatName(): ours
 *        only; the 16 folders and other files stay), then write the mark
 *        file so that it is not looked at again.
 * @param cancel Optional; stops it (the rest next time; no mark)
 * @param removed Optional; the files deleted
 * @param failed Optional; the files that could not be deleted (no mark then)
 * @return False when cancelled or some could not be deleted
 */
bool PruneFlat(const char* dir, const volatile bool* cancel, int* removed, int* failed);

} // namespace progress_path
} // namespace viewer
