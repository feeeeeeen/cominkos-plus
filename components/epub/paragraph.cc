#include "paragraph.h"

#include <algorithm>

#include "kinsoku.h"
#include "utf8.h"

namespace epub {

namespace {

// One CJK character (crosspoint-jp's isSingleCjkWord(): no space between two of these).
bool IsSingleCjk(const std::string& w) {
    if (w.empty()) return false;
    const auto* p = reinterpret_cast<const unsigned char*>(w.c_str());
    const uint32_t cp = Utf8Next(&p);
    return *p == 0 && vertical::IsUprightInVertical(cp);
}

// One kana (a ruby may overhang it).
bool IsKana(const std::string& w) {
    if (w.empty()) return false;
    const auto* p = reinterpret_cast<const unsigned char*>(w.c_str());
    const uint32_t cp = Utf8Next(&p);
    return *p == 0 && ((cp >= 0x3041 && cp <= 0x309F) || (cp >= 0x30A1 && cp <= 0x30FA) || cp == 0x30FC);
}

// 、。，． alone: may hang past a line's end.
bool IsHanging(const std::string& w) {
    if (w.empty()) return false;
    const auto* p = reinterpret_cast<const unsigned char*>(w.c_str());
    const uint32_t cp = Utf8Next(&p);
    return *p == 0 && (cp == 0x3001 || cp == 0x3002 || cp == 0xFF0C || cp == 0xFF0E);
}

bool IsSpaceOnly(const std::string& w) {
    if (w.empty()) return false;
    for (char c : w) {
        if (c != ' ') return false;
    }
    return true;
}

}  // namespace

void Paragraph::AddRuby(size_t first, size_t end, std::string text) {
    if (end <= first || text.empty()) return;
    rubies_.push_back({first, end, std::move(text)});
}

void Paragraph::Clear() {
    words_.clear();
    rubies_.clear();
}

TextFont* Paragraph::FontFor(FontProvider& fonts, bool bold, int em) const {
    TextFont* f = fonts.Get(em, bold);
    if (!f && bold) f = fonts.Get(em, false);
    return f;
}

int Paragraph::Measure(FontProvider& fonts, const LayoutParams& params, Word& w) {
    if (w.image) return format.em;
    TextFont* f = FontFor(fonts, w.bold, w.script == Script::Normal ? format.em : ScriptEm(format.em));
    if (!f) return 0;
    if (!params.vertical) return TextAdvance(*f, w.text);
    switch (w.behavior) {
        case vertical::Behavior::Sideways:
            return TextAdvance(*f, w.text);
        case vertical::Behavior::TateChuYoko:
            return f->Em();
        default:
            return f->Em() * Utf8Count(w.text);
    }
}

// A word longer than a line is cut where the most of it fits (at least one character a part).
void Paragraph::SplitLongWords(FontProvider& fonts, const LayoutParams& params, std::vector<int>& sizes, int limit) {
    if (limit <= 0) return;
    for (size_t i = 0; i < words_.size(); ++i) {
        if (sizes[i] <= limit || words_[i].image || Utf8Count(words_[i].text) < 2) continue;
        const std::string& text = words_[i].text;
        size_t cut = 0;
        size_t pos = 0;
        while (pos < text.size()) {
            const size_t next = pos + static_cast<size_t>(Utf8Length(static_cast<unsigned char>(text[pos])));
            Word probe = words_[i];
            probe.text = text.substr(0, next);
            if (cut > 0 && Measure(fonts, params, probe) > limit) break;
            cut = next;
            pos = next;
        }
        if (cut == 0 || cut >= text.size()) continue;
        Word rest = words_[i];
        rest.text = text.substr(cut);
        rest.attach = false;
        rest.cut = true;
        rest.space_before = false;
        words_[i].text.resize(cut);
        words_.insert(words_.begin() + static_cast<long>(i) + 1, rest);
        sizes[i] = Measure(fonts, params, words_[i]);
        sizes.insert(sizes.begin() + static_cast<long>(i) + 1, Measure(fonts, params, words_[i + 1]));
        for (RubyGroup& g : rubies_) {
            if (g.first > i) ++g.first;
            if (g.end > i) ++g.end;
        }
    }
}

void Paragraph::Layout(FontProvider& fonts, const LayoutParams& params, int inline_length,
                       const std::function<void(LineOut&&)>& emit) {
    if (words_.empty()) return;
    TextFont* regular = FontFor(fonts, false, format.em);
    if (!regular) return;
    const int em = regular->Em();
    const int line_length = std::max(em, inline_length - format.inline_start - format.inline_end);
    const int space = TextAdvance(*regular, " ");
    const bool start_aligned = format.align == CssAlign::Start || format.align == CssAlign::Justify;
    const int indent = start_aligned ? format.indent : 0;

    // Vectors here are kept past 16 bytes (the device's malloc puts smaller
    // blocks into internal RAM).
    std::vector<int> sizes(std::max<size_t>(words_.size(), 8));
    sizes.resize(words_.size());
    for (size_t i = 0; i < words_.size(); ++i) sizes[i] = Measure(fonts, params, words_[i]);
    SplitLongWords(fonts, params, sizes, line_length - std::max(0, indent));
    const size_t n = words_.size();

    // No gap before word i: it continues the previous word, or is part of a
    // cut word, or one side is a single CJK character (or spaces only) and
    // the source had no space there.
    std::vector<bool> continues(std::max<size_t>(n, 256));
    std::vector<uint8_t> tight(std::max<size_t>(n, 32));
    continues.resize(n);
    tight.resize(n);
    bool prev_tight = false;
    for (size_t i = 0; i < n; ++i) {
        const bool t = words_[i].image || IsSingleCjk(words_[i].text) || IsSpaceOnly(words_[i].text);
        continues[i] = words_[i].attach;
        tight[i] = i > 0 && (words_[i].cut || (!words_[i].space_before && (t || prev_tight)));
        prev_tight = t;
    }
    // Plus a table cell's lead (none at a line's start).
    auto gap_before = [&](size_t i, size_t line_start) {
        if (i == line_start) return 0;
        return words_[i].lead + ((continues[i] || tight[i]) ? 0 : space);
    };
    // An image word is a character with no kinsoku rule for the breaking (its text is a path).
    static const std::string kImageText = "〓";  // the geta mark
    auto text_at = [&](size_t i) -> const std::string& { return words_[i].image ? kImageText : words_[i].text; };

    // Long ruby (docs/epub-ja.md): a group's ruby may
    // overhang a kana next to it (one without ruby or emphasis marks) by a ruby character at
    // most; what is still too long spaces the base out (pad_before on its
    // first word, pad_after on its last). Ruby is not measured when it is
    // not shown (ruby_percent 0).
    TextFont* ruby_font = params.RubySize(format.em) > 0 ? fonts.Get(params.RubySize(format.em), false) : nullptr;
    const int rem = ruby_font ? ruby_font->Em() : 0;
    auto ruby_width = [&](const std::string& t) {
        if (!ruby_font) return 0;
        return params.vertical ? Utf8Count(t) * rem : TextAdvance(*ruby_font, t);
    };
    std::vector<int16_t> pad_before(std::max<size_t>(n, 16)), pad_after(std::max<size_t>(n, 16));
    std::vector<uint8_t> in_ruby(std::max<size_t>(n, 32));
    pad_before.assign(n, 0);
    pad_after.assign(n, 0);
    in_ruby.assign(n, 0);
    for (const RubyGroup& g : rubies_) {
        for (size_t i = g.first; i < g.end && i < n; ++i) in_ruby[i] = 1;
    }
    // Not a kana with emphasis marks: they sit where the ruby would overhang.
    auto free_kana = [&](size_t i) {
        return i < n && !in_ruby[i] && !words_[i].image && words_[i].emphasis == Emphasis::None && IsKana(words_[i].text);
    };
    // A kana between two groups is shared: half of it each at most.
    auto allow_on = [&](size_t k, bool other_side_ruby) {
        if (!free_kana(k)) return 0;
        return other_side_ruby ? std::min(rem, sizes[k] / 2) : rem;
    };
    auto allow_before = [&](const RubyGroup& g) {
        if (g.first == 0) return 0;
        const size_t k = g.first - 1;
        return allow_on(k, k > 0 && in_ruby[k - 1]);
    };
    auto allow_after = [&](const RubyGroup& g) { return allow_on(g.end, g.end + 1 < n && in_ruby[g.end + 1]); };
    if (ruby_font) {
        for (const RubyGroup& g : rubies_) {
            if (g.end > n || g.end <= g.first) continue;
            int base = 0;
            for (size_t i = g.first; i < g.end; ++i) base += sizes[i] + gap_before(i, g.first);
            const int need = ruby_width(g.text) - base - allow_before(g) - allow_after(g);
            if (need <= 0) continue;
            pad_before[g.first] = static_cast<int16_t>(pad_before[g.first] + need / 2);
            pad_after[g.end - 1] = static_cast<int16_t>(pad_after[g.end - 1] + need - need / 2);
        }
    }
    // A word's extent on its line: itself and the ruby's spacing.
    auto extent = [&](size_t i) { return sizes[i] + pad_before[i] + pad_after[i]; };

    // Hanging punctuation (docs/epub-ja.md 3.8): 、。，． that does not fit at a line's end
    // stays on it, outside the line, when there is room for its ink (the
    // upper or left half of its em) past the end: the margin there (for a
    // column less the status bar's tallest band, LayoutParams::hang_reserve)
    // and the block's own inset.
    const int hang_room = params.HangRoom() + format.inline_end;

    // Greedy breaking, then hanging or kinsoku (pushing out).
    std::vector<size_t> breaks;
    std::vector<uint8_t> hangs;
    breaks.reserve(8);
    hangs.reserve(32);
    auto break_lines = [&]() {
        breaks.clear();
        hangs.clear();
        size_t cur = 0;
        bool first = true;
        while (cur < n) {
            const size_t start = cur;
            const int limit = first ? line_length - indent : line_length;
            int used = 0;
            while (cur < n) {
                const int add = gap_before(cur, start) + extent(cur);
                if (used + add <= limit || cur == start) {
                    used += add;
                    ++cur;
                    continue;
                }
                break;
            }
            bool hang = false;
            if (cur < n && cur > start && IsHanging(text_at(cur)) && !continues[cur] && gap_before(cur, start) == 0 &&
                extent(cur) == sizes[cur] && (sizes[cur] + 1) / 2 <= hang_room &&
                (cur + 1 >= n || (!continues[cur + 1] && !kinsoku::IsLineStartProhibited(Utf8First(text_at(cur + 1)))))) {
                ++cur;
                hang = true;
            } else {
                cur = kinsoku::AdjustBreak(n, text_at, continues, cur, start);
                while (cur > start + 1 && cur < n && continues[cur]) --cur;
            }
            breaks.push_back(cur);
            hangs.push_back(hang ? 1 : 0);
            first = false;
        }
    };
    break_lines();
    // A whole ruby group at a line's start (end) cannot overhang the kana
    // before (after) it, which is on another line: what it then lacks spaces
    // its base out too, and the lines are broken again (rarely; the spacing
    // only grows, so a few rounds settle it).
    for (int round = 0; ruby_font && round < 3; ++round) {
        bool changed = false;
        size_t b0 = 0;
        for (size_t li = 0; li < breaks.size(); ++li) {
            const size_t e0 = breaks[li];
            for (const RubyGroup& g : rubies_) {
                if (g.first < b0 || g.end > e0 || g.end <= g.first) continue;
                const bool at_start = g.first == b0, at_end = g.end == e0;
                if (!at_start && !at_end) continue;
                int base = 0;
                for (size_t i = g.first; i < g.end; ++i) base += extent(i) + gap_before(i, g.first);
                const int ab = at_start ? 0 : allow_before(g), aa = at_end ? 0 : allow_after(g);
                const int lack = ruby_width(g.text) - base - ab - aa;
                if (lack <= 0) continue;
                if (at_start) pad_before[g.first] = static_cast<int16_t>(pad_before[g.first] + (at_end ? lack / 2 : lack));
                if (at_end) pad_after[g.end - 1] = static_cast<int16_t>(pad_after[g.end - 1] + (at_start ? lack - lack / 2 : lack));
                changed = true;
            }
            b0 = e0;
        }
        if (!changed) break;
        break_lines();
    }

    size_t begin = 0;
    for (size_t li = 0; li < breaks.size(); ++li) {
        const size_t end = breaks[li];
        const bool hang = hangs[li] != 0;
        const size_t body_end = hang ? end - 1 : end;  // the hanging character is not in the line's length
        const bool first_line = li == 0;
        const bool last_line = li + 1 == breaks.size();
        const int start_pos = first_line ? indent : 0;
        const int avail = line_length - start_pos;
        int sum = 0;
        int gaps = 0;
        for (size_t i = begin; i < body_end; ++i) {
            sum += extent(i) + gap_before(i, begin);
            if (i > begin && !continues[i]) ++gaps;
        }
        const int free_space = avail - sum;
        // A line with a hanging character is set to the line's length, even the last.
        const bool justify =
            format.align == CssAlign::Justify && (!last_line || hang) && gaps > 0 && free_space > 0;
        const int each = justify ? free_space / gaps : 0;
        int extra = justify ? free_space % gaps : 0;
        int pos = start_pos;
        if (format.align == CssAlign::End) pos = start_pos + std::max(0, free_space);
        else if (format.align == CssAlign::Center) pos = start_pos + std::max(0, free_space) / 2;

        LineOut line;
        line.words.reserve(std::max<size_t>(end - begin, 1));
        line.inline_start = format.inline_start;
        line.em = static_cast<int16_t>(format.em);
        line.thickness = static_cast<int16_t>(params.Pitch(format.em));
        line.heading = format.heading;
        for (size_t i = begin; i < end; ++i) {
            if (i > begin) {
                pos += gap_before(i, begin);
                if (justify && !continues[i] && i < body_end) {
                    pos += each;
                    if (extra > 0) {
                        ++pos;
                        --extra;
                    }
                }
            }
            pos += pad_before[i];
            WordOut w;
            w.text = words_[i].text;
            w.pos = static_cast<int16_t>(pos);
            w.size = static_cast<int16_t>(sizes[i]);
            w.bold = words_[i].bold;
            w.behavior = words_[i].behavior;
            w.emphasis = words_[i].emphasis;
            w.script = words_[i].script;
            w.image = words_[i].image;
            w.image_chars = words_[i].image_chars;
            line.words.push_back(std::move(w));
            pos += sizes[i] + pad_after[i];
        }
        line.hangs = hang;

        // Ruby: a group whole on this line spans its base words; a group cut
        // by the break gets its share of the ruby characters by base characters.
        for (const RubyGroup& g : rubies_) {
            const size_t a = std::max(g.first, begin);
            const size_t b = std::min(g.end, end);
            if (a >= b) continue;
            std::string text = g.text;
            if (a != g.first || b != g.end) {
                int base_total = 0, base_before = 0, base_here = 0;
                for (size_t i = g.first; i < g.end; ++i) {
                    const int c = Utf8Count(words_[i].text);
                    base_total += c;
                    if (i < a) base_before += c;
                    else if (i < b) base_here += c;
                }
                const int ruby_chars = Utf8Count(g.text);
                const int from = base_total ? ruby_chars * base_before / base_total : 0;
                const int to = base_total ? ruby_chars * (base_before + base_here) / base_total : ruby_chars;
                text.clear();
                int k = 0;
                for (size_t p = 0; p < g.text.size();) {
                    const size_t len = static_cast<size_t>(Utf8Length(static_cast<unsigned char>(g.text[p])));
                    if (k >= from && k < to) text.append(g.text, p, len);
                    p += len;
                    ++k;
                }
                if (text.empty()) continue;
            }
            RubyOut r;
            const WordOut& fw = line.words[a - begin];
            const WordOut& lw = line.words[b - 1 - begin];
            // The base with its spacing; a longer ruby overhangs it as far
            // as the kana beside it allow (not past the line's ends), centred
            // when it can be. The ruby's own box then: drawn centred, it
            // lands where it was put.
            const int box_from = fw.pos - pad_before[a];
            const int box_to = lw.pos + lw.size + pad_after[b - 1];
            const int rw = ruby_width(text);
            const int over = rw - (box_to - box_from);
            if (over <= 0) {
                r.pos = static_cast<int16_t>(box_from);
                r.size = static_cast<int16_t>(box_to - box_from);
            } else {
                const int ab = (a == g.first && a != begin) ? allow_before(g) : 0;
                const int aa = (b == g.end && b != end) ? allow_after(g) : 0;
                int ob = std::min(over / 2, ab);
                ob = std::max(ob, over - aa);
                r.pos = static_cast<int16_t>(box_from - ob);
                r.size = static_cast<int16_t>(rw);
            }
            r.text = std::move(text);
            line.rubies.push_back(std::move(r));
        }
        emit(std::move(line));
        begin = end;
    }
}

}  // namespace epub
