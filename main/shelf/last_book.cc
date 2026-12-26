/**
 * @file last_book.cc
 * @brief The book opened last: the history's newest book (see last_book.h).
 */

#include "last_book.h"

#include "recent_books.h"

namespace shelf::last_book {

bool Record(const std::string& path, const std::string& when, int max) {
    return recent_books::Touch(path, when, recent_books::Kind::Comic, max);
}

std::string Load() {
    // The comics' (the history holds EPUBs too since stage E4; the EPUB
    // bookshelf has its own bookmark).
    return recent_books::NewestOf(recent_books::Kind::Comic);
}

bool FolderContains(const std::string& folder, const std::string& book) {
    std::string prefix = folder;
    while (prefix.size() > 1 && prefix.back() == '/') prefix.pop_back();
    if (prefix != "/") prefix += '/';
    return book.size() > prefix.size() && book.compare(0, prefix.size(), prefix) == 0;
}

} // namespace shelf::last_book
