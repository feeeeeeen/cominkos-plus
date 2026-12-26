/**
 * @file image_sniff.h
 * @brief A picture's format and size from its first bytes (docs/epub-ja.md
 *        3.3): the format from the content (magic bytes), never from the
 *        file name or the manifest's media type; the size from the header
 *        (JPEG SOF, PNG IHDR, GIF screen, WebP VP8 / VP8L / VP8X, BMP).
 *
 * The reader draws JPEG, PNG and WebP. A picture of another format (GIF,
 * BMP, SVG, anything else), or a tiny one (a spacer of a few pixels), gets
 * no page of its own: it is skipped, with no error. Header only, no
 * ESP-IDF (the host tests).
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace epub {

enum class ImageFormat : uint8_t { Unknown, Jpeg, Png, Webp, Gif, Bmp, Svg };

struct ImageHead {
    ImageFormat format = ImageFormat::Unknown;
    int width = 0;   // 0: not in the bytes given
    int height = 0;
};

/** @brief The bytes a header needs at most for SniffImage() (a JPEG's SOF after small segments). */
constexpr size_t kImageHeadBytes = 4096;
/** @brief A picture with a side below this is a spacer: no page of its own. */
constexpr int kImageMinSide = 16;

inline const char* ImageFormatName(ImageFormat f) {
    switch (f) {
        case ImageFormat::Jpeg: return "JPEG";
        case ImageFormat::Png: return "PNG";
        case ImageFormat::Webp: return "WebP";
        case ImageFormat::Gif: return "GIF";
        case ImageFormat::Bmp: return "BMP";
        case ImageFormat::Svg: return "SVG";
        default: return "unknown";
    }
}

/** @brief JPEG, PNG and WebP: the formats the reader decodes. */
inline bool ImageFormatDrawn(ImageFormat f) {
    return f == ImageFormat::Jpeg || f == ImageFormat::Png || f == ImageFormat::Webp;
}

inline ImageHead SniffImage(const uint8_t* d, size_t n) {
    ImageHead h;
    auto be16 = [d](size_t i) { return (d[i] << 8) | d[i + 1]; };
    auto le16 = [d](size_t i) { return d[i] | (d[i + 1] << 8); };
    auto be32 = [d](size_t i) {
        return (uint32_t(d[i]) << 24) | (uint32_t(d[i + 1]) << 16) | (uint32_t(d[i + 2]) << 8) | uint32_t(d[i + 3]);
    };
    auto le32 = [d](size_t i) {
        return uint32_t(d[i]) | (uint32_t(d[i + 1]) << 8) | (uint32_t(d[i + 2]) << 16) | (uint32_t(d[i + 3]) << 24);
    };
    // A size past INT_MAX (or a negative one) is not known: 0.
    auto side = [](uint32_t v) { return v > 0x7FFFFFFFu ? 0 : static_cast<int>(v); };
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) {
        h.format = ImageFormat::Jpeg;
        size_t i = 2;
        while (i + 9 <= n && d[i] == 0xFF) {
            const int m = d[i + 1];
            if (m == 0xFF) {
                ++i;
                continue;
            }
            if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) {
                i += 2;
                continue;
            }
            // SOF0..SOF15 but DHT (C4), JPG (C8), DAC (CC)
            if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
                h.height = be16(i + 5);
                h.width = be16(i + 7);
                break;
            }
            if (m == 0xDA || m == 0xD9) break;  // scan or end before a frame
            i += 2 + static_cast<size_t>(be16(i + 2));
        }
        return h;
    }
    if (n >= 8 && std::memcmp(d, "\x89PNG\r\n\x1a\n", 8) == 0) {
        h.format = ImageFormat::Png;
        if (n >= 24 && std::memcmp(d + 12, "IHDR", 4) == 0) {
            h.width = side(be32(16));
            h.height = side(be32(20));
        }
        return h;
    }
    if (n >= 12 && std::memcmp(d, "RIFF", 4) == 0 && std::memcmp(d + 8, "WEBP", 4) == 0) {
        h.format = ImageFormat::Webp;
        if (n >= 30 && std::memcmp(d + 12, "VP8 ", 4) == 0) {
            h.width = le16(26) & 0x3FFF;
            h.height = le16(28) & 0x3FFF;
        } else if (n >= 25 && std::memcmp(d + 12, "VP8L", 4) == 0) {
            const uint32_t b = d[21] | (uint32_t(d[22]) << 8) | (uint32_t(d[23]) << 16) | (uint32_t(d[24]) << 24);
            h.width = static_cast<int>((b & 0x3FFF) + 1);
            h.height = static_cast<int>(((b >> 14) & 0x3FFF) + 1);
        } else if (n >= 30 && std::memcmp(d + 12, "VP8X", 4) == 0) {
            h.width = 1 + (d[24] | (d[25] << 8) | (d[26] << 16));
            h.height = 1 + (d[27] | (d[28] << 8) | (d[29] << 16));
        }
        return h;
    }
    if (n >= 6 && (std::memcmp(d, "GIF87a", 6) == 0 || std::memcmp(d, "GIF89a", 6) == 0)) {
        h.format = ImageFormat::Gif;
        if (n >= 10) {
            h.width = le16(6);
            h.height = le16(8);
        }
        return h;
    }
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') {
        h.format = ImageFormat::Bmp;
        if (n >= 26) {
            // BITMAPINFOHEADER: the width signed (a negative one is not
            // known), the height signed (negative: rows top-down).
            h.width = side(le32(18));
            const uint32_t hh = le32(22);
            h.height = hh == 0x80000000u ? 0 : side(hh > 0x7FFFFFFFu ? 0u - hh : hh);
        }
        return h;
    }
    // SVG: XML text with an <svg element near the start.
    size_t i = 0;
    if (n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) i = 3;  // UTF-8 BOM
    while (i < n && (d[i] == ' ' || d[i] == '\t' || d[i] == '\r' || d[i] == '\n')) ++i;
    if (i < n && d[i] == '<') {
        for (size_t k = i; k + 4 <= n && k < i + 1024; ++k) {
            if (std::memcmp(d + k, "<svg", 4) == 0) {
                h.format = ImageFormat::Svg;
                break;
            }
        }
    }
    return h;
}

}  // namespace epub
