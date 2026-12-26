/**
 * @file epub_index.cc
 * @brief The EPUB bookshelf's index (see epub_index.h).
 */

#include "epub_index.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>

namespace shelf::epub_index {

namespace {

constexpr const char* kHeader = "# cominkos-plus epub index 1";
// More books than this: the oldest lines go (a card can hold a lot; a line
// is about 150 bytes, all of it in PSRAM).
constexpr size_t kMaxLines = 2000;

std::mutex s_mutex;
std::map<std::string, Info> s_lines;
bool s_loaded = false;
bool s_changed = false;

bool ReadAll(const std::string& file, std::string* out) {
    FILE* f = std::fopen(file.c_str(), "rb");
    if (f == nullptr) return false;
    char buf[1024];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out->append(buf, n);
    std::fclose(f);
    return true;
}

bool ParseInt(const std::string& s, int64_t* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const long long v = std::strtoll(s.c_str(), &end, 10);
    if (end != s.c_str() + s.size()) return false;
    *out = v;
    return true;
}

}  // namespace

std::string Clean(const std::string& text) {
    std::string s;
    s.reserve(text.size());
    for (char c : text) s += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
    size_t a = 0, b = s.size();
    while (a < b && s[a] == ' ') ++a;
    while (b > a && s[b - 1] == ' ') --b;
    return s.substr(a, b - a);
}

std::vector<Info> Parse(const std::string& text) {
    std::vector<Info> lines;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> f;
        size_t a = 0;
        for (int i = 0; i < 5; ++i) {
            const size_t t = line.find('\t', a);
            if (t == std::string::npos) break;
            f.push_back(line.substr(a, t - a));
            a = t + 1;
        }
        if (f.size() != 5) continue;
        f.push_back(line.substr(a));
        Info info;
        info.path = f[0];
        if (info.path.empty() || !ParseInt(f[1], &info.size) || info.size < 0 || !ParseInt(f[2], &info.mtime) ||
            (f[3] != "0" && f[3] != "1")) {
            continue;
        }
        info.cover = f[3] == "1";
        info.title = f[4];
        info.author = f[5];
        lines.push_back(std::move(info));
    }
    return lines;
}

std::string Format(const std::vector<Info>& lines) {
    std::string text = kHeader;
    text += '\n';
    for (const Info& i : lines) {
        if (i.path.empty() || i.path.find_first_of("\t\n\r") != std::string::npos) continue;
        char nums[64];
        std::snprintf(nums, sizeof(nums), "\t%lld\t%lld\t%d\t", static_cast<long long>(i.size),
                      static_cast<long long>(i.mtime), i.cover ? 1 : 0);
        text += i.path;
        text += nums;
        text += Clean(i.title);
        text += '\t';
        text += Clean(i.author);
        text += '\n';
    }
    return text;
}

bool Load(const std::string& file) {
    std::lock_guard<std::mutex> lock(s_mutex);
    if (s_loaded) return !s_lines.empty();
    s_loaded = true;
    s_changed = false;
    s_lines.clear();
    std::string text;
    if (!ReadAll(file, &text)) return false;
    for (Info& i : Parse(text)) {
        const std::string path = i.path;
        s_lines[path] = std::move(i);
    }
    return true;
}

bool Find(const std::string& path, int64_t size, int64_t mtime, Info* out) {
    std::lock_guard<std::mutex> lock(s_mutex);
    const auto it = s_lines.find(path);
    if (it == s_lines.end() || !Fresh(it->second, size, mtime)) return false;
    if (out != nullptr) *out = it->second;
    return true;
}

void Put(const Info& info) {
    if (info.path.empty()) return;
    std::lock_guard<std::mutex> lock(s_mutex);
    Info i = info;
    i.title = Clean(i.title);
    i.author = Clean(i.author);
    if (s_lines.size() >= kMaxLines && s_lines.count(i.path) == 0) s_lines.erase(s_lines.begin());
    s_lines[i.path] = std::move(i);
    s_changed = true;
}

bool SaveIfChanged(const std::string& file) {
    std::string text;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (!s_changed) return true;
        std::vector<Info> lines;
        lines.reserve(s_lines.size());
        for (const auto& kv : s_lines) lines.push_back(kv.second);
        text = Format(lines);
        s_changed = false;
    }
    const std::string tmp = file + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    bool ok = f != nullptr && std::fwrite(text.data(), 1, text.size(), f) == text.size();
    if (f != nullptr) ok = std::fclose(f) == 0 && ok;
    if (ok) {
        std::remove(file.c_str());
        ok = std::rename(tmp.c_str(), file.c_str()) == 0;
    } else {
        std::remove(tmp.c_str());
    }
    if (!ok) {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_changed = true;  // tried again later
    }
    return ok;
}

bool Clear(const std::string& file) {
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_lines.clear();
        s_changed = false;
        s_loaded = true;  // nothing on the card now
    }
    std::remove((file + ".tmp").c_str());
    return std::remove(file.c_str()) == 0;
}

int Count() {
    std::lock_guard<std::mutex> lock(s_mutex);
    return static_cast<int>(s_lines.size());
}

}  // namespace shelf::epub_index
