/**
 * @file thumbs.h
 * @brief Book cover thumbnails for the bookshelf, kept on the SD card.
 *
 * A thumbnail is the book's first page scaled to cover a kThumbW x kThumbH
 * slot (cropped to it at the center, as ComInkOS's writeThumbBmp covers its
 * slot) and quantized to 16 levels. File:
 * READER_DATA_DIR/thumbs/<FNV-1a of path, size, mtime>_<w>x<h>_v<n>a<a>d<d>.t4
 * (a book replaced under the same name gets a new one; so does every book
 * when the tone settings <a>, <d> or the processing version <n> change.
 * Files of the earlier name, <hash>_<w>x<h>.t4, are pruned) = "CIPT", version, w,
 * h (u16 LE each), then w*h/2 bytes, row-major, two pixels per byte (left
 * pixel in the high nibble), 0 = black. Written to a temporary file and
 * renamed, so a reader never sees a half-written one.
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace shelf {

constexpr int kThumbW = 200;
constexpr int kThumbH = 280;
constexpr int kThumbBytes = kThumbW * kThumbH / 2;

/** @brief Defaults of the thumbnail tone (also device_settings'). */
constexpr uint8_t kThumbAutoToneDefault = 2; // 濃さ1
constexpr uint8_t kThumbDarkenDefault = 0;

/** @brief Bookshelf tone settings (device settings "サムネイルの自動レベル" /
 *         "サムネイルの全体の濃さ"; page_image::ToneSettings autoTone and darken,
 *         the black and white measured on each thumbnail). The thumbnails of
 *         other values are no longer found (then pruned). Call with the
 *         thumbnail worker paused. */
void SetThumbTone(uint8_t auto_tone, uint8_t darken);
uint8_t ThumbAutoTone();
uint8_t ThumbDarken();

/** @brief Whether the book has a thumbnail file. */
bool HasThumb(const std::string& book);

/**
 * @brief Where a LoadThumb() spent its time (microseconds), for the
 *        bookshelf's log (docs/shelf-ja.md): `name_us` the
 *        file's name (the book's stat() for its size and time), `open_us`
 *        fopen() of the thumbnail file (missing ones too), `read_us` fread()
 *        and fclose().
 */
struct ThumbLoadTimes {
    int64_t name_us = 0;
    int64_t open_us = 0;
    int64_t read_us = 0;
};

/** @brief Read a book's thumbnail (kThumbBytes, packed). False when missing or bad. */
bool LoadThumb(const std::string& book, uint8_t* packed);
/** @brief LoadThumb(), its times added to `times`. */
bool LoadThumbTimed(const std::string& book, uint8_t* packed, ThumbLoadTimes* times);

/**
 * @brief Make a book's thumbnail from its first page.
 * @param cancel Optional; setting it stops the work (returns false)
 * @return False on failure (unreadable book, no decodable first page) or cancel
 */
bool MakeThumb(const std::string& book, const volatile bool* cancel);

/**
 * @brief Delete thumbnail files no book under `root` uses any more (books
 *        removed, or replaced under the same name: the name includes the
 *        book's size and time), and half-written ".tmp" files. Moves the
 *        flat ones first (MigrateThumbs(); -1 when that is not done).
 * @param cancel Optional; stops the walk (nothing is deleted then)
 * @return Files deleted, or -1 when `root` could not be read or it was cancelled
 */
int PruneThumbs(const std::string& root, const volatile bool* cancel);

/** @brief Delete every thumbnail file (settings: clear the reading cache). Returns the files deleted. */
int DeleteAllThumbs();

/**
 * @brief Move the thumbnails of the earlier flat folder (thumbs/<name>) into
 *        the 16 subfolders (thumbs/<first hex digit>/<name>; 2026-11-29,
 *        docs/shelf-ja.md). Until they are moved they
 *        are read where they are. Done once (a mark file then says none are
 *        left); the thumbnail task's clean-up (PruneThumbs()) starts with it.
 *        Each move is a rename (no copy). One found in both places (a move
 *        cut off by the power) is removed from both, and made again.
 * @param cancel Optional; stops it (the rest moved next time)
 * @return Thumbnails moved, 0 when there were none, -1 when cancelled or
 *         some are left (tried again at the next clean-up)
 */
int MigrateThumbs(const volatile bool* cancel);

/**
 * @brief Forget the books' sizes and times remembered for the file names
 *        (the card's contents may have changed: after the USB disk).
 */
void ForgetBookStamps();

// ---- EPUB books (docs/epub-ja.md) ----
//
// A book whose name ends in ".epub" gets its thumbnail (and its large
// cover) from its cover picture, through the source the app sets (the
// EPUB code stays out of here and out of the host builds that use this
// file). Its thumbnails go to READER_DATA_DIR/ethumbs/ (named as the
// others), pruned against the EPUB bookshelf's folder. Without a source,
// or for a book without a cover picture, the making fails (the bookshelf
// and the home screen draw the book's title instead).

/** @brief The cover picture's bytes of an EPUB (malloc()ed; the caller frees them). */
using EpubCoverSource = bool (*)(const std::string& book, uint8_t** data, size_t* size);
void SetEpubCoverSource(EpubCoverSource source);
/** @brief Whether `book` is an EPUB (its name ends in ".epub"). */
bool IsEpubBook(const std::string& book);
/** @brief As PruneThumbs(), for the EPUB thumbnails and the EPUB bookshelf's folder. */
int PruneEpubThumbs(const std::string& root, const volatile bool* cancel);

// ---- The home screen's large covers (docs/home-ja.md) ----
//
// The same file format and making as the thumbnails, kCoverW x kCoverH, in
// READER_DATA_DIR/covers/ (named the same way; the bookshelf's tone settings).

constexpr int kCoverW = 300;
constexpr int kCoverH = 420;
constexpr int kCoverBytes = kCoverW * kCoverH / 2;

bool HasCover(const std::string& book);
/** @brief Read a book's large cover (kCoverBytes, packed). False when missing or bad. */
bool LoadCover(const std::string& book, uint8_t* packed);
/** @brief Make it from the book's first page (as MakeThumb()). */
bool MakeCover(const std::string& book, const volatile bool* cancel);
/** @brief Delete the large covers of books not in `books` (the history), and half-written ones. */
int PruneCovers(const std::vector<std::string>& books, const volatile bool* cancel);
/** @brief Delete every large cover (clearing the reading cache, or the history). */
int DeleteAllCovers();

} // namespace shelf
