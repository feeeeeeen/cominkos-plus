#include "position.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace epub {

namespace {

// One line "spine \t chr \t path" into its parts; false when it is not one.
bool ParseLine(const std::string& line, Position* pos, std::string* book) {
    const size_t a = line.find('\t');
    if (a == std::string::npos) return false;
    const size_t b = line.find('\t', a + 1);
    if (b == std::string::npos || b + 1 >= line.size()) return false;
    char* end = nullptr;
    const long spine = std::strtol(line.c_str(), &end, 10);
    if (end != line.c_str() + a || spine < 0) return false;
    const long chr = std::strtol(line.c_str() + a + 1, &end, 10);
    if (chr < 0) return false;
    Position p;
    p.spine = static_cast<int>(spine);
    p.chr = static_cast<int>(chr);
    if (*end == ',') {
        // ",permille,chapter,count" (stage E4); a broken tail is dropped, not the line.
        long v[3] = {-1, 0, 0};
        int n = 0;
        while (*end == ',' && n < 3) {
            char* next = nullptr;
            v[n] = std::strtol(end + 1, &next, 10);
            if (next == end + 1) break;
            end = next;
            ++n;
        }
        if (n == 3 && v[0] >= 0 && v[0] <= 1000 && v[1] >= 0 && v[2] >= v[1]) {
            p.permille = static_cast<int>(v[0]);
            p.chapter = static_cast<int>(v[1]);
            p.chapter_count = static_cast<int>(v[2]);
        }
        while (end < line.c_str() + b && *end != '\t') ++end;
    }
    if (end != line.c_str() + b) return false;
    *pos = p;
    *book = line.substr(b + 1);
    return true;
}

std::vector<std::string> ReadLines(const std::string& path) {
    std::vector<std::string> lines;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return lines;
    std::string line;
    char buf[512];
    while (std::fgets(buf, sizeof(buf), f)) {
        line += buf;
        if (!line.empty() && line.back() == '\n') {
            line.pop_back();
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
            line.clear();
        }
    }
    if (!line.empty()) lines.push_back(line);
    std::fclose(f);
    return lines;
}

// A text file written to its end: empty (no books), or its last line ends with "\n".
bool WholeText(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    bool whole = std::fseek(f, 0, SEEK_END) == 0;
    const long size = whole ? std::ftell(f) : -1;
    whole = size == 0 || (size > 0 && std::fseek(f, size - 1, SEEK_SET) == 0 && std::fgetc(f) == '\n');
    std::fclose(f);
    return whole;
}

// The file's lines. Write() removes the file and then renames its ".tmp" into
// place (FAT does not rename over a file). Cut between the two, only the
// ".tmp" is left: taken when it is whole, and moved into place.
std::vector<std::string> ReadRecord(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f) {
        std::fclose(f);
        return ReadLines(path);
    }
    const std::string tmp = path + ".tmp";
    if (!WholeText(tmp)) return {};
    std::vector<std::string> lines = ReadLines(tmp);
    std::rename(tmp.c_str(), path.c_str());  // read all the same when this fails
    return lines;
}

}  // namespace

bool PositionFile::Load(const std::string& book, Position* pos) const {
    for (const std::string& line : ReadRecord(path_)) {
        Position p;
        std::string b;
        if (ParseLine(line, &p, &b) && b == book) {
            *pos = p;
            return true;
        }
    }
    return false;
}

bool PositionFile::Write(const std::string& first_line, const std::string& skip_book) const {
    const std::vector<std::string> old = ReadRecord(path_);
    const std::string tmp = path_ + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    int count = 0;
    bool ok = true;
    if (!first_line.empty()) {
        ok = std::fprintf(f, "%s\n", first_line.c_str()) > 0;
        ++count;
    }
    for (const std::string& line : old) {
        if (count >= kMaxBooks) break;
        Position p;
        std::string b;
        if (!ParseLine(line, &p, &b) || b == skip_book) continue;  // bad lines go too
        ok = ok && std::fprintf(f, "%s\n", line.c_str()) > 0;
        ++count;
    }
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) {
        std::remove(tmp.c_str());
        return false;
    }
    std::remove(path_.c_str());
    return std::rename(tmp.c_str(), path_.c_str()) == 0;
}

bool PositionFile::Save(const std::string& book, const Position& pos) const {
    if (book.empty() || book.find('\n') != std::string::npos) return false;
    char head[64];
    if (pos.permille >= 0) {
        std::snprintf(head, sizeof(head), "%d\t%d,%d,%d,%d\t", pos.spine, pos.chr, pos.permille, pos.chapter,
                      pos.chapter_count);
    } else {
        std::snprintf(head, sizeof(head), "%d\t%d\t", pos.spine, pos.chr);
    }
    return Write(head + book, book);
}

bool PositionFile::Forget(const std::string& book) const {
    return Write(std::string(), book);
}

std::vector<std::pair<std::string, Position>> PositionFile::LoadAll() const {
    std::vector<std::pair<std::string, Position>> all;
    for (const std::string& line : ReadRecord(path_)) {
        Position p;
        std::string b;
        if (ParseLine(line, &p, &b)) all.emplace_back(std::move(b), p);
    }
    return all;
}

}  // namespace epub
