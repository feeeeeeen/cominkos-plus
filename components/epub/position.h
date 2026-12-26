/**
 * @file position.h
 * @brief Where each EPUB was left: one text file for all books.
 *
 * A line per book: "<spine index>\t<character>\t<book path>". The
 * character is Page::first_char of the page on screen (the chapter's text
 * before it, counted the same at any font size or margins), so a book
 * comes back to the same place after the reading settings change. The
 * newest book is written first; at most kMaxBooks lines are kept.
 */
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace epub {

struct Position {
    int spine = 0;
    int chr = 0;
    // What the bookshelf and the home screen show of the place (stage E4,
    // docs/epub-ja.md): the share of the book (0..1000; -1: not
    // known, a line written before them) and the table of contents' entry
    // (1-based; 0: none) with the entries' count. In the line as
    // "chr,permille,chapter,count" (the older "chr" alone still reads).
    int permille = -1;
    int chapter = 0;
    int chapter_count = 0;
};

class PositionFile {
public:
    static constexpr int kMaxBooks = 300;

    explicit PositionFile(std::string path) : path_(std::move(path)) {}

    /** @return false when the book has no line (pos left as it was) */
    bool Load(const std::string& book, Position* pos) const;
    /** @brief Write the book's line first (the file written again, through a .tmp file). */
    bool Save(const std::string& book, const Position& pos) const;
    /** @brief Drop the book's line. */
    bool Forget(const std::string& book) const;
    /** @brief Every book's line, newest first (one read of the file: the bookshelf's list). */
    std::vector<std::pair<std::string, Position>> LoadAll() const;

private:
    bool Write(const std::string& first_line, const std::string& skip_book) const;
    std::string path_;
};

}  // namespace epub
