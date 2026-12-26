#include "chapter.h"

#include "image_sniff.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "paragraph.h"
#include "utf8.h"
#include "xml_walk.h"

namespace epub {

namespace {

bool IsAsciiSpace(char c) { return c == ' ' || c == '\r' || c == '\n' || c == '\t' || c == '\f'; }

// Zero-width and direction marks a font cannot show (crosspoint-jp's isInvisibleCodepoint()).
bool IsInvisible(uint32_t cp) {
    return cp == 0xFEFF || (cp >= 0x200B && cp <= 0x200F) || cp == 0x2060 || cp == 0x00AD || cp == 0x034F ||
           cp == 0x061C || (cp >= 0x2066 && cp <= 0x2069) || (cp >= 0x202A && cp <= 0x202E);
}

bool IsOneOf(const std::string& tag, std::initializer_list<const char*> names) {
    for (const char* n : names) {
        if (tag == n) return true;
    }
    return false;
}

bool IsBlockTag(const std::string& t) {
    return IsOneOf(t, {"body", "div", "p", "h1", "h2", "h3", "h4", "h5", "h6", "blockquote", "li", "ul", "ol", "dl",
                       "dt", "dd", "section", "article", "header", "footer", "aside", "nav", "figure", "figcaption",
                       "center", "table", "tr", "caption", "pre", "address", "main", "hr", "tbody", "thead",
                       "tfoot"});  // td, th: inline in their row (a row is a paragraph)
}

int HeadingLevel(const std::string& t) {
    if (t.size() == 2 && t[0] == 'h' && t[1] >= '1' && t[1] <= '6') return t[1] - '0';
    return 0;
}

std::string LowerTag(const char* qname) {
    std::string s = LocalName(qname);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string CollapseSpaces(const std::string& s) {
    std::string out;
    bool space = false;
    for (char c : s) {
        if (IsAsciiSpace(c)) {
            space = !out.empty();
            continue;
        }
        if (space) out.push_back(' ');
        space = false;
        out.push_back(c);
    }
    return out;
}

struct Elem {
    CssElement key;
    bool skip = false;      // display:none or a tag left out (head, rp, script ...)
    bool block = false;
    bool bold = false;
    CssAlign align = CssAlign::Justify;
    int indent = 0;
    int em = 0;
    bool heading = false;
    bool tcy = false;
    int add_start = 0;      // inline insets this block added
    int add_end = 0;
    int space_after = 0;    // its margin after (block axis)
    int pad_after = 0;
    Emphasis emphasis = Emphasis::None;  // inherited (CSS text-emphasis is)
    Script script = Script::Normal;      // <sup>, <sub>, vertical-align; kept by the inline elements inside
};

// What a word takes from the element it is in.
struct WordStyle {
    bool bold = false;
    Emphasis emphasis = Emphasis::None;
    Script script = Script::Normal;
};

WordStyle StyleOf(const Elem& e) {
    WordStyle s;
    s.bold = e.bold;
    s.emphasis = e.emphasis;
    s.script = e.script;
    return s;
}

class Builder {
public:
    Builder(const Book& book, StyleCache& styles, FontProvider& fonts, const LayoutParams& params,
            const std::string& path, int spine_index, std::vector<Page>* pages, ChapterStats* stats,
            const PageDone& on_page)
        : book_(book), styles_(styles), fonts_(fonts), p_(params), path_(path), spine_index_(spine_index),
          pages_(pages), stats_(stats), on_page_(on_page) {}

    /** @brief The page callback asked to stop. */
    bool Stopped() const { return stopped_; }
    int Chars() const { return chars_; }

    void Start(const char* qname, const char** atts);
    void End(const char* qname);
    void Text(const char* s, int len);
    void Finish();
    int CharsSoFar() const;  // laid out, plus the paragraph being gathered

private:
    const Elem& Top() const { return stack_.back(); }
    bool Skipping() const { return !stack_.empty() && stack_.back().skip; }

    void ApplyStyle(Elem& e, const CssStyle& st, int heading);
    void FlushRun(bool attach_next = false);
    void AddWord(std::string text, vertical::Behavior b, bool attach, bool space_before, const WordStyle& style,
                 bool image = false, uint8_t image_chars = 0);
    static bool SmallImage(const CssStyle& st, const char** atts);
    void FlushParagraph();
    void AddLine(LineOut&& line);
    void BlankLine();
    void NewPage();
    void ImagePage(const std::string& href);

    const Book& book_;
    StyleCache& styles_;
    FontProvider& fonts_;
    const LayoutParams& p_;
    std::string path_;
    int spine_index_;
    std::vector<Page>* pages_;
    ChapterStats* stats_;
    const PageDone& on_page_;
    bool stopped_ = false;
    int chars_ = 0;  // characters laid out so far (Page::first_char)
    bool in_para_layout_ = false;
    bool title_page_ = false;
    int page_count_at_start_ = 0;

    const CssSheet* css_ = nullptr;
    std::vector<std::string> links_;
    std::string inline_css_;
    bool in_style_ = false;
    bool doc_vertical_ = false;

    std::vector<Elem> stack_;
    std::vector<const CssElement*> chain_;

    Paragraph para_;
    std::string run_;
    WordStyle run_style_;
    bool pending_space_ = false;
    bool next_attach_ = false;
    bool no_indent_ = false;  // the paragraph continues after a <br>

    int ruby_depth_ = -1;
    size_t ruby_base_ = 0;
    bool in_rt_ = false;
    std::string rt_text_;
    int tcy_depth_ = -1;
    std::string tcy_text_;

    // Tables (docs/epub-ja.md): a row is a paragraph,
    // its cells apart by an em (Paragraph::Word::lead).
    int table_depth_ = 0;
    bool cell_gap_ = false;  // the next word starts a cell after another in its row

    Page page_;
    int block_pos_ = 0;
    int pending_space_block_ = 0;
    int inset_start_ = 0;
    int inset_end_ = 0;
    int page_in_chapter_ = 0;
};


// Inherited values from the parent, then the UA defaults, then the CSS.
void Builder::ApplyStyle(Elem& e, const CssStyle& st, int heading) {
    const Elem* parent = stack_.size() > 1 ? &stack_[stack_.size() - 2] : nullptr;
    const int parent_em = (parent && parent->em > 0) ? parent->em : p_.font_size;
    e.bold = parent ? parent->bold : false;
    e.align = parent ? parent->align : CssAlign::Justify;
    e.indent = parent ? parent->indent : 0;
    e.em = parent_em;
    e.heading = parent ? parent->heading : false;
    e.emphasis = parent ? parent->emphasis : Emphasis::None;
    e.script = (parent && !e.block) ? parent->script : Script::Normal;
    const std::string& t = e.key.tag;
    if (!e.block && t == "sup") e.script = Script::Super;
    if (!e.block && t == "sub") e.script = Script::Sub;
    if (heading > 0 || t == "b" || t == "strong" || t == "th") e.bold = true;
    if (t == "center") e.align = CssAlign::Center;
    if (heading > 0) {
        static const int kDefault[] = {150, 130, 117, 100, 100, 100};
        e.heading = true;
        e.em = p_.font_size * kDefault[heading - 1] / 100;
        e.align = CssAlign::Start;
    }
    if (st.Has(CssStyle::kBold)) e.bold = st.bold;
    if (st.Has(CssStyle::kAlign)) e.align = st.align;
    // Font sizes only for headings for now (docs/epub-ja.md).
    if (e.heading && st.Has(CssStyle::kFontSize)) {
        e.em = std::clamp(st.font_size.ToPx(parent_em, parent_em), p_.font_size / 2, p_.font_size * 5 / 2);
    }
    if (st.Has(CssStyle::kIndent)) e.indent = st.indent.ToPx(e.em, p_.InlineLength());
    if (st.Has(CssStyle::kCombine)) e.tcy = st.combine_upright;
    if (st.Has(CssStyle::kEmphasis)) e.emphasis = static_cast<Emphasis>(st.emphasis);
    if (st.Has(CssStyle::kVerticalAlign) && !e.block) e.script = static_cast<Script>(st.script);
    if (st.Has(CssStyle::kDisplayNone) && st.display_none) e.skip = true;

    if (e.block && !e.skip && !title_page_) {
        // Physical CSS sides in the document's own mode -> logical.
        // Sides: 0 top, 1 right, 2 bottom, 3 left.
        const int before = doc_vertical_ ? 1 : 0, after = doc_vertical_ ? 3 : 2;
        const int start = doc_vertical_ ? 0 : 3, end = doc_vertical_ ? 2 : 1;
        const int base = p_.InlineLength();
        auto m = [&](int side) {
            return st.Has(CssStyle::kMarginTop << side) ? st.margin[side].ToPx(e.em, base) : 0;
        };
        auto pd = [&](int side) {
            return st.Has(CssStyle::kPaddingTop << side) ? st.padding[side].ToPx(e.em, base) : 0;
        };
        const int limit = p_.InlineLength() / 2;  // a block keeps at least half the line
        e.add_start = std::clamp(m(start) + pd(start), -limit, limit);
        e.add_end = std::clamp(m(end) + pd(end), 0, limit);
        if (inset_start_ + e.add_start < 0) e.add_start = -inset_start_;
        if (inset_start_ + e.add_start > limit) e.add_start = std::max(0, limit - inset_start_);
        if (inset_end_ + e.add_end > limit) e.add_end = std::max(0, limit - inset_end_);
        pending_space_block_ = std::max(pending_space_block_, std::max(0, m(before))) + std::max(0, pd(before));
        e.space_after = std::max(0, m(after));
        e.pad_after = std::max(0, pd(after));
        inset_start_ += e.add_start;
        inset_end_ += e.add_end;
    }
}

void Builder::Start(const char* qname, const char** atts) {
    Elem e;
    e.key.tag = LowerTag(qname);
    const std::string tag = e.key.tag;
    if (const char* cl = Attribute(atts, "class")) {
        const std::string c = cl;
        size_t i = 0;
        while (i < c.size()) {
            while (i < c.size() && IsAsciiSpace(c[i])) ++i;
            size_t j = i;
            while (j < c.size() && !IsAsciiSpace(c[j])) ++j;
            if (j > i) e.key.classes.push_back(c.substr(i, j - i));
            i = j;
        }
    }
    if (const char* id = Attribute(atts, "id")) e.key.id = id;

    // Inside something left out, or in <head>: only the style sheets matter.
    if (tag == "link") {
        const char* rel = Attribute(atts, "rel");
        const char* href = Attribute(atts, "href");
        if (rel && href && std::strstr(rel, "stylesheet")) links_.push_back(ResolvePath(path_, href));
    }
    if (tag == "style") in_style_ = true;
    if (Skipping() || IsOneOf(tag, {"head", "rp", "script", "style", "title", "noscript"})) {
        e.skip = true;
        stack_.push_back(std::move(e));
        return;
    }
    if (!css_ && tag != "html") {
        const int64_t t0 = (stats_ && stats_->clock_us) ? stats_->clock_us() : 0;
        css_ = &styles_.Get(links_, inline_css_);
        if (stats_ && stats_->clock_us) stats_->css_us += stats_->clock_us() - t0;
        // <html>'s own style, now that the sheets are known.
        if (!stack_.empty()) {
            std::vector<const CssElement*> html_chain;
            html_chain.reserve(8);
            html_chain.push_back(&stack_.front().key);
            const CssStyle hs = css_->Resolve(html_chain);
            if (hs.Has(CssStyle::kWriting)) doc_vertical_ = hs.writing != CssWriting::HorizontalTb;
        }
    }

    e.block = IsBlockTag(tag);
    stack_.push_back(std::move(e));
    // chain_ points into stack_: made again after every push and pop.
    chain_.clear();
    chain_.reserve(16);
    for (const Elem& x : stack_) chain_.push_back(&x.key);
    Elem& cur = stack_.back();
    if (tag == "html") {
        cur.em = p_.font_size;
        return;
    }
    CssStyle st = css_ ? css_->Resolve(chain_) : CssStyle();
    if (const char* inline_style = Attribute(atts, "style")) st.ApplyOver(CssSheet::ParseDeclarations(inline_style));
    if (tag == "body" && st.Has(CssStyle::kWriting)) doc_vertical_ = st.writing != CssWriting::HorizontalTb;
    if (stats_) stats_->document_vertical = doc_vertical_;
    const int heading = HeadingLevel(tag);
    if (cur.block) {
        FlushRun();
        FlushParagraph();
    }
    if (tag == "body") {
        for (const std::string& c : cur.key.classes) title_page_ = title_page_ || c == "p-titlepage";
        if (stats_) stats_->title_page = title_page_;
        page_count_at_start_ = static_cast<int>(pages_->size());
    }
    ApplyStyle(cur, st, heading);
    if (cur.skip) return;
    if (!cur.key.id.empty() && stats_ && stats_->anchors) stats_->anchors->emplace_back(cur.key.id, CharsSoFar());
    if (heading > 0 && stats_) ++stats_->headings;

    if (tag == "hr") {
        BlankLine();
        return;
    }
    if (tag == "br") {
        FlushRun();
        if (para_.Empty()) {
            BlankLine();
        } else {
            FlushParagraph();
            no_indent_ = true;
        }
        return;
    }
    if (tag == "img" || tag == "image") {
        FlushRun();
        const char* src = Attribute(atts, "src");
        if (!src) src = Attribute(atts, "xlink:href");
        if (!src) src = Attribute(atts, "href");
        bool gaiji = false;
        for (const std::string& c : cur.key.classes) gaiji = gaiji || c.find("gaiji") != std::string::npos;
        // A gaiji (外字) or another small <img>: one em box in the text
        // (docs/epub-ja.md). A gaiji counts one character
        // (the geta mark it was), another small image none (the page it was).
        if (src && tag == "img" && (gaiji || SmallImage(st, atts))) {
            AddWord(ResolvePath(path_, src), vertical::Behavior::Upright, false, pending_space_, StyleOf(cur), true,
                    gaiji ? 1 : 0);
            pending_space_ = false;
            if (stats_) ++stats_->inline_images;
        } else if (gaiji) {
            AddWord("\xE3\x80\x93", vertical::Behavior::Upright, false, pending_space_, StyleOf(cur));  // geta mark
            pending_space_ = false;
        } else if (src) {
            ImagePage(ResolvePath(path_, src));
        }
        return;
    }
    if (tag == "table") {
        ++table_depth_;
        pending_space_block_ = std::max(pending_space_block_, p_.Pitch(cur.em));  // a line's space before
        if (stats_) ++stats_->tables;
        return;
    }
    if (tag == "tr") {
        cell_gap_ = false;
        return;
    }
    if (tag == "td" || tag == "th") {
        // A cell is inline in its row's paragraph: after another cell, an em apart.
        FlushRun();
        next_attach_ = false;
        pending_space_ = false;
        cell_gap_ = !para_.Empty();
        return;
    }
    if (tag == "ruby") {
        FlushRun();
        ruby_depth_ = static_cast<int>(stack_.size()) - 1;
        ruby_base_ = para_.Size();
        return;
    }
    if (tag == "rt" && ruby_depth_ >= 0) {
        FlushRun();
        in_rt_ = true;
        rt_text_.clear();
        return;
    }
    if (cur.tcy && tcy_depth_ < 0 && !cur.block) {
        FlushRun();
        tcy_depth_ = static_cast<int>(stack_.size()) - 1;
        tcy_text_.clear();
        return;
    }
    // An inline element: a word cut here continues across it (bold <-> regular).
    if (!cur.block) FlushRun(true);
}

void Builder::End(const char* qname) {
    if (stack_.empty()) return;
    const std::string tag = LowerTag(qname);
    if (tag == "style") in_style_ = false;
    const Elem e = std::move(stack_.back());
    const int depth = static_cast<int>(stack_.size()) - 1;
    if (!e.skip) {
        if (in_rt_ && tag == "rt") {
            in_rt_ = false;
            const std::string text = CollapseSpaces(rt_text_);
            if (!text.empty() && para_.Size() > ruby_base_) {
                para_.AddRuby(ruby_base_, para_.Size(), text);
                if (stats_) ++stats_->ruby_groups;
            }
            ruby_base_ = para_.Size();
        } else if (depth == ruby_depth_) {
            FlushRun();
            ruby_depth_ = -1;
        } else if (depth == tcy_depth_) {
            tcy_depth_ = -1;
            const std::string text = CollapseSpaces(tcy_text_);
            if (!text.empty()) {
                const bool fits = Utf8Count(text) <= 3;
                AddWord(text, fits ? vertical::Behavior::TateChuYoko : vertical::Behavior::Sideways, next_attach_,
                        pending_space_, StyleOf(e));
                pending_space_ = false;
                next_attach_ = false;
            }
        }
        if (e.block) {
            FlushRun();
            FlushParagraph();
            no_indent_ = false;
            pending_space_block_ = std::max(pending_space_block_, e.space_after) + e.pad_after;
            inset_start_ -= e.add_start;
            inset_end_ -= e.add_end;
            if (tag == "table" && table_depth_ > 0) {
                --table_depth_;
                pending_space_block_ = std::max(pending_space_block_, p_.Pitch(e.em));  // and after
            }
        } else {
            FlushRun(true);
        }
    }
    stack_.pop_back();
    chain_.clear();
    chain_.reserve(16);
    for (const Elem& x : stack_) chain_.push_back(&x.key);
}

void Builder::Text(const char* s, int len) {
    if (in_style_) {
        inline_css_.append(s, static_cast<size_t>(len));
        return;
    }
    if (stack_.empty() || Skipping()) return;
    if (in_rt_) {
        rt_text_.append(s, static_cast<size_t>(len));
        return;
    }
    if (tcy_depth_ >= 0) {
        tcy_text_.append(s, static_cast<size_t>(len));
        return;
    }
    const WordStyle style = StyleOf(Top());
    const auto* p = reinterpret_cast<const unsigned char*>(s);
    const auto* end = p + len;
    while (p < end) {
        if (IsAsciiSpace(static_cast<char>(*p))) {
            FlushRun();
            next_attach_ = false;
            bool segment_break = false;
            while (p < end && IsAsciiSpace(static_cast<char>(*p))) {
                if (*p == '\n' || *p == '\r') segment_break = true;
                ++p;
            }
            // A line break in the source between words is not a space (CSS
            // Text segment break; Japanese XHTML is often wrapped).
            if (!segment_break && !para_.Empty()) pending_space_ = true;
            continue;
        }
        const int n = Utf8Length(*p);
        if (p + n > end) break;
        const unsigned char* q = p;
        const uint32_t cp = Utf8Next(&q);
        p = q;
        if (IsInvisible(cp)) continue;
        if (cp == 0xA0 || cp == 0x202F) {
            FlushRun();
            AddWord(" ", vertical::Behavior::Sideways, true, false, style);
            next_attach_ = true;
            continue;
        }
        if (vertical::IsUprightInVertical(cp)) {
            FlushRun();
            std::string w;
            Utf8Append(w, cp);
            AddWord(std::move(w), vertical::Behavior::Upright, false, pending_space_, style);
            pending_space_ = false;
            next_attach_ = false;
            continue;
        }
        if (run_.empty()) run_style_ = style;
        Utf8Append(run_, cp);
    }
}

// An <img> no larger than 2 em each way it gives a size (CSS width and
// height, else the width and height attributes): em against the document's
// own em, px against CSS's 16 px em (32 px), pt 24 pt; percents and "auto"
// are not small. No size given: not small (a page of its own, as before).
bool Builder::SmallImage(const CssStyle& st, const char** atts) {
    auto small = [](const CssLength& l) {
        switch (l.unit) {
            case CssUnit::Em:
            case CssUnit::Rem: return l.hundredths > 0 && l.hundredths <= 200;
            case CssUnit::Px: return l.hundredths > 0 && l.hundredths <= 3200;
            case CssUnit::Pt: return l.hundredths > 0 && l.hundredths <= 2400;
            default: return false;
        }
    };
    // An attribute: a bare number is px.
    auto attr = [&](const char* name, CssLength* out) {
        const char* v = Attribute(atts, name);
        if (!v || !*v) return false;
        std::string value = v;
        const bool bare = value.find_first_not_of("0123456789.") == std::string::npos;
        const CssStyle a = CssSheet::ParseDeclarations(std::string(name) + ":" + value + (bare ? "px" : ""));
        const bool width = name[0] == 'w';
        if (!a.Has(width ? CssStyle::kWidth : CssStyle::kHeight)) return false;
        *out = width ? a.width : a.height;
        return true;
    };
    CssLength w, h;
    bool has_w = false, has_h = false;
    if (st.Has(CssStyle::kWidth)) w = st.width, has_w = true;
    else has_w = attr("width", &w);
    if (st.Has(CssStyle::kHeight)) h = st.height, has_h = true;
    else has_h = attr("height", &h);
    if (!has_w && !has_h) return false;
    return (!has_w || small(w)) && (!has_h || small(h));
}

void Builder::FlushRun(bool attach_next) {
    if (run_.empty()) return;
    vertical::Behavior b = vertical::Behavior::Sideways;
    bool digits = true;
    for (char c : run_) digits = digits && c >= '0' && c <= '9';
    if (digits && run_.size() <= 2) b = vertical::Behavior::TateChuYoko;
    std::string text = std::move(run_);
    run_.clear();
    AddWord(std::move(text), b, next_attach_, pending_space_, run_style_);
    pending_space_ = false;
    next_attach_ = attach_next;
}

void Builder::AddWord(std::string text, vertical::Behavior b, bool attach, bool space_before, const WordStyle& style,
                      bool image, uint8_t image_chars) {
    if (text.empty()) return;
    if (para_.Empty()) {
        // The paragraph takes the innermost block's format.
        const Elem* block = &Top();
        for (auto it = stack_.rbegin(); it != stack_.rend(); ++it) {
            if (it->block) {
                block = &*it;
                break;
            }
        }
        BlockFormat f;
        f.align = block->align;
        f.indent = no_indent_ ? 0 : block->indent;
        f.inline_start = inset_start_;
        f.inline_end = inset_end_;
        f.em = block->em > 0 ? block->em : p_.font_size;
        f.heading = block->heading;
        para_.format = f;
        attach = false;
        space_before = false;
    }
    Paragraph::Word w;
    if (cell_gap_ && !para_.Empty()) {
        w.lead = static_cast<int16_t>(para_.format.em);  // the cells' gap: an em, no character
        attach = false;
        space_before = false;
    }
    cell_gap_ = false;
    w.text = std::move(text);
    w.bold = style.bold;
    w.attach = attach;
    w.space_before = space_before;
    w.behavior = (p_.vertical && !image) ? b : vertical::Behavior::Upright;
    w.emphasis = style.emphasis;
    w.script = style.script;
    w.image = image;
    w.image_chars = image_chars;
    para_.Add(std::move(w));
    if (stats_) ++stats_->words;
}

void Builder::FlushParagraph() {
    if (para_.Empty()) return;
    const int64_t t0 = (stats_ && stats_->clock_us) ? stats_->clock_us() : 0;
    in_para_layout_ = true;
    para_.Layout(fonts_, p_, p_.InlineLength(), [this](LineOut&& l) { AddLine(std::move(l)); });
    in_para_layout_ = false;
    if (stats_ && stats_->clock_us) stats_->layout_us += stats_->clock_us() - t0;
    if (p_.paragraph_space_percent > 0) {
        pending_space_block_ = std::max(pending_space_block_, para_.format.em * p_.paragraph_space_percent / 100);
    }
    para_.Clear();
}

void Builder::AddLine(LineOut&& line) {
    if (!page_.lines.empty()) block_pos_ += pending_space_block_;
    pending_space_block_ = 0;
    if (!page_.lines.empty() && block_pos_ + line.thickness > p_.BlockLength()) NewPage();
    if (page_.lines.empty()) page_.first_char = chars_;
    for (const WordOut& w : line.words) chars_ += WordChars(w);
    page_.AddLine(line, block_pos_);
    block_pos_ += line.thickness;
}

void Builder::BlankLine() {
    LineOut l;
    const int em = stack_.empty() ? p_.font_size : std::max(1, Top().em);
    l.em = static_cast<int16_t>(em);
    l.thickness = static_cast<int16_t>(p_.Pitch(em));
    l.inline_start = inset_start_;
    AddLine(std::move(l));
}

void Builder::NewPage() {
    const bool has_content = !page_.image.empty() || !page_.words.empty();
    if (has_content) {  // a page of blank lines only is not kept
        page_.Shrink();
        page_.spine_index = spine_index_;
        page_.page_in_chapter = page_in_chapter_++;
        pages_->push_back(std::move(page_));
        if (on_page_ && !stopped_) {
            const int64_t c0 = (stats_ && stats_->clock_us) ? stats_->clock_us() : 0;
            if (!on_page_(*pages_)) stopped_ = true;
            if (stats_ && stats_->clock_us) {
                const int64_t dt = stats_->clock_us() - c0;
                stats_->callback_us += dt;
                if (in_para_layout_) stats_->layout_us -= dt;  // added back by FlushParagraph()'s span
            }
        }
    }
    page_ = Page();
    block_pos_ = 0;
    pending_space_block_ = 0;
}

void Builder::ImagePage(const std::string& href) {
    // The picture's header first: a format the reader does not draw, a
    // spacer or a missing file gets no page (no empty page in the book).
    std::string head;
    if (!book_.ReadHead(href, kImageHeadBytes, &head)) {
        if (stats_) ++stats_->images_missing;
        return;
    }
    const ImageHead h = SniffImage(reinterpret_cast<const uint8_t*>(head.data()), head.size());
    if (!ImageFormatDrawn(h.format)) {
        if (stats_) ++stats_->images_unsupported;
        return;
    }
    if ((h.width > 0 && h.width < kImageMinSide) || (h.height > 0 && h.height < kImageMinSide)) {
        if (stats_) ++stats_->images_tiny;
        return;
    }
    FlushRun();
    FlushParagraph();
    NewPage();
    page_.image = href;
    page_.first_char = chars_;
    if (stats_) ++stats_->images;
    NewPage();
}

void Builder::Finish() {
    FlushRun();
    FlushParagraph();
    // A title page on one page: centred along the block axis.
    if (title_page_ && static_cast<int>(pages_->size()) == page_count_at_start_ && !page_.lines.empty()) {
        const int shift = (p_.BlockLength() - block_pos_) / 2;
        if (shift > 0) {
            for (Line& l : page_.lines) l.block_pos = static_cast<int16_t>(l.block_pos + shift);
        }
    }
    NewPage();
}

int Builder::CharsSoFar() const {
    int n = chars_ + Utf8Count(run_);
    for (const Paragraph::Word& w : para_.Words()) n += w.image ? w.image_chars : Utf8Count(w.text);
    return n;
}

}  // namespace

const CssSheet& StyleCache::Get(const std::vector<std::string>& links, const std::string& inline_css) {
    std::string key;
    for (const std::string& l : links) key += l + "\n";
    key += inline_css;
    for (const Entry& e : entries_) {
        if (e.key == key) return *e.sheet;
    }
    Entry e;
    e.key = key;
    e.sheet.reset(new CssSheet);
    const Book& book = book_;
    auto loader = [&book](const std::string& path, std::string* out) { return book.ReadFile(path, out); };
    for (const std::string& l : links) {
        std::string text;
        if (book.ReadFile(l, &text)) e.sheet->Parse(text, l, loader);
    }
    if (!inline_css.empty()) e.sheet->Parse(inline_css, "", loader);
    entries_.push_back(std::move(e));
    return *entries_.back().sheet;
}

bool LayoutChapter(const Book& book, StyleCache& styles, FontProvider& fonts, const LayoutParams& params,
                   const std::string& path, int spine_index, std::vector<Page>* pages, ChapterStats* stats,
                   std::string* error, const PageDone& on_page) {
    const int64_t t0 = (stats && stats->clock_us) ? stats->clock_us() : 0;
    std::string xml;
    if (!book.ReadFile(path, &xml)) {
        if (error) *error = "cannot read " + path + " (missing, or larger than the free memory)";
        return false;
    }
    if (stats) {
        stats->xml_bytes = static_cast<int>(xml.size());
        if (stats->clock_us) stats->read_us = stats->clock_us() - t0;
    }
    Builder b(book, styles, fonts, params, path, spine_index, pages, stats, on_page);
    XmlWalk walk;
    // After the page callback said stop: the parse ends at the next callback.
    walk.on_start = [&b, &walk](const char* n, const char** a) {
        if (b.Stopped()) return walk.Stop();
        b.Start(n, a);
    };
    walk.on_end = [&b, &walk](const char* n) {
        if (b.Stopped()) return walk.Stop();
        b.End(n);
    };
    walk.on_text = [&b, &walk](const char* s, int len) {
        if (b.Stopped()) return walk.Stop();
        b.Text(s, len);
    };
    bool ok = walk.Parse(xml);
    if (!b.Stopped()) b.Finish();
    ok = ok && !b.Stopped();
    if (!ok && error) *error = path + ": " + (b.Stopped() ? std::string("stopped") : walk.Error());
    if (stats) {
        stats->stopped = b.Stopped();
        stats->chars = b.Chars();
        if (stats->clock_us) stats->total_us = stats->clock_us() - t0;
    }
    return ok;
}

int PageForChar(const std::vector<Page>& pages, int chr) {
    int found = 0;
    for (size_t i = 0; i < pages.size(); ++i) {
        if (pages[i].first_char <= chr) found = static_cast<int>(i);
        else break;
    }
    return found;
}

int PageForTarget(const std::vector<Page>& pages, int chr) {
    for (size_t i = 0; i < pages.size(); ++i) {
        const int first = pages[i].first_char;
        const int end = pages[i].EndChar();
        if (first > chr) break;
        if (first == chr || chr < end) return static_cast<int>(i);
    }
    return PageForChar(pages, chr);
}

}  // namespace epub
