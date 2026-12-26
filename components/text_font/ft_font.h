/**
 * @file ft_font.h
 * @brief epub::TextFont / FontProvider with FreeType: TTF or OTF files,
 *        drawn at any pixel size, 8-bit coverage, with the 'vert' table
 *        (vert_table.h) and one fallback face for characters the main
 *        face lacks.
 *
 * Follows the vendor firmware's runtime TTF font (reference/
 * Metalio-E-INK4-Plus/main/display/font/ttf_face.cc / ttf_runtime.cc, MIT)
 * and the FreeType test build measured on the device (* docs/epub-ja.md):
 * - the file is read through an FT_Stream with a cache of 4 KB blocks
 *   (4-way, the least recently used block goes; without it the advances
 *   alone took 150 times as long), or read whole into memory;
 * - FreeType's memory and every table here come from Options::alloc (the
 *   device: PSRAM first); no small blocks (the device's malloc puts blocks
 *   of 16 bytes or less into internal RAM): the advances and the character
 *   map are flat arrays, the glyph pictures one block each;
 * - no hinting (advances in 26.6 as designed, the same at every size; the
 *   hinted glyphs were slower and no better, 6.2);
 * - drawn glyphs are kept up to Options::glyph_cache_bytes (the oldest go).
 *
 * Not thread-safe: one task makes every call (on the device a task of its
 * own with its stack in PSRAM, main/viewer/epub_view.cc).
 *
 * Glyph ids: the main face's own; the fallback face's with bit 24 set.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "text_font.h"
#include "vert_table.h"

namespace text_font {

struct FaceInfo {
    std::string family;
    std::string style;
    int units_per_em = 0;
    int glyphs = 0;
    int ascender = 0;        // hhea, font units
    int descender = 0;       // hhea, font units (negative)
    int typo_ascender = 0;   // OS/2
    int typo_descender = 0;  // OS/2
    bool has_kern = false;
    VertTableInfo vert;
};

struct Options {
    /**
     * @brief Read cache of the main face (4 KB blocks; the bold face gets a
     *        third of it); 0: the whole file read into memory. On the device
     *        the longest chapter read 472 KB of Noto Sans JP.
     */
    size_t stream_cache_bytes = 768 * 1024;
    /** @brief Read cache of the fallback face (used for a few characters). */
    size_t fallback_cache_bytes = 128 * 1024;
    /** @brief Drawn glyphs kept (all sizes together); 0: no limit. */
    size_t glyph_cache_bytes = 2 * 1024 * 1024;
    /** @brief Memory for FreeType and the tables (nullptr: malloc / free). */
    void* (*alloc)(size_t bytes) = nullptr;
    void (*free)(void* p) = nullptr;
    /** @brief Microseconds, for the render time in Stats (nullptr: not timed). */
    int64_t (*clock_us)() = nullptr;
};

struct Stats {
    // Drawn glyphs
    uint32_t glyph_hits = 0;
    uint32_t glyph_misses = 0;   // rendered by FreeType
    uint32_t glyph_evicted = 0;
    uint32_t glyphs_kept = 0;
    size_t glyph_bytes = 0;      // pixels kept
    int64_t render_us = 0;       // FreeType's load + render of the misses
    // The files (all faces)
    uint32_t block_hits = 0;
    uint32_t block_misses = 0;   // 4 KB blocks read from the file
    uint64_t file_bytes = 0;     // bytes read from the file
    // Memory held (bytes)
    size_t read_cache_bytes = 0;  // the files' block caches (or the whole files)
    size_t table_bytes = 0;       // character maps and advances (pages of 256 made as used)
    size_t freetype_bytes = 0;    // FreeType's own heap now
    size_t freetype_peak = 0;
};

class Face;

class FtFontProvider : public epub::FontProvider {
public:
    FtFontProvider();
    explicit FtFontProvider(const Options& options);
    ~FtFontProvider() override;
    FtFontProvider(const FtFontProvider&) = delete;
    FtFontProvider& operator=(const FtFontProvider&) = delete;

    /**
     * @param regular the main face (required)
     * @param bold its bold face ("" : none; bold text uses the regular face then)
     * @param fallback a face for characters the main one lacks ("" : none)
     */
    bool Open(const std::string& regular, const std::string& bold, const std::string& fallback);
    epub::TextFont* Get(int pixel_size, bool bold) override;

    const FaceInfo& RegularInfo() const;
    bool HasBold() const { return bold_ != nullptr; }
    bool HasFallback() const { return fallback_ != nullptr; }
    /** @brief Characters asked for that the main face lacks (fallback or not), and how often they were looked up. */
    const std::map<uint32_t, int>& MissingInMain() const { return missing_main_; }
    /** @brief Characters no face has. */
    const std::set<uint32_t>& MissingEverywhere() const { return missing_all_; }
    /** @brief Whether the main face (regular) has `cp`. */
    bool MainHas(uint32_t cp) const;
    bool FallbackHas(uint32_t cp) const;
    /** @brief The main face's glyph id of `cp` and its 'vert' substitute (0 when none). */
    uint32_t MainGlyph(uint32_t cp) const;
    uint32_t MainVert(uint32_t glyph) const;

    const Stats& GetStats() const { return stats_; }
    /** @brief Drop the drawn glyphs (the faces and sizes stay). */
    void ForgetGlyphs();
    const std::string& Error() const { return error_; }

    // For the fonts it makes (ft_font.cc).
    void NoteMissing(uint32_t cp, bool anywhere);
    /** @brief The glyph id of `cp` in `main` or the fallback (0: none), from `main`'s table for the BMP. */
    uint32_t Lookup(Face* main, uint32_t cp);
    /** @brief A glyph picture of `bytes` kept: older ones go past the limit. */
    void Kept(void* font, uint32_t glyph, size_t bytes);
    void Dropped(size_t bytes);
    Stats& MutableStats() { return stats_; }
    const Options& GetOptions() const { return options_; }
    void* Alloc(size_t n) const;
    void Free(void* p) const;
    // FreeType's memory (counted in Stats).
    void* FtAlloc(size_t n);
    void FtFree(void* p);
    void* FtRealloc(void* p, size_t cur, size_t n);

private:
    struct Lib;
    Options options_;
    std::unique_ptr<Lib> lib_;
    std::unique_ptr<Face> regular_, bold_, fallback_;
    std::map<std::pair<int, bool>, std::unique_ptr<epub::TextFont>> fonts_;
    struct KeptGlyph {
        void* font;
        uint32_t glyph;
        uint32_t bytes;
    };
    KeptGlyph* order_ = nullptr;  // ring of the glyphs kept, oldest first
    size_t order_cap_ = 0, order_head_ = 0, order_count_ = 0;
    std::map<uint32_t, int> missing_main_;
    std::set<uint32_t> missing_all_;
    Stats stats_;
    std::string error_;
};

}  // namespace text_font
