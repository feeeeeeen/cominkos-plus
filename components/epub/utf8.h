/**
 * @file utf8.h
 * @brief Small UTF-8 helpers shared by the EPUB parser and the layout.
 */
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace epub {

/** @brief Decode the code point at *p and advance; 0 at the end (NUL). Bad bytes read as themselves. */
inline uint32_t Utf8Next(const unsigned char** p) {
    const unsigned char* s = *p;
    const uint32_t b0 = s[0];
    if (b0 == 0) return 0;
    int len = 1;
    uint32_t cp = b0;
    if ((b0 & 0xE0) == 0xC0) { len = 2; cp = b0 & 0x1F; }
    else if ((b0 & 0xF0) == 0xE0) { len = 3; cp = b0 & 0x0F; }
    else if ((b0 & 0xF8) == 0xF0) { len = 4; cp = b0 & 0x07; }
    for (int i = 1; i < len; ++i) {
        if ((s[i] & 0xC0) != 0x80) { *p = s + 1; return b0; }
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    *p = s + len;
    return cp;
}

/** @brief Bytes of the UTF-8 sequence that starts with `lead`. */
inline int Utf8Length(unsigned char lead) {
    if (lead < 0x80) return 1;
    if ((lead & 0xE0) == 0xC0) return 2;
    if ((lead & 0xF0) == 0xE0) return 3;
    if ((lead & 0xF8) == 0xF0) return 4;
    return 1;
}

inline void Utf8Append(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

/** @brief Number of code points in `s`. */
inline int Utf8Count(std::string_view s) {
    int n = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) ++n;
    }
    return n;
}

/** @brief First code point of `s` (0 when empty). */
inline uint32_t Utf8First(std::string_view s) {
    if (s.empty()) return 0;
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    return Utf8Next(&p);
}

/** @brief Last code point of `s` (0 when empty). */
inline uint32_t Utf8Last(std::string_view s) {
    if (s.empty()) return 0;
    size_t i = s.size() - 1;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
    const auto* p = reinterpret_cast<const unsigned char*>(s.data() + i);
    return Utf8Next(&p);
}

}  // namespace epub
