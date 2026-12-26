/**
 * @file library.cc
 * @brief Folder listing and folder covers.
 */

#include "library.h"

#include "cbz_book.h"

#include <algorithm>
#include <cstring>
#include <strings.h>

#include <dirent.h>
#include <sys/stat.h>

namespace shelf {

namespace {

bool HasExtension(const char* name, const char* ext) {
    const size_t len = std::strlen(name);
    const size_t ext_len = std::strlen(ext);
    return len > ext_len && strcasecmp(name + len - ext_len, ext) == 0;
}

// Depth-first walk in listing order; stops when `usable` accepts a book or
// `budget` books have been offered. A folder's chosen book (when there is
// one and it is still there) comes before its listing.
bool Walk(const std::string& dir, std::string* book, bool (*usable)(const std::string&), int* budget, int depth,
          std::string (*chosen)(const std::string&)) {
    if (depth > 4 || *budget <= 0) return false;
    if (chosen != nullptr) {
        const std::string pick = chosen(dir);
        struct stat st;
        if (!pick.empty() && stat(pick.c_str(), &st) == 0) {
            --*budget;
            if (usable == nullptr || usable(pick)) {
                *book = pick;
                return true;
            }
        }
    }
    std::vector<Entry> entries;
    if (!ListFolder(dir, &entries)) return false;
    // Listing order (folders first), going into each folder as it comes
    // (ComInkOS bookshelf spec, 3.).
    for (const Entry& e : entries) {
        if (e.dir) {
            if (Walk(e.path, book, usable, budget, depth + 1, chosen)) return true;
            if (*budget <= 0) return false;
            continue;
        }
        if ((*budget)-- <= 0) return false;
        if (usable == nullptr || usable(e.path)) {
            *book = e.path;
            return true;
        }
    }
    return false;
}


// Names starting with "." are never listed: this project's data folder,
// macOS "._" files and the like (the "隠しファイルを表示" setting went on
// 2026-11-25: the shelf lists only folders and books).
bool Hidden(const char* name) {
    return name[0] == '.';
}

} // namespace

bool IsBookName(const char* name) {
    return !Hidden(name) && (HasExtension(name, ".cbz") || HasExtension(name, ".zip"));
}

bool IsEpubName(const char* name) {
    return !Hidden(name) && HasExtension(name, ".epub");
}

namespace {

bool ListWith(const std::string& dir, std::vector<Entry>* out, bool (*is_book)(const char*)) {
    out->clear();
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) return false;
    while (dirent* e = readdir(d)) {
        if (Hidden(e->d_name) || std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0) continue;
        const bool is_dir = e->d_type == DT_DIR;
        if (!is_dir && !is_book(e->d_name)) continue;
        Entry entry;
        entry.name = e->d_name;
        entry.path = dir + "/" + e->d_name;
        entry.dir = is_dir;
        out->push_back(std::move(entry));
    }
    closedir(d);
    return true;
}

// The value 0-9 of a digit at `s` (ASCII, or full-width U+FF10-FF19 in
// UTF-8) and its length in bytes; -1 when `s` is not at a digit.
int DigitAt(const char* s, int* len) {
    const unsigned char c = static_cast<unsigned char>(s[0]);
    if (c >= '0' && c <= '9') {
        *len = 1;
        return c - '0';
    }
    if (c == 0xEF && static_cast<unsigned char>(s[1]) == 0xBC) {
        const unsigned char c2 = static_cast<unsigned char>(s[2]);
        if (c2 >= 0x90 && c2 <= 0x99) {
            *len = 3;
            return c2 - 0x90;
        }
    }
    return -1;
}

int LowerByte(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return u >= 'A' && u <= 'Z' ? u - 'A' + 'a' : u;
}

// A book's title, made once before the sort (not per comparison) and
// dropped with it.
struct Keyed {
    Entry entry;
    std::string title; // BookTitle(); "" for a folder
};

// Folders first, by name; books by title, the same title by file name; the
// file name's plain bytes last, so the order is the same every time.
bool KeyedLess(const Keyed& a, const Keyed& b) {
    if (a.entry.dir != b.entry.dir) return a.entry.dir;
    if (!a.entry.dir) {
        if (ShelfNameLess(a.title.c_str(), b.title.c_str())) return true;
        if (ShelfNameLess(b.title.c_str(), a.title.c_str())) return false;
    }
    if (ShelfNameLess(a.entry.name.c_str(), b.entry.name.c_str())) return true;
    if (ShelfNameLess(b.entry.name.c_str(), a.entry.name.c_str())) return false;
    return a.entry.name < b.entry.name;
}

} // namespace

bool ShelfNameLess(const char* s1, const char* s2) {
    while (*s1 && *s2) {
        int l1 = 0;
        int l2 = 0;
        const int d1 = DigitAt(s1, &l1);
        const int d2 = DigitAt(s2, &l2);
        if (d1 >= 0 && d2 >= 0) {
            // Both at a number (half- and full-width digits may mix): leading
            // zeros skipped, the one with more digits is larger, then digit
            // by digit.
            while (DigitAt(s1, &l1) == 0) s1 += l1;
            while (DigitAt(s2, &l2) == 0) s2 += l2;
            int n1 = 0;
            int n2 = 0;
            for (const char* p = s1; DigitAt(p, &l1) >= 0; p += l1) ++n1;
            for (const char* p = s2; DigitAt(p, &l2) >= 0; p += l2) ++n2;
            if (n1 != n2) return n1 < n2;
            for (int i = 0; i < n1; ++i) {
                const int v1 = DigitAt(s1, &l1);
                const int v2 = DigitAt(s2, &l2);
                if (v1 != v2) return v1 < v2;
                s1 += l1;
                s2 += l2;
            }
            continue;
        }
        // A digit against anything else counts as its ASCII digit, so that
        // full-width digits sort where ASCII ones do (a strict weak order).
        const int c1 = d1 >= 0 ? '0' + d1 : LowerByte(*s1);
        const int c2 = d2 >= 0 ? '0' + d2 : LowerByte(*s2);
        if (c1 != c2) return c1 < c2;
        ++s1; // neither is a digit here: a digit never equals another byte
        ++s2;
    }
    return *s1 == '\0' && *s2 != '\0';
}

bool ListFolder(const std::string& dir, std::vector<Entry>* out) {
    if (!ListWith(dir, out, IsBookName)) return false;
    // By the names the bookshelf shows.
    std::vector<Keyed> keyed;
    keyed.reserve(out->size());
    for (Entry& e : *out) {
        Keyed k;
        if (!e.dir) k.title = BookTitle(e.name);
        k.entry = std::move(e);
        keyed.push_back(std::move(k));
    }
    std::sort(keyed.begin(), keyed.end(), KeyedLess);
    for (size_t i = 0; i < keyed.size(); ++i) (*out)[i] = std::move(keyed[i].entry);
    return true;
}

bool ListEpubFolder(const std::string& dir, std::vector<Entry>* out) {
    if (!ListWith(dir, out, IsEpubName)) return false;
    // File names in natural order, as before (the EPUB bookshelf keeps it).
    std::sort(out->begin(), out->end(), [](const Entry& a, const Entry& b) {
        if (a.dir != b.dir) return a.dir;
        return viewer::NaturalLess(a.name.c_str(), b.name.c_str());
    });
    return true;
}

bool HasEpubBooks(const std::string& dir, int depth) {
    if (depth > 4) return false;
    std::vector<Entry> entries;
    if (!ListEpubFolder(dir, &entries)) return false;
    for (const Entry& e : entries) {
        if (!e.dir) return true;  // books after the folders: one is enough
    }
    for (const Entry& e : entries) {
        if (HasEpubBooks(e.path, depth + 1)) return true;
    }
    return false;
}

bool FindFolderCover(const std::string& dir, std::string* book, bool (*usable)(const std::string&), int max_books,
                     std::string (*chosen)(const std::string&)) {
    int budget = max_books;
    return Walk(dir, book, usable, &budget, 0, chosen);
}

std::string DisplayName(const Entry& entry) {
    if (entry.dir) return entry.name;
    return BookTitle(entry.name);
}

namespace {

// UTF-8 of the brackets and spaces BookTitle() removes.
struct Bracket {
    const char* open;
    const char* close;
};
constexpr Bracket kBrackets[] = {{"[", "]"}, {"\xEF\xBC\xBB", "\xEF\xBC\xBD"},  // full-width [ ]
                                 {"(", ")"}, {"\xEF\xBC\x88", "\xEF\xBC\x89"}}; // full-width ( )
constexpr const char* kSpaces[] = {" ", "\t", "\xE3\x80\x80"};                 // full-width space

bool StartsWith(const std::string& s, size_t pos, const char* prefix) {
    return s.compare(pos, std::strlen(prefix), prefix) == 0;
}

// Whether s[begin, end) ends with `suffix`.
bool EndsWith(const std::string& s, size_t begin, size_t end, const char* suffix) {
    const size_t n = std::strlen(suffix);
    return end - begin >= n && s.compare(end - n, n, suffix) == 0;
}

// Whether s[begin, end) is one or more digits (ASCII or full-width).
bool OnlyDigits(const std::string& s, size_t begin, size_t end) {
    if (begin >= end) return false;
    for (size_t i = begin; i < end;) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= '0' && c <= '9') {
            ++i;
        } else if (i + 2 < end && c == 0xEF && static_cast<unsigned char>(s[i + 1]) == 0xBC &&
                   static_cast<unsigned char>(s[i + 2]) >= 0x90 && static_cast<unsigned char>(s[i + 2]) <= 0x99) {
            i += 3;
        } else {
            return false;
        }
    }
    return true;
}

} // namespace

std::string BookTitle(const std::string& name_or_path) {
    const size_t slash = name_or_path.find_last_of('/');
    std::string name = slash == std::string::npos ? name_or_path : name_or_path.substr(slash + 1);
    const size_t dot = name.rfind('.');
    if (dot != std::string::npos) name.erase(dot);

    size_t pos = 0;
    for (bool removed = true; removed && pos < name.size();) {
        removed = false;
        for (const char* space : kSpaces) {
            if (StartsWith(name, pos, space)) {
                pos += std::strlen(space);
                removed = true;
                break;
            }
        }
        if (removed) continue;
        for (const Bracket& b : kBrackets) {
            if (!StartsWith(name, pos, b.open)) continue;
            const size_t close = name.find(b.close, pos + std::strlen(b.open));
            if (close != std::string::npos) {
                pos = close + std::strlen(b.close);
                removed = true;
            }
            break; // unclosed: stop here
        }
    }
    if (pos >= name.size()) return name; // nothing left: the name as it is

    // The same at the end ("題名 第01巻 [DL版]", "題名 (シリーズ名)"), so the
    // volume is what the bookshelf's one line ends with. A group of digits
    // only stays: "題名 (2)" is the volume itself.
    size_t end = name.size();
    for (bool removed = true; removed && end > pos;) {
        removed = false;
        for (const char* space : kSpaces) {
            if (EndsWith(name, pos, end, space)) {
                end -= std::strlen(space);
                removed = true;
                break;
            }
        }
        if (removed) continue;
        for (const Bracket& b : kBrackets) {
            if (!EndsWith(name, pos, end, b.close)) continue;
            const size_t inner_end = end - std::strlen(b.close);
            const size_t open = inner_end == 0 ? std::string::npos : name.rfind(b.open, inner_end - 1);
            if (open != std::string::npos && open >= pos) {
                const size_t inner = open + std::strlen(b.open);
                if (inner <= inner_end && !OnlyDigits(name, inner, inner_end)) {
                    end = open;
                    removed = true;
                }
            }
            break; // unopened, or the volume: stop here
        }
    }
    return end > pos ? name.substr(pos, end - pos) : name.substr(pos);
}

} // namespace shelf
