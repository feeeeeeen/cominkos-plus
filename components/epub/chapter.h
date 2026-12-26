/*
 * One spine item (XHTML) to pages.
 *
 * Adapted from crosspoint-jp's ChapterHtmlSlimParser
 * (lib/Epub/Epub/parsers/ChapterHtmlSlimParser.cpp, e38baec; MIT,
 * Copyright (c) 2025 Dave Allie, Copyright (c) 2025 aBER, Japanese
 * additions by zrn-ns; LICENSE-crosspoint-jp): the text is split into words
 * the same way (a CJK character a word, a segment break between CJK
 * characters dropped, ideographic spaces kept, no-break spaces attached),
 * ruby from <ruby>/<rt> (<rp> skipped), 1-2 digits set tate-chu-yoko,
 * other Latin runs sideways, block tags start paragraphs, <br> breaks.
 * Changes:
 * - the whole file is parsed in memory (no 1 KB reads, no mid-paragraph
 *   flushing, no section cache file);
 * - CSS cascades with ancestors (css.h); margins and paddings are read in
 *   the document's own writing mode (a vertical book's padding-top is the
 *   indent from the column's top) and then set in the reader's mode;
 * - heading sizes from CSS font-size (or h1 150%, h2 130%, h3 117%);
 * - an empty block with <br> keeps its blank line (Aozora Bunko's <p><br/></p>);
 * - text-combine-upright (CSS) makes its text one tate-chu-yoko word;
 * - <img> and SVG <image> get a page of their own; images with a "gaiji"
 *   class become the geta mark (U+3013);
 * - a title page (body class "p-titlepage", Aozora Bunko's EPUBs: a
 *   horizontal document holding a vertical block centred on the page;
 *   stage E3) is laid out without the blocks' margins and paddings and,
 *   when it fits one page, centred along the block axis;
 * - emphasis marks (CSS text-emphasis: sesame or dot), <sup>/<sub> and
 *   vertical-align super/sub (60 % of the em), gaiji and other images of at
 *   most 2 em in one em box in the text, a table row as a paragraph with an
 *   em between its cells and a line's space around the table
 *   (docs/epub-ja.md);
 * - no list markers, footnotes, links or <pre>.
 */
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "book.h"
#include "css.h"
#include "layout.h"
#include "text_font.h"

namespace epub {

struct ChapterStats {
    int words = 0;
    int ruby_groups = 0;
    int headings = 0;
    int images = 0;          // pages of their own
    // Pictures given no page (image_sniff.h): a format not drawn (GIF, BMP,
    // SVG, other), a spacer (a side below kImageMinSide px), a file not in the book.
    int images_unsupported = 0;
    int images_tiny = 0;
    int images_missing = 0;
    int inline_images = 0;   // gaiji and other small images in the text (one em box)
    int tables = 0;
    bool document_vertical = false;  // the XHTML's own writing-mode
    int chars = 0;                   // characters laid out (as Page::first_char counts them)
    int xml_bytes = 0;
    // Timing (only when `clock_us` is set by the caller): the whole call,
    // and the part spent breaking paragraphs into lines (the rest is reading
    // the ZIP, the XML and the CSS).
    int64_t (*clock_us)() = nullptr;
    int64_t total_us = 0;
    int64_t layout_us = 0;
    int64_t css_us = 0;    // reading the chapter's style sheets (the first chapter of a set; then cached)
    int64_t read_us = 0;   // the XHTML out of the ZIP
    // In the page callback (`on_page`: a reader draws pages there, waits);
    // not in layout_us. The XML and the words: total - read - css - layout - callback.
    int64_t callback_us = 0;
    // When set: each element id and the character it starts at (a table of
    // contents' #fragment -> the place).
    std::vector<std::pair<std::string, int>>* anchors = nullptr;
    bool title_page = false;  // laid out as a title page (below)
    // LayoutChapter() returned false because `on_page` stopped it (not
    // because the chapter could not be read): tell the two apart by this,
    // not by the error text (it holds the chapter's path).
    bool stopped = false;
};

/**
 * @brief The style sheets of a book, by the set a chapter links (<link
 *        rel="stylesheet"> and <style>, with their @imports), read once.
 */
class StyleCache {
public:
    explicit StyleCache(const Book& book) : book_(book) {}
    const CssSheet& Get(const std::vector<std::string>& links, const std::string& inline_css);

private:
    struct Entry {
        std::string key;
        std::unique_ptr<CssSheet> sheet;
    };
    const Book& book_;
    std::vector<Entry> entries_;
};

/** @brief Called after each finished page (`pages` as far as it is); return false to stop the layout. */
using PageDone = std::function<bool(const std::vector<Page>& pages)>;

/**
 * @brief Parse spine item `path` of `book` and add its pages to `pages`.
 * @param on_page optional: after each page (a reader can show the first
 *                pages while the rest of a long chapter is laid out)
 * @return false when the file is missing or is not well-formed XML
 *         (`error`), or `on_page` stopped it
 */
bool LayoutChapter(const Book& book, StyleCache& styles, FontProvider& fonts, const LayoutParams& params,
                   const std::string& path, int spine_index, std::vector<Page>* pages, ChapterStats* stats = nullptr,
                   std::string* error = nullptr, const PageDone& on_page = nullptr);

/** @brief The page of `pages` that holds character `chr` (Page::first_char); 0 when empty. */
int PageForChar(const std::vector<Page>& pages, int chr);

/**
 * @brief The page a jump to a target at character `chr` shows (a table of
 *        contents entry): the first page that holds it, a page of no
 *        characters at `chr` (a full-page picture) included; PageForChar()
 *        when no page laid out holds it yet. PageForChar() alone would pass
 *        a picture at an item's start (its next page starts at the same
 *        character), and the reading place keeps using it.
 */
int PageForTarget(const std::vector<Page>& pages, int chr);

}  // namespace epub
