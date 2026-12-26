/**
 * @file epub_books.h
 * @brief The EPUB books' part of the bookshelf, the home screen and the
 *        sleep screen that needs the EPUB code (stage E4,
 *        docs/epub-ja.md): a book's information for the index,
 *        its cover picture for the thumbnails, its cover for the sleep and
 *        power-off screens. Each opens the book (components/epub), on the
 *        task that calls it; the reader's own book is not touched.
 */
#pragma once

#include <cstdint>
#include <string>

#include "epub_index.h"

namespace shelf::epub_books {

/** @brief READER_DATA_DIR/epub_index.txt */
const char* IndexFile();

/**
 * @brief Hooks the EPUB parts into the thumbnails and their task
 *        (thumbs.h SetEpubCoverSource(), thumb_worker SetEpubReader()),
 *        the EPUB code's C libraries onto PSRAM. Once at the start.
 */
void Init();

/** @brief A book's information (opens it). False when it is not a readable EPUB. */
bool ReadInfo(const std::string& book, epub_index::Info* info);

/** @brief The title and author to show: the index's (read now when the book is not in it), else the file name's. */
void TitleOf(const std::string& book, std::string* title, std::string* author);

/**
 * @brief The book's cover over the whole screen into `frame` (FrameBytes()):
 *        its cover picture, else the text cover (ui/text_cover.h). False
 *        only when even that could not be drawn.
 */
bool ComposeCover(const std::string& book, uint8_t* frame);

}  // namespace shelf::epub_books
