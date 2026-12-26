/**
 * @file kept_screen.cc
 * @brief The kept screen's decisions at a light sleep's wake.
 */

#include "kept_screen.h"

namespace kept_screen {

const char* WhyNotShown(const Meta& meta, bool frame_there, uint32_t crc_now, const std::string& wake_book) {
    if (meta.kind == Kind::None || !frame_there) return "nothing kept";
    if (crc_now != meta.crc) return "kept frame changed";
    if (meta.kind == Kind::Book) {
        if (wake_book.empty() || wake_book != meta.book) return "not the book to open";
        if (meta.page < 0 || meta.page >= meta.page_count) return "page out of the book";
        if (meta.half != 0 && !meta.split) return "second half of an image not split";
    } else if (meta.kind == Kind::EpubPage) {
        if (wake_book.empty() || wake_book != meta.book) return "not the book to open";
    } else if (!wake_book.empty()) {
        return meta.kind == Kind::Home    ? "a book to open, the home screen kept"
               : meta.kind == Kind::Books ? "a book to open, the EPUB bookshelf kept"
                                          : "a book to open, the bookshelf kept";
    }
    return "";
}

bool SameScreen(const Meta& meta, int open_page, int open_half, bool taken, uint32_t taken_crc) {
    return meta.kind == Kind::Book && taken && open_page == meta.page && open_half == meta.half &&
           taken_crc == meta.crc;
}

} // namespace kept_screen
