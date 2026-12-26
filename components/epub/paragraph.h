/*
 * A paragraph's words and their lines (or vertical columns).
 *
 * Adapted from crosspoint-jp's ParsedText (lib/Epub/Epub/ParsedText.cpp,
 * e38baec; MIT, Copyright (c) 2025 Dave Allie, Copyright (c) 2025 aBER,
 * Japanese additions by zrn-ns; LICENSE-crosspoint-jp): CJK one character
 * a word, no space between CJK words unless the source had one, greedy
 * breaking, kinsoku pushing out, justification. Changes:
 * - one layout for both directions on logical axes (crosspoint-jp has a
 *   separate vertical pass without justification or text-indent from CSS);
 *   vertical columns are justified too;
 * - ruby kept per <rt> group and placed over the whole group on a line
 *   (crosspoint-jp splits it over the base characters one by one); split
 *   in proportion only when the group is broken across lines;
 * - the justification remainder is spread over the first gaps (the line
 *   ends exactly at the end);
 * - ruby longer than its base overhangs a kana beside it by a ruby
 *   character at most, else the base is spaced out; 、。，． hang past a
 *   line's end when there is room; super- and subscripts at 60 % of the em,
 *   small images in an em box, table cells an em apart
 *   (docs/epub-ja.md);
 * - no hyphenation or code frames; a word longer than a line is cut by
 *   characters;
 * - no automatic first-line indent (Japanese text carries its own
 *   ideographic space, or CSS text-indent).
 */
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "css.h"
#include "layout.h"
#include "text_font.h"

namespace epub {

struct BlockFormat {
    CssAlign align = CssAlign::Justify;
    int indent = 0;        // first line, px (negative: hanging)
    int inline_start = 0;  // px from the text area's inline start
    int inline_end = 0;    // px from its inline end
    int em = 0;            // px
    bool heading = false;
};

class Paragraph {
public:
    struct Word {
        std::string text;
        bool bold = false;
        bool attach = false;        // no break before this word (it continues the previous one)
        bool space_before = false;  // the source had a space before it
        vertical::Behavior behavior = vertical::Behavior::Upright;
        bool cut = false;           // a later part of a word cut to fit: no gap, a break allowed
        Emphasis emphasis = Emphasis::None;
        Script script = Script::Normal;
        bool image = false;         // `text` is a picture's path: one em box
        uint8_t image_chars = 0;    // what it counts as (WordChars())
        int16_t lead = 0;           // space before it, px (between table cells); none at a line's start
    };

    BlockFormat format;

    void Add(Word w) { words_.push_back(std::move(w)); }
    size_t Size() const { return words_.size(); }
    bool Empty() const { return words_.empty(); }
    const std::vector<Word>& Words() const { return words_; }
    /** @brief Ruby `text` over words [first, end). */
    void AddRuby(size_t first, size_t end, std::string text);
    void Clear();

    /**
     * @brief Break into lines and hand each to `emit` (block_pos left 0).
     * @param inline_length the text area's line (column) length
     */
    void Layout(FontProvider& fonts, const LayoutParams& params, int inline_length,
                const std::function<void(LineOut&&)>& emit);

private:
    struct RubyGroup {
        size_t first = 0;
        size_t end = 0;
        std::string text;
    };

    int Measure(FontProvider& fonts, const LayoutParams& params, Word& w);
    void SplitLongWords(FontProvider& fonts, const LayoutParams& params, std::vector<int>& sizes, int limit);
    TextFont* FontFor(FontProvider& fonts, bool bold, int em) const;

    std::vector<Word> words_;
    std::vector<RubyGroup> rubies_;
};

}  // namespace epub
