/**
 * @file cbz_book.h
 * @brief CBZ (ZIP of page images) on the SD card, read with miniz.
 *
 * Based on PaperS3BookReader's comic/cbz_book (miniz over stdio); the page
 * filter and order follow ComInkOS lib/Cbz: JPEG / PNG / WebP entries,
 * skipping directories, hidden files and macOS resource forks, sorted in
 * natural (numeric-aware, case-insensitive) order of the full path.
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace viewer {

/** @brief Numeric-aware, case-insensitive "a < b" (ComInkOS FsHelpers::naturalLess). */
bool NaturalLess(const char* a, const char* b);

class CbzBook {
public:
    CbzBook() = default;
    ~CbzBook();

    CbzBook(const CbzBook&) = delete;
    CbzBook& operator=(const CbzBook&) = delete;

    /** @brief Open an archive and build the page list. False on error or no pages. */
    bool Open(const char* path);
    void Close();
    bool IsOpen() const { return zip_ != nullptr; }
    int PageCount() const { return page_count_; }

    /**
     * @brief Decompress page `index` (0-based) into a new heap buffer.
     * @param out_data Receives the buffer; free it with free()
     * @param out_size Receives its length
     * @param name Optional buffer for the entry path
     */
    bool Extract(int index, uint8_t** out_data, size_t* out_size, char* name = nullptr,
                 size_t name_size = 0);

    /** @brief Whether the last Extract() had to inflate the entry (false: stored as it is). */
    bool LastExtractDeflated() const { return last_deflated_; }

private:
    void* zip_ = nullptr;        // mz_zip_archive*
    int* page_entries_ = nullptr; // Archive entry index of each page, in page order
    int page_count_ = 0;
    bool last_deflated_ = false;
};

} // namespace viewer
