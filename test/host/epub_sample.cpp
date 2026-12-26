// Pages of an EPUB as the device would draw them (EPUB stage E0,
// docs/epub-ja.md): components/epub lays out the book, text_font draws
// the glyphs with FreeType, page_image decodes the illustrations.
//
//   epub_sample.exe BOOK.epub OUT_DIR [options]
//     --font F.ttf --bold B.ttf --fallback X.ttf   faces (--font is required)
//     --size N        body em in px (34)          --pitch P   line pitch % (175)
//     --ruby P        ruby em % (50)              --margins T,R,B,L (64,48,64,48)
//     --mode v|h      vertical / horizontal (default: what the book prefers)
//     --vert all|punct|none   which 'vert' substitutes to use (all)
//     --pages LIST    pages to write, as "0-3,10" (none by default)
//     --prefix NAME   file names NAME_pNNN.pgm (page)
//     --list          one line per page: index spine lines rubies heading image rubybox
//                     marks scripts pictures (words with emphasis marks, super- or
//                     subscripts, small pictures; docs/epub-ja.md)
//     --stats         font and vert table facts, characters the font lacks
//     --dump N        page N's lines: place, words, ends (no text)
//     --hash          every page drawn: its frame's CRC (to compare two builds)
//     --fixture PATH  write the made-up test EPUB (epub_fixture.h) to PATH and stop
//
// PGM: 684 x 1216, 8-bit, the 16 levels as level * 17. Book text is never
// printed (only counts and single characters the font lacks).
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "PageImage.h"
#include "local/miniz.h"
#include "memory.h"
#include "book.h"
#include "chapter.h"
#include "epub_fixture.h"
#include "frame.h"
#include "ft_font.h"
#include "page_draw.h"
#include "utf8.h"

// ---- Heap accounting (C++ new/delete of this program): what a laid-out
// chapter keeps, and how many blocks of 16 bytes or less (the device's
// malloc puts those into internal RAM) are alive. ----
namespace heap_count {
size_t live_bytes = 0, live_blocks = 0, small_live = 0, small_peak = 0, small_total = 0;
// expat and miniz through epub::SetMemoryHooks()
size_t c_small_live = 0, c_small_peak = 0, c_total = 0;

void* CAlloc(size_t n) {
    auto* p = static_cast<size_t*>(std::malloc(n + 16));
    if (!p) return nullptr;
    p[0] = n;
    ++c_total;
    if (n <= 16 && ++c_small_live > c_small_peak) c_small_peak = c_small_live;
    return reinterpret_cast<char*>(p) + 16;
}
void CFree(void* q) {
    if (!q) return;
    auto* p = reinterpret_cast<size_t*>(static_cast<char*>(q) - 16);
    if (p[0] <= 16) --c_small_live;
    std::free(p);
}
void* CRealloc(void* q, size_t n) {
    if (!q) return CAlloc(n);
    auto* p = reinterpret_cast<size_t*>(static_cast<char*>(q) - 16);
    void* r = CAlloc(n);
    if (!r) return nullptr;
    std::memcpy(r, q, p[0] < n ? p[0] : n);
    CFree(q);
    return r;
}
}  // namespace heap_count

void* operator new(size_t n) {
    auto* p = static_cast<size_t*>(std::malloc(n + 16));
    if (!p) std::abort();
    p[0] = n;
    heap_count::live_bytes += n;
    ++heap_count::live_blocks;
    if (n <= 16) {
        ++heap_count::small_live;
        ++heap_count::small_total;
        if (heap_count::small_live > heap_count::small_peak) heap_count::small_peak = heap_count::small_live;
    }
    return reinterpret_cast<char*>(p) + 16;
}
void operator delete(void* q) noexcept {
    if (!q) return;
    auto* p = reinterpret_cast<size_t*>(static_cast<char*>(q) - 16);
    heap_count::live_bytes -= p[0];
    --heap_count::live_blocks;
    if (p[0] <= 16) --heap_count::small_live;
    std::free(p);
}
void operator delete(void* q, size_t) noexcept {
    operator delete(q);
}

namespace {

using Clock = std::chrono::steady_clock;

double Ms(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}

std::vector<int> ParseList(const std::string& s) {
    std::vector<int> out;
    size_t i = 0;
    while (i < s.size()) {
        size_t j = s.find(',', i);
        if (j == std::string::npos) j = s.size();
        const std::string part = s.substr(i, j - i);
        const size_t dash = part.find('-');
        if (dash == std::string::npos) {
            out.push_back(std::atoi(part.c_str()));
        } else {
            const int a = std::atoi(part.substr(0, dash).c_str()), b = std::atoi(part.substr(dash + 1).c_str());
            for (int k = a; k <= b; ++k) out.push_back(k);
        }
        i = j + 1;
    }
    return out;
}

bool WritePgm(const std::string& path, epub::Frame& f) {
    FILE* out = std::fopen(path.c_str(), "wb");
    if (!out) return false;
    std::fprintf(out, "P5\n%d %d\n255\n", f.Width(), f.Height());
    std::vector<uint8_t> row(static_cast<size_t>(f.Width()));
    for (int y = 0; y < f.Height(); ++y) {
        for (int x = 0; x < f.Width(); ++x) row[x] = static_cast<uint8_t>(f.GetPixel(x, y) * 17);
        std::fwrite(row.data(), 1, row.size(), out);
    }
    std::fclose(out);
    return true;
}

const char* Hex(uint32_t cp) {
    static char buf[16];
    std::snprintf(buf, sizeof(buf), "U+%04X", cp);
    return buf;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && std::strcmp(argv[1], "--fixture") == 0) {
        const bool ok = fixture::WriteEpub(argv[2]);
        std::printf(ok ? "fixture written\n" : "fixture FAILED\n");
        return ok ? 0 : 1;
    }
    if (argc < 3) {
        std::fprintf(stderr, "usage: epub_sample BOOK.epub OUT_DIR [options] (see the source)\n");
        return 2;
    }
    const std::string book_path = argv[1], out_dir = argv[2];
    std::string font, bold, fallback, prefix = "page", mode, vert = "all";
    epub::LayoutParams params;
    std::vector<int> pages_wanted;
    bool list = false, stats = false, hash = false;
    int dump = -1;  // a page's line geometry (no text)
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--font") font = next();
        else if (a == "--bold") bold = next();
        else if (a == "--fallback") fallback = next();
        else if (a == "--size") params.font_size = std::atoi(next().c_str());
        else if (a == "--pitch") params.line_pitch_percent = std::atoi(next().c_str());
        else if (a == "--ruby") params.ruby_percent = std::atoi(next().c_str());
        else if (a == "--margins") {
            const std::string m = next();
            std::sscanf(m.c_str(), "%d,%d,%d,%d", &params.margin_top, &params.margin_right, &params.margin_bottom,
                        &params.margin_left);
        } else if (a == "--mode") mode = next();
        else if (a == "--vert") vert = next();
        else if (a == "--pages") pages_wanted = ParseList(next());
        else if (a == "--prefix") prefix = next();
        else if (a == "--list") list = true;
        else if (a == "--stats") stats = true;
        else if (a == "--hash") hash = true;
        else if (a == "--dump") dump = std::atoi(next().c_str());
        else {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        }
    }
    if (font.empty()) {
        std::fprintf(stderr, "--font is required\n");
        return 2;
    }

    epub::MemoryHooks hooks;
    hooks.alloc = heap_count::CAlloc;
    hooks.realloc = heap_count::CRealloc;
    hooks.free = heap_count::CFree;
    epub::SetMemoryHooks(hooks);
    const auto t0 = Clock::now();
    text_font::FtFontProvider fonts;
    if (!fonts.Open(font, bold, fallback)) {
        std::fprintf(stderr, "font: %s\n", fonts.Error().c_str());
        return 1;
    }
    const auto t1 = Clock::now();
    epub::Book book;
    if (!book.Open(book_path)) {
        std::fprintf(stderr, "book: %s\n", book.Error().c_str());
        return 1;
    }
    const auto t2 = Clock::now();
    params.vertical = mode.empty() ? book.PrefersVertical() : mode == "v";
    epub::StyleCache styles(book);
    std::vector<epub::Page> pages;
    double longest_ms = 0;
    size_t longest_heap = 0, longest_blocks = 0, longest_small = 0;
    int longest_chars = 0;
    size_t longest_bytes = 0;
    int longest_pages = 0;
    epub::ChapterStats total;
    for (size_t s = 0; s < book.Spine().size(); ++s) {
        const auto c0 = Clock::now();
        const size_t before = pages.size();
        const size_t heap0 = heap_count::live_bytes, blocks0 = heap_count::live_blocks,
                     small0 = heap_count::small_live;
        epub::ChapterStats cs;
        cs.clock_us = []() -> int64_t {
            return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
        };
        std::string err;
        if (!epub::LayoutChapter(book, styles, fonts, params, book.Spine()[s], static_cast<int>(s), &pages, &cs,
                                 &err)) {
            std::fprintf(stderr, "chapter %zu: %s\n", s, err.c_str());
        }
        const double ms = Ms(c0, Clock::now());
        std::string xml;
        book.ReadFile(book.Spine()[s], &xml);
        if (xml.size() > longest_bytes) {
            longest_bytes = xml.size();
            longest_ms = ms;
            longest_pages = static_cast<int>(pages.size() - before);
            longest_heap = heap_count::live_bytes - heap0;
            longest_blocks = heap_count::live_blocks - blocks0;
            longest_small = heap_count::small_live - small0;
            longest_chars = cs.chars;
        }
        if (cs.css_us > 0) {
            std::printf("chapter %zu: style sheets %.1f ms (of %.1f ms; ZIP %.1f ms, lines %.1f ms)\n", s,
                        cs.css_us / 1000.0, cs.total_us / 1000.0, cs.read_us / 1000.0, cs.layout_us / 1000.0);
        }
        total.words += cs.words;
        total.ruby_groups += cs.ruby_groups;
        total.headings += cs.headings;
        total.images += cs.images;
        total.document_vertical = total.document_vertical || cs.document_vertical;
    }
    const auto t3 = Clock::now();

    std::printf("book: spine %zu, toc %zu, pages %zu, %s, words %d, ruby groups %d, headings %d, images %d, "
                "document %s\n",
                book.Spine().size(), book.Toc().size(), pages.size(), params.vertical ? "vertical" : "horizontal",
                total.words, total.ruby_groups, total.headings, total.images,
                total.document_vertical ? "vertical" : "horizontal");
    std::printf("time: font open %.1f ms, book open %.1f ms, layout all %.1f ms, longest chapter %zu bytes %.1f ms "
                "(%d pages)\n",
                Ms(t0, t1), Ms(t1, t2), Ms(t2, t3), longest_bytes, longest_ms, longest_pages);

    std::printf("heap: the longest chapter (%d chars) keeps %zu KB in %zu blocks (%zu of 16 B or less); "
                "now %zu KB live, %zu blocks of 16 B or less live (peak %zu, %zu made)\n",
                longest_chars, longest_heap / 1024, longest_blocks, longest_small, heap_count::live_bytes / 1024,
                heap_count::small_live, heap_count::small_peak, heap_count::small_total);
    std::printf("heap (expat, miniz): %zu blocks made, blocks of 16 B or less live %zu (peak %zu)\n", heap_count::c_total,
                heap_count::c_small_live, heap_count::c_small_peak);

    epub::DrawOptions opt;
    opt.vert = vert == "none" ? epub::VertPolicy::None
               : vert == "punct" ? epub::VertPolicy::Punctuation : epub::VertPolicy::All;
    // Small pictures in the text, as main/viewer/epub_view.cc decodes them.
    opt.small_image = [&book](const std::string& path, int size, std::vector<uint8_t>* ink) {
        std::string data;
        page_image::GrayImage img;
        if (!book.ReadFile(path, &data) ||
            !page_image::decode(reinterpret_cast<const uint8_t*>(data.data()), data.size(), size, size, img) ||
            !page_image::fitToBox(img, size, size, true)) {
            return false;
        }
        ink->assign(static_cast<size_t>(size) * size, 0);
        const int ox = (size - img.width()) / 2, oy = (size - img.height()) / 2;
        for (int y = 0; y < img.height() && oy + y < size; ++y) {
            const uint8_t* row = img.row(y);
            for (int x = 0; x < img.width() && ox + x < size; ++x) {
                (*ink)[static_cast<size_t>(oy + y) * size + ox + x] = static_cast<uint8_t>(255 - row[x]);
            }
        }
        return true;
    };
    opt.image = [&book](const std::string& path, epub::Frame& frame, int x, int y, int w, int h) {
        std::string data;
        page_image::GrayImage img;
        if (!book.ReadFile(path, &data) ||
            !page_image::decode(reinterpret_cast<const uint8_t*>(data.data()), data.size(), w, h, img) ||
            !page_image::fitToBox(img, w, h, true)) {
            frame.FillRect(x, y, w, h, 12);
            return;
        }
        const int ox = x + (w - img.width()) / 2, oy = y + (h - img.height()) / 2;
        for (int yy = 0; yy < img.height(); ++yy) {
            const uint8_t* row = img.row(yy);
            for (int xx = 0; xx < img.width(); ++xx) frame.SetPixel(ox + xx, oy + yy, (row[xx] * 15 + 127) / 255);
        }
    };

    if (list) {
        for (size_t i = 0; i < pages.size(); ++i) {
            const epub::Page& p = pages[i];
            int rubies = 0, chars = 0, marks = 0, scripts = 0, pictures = 0;
            bool heading = false;
            for (const epub::Line& l : p.lines) {
                rubies += l.ruby_count;
                heading = heading || l.heading;
                for (int k = 0; k < l.word_count; ++k) {
                    const epub::PlacedWord& w = p.Words(l)[k];
                    chars += p.Chars(w);
                    marks += w.Emphasis() != epub::Emphasis::None;
                    scripts += w.Script() != epub::Script::Normal;
                    pictures += w.Image();
                }
            }
            // The box of the first line with ruby (panel pixels), for an enlarged crop.
            int bx = 0, by = 0, bw = 0, bh = 0;
            for (const epub::Line& l : p.lines) {
                if (l.ruby_count == 0) continue;
                const int r = p.Rubies(l)[0].pos + l.inline_start;
                if (params.vertical) {
                    bx = params.page_width - params.margin_right - l.block_pos - l.thickness - 8;
                    bw = l.thickness + l.thickness / 2 + 16;
                    by = params.margin_top + std::max(0, r - 6 * l.em);
                    bh = 12 * l.em;
                } else {
                    by = params.margin_top + l.block_pos - l.thickness / 2;
                    bh = l.thickness * 2;
                    bx = params.margin_left + std::max(0, r - 5 * l.em);
                    bw = 10 * l.em;
                }
                break;
            }
            std::printf("page %zu spine %d lines %zu chars %d rubies %d heading %d image %d rubybox %d %d %d %d "
                        "marks %d scripts %d pictures %d\n",
                        i, p.spine_index, p.lines.size(), chars, rubies, heading ? 1 : 0, p.image.empty() ? 0 : 1, bx,
                        by, bw, bh, marks, scripts, pictures);
        }
    }

    if (dump >= 0 && dump < static_cast<int>(pages.size())) {
        for (const epub::Line& l : pages[dump].lines) {
            const epub::PlacedWord* w = pages[dump].Words(l);
            const int end = l.word_count == 0 ? 0 : w[l.word_count - 1].pos + w[l.word_count - 1].size;
            std::printf("line block %d start %d em %d thick %d words %zu first %d end %d rubies %zu\n", l.block_pos,
                        l.inline_start, l.em, l.thickness, static_cast<size_t>(l.word_count),
                        l.word_count == 0 ? 0 : w[0].pos, end, static_cast<size_t>(l.ruby_count));
        }
    }

    std::vector<uint8_t> native(1216 / 2 * 684);
    epub::Frame frame(native.data(), 1216, 684);
    if (hash) {
        uint32_t all = 0;
        for (size_t i = 0; i < pages.size(); ++i) {
            frame.Fill(15);
            epub::DrawPage(pages[i], params, fonts, frame, opt);
            const uint32_t crc = static_cast<uint32_t>(mz_crc32(MZ_CRC32_INIT, native.data(), native.size()));
            all = static_cast<uint32_t>(mz_crc32(all, reinterpret_cast<const uint8_t*>(&crc), 4));
            std::printf("hash page %zu %08x\n", i, crc);
        }
        std::printf("hash all %08x (%zu pages)\n", all, pages.size());
    }
    double draw_ms = 0;
    int drawn = 0;
    epub::DrawStats ds;
    for (int idx : pages_wanted) {
        if (idx < 0 || idx >= static_cast<int>(pages.size())) continue;
        frame.Fill(15);
        const auto d0 = Clock::now();
        epub::DrawPage(pages[idx], params, fonts, frame, opt, &ds);
        draw_ms += Ms(d0, Clock::now());
        ++drawn;
        char name[64];
        std::snprintf(name, sizeof(name), "_p%03d.pgm", idx);
        WritePgm(out_dir + "/" + prefix + name, frame);
    }
    if (drawn) {
        std::printf("draw: %d pages, %.1f ms a page (glyph cache warm after the first); glyphs %d, vert %d, "
                    "rotated %d, shifted %d, small kana shifted %d, missing %d; marks %d, scripts %d, small pictures "
                    "%d (%d decoded)\n",
                    drawn, draw_ms / drawn, ds.glyphs, ds.vert_substituted, ds.fallback_rotated, ds.fallback_shifted,
                    ds.small_kana_shifted, ds.missing, ds.emphasis_marks, ds.script_words, ds.inline_images,
                    ds.images_decoded);
    }

    if (stats) {
        const text_font::FaceInfo& fi = fonts.RegularInfo();
        std::printf("font: %s %s, upem %d, glyphs %d, hhea %d/%d, typo %d/%d, kern %d\n", fi.family.c_str(),
                    fi.style.c_str(), fi.units_per_em, fi.glyphs, fi.ascender, fi.descender, fi.typo_ascender,
                    fi.typo_descender, fi.has_kern ? 1 : 0);
        if (epub::TextFont* f = fonts.Get(params.font_size, false)) {
            std::printf("em box at %d px: top %d px above the baseline (line box %d / %d)\n", f->Em(), f->EmBoxTop(),
                        f->Ascender(), f->Descender());
        }
        std::printf("vert: gsub %d, vert %d, vrt2 %d (used %s), lookups %d, single subtables %d, other %d, pairs %d\n",
                    fi.vert.has_gsub, fi.vert.has_vert, fi.vert.has_vrt2, fi.vert.used_vrt2 ? "vrt2" : "vert",
                    fi.vert.lookups, fi.vert.single_subtables, fi.vert.other_subtables, fi.vert.pairs);
        // Characters of the book (text and ruby): which have a vertical form, which the font lacks.
        std::map<uint32_t, int> used;
        for (const epub::Page& p : pages) {
            auto count = [&](std::string_view s) {
                const auto* q = reinterpret_cast<const unsigned char*>(s.data());
                const auto* end = q + s.size();
                while (q < end) ++used[epub::Utf8Next(&q)];
            };
            for (const epub::PlacedWord& w : p.words) {
                if (!w.Image()) count(p.Text(w));  // an image word's text is a path
            }
            for (const epub::PlacedRuby& r : p.rubies) count(p.Text(r));
        }
        std::string with_vert;
        int vert_chars = 0;
        for (const auto& [cp, n] : used) {
            const uint32_t g = fonts.MainGlyph(cp);
            if (g && fonts.MainVert(g)) {
                epub::Utf8Append(with_vert, cp);
                ++vert_chars;
            }
        }
        std::printf("chars: %zu distinct; %d of them have a vert form: %s\n", used.size(), vert_chars,
                    with_vert.c_str());
        int missing = 0, missing_n = 0, fallback_has = 0;
        std::string list_chars;
        for (const auto& [cp, n] : used) {
            if (cp <= 0x20 || fonts.MainHas(cp)) continue;
            ++missing;
            missing_n += n;
            if (fonts.FallbackHas(cp)) ++fallback_has;
            std::printf("missing %s ", Hex(cp));
            std::string ch;
            epub::Utf8Append(ch, cp);
            std::printf("%s x%d%s\n", ch.c_str(), n, fonts.FallbackHas(cp) ? " (fallback has it)" : "");
        }
        std::printf("missing: %d distinct, %d times; the fallback face has %d of them\n", missing, missing_n,
                    fallback_has);
    }
    return 0;
}
