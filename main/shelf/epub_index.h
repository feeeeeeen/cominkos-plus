/**
 * @file epub_index.h
 * @brief What the EPUB bookshelf knows of each book without opening it
 *        (docs/epub-ja.md): its title, author and
 *        whether it has a cover picture, read once from the book's own
 *        information (the OPF) and kept on the card.
 *
 * READER_DATA_DIR/epub_index.txt, UTF-8: a first line "# cominkos-plus epub
 * index 1", then one book a line, six fields split by tabs: the book's full
 * path, its size in bytes, its time of last change (seconds), "1" when it
 * has a cover picture ("0" when not), the title, the author. A line stands
 * for the book only while its size and time are the same (a book the PC
 * replaced under the same name is read again). Tabs and line breaks in a
 * title or an author become spaces. Broken lines are skipped.
 *
 * The bookshelf reads the file once and keeps it in memory; the thumbnail
 * task adds the books it read (Put()), the main task writes the file
 * (SaveIfChanged()). Guarded by a mutex: both tasks use it.
 *
 * No ESP-IDF here (the host tests build it).
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace shelf::epub_index {

struct Info {
    std::string path;
    int64_t size = -1;
    int64_t mtime = 0;
    bool cover = false;  // the book names a cover picture
    std::string title;   // "" when the book has none (the file name is shown)
    std::string author;
};

/** @brief The file read (once; again after Forget()). False when there is none (an empty index). */
bool Load(const std::string& file);
/**
 * @brief The book's line when it still stands for it (`size`, `mtime` of
 *        the file now). False: not read yet, or the book changed.
 */
bool Find(const std::string& path, int64_t size, int64_t mtime, Info* out);
/** @brief A book read (its older line replaced). */
void Put(const Info& info);
/** @brief Write the file when lines were put since it was read or written. */
bool SaveIfChanged(const std::string& file);
/** @brief Forget the lines in memory and remove the file (clearing the reading cache). */
bool Clear(const std::string& file);
/** @brief Lines held now (for the log). */
int Count();

// ---- The parts, for the host tests ----

std::vector<Info> Parse(const std::string& text);
std::string Format(const std::vector<Info>& lines);
/** @brief A title or an author as the file keeps it (tabs, line breaks to spaces; trimmed). */
std::string Clean(const std::string& text);
/** @brief Whether a line stands for the book now. */
inline bool Fresh(const Info& info, int64_t size, int64_t mtime) {
    return info.size == size && info.mtime == mtime;
}

}  // namespace shelf::epub_index
