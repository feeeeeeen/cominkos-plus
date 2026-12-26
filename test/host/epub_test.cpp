// Automatic checks of components/epub and components/text_font (EPUB stage
// E0, docs/epub-ja.md). The book is the made-up one of epub_fixture.h;
// most checks use a stand-in font with simple metrics (no FreeType), so the
// expected places are exact. Each font given after WORK_DIR is opened with
// FreeType and its 'vert' table checked; "?path" means "if it is there".
//
//   epub_test.exe WORK_DIR [FONT.ttf | ?FONT.ttf ...]
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "book.h"
#include "chapter.h"
#include "css.h"
#include "epub_fixture.h"
#include "frame.h"
#include "ft_font.h"
#include "kinsoku.h"
#include "memory.h"
#include "xml_walk.h"
#include "page_draw.h"
#include "paragraph.h"
#include "book_position.h"
#include "font_catalog.h"
#include "image_sniff.h"
#include "position.h"
#include "text_settings.h"
#include "utf8.h"
#include "vert_table.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

std::string U(uint32_t cp) {
    std::string s;
    epub::Utf8Append(s, cp);
    return s;
}

// A font with simple metrics: CJK one em, ASCII half an em (space: a
// quarter), a solid box for each glyph. 、 and 「 have a 'vert' glyph (cp + 0x100000).
class FakeFont : public epub::TextFont {
public:
    explicit FakeFont(int em) : em_(em), pixels_(static_cast<size_t>(em) * em, 255) {}
    int Em() const override { return em_; }
    int Ascender() const override { return em_ * 9 / 10; }
    int Descender() const override { return em_ / 5; }
    int EmBoxTop() const override { return em_ * 88 / 100; }
    uint32_t GlyphIndex(uint32_t cp) override { return cp == 0x4E0D ? 0 : cp; }  // 不 is "missing"
    int32_t Advance(uint32_t g) override {
        if (g == ' ') return (em_ / 4) << 6;
        return (g < 0x80 ? em_ / 2 : em_) << 6;
    }
    int32_t Kerning(uint32_t, uint32_t) override { return 0; }
    uint32_t VerticalGlyph(uint32_t g) override { return (g == 0x3001 || g == 0x300C) ? g + 0x100000 : g; }
    bool Glyph(uint32_t g, epub::GlyphImage* out) override {
        const int w = (g < 0x80) ? em_ / 2 : em_;
        out->left = 0;
        out->top = EmBoxTop();
        out->width = w / 2;
        out->height = em_ / 2;
        out->pitch = em_;
        out->coverage = pixels_.data();
        return true;
    }

private:
    int em_;
    std::vector<uint8_t> pixels_;
};

class FakeFonts : public epub::FontProvider {
public:
    epub::TextFont* Get(int px, bool) override {
        auto& f = fonts_[px];
        if (!f) f.reset(new FakeFont(px));
        return f.get();
    }

private:
    std::map<int, std::unique_ptr<FakeFont>> fonts_;
};

// A kept page's lines with their words as strings again (for the checks).
struct TestLine {
    std::vector<epub::WordOut> words;
    std::vector<epub::RubyOut> rubies;
    int block_pos = 0, inline_start = 0, em = 0, thickness = 0;
    bool heading = false;
};

std::vector<TestLine> Expand(const epub::Page& page) {
    std::vector<TestLine> out;
    for (const epub::Line& l : page.lines) {
        TestLine t;
        t.block_pos = l.block_pos;
        t.inline_start = l.inline_start;
        t.em = l.em;
        t.thickness = l.thickness;
        t.heading = l.heading;
        const epub::PlacedWord* w = page.Words(l);
        for (int i = 0; i < l.word_count; ++i) {
            epub::WordOut o;
            o.text = std::string(page.Text(w[i]));
            o.pos = w[i].pos;
            o.size = w[i].size;
            o.bold = w[i].Bold();
            o.behavior = w[i].Behavior();
            t.words.push_back(o);
        }
        const epub::PlacedRuby* r = page.Rubies(l);
        for (int i = 0; i < l.ruby_count; ++i) {
            epub::RubyOut o;
            o.text = std::string(page.Text(r[i]));
            o.pos = r[i].pos;
            o.size = r[i].size;
            t.rubies.push_back(o);
        }
        out.push_back(t);
    }
    return out;
}

void TestPaths() {
    CHECK(epub::ResolvePath("item/xhtml/a.xhtml", "../style/b.css") == "item/style/b.css");
    CHECK(epub::ResolvePath("item/standard.opf", "xhtml/ch%202.xhtml#x") == "item/xhtml/ch 2.xhtml");
    CHECK(epub::ResolvePath("a.opf", "./x/../y.xhtml") == "y.xhtml");
    CHECK(epub::ResolvePath("a/b/c.xhtml", "/root.css") == "root.css");
}

void TestBook(const std::string& path) {
    epub::Book book;
    CHECK(book.Open(path));
    CHECK(book.Title() == "\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88\xE3\x81\xAE\xE6\x9C\xAC");
    CHECK(book.Author() == "\xE8\xA9\xA6\xE9\xA8\x93 \xE5\xA4\xAA\xE9\x83\x8E");
    CHECK(book.Language() == "ja");
    CHECK(book.RightToLeft());
    CHECK(book.PrefersVertical());
    CHECK(book.Spine().size() == 8);
    if (book.Spine().size() == 8) {
        CHECK(book.Spine()[0] == "item/xhtml/ch1.xhtml");
        CHECK(book.Spine()[1] == "item/xhtml/ch 2.xhtml");
        CHECK(book.Spine()[3] == "item/xhtml/pic.xhtml");
    }
    CHECK(book.CoverImage() == "item/image/pic.png");
    CHECK(book.StyleSheets().size() == 2);
    CHECK(book.Toc().size() == 3);
    if (book.Toc().size() == 3) {
        CHECK(book.Toc()[0].title == "One" && book.Toc()[0].spine_index == 0 && book.Toc()[0].depth == 0);
        CHECK(book.Toc()[1].fragment == "h" && book.Toc()[1].spine_index == 1);
        CHECK(book.Toc()[2].depth == 1 && book.Toc()[2].spine_index == 2);
    }
    std::string css;
    CHECK(book.ReadFile("item/style/book.css", &css) && css == fixture::kStyle);
    CHECK(!book.HasFile("item/none.css"));
    epub::Book bad;
    CHECK(!bad.Open(path + ".missing"));
}

void TestCss() {
    epub::CssSheet sheet;
    auto loader = [](const std::string& p, std::string* out) {
        if (p != "s/base.css") return false;
        *out = fixture::kBase;
        return true;
    };
    sheet.Parse(fixture::kStyle, "s/book.css", loader);
    epub::CssElement html{"html", {"vrtl"}, ""}, body{"body", {}, ""}, div{"div", {"pt2", "main"}, ""};
    epub::CssElement p{"p", {}, ""}, h1{"h1", {}, ""}, tcy{"span", {"tcy"}, ""}, center{"p", {"center"}, ""};
    epub::CssElement bold{"span", {"bold"}, ""}, a{"a", {}, ""};
    const epub::CssStyle sb = sheet.Resolve({&html, &body});
    CHECK(sb.Has(epub::CssStyle::kWriting) && sb.writing == epub::CssWriting::VerticalRl);
    const epub::CssStyle sd = sheet.Resolve({&html, &body, &div});
    CHECK(sd.Has(epub::CssStyle::kPaddingTop) && sd.padding[0].ToPx(30, 0) == 60);
    // Without the .vrtl ancestor the descendant rule does not apply.
    const epub::CssStyle sd2 = sheet.Resolve({&body, &div});
    CHECK(!sd2.Has(epub::CssStyle::kPaddingTop));
    const epub::CssStyle sh = sheet.Resolve({&html, &body, &h1});
    CHECK(sh.Has(epub::CssStyle::kFontSize) && sh.font_size.ToPx(30, 30) == 42);
    CHECK(sh.Has(epub::CssStyle::kMarginTop << 3) && sh.margin[3].ToPx(30, 0) == 60);
    CHECK(sheet.Resolve({&html, &body, &tcy}).combine_upright);
    const epub::CssStyle sc = sheet.Resolve({&html, &body, &center});
    CHECK(sc.Has(epub::CssStyle::kAlign) && sc.align == epub::CssAlign::Center);
    const epub::CssStyle sp = sheet.Resolve({&html, &body, &p});
    CHECK(!sp.Has(epub::CssStyle::kAlign));                  // @media and comments left out
    CHECK(sp.Has(epub::CssStyle::kMarginTop) && sp.margin[0].hundredths == 0);  // from @import
    CHECK(sheet.Resolve({&html, &body, &bold}).bold);        // from @import
    CHECK(!sheet.Resolve({&html, &body, &a}).Has(epub::CssStyle::kBold));  // :hover left out
    const epub::CssStyle in = epub::CssSheet::ParseDeclarations("margin: 1em 2em; text-indent:-1.5em !important");
    CHECK(in.margin[0].ToPx(20, 0) == 20 && in.margin[1].ToPx(20, 0) == 40 && in.margin[2].ToPx(20, 0) == 20 &&
          in.margin[3].ToPx(20, 0) == 40);
    CHECK(in.indent.ToPx(20, 0) == -30);
    epub::CssLength pct{5000, epub::CssUnit::Percent};
    CHECK(pct.ToPx(0, 600) == 300);
    // Specificity: tag.class beats .class beats tag, whatever the order.
    epub::CssSheet s2;
    s2.Parse("p.c { text-align: right } .c { text-align: center } p { text-align: left }", "", nullptr);
    epub::CssElement pc{"p", {"c"}, ""};
    CHECK(s2.Resolve({&pc}).align == epub::CssAlign::End);
}

void TestKinsoku() {
    using epub::kinsoku::IsLineEndProhibited;
    using epub::kinsoku::IsLineStartProhibited;
    CHECK(IsLineStartProhibited(0x3002) && IsLineStartProhibited(0x300D) && IsLineStartProhibited(0x30FC));
    CHECK(IsLineStartProhibited(0x3063));  // small tsu
    CHECK(!IsLineStartProhibited(0x3042));
    CHECK(IsLineEndProhibited(0x300C) && !IsLineEndProhibited(0x300D));
    // あいう」えお: a break before 」 moves back one.
    std::vector<std::string> w = {U(0x3042), U(0x3044), U(0x3046), U(0x300D), U(0x3048), U(0x304A)};
    std::vector<bool> cont(w.size(), false);
    auto at = [&](size_t i) -> const std::string& { return w[i]; };
    CHECK(epub::kinsoku::AdjustBreak(w.size(), at, cont, 3, 0) == 2);
    // ……: not split.
    std::vector<std::string> w2 = {U(0x3042), U(0x3044), U(0x2026), U(0x2026), U(0x3048)};
    std::vector<bool> c2(w2.size(), false);
    auto at2 = [&](size_t i) -> const std::string& { return w2[i]; };
    CHECK(epub::kinsoku::AdjustBreak(w2.size(), at2, c2, 3, 0) == 2);
}

// A paragraph of one-em characters on 10-em lines (vertical): kinsoku,
// justification, ruby.
void TestParagraph() {
    FakeFonts fonts;
    epub::LayoutParams lp;
    lp.vertical = true;
    lp.font_size = 20;
    epub::Paragraph para;
    para.format.em = 20;
    para.format.align = epub::CssAlign::Justify;
    // 9 kana, then 。 at the 10th place fits; then あ x 9 and 」 at the 11th -> 」 is pushed with one before it.
    for (int i = 0; i < 9; ++i) para.Add({U(0x3042)});
    para.Add({U(0x3002)});
    for (int i = 0; i < 10; ++i) para.Add({U(0x3044)});
    para.Add({U(0x300D)});
    para.Add({U(0x3046)});
    para.AddRuby(1, 3, U(0x304B) + U(0x304B) + U(0x304B));  // over words 1-2
    para.AddRuby(18, 22, U(0x3055) + U(0x3055) + U(0x3055) + U(0x3055));  // across the break
    std::vector<epub::LineOut> lines;
    para.Layout(fonts, lp, 200, [&](epub::LineOut&& l) { lines.push_back(std::move(l)); });
    CHECK(lines.size() == 3);
    if (lines.size() == 3) {
        CHECK(lines[0].words.size() == 10);
        CHECK(lines[1].words.size() == 9);  // い x 9: the 10th い goes with 」
        CHECK(lines[2].words.size() == 3 && lines[2].words[1].text == U(0x300D));
        // Justified: the second line ends at the end (9 words over 200 px).
        const epub::WordOut& last = lines[1].words.back();
        CHECK(last.pos + last.size == 200);
        CHECK(lines[2].words.back().pos + lines[2].words.back().size == 60);  // the last line is not
        CHECK(lines[0].rubies.size() == 1 && lines[0].rubies[0].pos == 20 && lines[0].rubies[0].size == 40);
        CHECK(lines[0].rubies.size() == 1 && epub::Utf8Count(lines[0].rubies[0].text) == 3);
        // Group 18..22 = い | い 」 う: 1 and 3 of 4 base characters -> 1 + 3 ruby characters.
        CHECK(lines[1].rubies.size() == 1 && epub::Utf8Count(lines[1].rubies[0].text) == 1);
        CHECK(lines[2].rubies.size() == 1 && epub::Utf8Count(lines[2].rubies[0].text) == 3);
        CHECK(lines[0].thickness == 35);  // 175 % of 20
    }
}

void TestChapters(const std::string& path) {
    epub::Book book;
    if (!book.Open(path)) {
        CHECK(false);
        return;
    }
    FakeFonts fonts;
    epub::LayoutParams lp;
    lp.vertical = true;
    lp.font_size = 30;
    epub::StyleCache styles(book);
    std::vector<epub::Page> pages;
    epub::ChapterStats s1, s2, s4;
    std::string err;
    CHECK(epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[0], 0, &pages, &s1, &err));
    CHECK(s1.document_vertical);
    CHECK(s1.ruby_groups == 3);
    CHECK(pages.size() == 1);
    if (pages.size() == 1) {
        const std::vector<TestLine> L = Expand(pages[0]);
        // The first paragraph starts with the ideographic space and has two ruby groups.
        CHECK(!L.empty() && L[0].words.size() > 2 && L[0].words[0].text == U(0x3000));
        CHECK(!L.empty() && L[0].rubies.size() == 2);
        if (!L.empty() && L[0].rubies.size() == 2) {
            CHECK(L[0].rubies[0].pos == 30 && L[0].rubies[0].size == 30);   // 朝 after the space
            CHECK(L[0].rubies[1].size == 60);                               // 窓辺: two characters
        }
        // The blank paragraph (<p><br/></p>) is an empty line.
        bool blank = false;
        for (const TestLine& l : L) blank = blank || l.words.empty();
        CHECK(blank);
    }
    const size_t before2 = pages.size();
    CHECK(epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[1], 1, &pages, &s2, &err));
    CHECK(s2.headings == 1);
    if (pages.size() > before2) {
        const std::vector<TestLine> L = Expand(pages[before2]);
        CHECK(!L.empty() && L[0].heading && L[0].em == 42);  // h1 { font-size: 1.4em }
        bool tcy12 = false, tcy3 = false, side = false, tcybang = false, wide = false, indented = false;
        bool hidden = false, centered = false, bold = false;
        for (const TestLine& l : L) {
            for (const epub::WordOut& w : l.words) {
                tcy12 = tcy12 || (w.text == "12" && w.behavior == epub::vertical::Behavior::TateChuYoko);
                tcy3 = tcy3 || (w.text == "3" && w.behavior == epub::vertical::Behavior::TateChuYoko);
                side = side || (w.text == "Tokyo" && w.behavior == epub::vertical::Behavior::Sideways);
                tcybang = tcybang || (w.text == "!?" && w.behavior == epub::vertical::Behavior::TateChuYoko);
                wide = wide || (w.text == "2026" && w.behavior == epub::vertical::Behavior::Sideways);
                hidden = hidden || w.text == "\xE8\xA6\x8B";
                bold = bold || (w.text == "\xE5\xA4\xAA" && w.bold);
            }
            // div.pt2: padding-top 2em in a vertical document = the column starts 2 em down.
            if (!l.words.empty() && l.words[0].text == "\xE5\xAD\x97") indented = l.inline_start == 60;
            if (!l.words.empty() && l.words[0].text == "\xE5\xA4\xAA") centered = l.words[0].pos > 0;
        }
        CHECK(tcy12 && tcy3 && side && tcybang && wide);
        CHECK(indented);
        CHECK(!hidden);
        CHECK(centered && bold);
        // h1 { margin-left: 2em } is after the heading in a vertical document: a gap before the next column.
        if (L.size() >= 2) CHECK(L[1].block_pos >= L[0].block_pos + L[0].thickness + 84);
    }
    const size_t before4 = pages.size();
    CHECK(epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[3], 3, &pages, &s4, &err));
    CHECK(s4.images == 1);
    CHECK(pages.size() == before4 + 1 && pages.back().image == "item/image/pic.png" && pages.back().lines.empty());

    // Horizontal: the same chapter, ruby and words on lines.
    epub::LayoutParams hp = lp;
    hp.vertical = false;
    std::vector<epub::Page> hpages;
    CHECK(epub::LayoutChapter(book, styles, fonts, hp, book.Spine()[1], 1, &hpages, nullptr, &err));
    bool upright = true;
    for (const epub::Page& p : hpages)
        for (const epub::PlacedWord& w : p.words) upright = upright && w.Behavior() == epub::vertical::Behavior::Upright;
    CHECK(upright);

    // Drawing: a vertical page has ink in its first (rightmost) column and none at the far left.
    std::vector<uint8_t> native(1216 / 2 * 684);
    epub::Frame frame(native.data(), 1216, 684);
    frame.Fill(15);
    epub::DrawOptions opt;
    epub::DrawStats ds;
    epub::DrawPage(pages[0], lp, fonts, frame, opt, &ds);
    int right_ink = 0, left_ink = 0;
    for (int y = 0; y < 1216; ++y) {
        for (int x = 684 - lp.margin_right - lp.Pitch(30); x < 684 - lp.margin_right; ++x) right_ink += frame.GetPixel(x, y) < 15;
        for (int x = 0; x < lp.margin_left; ++x) left_ink += frame.GetPixel(x, y) < 15;
    }
    CHECK(right_ink > 0);
    CHECK(left_ink == 0);
    CHECK(ds.vert_substituted > 0);  // 、 and 「 of ch1
    epub::DrawOptions none;
    none.vert = epub::VertPolicy::None;
    epub::DrawStats ds2;
    epub::DrawPage(pages[0], lp, fonts, frame, none, &ds2);
    CHECK(ds2.vert_substituted == 0 && ds2.fallback_rotated > 0 && ds2.fallback_shifted > 0);
}

// GSUB bytes: one 'vert' feature with two lookups (type 1 format 2, and type 7
// wrapping type 1 format 1), and a 'liga' feature that must be ignored.
std::vector<uint8_t> MakeGsub() {
    std::vector<uint8_t> b;
    auto u16 = [&](size_t at, int v) {
        if (b.size() < at + 2) b.resize(at + 2);
        b[at] = static_cast<uint8_t>(v >> 8);
        b[at + 1] = static_cast<uint8_t>(v);
    };
    auto u32 = [&](size_t at, uint32_t v) {
        u16(at, static_cast<int>(v >> 16));
        u16(at + 2, static_cast<int>(v & 0xFFFF));
    };
    auto tag = [&](size_t at, const char* t) {
        if (b.size() < at + 4) b.resize(at + 4);
        std::memcpy(&b[at], t, 4);
    };
    // Header
    u16(0, 1); u16(2, 0); u16(4, 10); u16(6, 12); u16(8, 40);
    u16(10, 0);  // script list: none (not read)
    // Feature list at 12: 2 records
    u16(12, 2);
    tag(14, "liga"); u16(18, 14);  // -> 26
    tag(20, "vert"); u16(24, 20);  // -> 32
    u16(26, 0); u16(28, 1); u16(30, 1);           // liga: lookup 1
    u16(32, 0); u16(34, 2); u16(36, 0); u16(38, 2);  // vert: lookups 0 and 2
    // Lookup list at 40: 3 lookups at +8 (48), +50 (90), +60 (100)
    u16(40, 3); u16(42, 8); u16(44, 50); u16(46, 60);
    // Lookup 0 at 48: type 1, one subtable at +8 -> 56
    u16(48, 1); u16(50, 0); u16(52, 1); u16(54, 8);
    // Single format 2 at 56: coverage at +10 -> 66, two substitutes
    u16(56, 2); u16(58, 10); u16(60, 2); u16(62, 500); u16(64, 501);
    u16(66, 1); u16(68, 2); u16(70, 10); u16(72, 11);  // coverage format 1: glyphs 10, 11
    b.resize(200, 0);
    // Lookup 1 at 90 (liga's): type 4, no subtables
    u16(90, 4); u16(92, 0); u16(94, 0);
    // Lookup 2 at 100: type 7, subtable at +8 -> 108
    u16(100, 7); u16(102, 0); u16(104, 1); u16(106, 8);
    u16(108, 1); u16(110, 1); u32(112, 12);  // -> 120
    // Single format 1 at 120: delta +100, coverage format 2 at +6 -> 126: range 20..22
    u16(120, 1); u16(122, 6); u16(124, 100);
    u16(126, 2); u16(128, 1); u16(130, 20); u16(132, 22); u16(134, 0);
    return b;
}

void TestVertTable() {
    const std::vector<uint8_t> g = MakeGsub();
    text_font::VertTable t;
    text_font::VertTableInfo info;
    CHECK(t.Parse(g.data(), g.size(), &info));
    CHECK(info.has_vert && !info.has_vrt2 && info.lookups == 2 && info.single_subtables == 2);
    CHECK(t.Map(10) == 500 && t.Map(11) == 501 && t.Map(12) == 12);
    CHECK(t.Map(20) == 120 && t.Map(22) == 122 && t.Map(23) == 23);
    CHECK(info.pairs == 5);
    // Broken offsets: no crash, no pairs from past the end.
    std::vector<uint8_t> cut(g.begin(), g.begin() + 60);
    text_font::VertTable t2;
    t2.Parse(cut.data(), cut.size());
    CHECK(t2.Map(20) == 20);
}

// A real font's 'vert' table: the vertical forms of the punctuation every
// Japanese font has, and the em box. `optional` (a path given as "?path"):
// skipped when the file is not there (the user's fonts/ is not committed).
void TestRealFont(std::string path) {
    const bool optional = !path.empty() && path[0] == '?';
    if (optional) path = path.substr(1);
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        std::fclose(f);
    } else {
        if (optional) {
            std::printf("skipped (not there): %s\n", path.c_str());
            return;
        }
    }
    text_font::FtFontProvider fonts;
    const bool opened = fonts.Open(path, "", "");
    CHECK(opened);
    if (!opened) {
        std::printf("font not opened: %s\n", fonts.Error().c_str());
        return;
    }
    const text_font::FaceInfo& fi = fonts.RegularInfo();
    std::printf("font %s %s: glyphs %d, vert %d, vrt2 %d (used %s), lookups %d, type 1 subtables %d, other %d, "
                "pairs %d\n",
                fi.family.c_str(), fi.style.c_str(), fi.glyphs, fi.vert.has_vert, fi.vert.has_vrt2,
                fi.vert.used_vrt2 ? "vrt2" : "vert", fi.vert.lookups, fi.vert.single_subtables, fi.vert.other_subtables,
                fi.vert.pairs);
    CHECK(fi.vert.has_vert || fi.vert.has_vrt2);
    CHECK(fi.vert.pairs > 100);
    // 、。「」『』（）ー…: a vertical form in every font tried.
    static const uint32_t kMust[] = {0x3001, 0x3002, 0x300C, 0x300D, 0x300E, 0x300F, 0xFF08, 0xFF09, 0x30FC, 0x2026};
    int missing = 0;
    for (uint32_t cp : kMust) {
        const uint32_t gid = fonts.MainGlyph(cp);
        if (gid == 0 || fonts.MainVert(gid) == 0) {
            std::printf("  no vertical form: U+%04X\n", cp);
            ++missing;
        }
    }
    CHECK(missing == 0);
    // Small kana: informational (fonts differ).
    static const uint32_t kSmall[] = {0x3041, 0x3063, 0x3083, 0x30A1, 0x30C3, 0x30E3, 0x30F5};
    int small = 0;
    for (uint32_t cp : kSmall) small += fonts.MainVert(fonts.MainGlyph(cp)) != 0;
    std::printf("  small kana with a vertical form: %d of %d\n", small, static_cast<int>(sizeof(kSmall) / 4));
    epub::TextFont* f = fonts.Get(32, false);
    CHECK(f && f->Em() == 32 && f->EmBoxTop() >= 26 && f->EmBoxTop() <= 30);  // about 0.88 em
    CHECK(f && f->Advance(f->GlyphIndex(0x3042)) > 0);
    if (f) std::printf("  em box at 32 px: top %d px above the baseline\n", f->EmBoxTop());
}

// Reading positions (stage E2): the file, Page::first_char, PageForChar(),
// the same place at another font size, a layout stopped by its page callback.
void TestPositions(const std::string& work, const std::string& book_path) {
    const std::string file = work + "/positions.txt";
    std::remove(file.c_str());
    epub::PositionFile pf(file);
    epub::Position p;
    CHECK(!pf.Load("a.epub", &p));
    CHECK(pf.Save("a.epub", {2, 345}));
    CHECK(pf.Save("b.epub", {0, 7}));
    CHECK(pf.Save("a.epub", {3, 10}));  // written again, first
    CHECK(pf.Load("a.epub", &p) && p.spine == 3 && p.chr == 10);
    CHECK(pf.Load("b.epub", &p) && p.spine == 0 && p.chr == 7);
    CHECK(pf.Forget("b.epub") && !pf.Load("b.epub", &p));
    CHECK(!pf.Save("bad\nname", {1, 1}));
    {
        FILE* f = std::fopen(file.c_str(), "ab");  // a broken line is skipped (and dropped at the next save)
        std::fputs("x\ty\n", f);
        std::fclose(f);
    }
    CHECK(pf.Load("a.epub", &p) && p.spine == 3);
    for (int i = 0; i < epub::PositionFile::kMaxBooks + 5; ++i) pf.Save("n" + std::to_string(i) + ".epub", {i, i});
    CHECK(!pf.Load("a.epub", &p));  // the oldest went past the limit
    CHECK(pf.Load("n304.epub", &p) && p.spine == 304);
    {
        // A save cut between removing the file and renaming its ".tmp": the whole ".tmp" is read and moved into
        // place, and the next save keeps the other books.
        const std::string tmp = file + ".tmp";
        CHECK(std::rename(file.c_str(), tmp.c_str()) == 0);
        CHECK(pf.Load("n304.epub", &p) && p.spine == 304);
        FILE* f = std::fopen(tmp.c_str(), "rb");
        CHECK(f == nullptr);
        if (f) std::fclose(f);
        CHECK(std::rename(file.c_str(), tmp.c_str()) == 0);
        CHECK(pf.Save("new.epub", {1, 2}) && pf.Load("n303.epub", &p) && p.spine == 303);
        CHECK(std::rename(file.c_str(), tmp.c_str()) == 0);
        f = std::fopen(tmp.c_str(), "ab");  // cut off while written
        std::fputs("5\t6\tcut", f);
        std::fclose(f);
        CHECK(!pf.Load("n304.epub", &p) && pf.LoadAll().empty());
        std::remove(tmp.c_str());
    }

    // first_char: increasing, the first page 0, the whole chapter counted.
    epub::Book book;
    CHECK(book.Open(book_path));
    FakeFonts fonts;
    epub::LayoutParams small;
    small.vertical = true;
    small.font_size = 60;  // many pages
    epub::StyleCache styles(book);
    std::vector<epub::Page> pages;
    epub::ChapterStats st;
    std::string err;
    CHECK(epub::LayoutChapter(book, styles, fonts, small, book.Spine()[2], 2, &pages, &st, &err));
    CHECK(pages.size() >= 2);
    CHECK(!pages.empty() && pages[0].first_char == 0);
    for (size_t i = 1; i < pages.size(); ++i) CHECK(pages[i].first_char > pages[i - 1].first_char);
    int counted = 0;
    for (const epub::Page& pg : pages)
        for (const epub::PlacedWord& w : pg.words) counted += epub::Utf8Count(pg.Text(w));
    CHECK(counted == st.chars && st.chars > 100);
    CHECK(epub::PageForChar(pages, 0) == 0);
    if (pages.size() >= 2) {
        CHECK(epub::PageForChar(pages, pages[1].first_char) == 1);
        CHECK(epub::PageForChar(pages, pages[1].first_char - 1) == 0);
    }
    CHECK(epub::PageForChar(pages, 1 << 30) == static_cast<int>(pages.size()) - 1);
    // The same character at another size: the page that shows it holds it.
    epub::LayoutParams big = small;
    big.font_size = 30;
    std::vector<epub::Page> pages2;
    epub::ChapterStats st2;
    CHECK(epub::LayoutChapter(book, styles, fonts, big, book.Spine()[2], 2, &pages2, &st2, &err));
    CHECK(st2.chars == st.chars);  // the count does not depend on the size
    if (pages.size() >= 2 && !pages2.empty()) {
        const int chr = pages[pages.size() - 1].first_char;
        const int p2 = epub::PageForChar(pages2, chr);
        CHECK(pages2[p2].first_char <= chr);
        CHECK(p2 + 1 == static_cast<int>(pages2.size()) || pages2[p2 + 1].first_char > chr);
    }
    // Stopped by the page callback after the first page.
    std::vector<epub::Page> part;
    int calls = 0;
    const bool done = epub::LayoutChapter(book, styles, fonts, small, book.Spine()[2], 2, &part, nullptr, &err,
                                          [&calls](const std::vector<epub::Page>&) { return ++calls < 1; });
    CHECK(!done && calls == 1 && part.size() == 1 && err.find("stopped") != std::string::npos);
    // Timing hook.
    epub::ChapterStats timed;
    static int64_t fake_now = 0;
    timed.clock_us = []() -> int64_t { return fake_now += 1000; };
    std::vector<epub::Page> pages3;
    CHECK(epub::LayoutChapter(book, styles, fonts, small, book.Spine()[0], 0, &pages3, &timed, &err));
    CHECK(timed.total_us > 0 && timed.layout_us > 0 && timed.layout_us < timed.total_us && timed.xml_bytes > 0);
}

// The FreeType font through the file cache and with a small glyph limit:
// the same advances and glyphs as with the whole file in memory.
void TestFontCache(const std::string& font_path) {
    if (FILE* f = std::fopen(font_path.c_str(), "rb")) {
        std::fclose(f);
    } else {
        return;
    }
    text_font::Options whole;
    whole.stream_cache_bytes = 0;
    whole.glyph_cache_bytes = 0;
    text_font::Options cached;
    cached.stream_cache_bytes = 64 * 1024;   // small: blocks come and go
    cached.glyph_cache_bytes = 20 * 1024;    // small: glyphs come and go
    text_font::FtFontProvider a(whole), b(cached);
    CHECK(a.Open(font_path, "", "") && b.Open(font_path, "", ""));
    epub::TextFont* fa = a.Get(34, false);
    epub::TextFont* fb = b.Get(34, false);
    if (!fa || !fb) {
        CHECK(false);
        return;
    }
    int same = 0, checked = 0;
    for (uint32_t cp = 0x4E00; cp < 0x4E00 + 3000; cp += 7) {
        const uint32_t ga = fa->GlyphIndex(cp), gb = fb->GlyphIndex(cp);
        if (ga == 0) continue;
        ++checked;
        epub::GlyphImage ia, ib;
        const bool ok = ga == gb && fa->Advance(ga) == fb->Advance(gb) && fa->Glyph(ga, &ia) && fb->Glyph(gb, &ib) &&
                        ia.width == ib.width && ia.height == ib.height && ia.left == ib.left && ia.top == ib.top &&
                        std::memcmp(ia.coverage, ib.coverage, static_cast<size_t>(ia.width) * ia.height) == 0;
        same += ok;
    }
    CHECK(checked > 100 && same == checked);
    const text_font::Stats& sb = b.GetStats();
    CHECK(sb.glyph_bytes <= 20 * 1024 + 34 * 34 * 2);  // within the limit (plus the glyph just made)
    CHECK(sb.glyph_evicted > 0 && sb.block_misses > 0 && sb.block_hits > 0);
    // A glyph dropped earlier comes back the same.
    const uint32_t g0 = fb->GlyphIndex(0x4E00);
    epub::GlyphImage again, ref;
    CHECK(fb->Glyph(g0, &again) && fa->Glyph(fa->GlyphIndex(0x4E00), &ref) && again.width == ref.width &&
          std::memcmp(again.coverage, ref.coverage, static_cast<size_t>(ref.width) * ref.height) == 0);
    std::printf("font cache: %d glyphs the same; kept %u (%u B), dropped %u; file blocks hit %u miss %u, %llu B read\n",
                same, unsigned(sb.glyphs_kept), unsigned(sb.glyph_bytes), unsigned(sb.glyph_evicted),
                unsigned(sb.block_hits), unsigned(sb.block_misses), (unsigned long long)sb.file_bytes);
}

// Stage E3: the text settings, the font catalog, the place in the book,
// anchors and the chapter number, the title page.
void TestTextSettings(const std::string& work) {
    const epub::TextSettings d;
    const epub::LayoutParams p = d.Params(684, 1216, true);
    const epub::LayoutParams e2;  // stage E2's fixed values
    CHECK(p.font_size == 34 && p.line_pitch_percent == 175 && p.ruby_percent == 50 && p.vertical);
    CHECK(p.margin_top == e2.margin_top && p.margin_right == e2.margin_right && p.margin_bottom == e2.margin_bottom &&
          p.margin_left == e2.margin_left && p.font_size == e2.font_size && p.ruby_percent == e2.ruby_percent);
    CHECK(d.RubyShown() && d.DarknessTable() == nullptr && d.family == "NotoSansJP");
    CHECK(!d.Params(684, 1216, false).vertical);
    epub::TextSettings s = d;
    s.Set(epub::TextField::Mode, 2);
    CHECK(!s.Params(684, 1216, true).vertical);
    s.Set(epub::TextField::Mode, 1);
    CHECK(s.Params(684, 1216, false).vertical);
    s.Set(epub::TextField::Size, 99);  // clamped
    CHECK(s.size == 7 && s.Params(684, 1216, true).font_size == 48);
    s.Set(epub::TextField::Ruby, 0);
    CHECK(!s.RubyShown());
    s.Set(epub::TextField::Ruby, 2);
    CHECK(s.Params(684, 1216, true).ruby_percent == 60);
    CHECK(epub::TextSettings::NeedsLayout(epub::TextField::Size) && epub::TextSettings::NeedsLayout(epub::TextField::Font) &&
          epub::TextSettings::NeedsLayout(epub::TextField::Ruby) &&
          !epub::TextSettings::NeedsLayout(epub::TextField::Darkness));
    for (uint8_t level = 1; level <= 2; ++level) {
        s.Set(epub::TextField::Darkness, level);
        const uint8_t* t = s.DarknessTable();
        bool rises = t != nullptr;
        for (int c = 1; t && c < 256; ++c) rises = rises && t[c] >= t[c - 1] && t[c] >= c;
        CHECK(rises && t[0] == 0 && t[255] == 255 && t[128] > 128 + 30 * level);
    }
    const std::string file = work + "/epub_settings.txt";
    s.family = "LINESeedJP_A_TTF";
    s.weight = 0;
    CHECK(s.Save(file));
    epub::TextSettings r;
    CHECK(r.Load(file) && r == s);
    {
        FILE* f = std::fopen(file.c_str(), "wb");
        std::fputs("size=200\nbogus\nmargin=x\nlineGap=1\n", f);
        std::fclose(f);
    }
    epub::TextSettings b;
    CHECK(b.Load(file) && b.size == 7 && b.line_gap == 1 && b.margin == 0 && b.family == "NotoSansJP");
    epub::TextSettings none;
    CHECK(!none.Load(work + "/no_such_settings.txt") && none == d);
    // A save cut between removing the file and renaming its ".tmp": the whole ".tmp" is read and moved into place.
    CHECK(s.Save(file));
    std::remove((file + ".tmp").c_str());
    CHECK(std::rename(file.c_str(), (file + ".tmp").c_str()) == 0);
    epub::TextSettings from_tmp;
    CHECK(from_tmp.Load(file) && from_tmp == s);
    const auto exists = [](const std::string& p) {
        FILE* f = std::fopen(p.c_str(), "rb");
        if (f) std::fclose(f);
        return f != nullptr;
    };
    CHECK(exists(file) && !exists(file + ".tmp"));
    {
        std::remove(file.c_str());
        FILE* f = std::fopen((file + ".tmp").c_str(), "wb");  // cut off while written
        std::fputs("size=3\nlineG", f);
        std::fclose(f);
    }
    epub::TextSettings cut;
    CHECK(!cut.Load(file) && cut == d);
    std::remove((file + ".tmp").c_str());
}

void TestFontCatalog() {
    const std::vector<std::string> names = {
        "NotoSansJP-Thin.ttf",       "NotoSansJP-Light.ttf",       "NotoSansJP-Regular.ttf",
        "NotoSansJP-Medium.ttf",     "NotoSansJP-Bold.ttf",        "NotoSansJP-ExtraBold.ttf",
        "NotoSerifJP-Regular.ttf",   "NotoSerifJP-SemiBold.ttf",   "LINESeedJP_A_TTF_Th.ttf",
        "LINESeedJP_A_TTF_Rg.ttf",   "LINESeedJP_A_TTF_Bd.ttf",    "LINESeedJP_A_TTF_Eb.ttf",
        "NotoSansJP-VariableFont_wght.ttf", "readme.txt", ".hidden.ttf", "MyFont.otf"};
    const std::vector<text_font::FontFamily> fams = text_font::GroupFonts(names);
    CHECK(fams.size() == 4);
    const text_font::FontFamily* sans = text_font::FindFamily(fams, "NotoSansJP");
    const text_font::FontFamily* serif = text_font::FindFamily(fams, "NotoSerifJP");
    const text_font::FontFamily* seed = text_font::FindFamily(fams, "LINESeedJP_A_TTF");
    const text_font::FontFamily* mine = text_font::FindFamily(fams, "MyFont");
    CHECK(sans && serif && seed && mine);
    if (!sans || !serif || !seed || !mine) return;
    CHECK(sans->label == "Noto Sans JP" && seed->label == "LINE Seed JP" && mine->label == "MyFont");
    CHECK(sans->Has(text_font::Weight::Thin) && sans->Has(text_font::Weight::ExtraBold) &&
          !sans->Has(text_font::Weight::Black));
    CHECK(seed->Has(text_font::Weight::Thin) && seed->Has(text_font::Weight::Regular) &&
          seed->Has(text_font::Weight::Bold) && seed->Has(text_font::Weight::ExtraBold));
    std::string reg, bold;
    text_font::PickFiles(*sans, 0, &reg, &bold);
    CHECK(reg == "NotoSansJP-Light.ttf" && bold == "NotoSansJP-Bold.ttf");
    text_font::PickFiles(*sans, 2, &reg, &bold);
    CHECK(reg == "NotoSansJP-Medium.ttf");
    text_font::PickFiles(*seed, 0, &reg, &bold);  // no Light: Regular
    CHECK(reg == "LINESeedJP_A_TTF_Rg.ttf" && bold == "LINESeedJP_A_TTF_Bd.ttf");
    text_font::PickFiles(*serif, 1, &reg, &bold);  // no Bold: SemiBold
    CHECK(reg == "NotoSerifJP-Regular.ttf" && bold == "NotoSerifJP-SemiBold.ttf");
    text_font::PickFiles(*mine, 1, &reg, &bold);
    CHECK(reg == "MyFont.otf" && bold.empty());
    CHECK(text_font::HasWeightSetting(*sans, 0) && !text_font::HasWeightSetting(*seed, 0) &&
          !text_font::HasWeightSetting(*seed, 2) && text_font::HasWeightSetting(*seed, 1));
}

void TestBookPosition() {
    epub::BookMap m;
    m.SetSizes({100, 0, 300, 600});  // 1001 bytes in all (the empty item counts 1)
    CHECK(m.Permille(0, 0, 1) == 0);
    CHECK(m.Permille(2, 0, 1) == 100 * 1000 / 1001 + 0 || m.Permille(2, 0, 1) == 101 * 1000 / 1001);
    CHECK(m.Permille(3, 1, 1) == 1000);
    CHECK(m.Permille(3, 1, 2) == (401 + 300) * 1000 / 1001);
    for (int pm = 0; pm <= 1000; pm += 37) {
        int spine = 0, within = 0;
        m.FromPermille(pm, &spine, &within);
        const int back = m.Permille(spine, within, 1000);
        CHECK(back <= pm && pm - back <= 2);  // integer steps
    }
    int spine = -1, within = -1;
    m.FromPermille(1000, &spine, &within);
    CHECK(spine == 3 && within == 1000);
    m.FromPermille(0, &spine, &within);
    CHECK(spine == 0 && within == 0);
    // Chapter numbers: entries (spine, char); before the first: none.
    const std::vector<epub::TocPoint> pts = {{1, 0}, {2, 0}, {2, 500}, {-1, 0}, {4, 0}, {5, epub::kTocUnknown}};
    CHECK(epub::TocIndexForPage(pts, 0, 0, 100) == -1);
    CHECK(epub::TocIndexForPage(pts, 1, 10, 200) == 0);
    CHECK(epub::TocIndexForPage(pts, 2, 300, 499) == 1);   // ends before 500
    CHECK(epub::TocIndexForPage(pts, 2, 300, 501) == 2);   // 500 inside the page: that entry's
    CHECK(epub::TocIndexForPage(pts, 2, 500, 700) == 2);   // starts at it
    CHECK(epub::TocIndexForPage(pts, 2, 500, 500) == 2);   // a page of no characters at it
    CHECK(epub::TocIndexForPage(pts, 3, 0, 10) == 2);
    CHECK(epub::TocIndexForPage(pts, 5, 0, 10) == 4);      // a fragment not reached yet: not this page's
    CHECK(epub::TocIndexForPage(pts, 9, 0, 0) == 5);       // a later item: any target in an earlier one counts
}

// The chapter of the page a table of contents entry jumps to (the page
// holding its target, PageForChar(), as the reader's Goto): that entry, from
// a partial layout (the anchors so far, at each page) and from the finished
// one alike. A made-up book: a cover before the first entry; an item with a
// full-page picture, then text with targets inside pages, two entries on one
// target and two targets on one page; an item per entry.
void TestTocChapters(const std::string& work) {
    const std::string path = work + "/toc_chapters.epub";
    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof(zip));
    CHECK(mz_zip_writer_init_file(&zip, path.c_str(), 0));
    auto add = [&](const std::string& name, const std::string& data) {
        return mz_zip_writer_add_mem(&zip, name.c_str(), data.data(), data.size(), MZ_NO_COMPRESSION) != 0;
    };
    const std::string kLine = "<p>\xE6\x9C\xAC\xE6\x96\x87\xE3\x81\xAE\xE8\xA1\x8C</p>\n";  // made up
    auto lines = [&](int n) {
        std::string t;
        for (int i = 0; i < n; ++i) t += kLine;
        return t;
    };
    const std::string container =
        "<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
        "<rootfiles><rootfile full-path=\"item/standard.opf\" media-type=\"application/oebps-package+xml\"/>"
        "</rootfiles></container>\n";
    const std::string opf =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">\n"
        "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>t</dc:title>"
        "<dc:identifier id=\"id\">x</dc:identifier></metadata>\n<manifest>\n"
        "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"
        "<item id=\"pic\" href=\"pic.png\" media-type=\"image/png\"/>\n"
        "<item id=\"c0\" href=\"cover.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"c1\" href=\"one.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"c2\" href=\"two.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"c3\" href=\"three.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "</manifest>\n<spine><itemref idref=\"c0\"/><itemref idref=\"c1\"/><itemref idref=\"c2\"/>"
        "<itemref idref=\"c3\"/></spine>\n</package>\n";
    // Entries: 0 two.xhtml (its start), 1 #a, 2 #a again, 3 #b, 4 #c (on #b's page), 5 #d, 6 three.xhtml.
    // cover.xhtml and one.xhtml come before entry 0's item.
    const std::string nav =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<html xmlns=\"http://www.w3.org/1999/xhtml\" "
        "xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>n</title></head><body>"
        "<nav epub:type=\"toc\"><ol><li><a href=\"two.xhtml\">0</a></li><li><a href=\"two.xhtml#a\">1</a></li>"
        "<li><a href=\"two.xhtml#a\">2</a></li><li><a href=\"two.xhtml#b\">3</a></li>"
        "<li><a href=\"two.xhtml#c\">4</a></li><li><a href=\"two.xhtml#d\">5</a></li>"
        "<li><a href=\"three.xhtml\">6</a></li></ol></nav></body></html>\n";
    const std::string two = fixture::Xhtml(("<div><img src=\"pic.png\" alt=\"\"/></div>" + lines(2) +
                                            "<h2 id=\"a\">A</h2>" + lines(30) + "<p id=\"b\">B</p>" +
                                            "<p id=\"c\">C</p>" + lines(30) + "<h2 id=\"d\">D</h2>" + lines(5))
                                               .c_str());
    const std::vector<uint8_t> png = fixture::PicturePng();
    CHECK(add("mimetype", "application/epub+zip") && add("META-INF/container.xml", container) &&
          add("item/standard.opf", opf) && add("item/nav.xhtml", nav) &&
          add("item/cover.xhtml", fixture::Xhtml(lines(3).c_str())) && add("item/one.xhtml", fixture::Xhtml(lines(3).c_str())) &&
          add("item/two.xhtml", two) && add("item/three.xhtml", fixture::Xhtml(lines(40).c_str())) &&
          mz_zip_writer_add_mem(&zip, "item/pic.png", png.data(), png.size(), MZ_NO_COMPRESSION));
    CHECK(mz_zip_writer_finalize_archive(&zip));
    mz_zip_writer_end(&zip);
    epub::Book book;
    if (!book.Open(path) || book.Toc().size() != 7 || book.Spine().size() != 4) {
        CHECK(false);
        return;
    }
    const std::vector<epub::TocEntry>& toc = book.Toc();
    std::vector<epub::TocPoint> points = epub::TocPoints(toc);
    CHECK(points[0].chr == 0 && points[1].chr == epub::kTocUnknown && points[6].chr == 0);
    FakeFonts fonts;
    epub::LayoutParams lp;
    lp.font_size = 60;
    epub::StyleCache styles(book);
    std::vector<std::vector<epub::Page>> all(book.Spine().size());
    // The chapter of every page as each page comes (a partial layout).
    std::vector<std::vector<int>> partial(book.Spine().size());
    for (int s = 0; s < static_cast<int>(book.Spine().size()); ++s) {
        std::vector<std::pair<std::string, int>> anchors;
        epub::ChapterStats st;
        st.anchors = &anchors;
        std::string err;
        CHECK(epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[s], s, &all[s], &st, &err,
                                  [&](const std::vector<epub::Page>& pages) {
                                      std::vector<epub::TocPoint> pts = points;
                                      epub::UpdateTocPoints(&pts, toc, s, anchors, false);
                                      const epub::Page& pg = pages.back();
                                      partial[s].push_back(
                                          epub::TocIndexForPage(pts, s, pg.first_char, pg.EndChar()));
                                      return true;
                                  }));
        epub::UpdateTocPoints(&points, toc, s, anchors, true);
        CHECK(!all[s].empty());
    }
    // The finished layout: the same chapters as while it went on.
    auto chapter = [&](int s, int p) {
        return epub::TocIndexForPage(points, s, all[s][p].first_char, all[s][p].EndChar());
    };
    for (int s = 0; s < static_cast<int>(all.size()); ++s) {
        CHECK(partial[s].size() == all[s].size());
        for (size_t p = 0; p < all[s].size() && p < partial[s].size(); ++p) CHECK(partial[s][p] == chapter(s, int(p)));
    }
    // Before the first entry: none.
    for (size_t p = 0; p < all[0].size(); ++p) CHECK(chapter(0, int(p)) == -1);
    for (size_t p = 0; p < all[1].size(); ++p) CHECK(chapter(1, int(p)) == -1);
    // two.xhtml: page 0 the picture (no characters), entry 0's.
    CHECK(!all[2][0].image.empty() && all[2][0].EndChar() == all[2][0].first_char);
    CHECK(chapter(2, 0) == 0);
    // Each entry's jump page (PageForTarget(), as the reader's table of contents
    // jump): that entry (#a twice: the last of the two; #b and #c on one page: #c).
    // Entry 0 (the item's start) shows the picture, not the page after it.
    CHECK(epub::PageForTarget(all[2], 0) == 0 && epub::PageForChar(all[2], 0) == 1);
    const int want[] = {0, 2, 2, 4, 4, 5, 6};
    bool inside = false;  // some target inside its page, not at its start (the case reported)
    for (int i = 0; i < 7; ++i) {
        const int s = toc[i].spine_index;
        const int chr = points[i].chr;
        CHECK(chr != epub::kTocUnknown);
        const int p = epub::PageForTarget(all[s], chr);
        inside = inside || all[s][p].first_char < chr;
        if (chapter(s, p) != want[i]) {
            std::printf("entry %d: spine %d chr %d page %d [%d, %d) chapter %d\n", i, s, chr, p, all[s][p].first_char,
                        all[s][p].EndChar(), chapter(s, p));
            for (size_t q = 0; q < all[s].size(); ++q)
                std::printf("  page %d: [%d, %d)%s\n", int(q), all[s][q].first_char, all[s][q].EndChar(),
                            all[s][q].image.empty() ? "" : " picture");
        }
        CHECK(chapter(s, p) == want[i]);
        if (p > 0) CHECK(chapter(s, p - 1) < want[i]);  // the page before: an earlier entry
    }
    CHECK(inside);
    // Turning forward into three.xhtml: its first page is entry 6 at once.
    CHECK(chapter(3, 0) == 6);
    CHECK(chapter(2, static_cast<int>(all[2].size()) - 1) == 5);
}

void TestAnchorsAndTitle(const std::string& path) {
    epub::Book book;
    if (!book.Open(path)) {
        CHECK(false);
        return;
    }
    FakeFonts fonts;
    epub::LayoutParams lp;
    lp.font_size = 30;
    epub::StyleCache styles(book);
    std::vector<epub::Page> pages;
    std::vector<std::pair<std::string, int>> anchors;
    epub::ChapterStats st;
    st.anchors = &anchors;
    std::string err;
    CHECK(epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[1], 1, &pages, &st, &err));
    CHECK(anchors.size() == 1 && anchors[0].first == "h" && anchors[0].second == 0);
    CHECK(!st.title_page);
    CHECK(book.Toc().size() == 3 && book.Toc()[1].fragment == "h" && book.Toc()[1].spine_index == 1);
    // The title page: one page, centred, no block margins.
    std::vector<epub::Page> tp;
    epub::ChapterStats ts;
    CHECK(epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[4], 4, &tp, &ts, &err));
    CHECK(ts.title_page && tp.size() == 1);
    if (tp.size() == 1 && !tp[0].lines.empty()) {
        const epub::Line& first = tp[0].lines.front();
        const epub::Line& last = tp[0].lines.back();
        const int used = last.block_pos + last.thickness - first.block_pos;
        const int before = first.block_pos, after = lp.BlockLength() - (last.block_pos + last.thickness);
        CHECK(before > 0 && std::abs(before - after) <= 1 && used < lp.BlockLength());
        bool no_inset = true;
        for (const epub::Line& l : tp[0].lines) no_inset = no_inset && l.inline_start == 0;
        CHECK(no_inset);
    }
}


// ---- docs/epub-ja.md ----------------------------------------

// The words of a chapter of the fixture, laid out (vertical unless `horizontal`).
struct Laid {
    std::vector<epub::Page> pages;
    epub::ChapterStats st;
    epub::LayoutParams lp;
};

Laid LayOut(const std::string& path, int spine, bool horizontal = false, int font_size = 30) {
    Laid out;
    epub::Book book;
    if (!book.Open(path)) {
        CHECK(false);
        return out;
    }
    FakeFonts fonts;
    out.lp.vertical = !horizontal;
    out.lp.font_size = font_size;
    epub::StyleCache styles(book);
    std::string err;
    CHECK(epub::LayoutChapter(book, styles, fonts, out.lp, book.Spine()[spine], spine, &out.pages, &out.st, &err));
    return out;
}

int CountedChars(const std::vector<epub::Page>& pages) {
    int n = 0;
    for (const epub::Page& pg : pages)
        for (const epub::PlacedWord& w : pg.words) n += pg.Chars(w);
    return n;
}

// The panel position of word `wi` of line `li` (vertical): the em box's left and top.
void VerticalBox(const epub::LayoutParams& p, const epub::Page& pg, const epub::Line& l, int wi, int* x, int* y) {
    const int col_left = p.page_width - p.margin_right - l.block_pos - l.thickness;
    *x = col_left + (l.thickness - l.em) / 2;
    *y = p.margin_top + l.inline_start + pg.Words(l)[wi].pos;
}

// 1. Emphasis marks; 2. super- and subscripts.
void TestMarksAndScripts(const std::string& path) {
    epub::CssStyle st = epub::CssSheet::ParseDeclarations("-epub-text-emphasis-style: filled sesame");
    CHECK(st.Has(epub::CssStyle::kEmphasis) && st.emphasis == epub::CssEmphasis::Sesame);
    CHECK(epub::CssSheet::ParseDeclarations("text-emphasis: open circle").emphasis == epub::CssEmphasis::Dot);
    CHECK(epub::CssSheet::ParseDeclarations("text-emphasis-style: '*'").emphasis == epub::CssEmphasis::Dot);
    CHECK(!epub::CssSheet::ParseDeclarations("text-emphasis: red").Has(epub::CssStyle::kEmphasis));
    CHECK(epub::CssSheet::ParseDeclarations("text-emphasis: none").emphasis == epub::CssEmphasis::None);
    CHECK(epub::CssSheet::ParseDeclarations("vertical-align: super").script == epub::CssScript::Super);
    CHECK(epub::CssSheet::ParseDeclarations("vertical-align: sub").script == epub::CssScript::Sub);
    CHECK(epub::CssSheet::ParseDeclarations("vertical-align: bottom").script == epub::CssScript::Normal);

    Laid v = LayOut(path, 5);
    CHECK(v.pages.size() == 1);
    if (v.pages.size() != 1) return;
    const epub::Page& pg = v.pages[0];
    int sesame = 0, dot = 0, super_n = 0, sub_n = 0, small_size = 0;
    for (const epub::PlacedWord& w : pg.words) {
        const int n = epub::Utf8Count(pg.Text(w));
        if (w.Emphasis() == epub::Emphasis::Sesame) sesame += n;
        if (w.Emphasis() == epub::Emphasis::Dot) dot += n;
        if (w.Script() == epub::Script::Super) ++super_n;
        if (w.Script() == epub::Script::Sub) ++sub_n;
        if (w.Script() != epub::Script::Normal) small_size += w.size == 18;  // 60 % of 30
    }
    CHECK(sesame == 5 + 3);  // 大切な話、 心から
    CHECK(dot == 5);         // よく聞いて
    CHECK(super_n == 3 && sub_n == 1 && small_size == 4);  // 1 ※ 印 / 2
    CHECK(CountedChars(v.pages) == v.st.chars);  // the scripts count as the text they are (as before)
    // The flags fit the 8-byte word.
    CHECK(sizeof(epub::PlacedWord) == 8);

    FakeFonts fonts;
    std::vector<uint8_t> native(1216 / 2 * 684);
    epub::Frame frame(native.data(), 1216, 684);
    frame.Fill(15);
    epub::DrawOptions opt;
    epub::DrawStats ds;
    epub::DrawPage(pg, v.lp, fonts, frame, opt, &ds);
    // Marks: 大切な話 (not 、), よく聞いて, から (心 has ruby).
    CHECK(ds.emphasis_marks == 4 + 5 + 2);
    CHECK(ds.script_words == 4);
    // The first marked character: ink at the mark's centre, right of the column.
    bool found = false;
    for (const epub::Line& l : pg.lines) {
        const epub::PlacedWord* w = pg.Words(l);
        for (int i = 0; i < l.word_count && !found; ++i) {
            if (w[i].Emphasis() != epub::Emphasis::Sesame) continue;
            int x = 0, y = 0;
            VerticalBox(v.lp, pg, l, i, &x, &y);
            const int cx = x + l.em + 1 + v.lp.RubySize(l.em) / 2, cy = y + l.em / 2;
            CHECK(frame.GetPixel(cx, cy) < 15);
            found = true;
        }
    }
    CHECK(found);
    epub::DrawOptions no_ruby;
    no_ruby.ruby = false;
    epub::DrawStats ds2;
    frame.Fill(15);
    epub::DrawPage(pg, v.lp, fonts, frame, no_ruby, &ds2);
    CHECK(ds2.emphasis_marks == 4 + 5 + 3);  // 心 too: no ruby is drawn
    // 心(こころ)から with marks: the ruby does not overhang か (its mark is there); 心 is spaced instead.
    for (int horizontal = 0; horizontal < 2; ++horizontal) {
        Laid m = LayOut(path, 5, horizontal != 0, 34);
        bool seen = false;
        for (const epub::Page& p : m.pages) {
            for (const epub::Line& l : p.lines) {
                const epub::PlacedWord* w = p.Words(l);
                for (int i = 0; i + 1 < l.word_count; ++i) {
                    if (p.Text(w[i]) != "\xE5\xBF\x83" || p.Text(w[i + 1]) != "\xE3\x81\x8B") continue;  // 心 か
                    const epub::PlacedRuby* r = p.Rubies(l);
                    for (int k = 0; k < l.ruby_count; ++k) {
                        if (r[k].pos > w[i].pos || r[k].pos + r[k].size <= w[i].pos) continue;  // not 心's
                        CHECK(r[k].pos + r[k].size <= w[i + 1].pos);
                        CHECK(r[k].size > w[i].size);  // longer than 心: the base was spaced
                        seen = true;
                    }
                }
            }
        }
        CHECK(seen);
    }
    // A superscript sits to the right of the column, a subscript to the left.
    for (const epub::Line& l : pg.lines) {
        const epub::PlacedWord* w = pg.Words(l);
        for (int i = 0; i < l.word_count; ++i) {
            if (w[i].Script() == epub::Script::Normal || w[i].Behavior() != epub::vertical::Behavior::Upright) continue;
            int x = 0, y = 0;
            VerticalBox(v.lp, pg, l, i, &x, &y);
            // FakeFont: a glyph is the left half of its em box, the top half.
            frame.Fill(15);
            epub::DrawPage(pg, v.lp, fonts, frame, no_ruby, nullptr);
            int left = 0, right = 0;
            for (int yy = y; yy < y + w[i].size; ++yy) {
                for (int xx = x; xx < x + l.em / 3; ++xx) left += frame.GetPixel(xx, yy) < 15;
                for (int xx = x + l.em - 18; xx < x + l.em - 9; ++xx) right += frame.GetPixel(xx, yy) < 15;
            }
            if (w[i].Script() == epub::Script::Super) CHECK(right > 0 && left == 0);
            break;
        }
    }

    // Horizontal: the same marks, over the line.
    Laid h = LayOut(path, 5, true);
    if (!h.pages.empty()) {
        epub::DrawStats hs;
        frame.Fill(15);
        epub::DrawPage(h.pages[0], h.lp, fonts, frame, opt, &hs);
        CHECK(hs.emphasis_marks == 4 + 5 + 2 && hs.script_words == 4);
    }
}


// A paragraph of single characters (code points), laid out on `length` px.
std::vector<epub::LineOut> LayOutChars(const std::vector<uint32_t>& cps, const epub::LayoutParams& lp, int length,
                                       epub::Paragraph* para) {
    FakeFonts fonts;
    para->format.em = lp.font_size;
    para->format.align = epub::CssAlign::Justify;
    for (uint32_t cp : cps) {
        epub::Paragraph::Word w;
        w.text = U(cp);
        para->Add(w);
    }
    std::vector<epub::LineOut> lines;
    para->Layout(fonts, lp, length, [&](epub::LineOut&& l) { lines.push_back(std::move(l)); });
    return lines;
}

// 3. Hanging punctuation.
void TestHanging() {
    epub::LayoutParams lp;
    lp.vertical = true;
    lp.font_size = 20;  // 10 em to a 200 px column
    std::vector<uint32_t> ten(10, 0x3042);  // あ x 10
    auto with = [&](std::vector<uint32_t> tail) {
        std::vector<uint32_t> v = ten;
        v.insert(v.end(), tail.begin(), tail.end());
        return v;
    };
    {
        // 。 after a full column: hangs (room 64 - 44 = 20 px >= half an em).
        epub::Paragraph para;
        const auto L = LayOutChars(with({0x3002, 0x3044, 0x3044}), lp, 200, &para);
        CHECK(L.size() == 2 && L[0].words.size() == 11 && L[0].hangs);
        if (L.size() == 2 && L[0].words.size() == 11) {
            CHECK(L[0].words[10].text == U(0x3002) && L[0].words[10].pos == 200);
            CHECK(L[0].words[9].pos + L[0].words[9].size == 200);  // the rest as long as the column
            CHECK(L[1].words.size() == 2 && !L[1].hangs);
        }
    }
    {
        // A narrow bottom margin (狭い, 40 px): no room under the status bar -> pushed out as before.
        epub::LayoutParams narrow = lp;
        narrow.margin_bottom = 40;
        epub::Paragraph para;
        const auto L = LayOutChars(with({0x3002, 0x3044}), narrow, 200, &para);
        CHECK(L.size() == 2 && L[0].words.size() == 9 && !L[0].hangs);
    }
    {
        // 。」: the 」 cannot start the next line -> no hanging, kinsoku as before.
        epub::Paragraph para;
        const auto L = LayOutChars(with({0x3002, 0x300D, 0x3044}), lp, 200, &para);
        CHECK(!L.empty() && !L[0].hangs && L[0].words.size() == 9);
    }
    {
        // 「 is not hung; ， and ． are.
        epub::Paragraph para;
        const auto L = LayOutChars(with({0xFF0C, 0x3044}), lp, 200, &para);
        CHECK(!L.empty() && L[0].hangs && L[0].words.size() == 11);
    }
    {
        // The last line of the paragraph hangs too and is set to the column's length.
        epub::Paragraph para;
        std::vector<uint32_t> v = {0x3042, 0x3042, 0x3042, 0x3042, 0x3042, 0x3042, 0x3042, 0x3042, 0x3042, 0x3042};
        v.push_back(0x3002);
        const auto L = LayOutChars(v, lp, 200, &para);
        CHECK(L.size() == 1 && L[0].hangs && L[0].words.size() == 11);
    }
    {
        // Horizontal: room is the right margin (48 px).
        epub::LayoutParams h = lp;
        h.vertical = false;
        epub::Paragraph para;
        const auto L = LayOutChars(with({0x3001, 0x3044}), h, 200, &para);
        CHECK(!L.empty() && L[0].hangs && L[0].words.size() == 11);
    }
    // The settings: which sizes hang at which margins (a column; LayoutParams::HangRoom()).
    epub::TextSettings ts;
    int hang_normal = 0, hang_wide = 0, hang_narrow = 0;
    for (uint8_t size = 0; size < 8; ++size) {
        ts.Set(epub::TextField::Size, size);
        for (uint8_t m = 0; m < 3; ++m) {
            ts.Set(epub::TextField::Margin, m);
            const epub::LayoutParams p = ts.Params(684, 1216, true);
            const bool hangs = (p.font_size + 1) / 2 <= p.HangRoom();
            (m == 0 ? hang_narrow : m == 1 ? hang_normal : hang_wide) += hangs;
        }
    }
    std::printf("hanging (column): 狭い %d, 普通 %d, 広い %d of 8 sizes\n", hang_narrow, hang_normal, hang_wide);
    CHECK(hang_narrow == 0 && hang_normal == 6 && hang_wide == 8);  // 普通: up to 40 px
}

// 4. Long ruby.
void TestLongRuby() {
    epub::LayoutParams lp;
    lp.vertical = true;
    lp.font_size = 20;  // ruby 10 px a character
    const std::string yuzuriha = U(0x3086) + U(0x305A) + U(0x308A) + U(0x306F);  // 4 ruby characters: 40 px
    auto one = [&](std::vector<uint32_t> cps, size_t base, const std::string& ruby, int length = 400) {
        epub::Paragraph para;
        for (uint32_t cp : cps) {
            epub::Paragraph::Word w;
            w.text = U(cp);
            para.Add(w);
        }
        para.AddRuby(base, base + 1, ruby);
        FakeFonts fonts;
        para.format.em = 20;
        para.format.align = epub::CssAlign::Start;
        std::vector<epub::LineOut> lines;
        para.Layout(fonts, lp, length, [&](epub::LineOut&& l) { lines.push_back(std::move(l)); });
        return lines;
    };
    {
        // の譲の: overhangs both kana by a ruby character, no spacing.
        const auto L = one({0x306E, 0x8B72, 0x306E}, 1, yuzuriha);
        CHECK(L.size() == 1 && L[0].words.size() == 3 && L[0].rubies.size() == 1);
        if (!L.empty() && L[0].words.size() == 3 && L[0].rubies.size() == 1) {
            CHECK(L[0].words[1].pos == 20 && L[0].words[2].pos == 40);
            CHECK(L[0].rubies[0].pos == 10 && L[0].rubies[0].size == 40);
        }
    }
    {
        // 漢譲漢: no overhang onto kanji -> the base is spaced 10 px each side.
        const auto L = one({0x6F22, 0x8B72, 0x6F22}, 1, yuzuriha);
        if (!L.empty() && L[0].words.size() == 3 && L[0].rubies.size() == 1) {
            CHECK(L[0].words[1].pos == 30 && L[0].words[2].pos == 60);
            CHECK(L[0].rubies[0].pos == 20 && L[0].rubies[0].size == 40);
        } else {
            CHECK(false);
        }
    }
    {
        // の譲漢: 10 px over the kana before, 10 px of spacing (5 + 5); the ruby ends with the spaced base.
        const auto L = one({0x306E, 0x8B72, 0x6F22}, 1, yuzuriha);
        if (!L.empty() && L[0].words.size() == 3 && L[0].rubies.size() == 1) {
            CHECK(L[0].words[1].pos == 25 && L[0].words[2].pos == 50);
            CHECK(L[0].rubies[0].pos == 15 - 5 && L[0].rubies[0].size == 40);
            CHECK(L[0].rubies[0].pos + L[0].rubies[0].size == 50);
        } else {
            CHECK(false);
        }
    }
    {
        // A short ruby: as before (its base's box).
        const auto L = one({0x306E, 0x8B72, 0x306E}, 1, U(0x3086));
        CHECK(!L.empty() && L[0].rubies.size() == 1 && L[0].rubies[0].pos == 20 && L[0].rubies[0].size == 20);
    }
    {
        // The group at a column's start: the kana before is on the column before -> spaced at the start instead.
        std::vector<uint32_t> v(10, 0x3042);
        v.push_back(0x8B72);
        v.push_back(0x306E);
        epub::Paragraph para;
        for (uint32_t cp : v) {
            epub::Paragraph::Word w;
            w.text = U(cp);
            para.Add(w);
        }
        para.AddRuby(10, 11, yuzuriha);
        FakeFonts fonts;
        para.format.em = 20;
        para.format.align = epub::CssAlign::Justify;
        std::vector<epub::LineOut> L;
        para.Layout(fonts, lp, 200, [&](epub::LineOut&& l) { L.push_back(std::move(l)); });
        CHECK(L.size() == 2);
        if (L.size() == 2 && !L[1].words.empty() && L[1].rubies.size() == 1) {
            CHECK(L[1].words[0].text == U(0x8B72) && L[1].words[0].pos == 10);  // 10 px spacing at the start
            CHECK(L[1].rubies[0].pos == 0 && L[1].rubies[0].size == 40);        // not out of the column
        }
    }
    {
        // 杠(ゆずりは)葉(ば)が: the neighbour 葉 has ruby -> no overhang that side.
        epub::Paragraph para;
        for (uint32_t cp : {0x6760u, 0x8449u, 0x304Cu}) {
            epub::Paragraph::Word w;
            w.text = U(cp);
            para.Add(w);
        }
        para.AddRuby(0, 1, yuzuriha);
        para.AddRuby(1, 2, U(0x3070));
        FakeFonts fonts;
        para.format.em = 20;
        para.format.align = epub::CssAlign::Start;
        std::vector<epub::LineOut> L;
        para.Layout(fonts, lp, 400, [&](epub::LineOut&& l) { L.push_back(std::move(l)); });
        if (L.size() == 1 && L[0].rubies.size() == 2) {
            CHECK(L[0].words[0].pos == 10 && L[0].words[1].pos == 40);
            CHECK(L[0].rubies[0].pos == 0 && L[0].rubies[0].size == 40);
            CHECK(L[0].rubies[1].pos + L[0].rubies[1].size <= 60);  // ば stays over 葉
            CHECK(L[0].rubies[0].pos + L[0].rubies[0].size <= L[0].rubies[1].pos + 5);  // no overlap
        } else {
            CHECK(false);
        }
    }
    {
        // Ruby not shown (ruby_percent 0): no spacing.
        epub::LayoutParams off = lp;
        off.ruby_percent = 0;
        epub::Paragraph para;
        for (uint32_t cp : {0x6F22u, 0x8B72u, 0x6F22u}) {
            epub::Paragraph::Word w;
            w.text = U(cp);
            para.Add(w);
        }
        para.AddRuby(1, 2, yuzuriha);
        FakeFonts fonts;
        para.format.em = 20;
        para.format.align = epub::CssAlign::Start;
        std::vector<epub::LineOut> L;
        para.Layout(fonts, off, 400, [&](epub::LineOut&& l) { L.push_back(std::move(l)); });
        CHECK(L.size() == 1 && L[0].words.size() == 3 && L[0].words[1].pos == 20);
    }
    // The setting: なし lays out without ruby spacing; 小 50 %, 大 60 %.
    epub::TextSettings ts;
    ts.Set(epub::TextField::Ruby, 0);
    CHECK(ts.Params(684, 1216, true).ruby_percent == 0);
    ts.Set(epub::TextField::Ruby, 1);
    CHECK(ts.Params(684, 1216, true).ruby_percent == 50);
}


// 5. Small pictures in the text; 6. tables.
void TestInlineImagesAndTables(const std::string& path) {
    Laid v = LayOut(path, 6);
    CHECK(v.st.inline_images == 5 && v.st.images == 1 && v.st.tables == 1);
    CHECK(v.pages.size() >= 3);  // text, the large picture's page, text
    if (v.pages.size() < 3) return;
    const epub::Page& pg = v.pages[0];
    int images = 0, counting = 0, text_chars = 0, sized = 0;
    for (const epub::PlacedWord& w : pg.words) {
        if (w.Image()) {
            ++images;
            counting += w.ImageChars();
            sized += w.size == 30;
            CHECK(w.Behavior() == epub::vertical::Behavior::Upright);
        } else {
            text_chars += epub::Utf8Count(pg.Text(w));
        }
    }
    CHECK(images == 5 && sized == 5);
    CHECK(counting == 3);  // the three gaiji (one of them missing) count one each, the small images none
    bool picture_page = false;
    for (const epub::Page& p : v.pages) picture_page = picture_page || p.image == "item/image/pic.png";
    CHECK(picture_page);
    CHECK(CountedChars(v.pages) == v.st.chars);
    CHECK(pg.Chars(pg.words[0]) == 1);  // the ideographic space

    // Drawn: each picture decoded once for the page; the missing one is the geta mark.
    FakeFonts fonts;
    std::vector<uint8_t> native(1216 / 2 * 684);
    epub::Frame frame(native.data(), 1216, 684);
    frame.Fill(15);
    epub::DrawOptions opt;
    int calls = 0;
    opt.small_image = [&calls](const std::string& p, int size, std::vector<uint8_t>* ink) {
        ++calls;
        if (p != "item/image/g1.png") return false;
        ink->assign(static_cast<size_t>(size) * size, 0);
        for (int y = 0; y < size; ++y) (*ink)[static_cast<size_t>(y) * size + size / 2] = 255;  // a line down the middle
        return true;
    };
    epub::DrawStats ds;
    epub::DrawPage(pg, v.lp, fonts, frame, opt, &ds);
    CHECK(calls == 2 && ds.images_decoded == 2);
    CHECK(ds.inline_images == 5);
    bool checked = false;
    for (const epub::Line& l : pg.lines) {
        const epub::PlacedWord* w = pg.Words(l);
        for (int i = 0; i < l.word_count && !checked; ++i) {
            if (!w[i].Image()) continue;
            int x = 0, y = 0;
            VerticalBox(v.lp, pg, l, i, &x, &y);
            CHECK(frame.GetPixel(x + l.em / 2, y + l.em / 2) == 0);  // the picture's ink
            CHECK(frame.GetPixel(x + 2, y + l.em / 2) == 15);
            checked = true;
        }
    }
    CHECK(checked);
    epub::DrawStats none;
    frame.Fill(15);
    epub::DrawPage(pg, v.lp, fonts, frame, epub::DrawOptions(), &none);  // no decoder: all geta marks
    CHECK(none.images_decoded == 0 && none.inline_images == 5);

    // The table: a row a paragraph, its cells an em apart, a line's space around it.
    const epub::Page& tp = v.pages.back();
    const std::vector<TestLine> L = Expand(tp);
    int head = -1, row = -1;
    for (size_t k = 0; k < L.size(); ++k) {
        if (!L[k].words.empty() && L[k].words[0].text == "\xE5\x90\x8D") head = static_cast<int>(k);  // 名
        if (!L[k].words.empty() && L[k].words[0].text == "\xE3\x82\x8A") row = static_cast<int>(k);   // り
    }
    CHECK(head >= 0 && row == head + 1);
    if (head >= 0 && row == head + 1) {
        const TestLine& h = L[head];
        CHECK(h.words.size() == 3 && h.words[0].bold && h.words[2].bold);  // th: bold
        if (h.words.size() == 3) CHECK(h.words[2].pos == h.words[1].pos + h.words[1].size + 30);
        const TestLine& r = L[row];
        CHECK(r.words.size() == 4 && !r.words[0].bold);
        if (r.words.size() == 4) CHECK(r.words[3].pos == r.words[2].pos + r.words[2].size + 30);
        const int pitch = v.lp.Pitch(30);
        if (head > 0) CHECK(h.block_pos >= L[head - 1].block_pos + L[head - 1].thickness + pitch);
        if (row + 1 < static_cast<int>(L.size())) CHECK(L[row + 1].block_pos >= r.block_pos + r.thickness + pitch);
    }
    // Horizontal too.
    Laid hz = LayOut(path, 6, true);
    CHECK(hz.st.inline_images == 5 && hz.st.chars == v.st.chars);
    // SVG <image> and a large <img> stay pages; an <img> with no size given too (pic.xhtml).
    Laid pic = LayOut(path, 3);
    CHECK(pic.st.images == 1 && pic.st.inline_images == 0);
}

// Every chapter of the fixture, both ways, a few sizes: words inside their
// line (the hanging character just past it), ruby boxes apart.
void TestLineInvariants(const std::string& path) {
    for (int spine = 0; spine < 8; ++spine) {
        for (int horizontal = 0; horizontal < 2; ++horizontal) {
            for (int size : {24, 34, 48}) {
                Laid v = LayOut(path, spine, horizontal != 0, size);
                const int length = v.lp.InlineLength();
                for (const epub::Page& pg : v.pages) {
                    for (const epub::Line& l : pg.lines) {
                        const epub::PlacedWord* w = pg.Words(l);
                        for (int i = 0; i < l.word_count; ++i) {
                            const int end = l.inline_start + w[i].pos + w[i].size;
                            const bool last = i + 1 == l.word_count;
                            if (!(end <= length || (last && end <= length + w[i].size))) {
                                std::printf("  spine %d %s %d: word past the line (%d > %d)\n", spine,
                                            horizontal ? "h" : "v", size, end, length);
                                CHECK(false);
                            }
                            if (i > 0) CHECK(w[i].pos >= w[i - 1].pos + w[i - 1].size);
                        }
                        const epub::PlacedRuby* r = pg.Rubies(l);
                        for (int i = 1; i < l.ruby_count; ++i) CHECK(r[i].pos >= r[i - 1].pos + r[i - 1].size);
                        // A ruby box and a word with emphasis marks: apart, or one over the
                        // other whole (the word is the ruby's base); never a ruby overhanging
                        // part of a marked word.
                        for (int k = 0; k < l.ruby_count; ++k) {
                            for (int i = 0; i < l.word_count; ++i) {
                                if (w[i].Emphasis() == epub::Emphasis::None) continue;
                                const int from = std::max<int>(r[k].pos, w[i].pos);
                                const int to = std::min<int>(r[k].pos + r[k].size, w[i].pos + w[i].size);
                                const int overlap = to - from;
                                if (overlap > 0 && overlap < std::min<int>(r[k].size, w[i].size)) {
                                    std::printf("  spine %d %s %d: ruby over part of a marked word\n", spine,
                                                horizontal ? "h" : "v", size);
                                    CHECK(false);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

// "Stopped" told by its value, not by the error text: a chapter named "stopped" that is not well-formed XML is
// not stopped; one the page callback stopped is.
void TestStoppedFlag(const std::string& work) {
    const std::string path = work + "/stopped.epub";
    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof(zip));
    CHECK(mz_zip_writer_init_file(&zip, path.c_str(), 0));
    auto add = [&](const char* name, const std::string& data) {
        return mz_zip_writer_add_mem(&zip, name, data.data(), data.size(), MZ_NO_COMPRESSION) != 0;
    };
    const std::string container =
        "<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
        "<rootfiles><rootfile full-path=\"item/standard.opf\" media-type=\"application/oebps-package+xml\"/>"
        "</rootfiles></container>\n";
    const std::string opf =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">\n"
        "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>t</dc:title>"
        "<dc:identifier id=\"id\">x</dc:identifier></metadata>\n<manifest>\n"
        "<item id=\"a\" href=\"stopped/stopped.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"b\" href=\"stopped/long.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "</manifest>\n<spine><itemref idref=\"a\"/><itemref idref=\"b\"/></spine>\n</package>\n";
    std::string many;
    for (int i = 0; i < 200; ++i) many += "<p>\xE6\x9C\xAC\xE6\x96\x87\xE3\x81\xAE\xE8\xA1\x8C</p>\n";  // made up
    CHECK(add("mimetype", "application/epub+zip") && add("META-INF/container.xml", container) &&
          add("item/standard.opf", opf) &&
          add("item/stopped/stopped.xhtml", fixture::Xhtml("<p>broken</div>")) &&
          add("item/stopped/long.xhtml", fixture::Xhtml(many.c_str())));
    CHECK(mz_zip_writer_finalize_archive(&zip));
    mz_zip_writer_end(&zip);
    epub::Book book;
    if (!book.Open(path)) {
        CHECK(false);
        return;
    }
    CHECK(book.Spine().size() == 2);
    if (book.Spine().size() != 2) return;
    FakeFonts fonts;
    epub::LayoutParams lp;
    lp.font_size = 60;
    epub::StyleCache styles(book);
    std::vector<epub::Page> pages;
    epub::ChapterStats st;
    std::string err;
    CHECK(!epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[0], 0, &pages, &st, &err));
    CHECK(!st.stopped && err.find("stopped") != std::string::npos);  // the path has it; not stopped
    pages.clear();
    epub::ChapterStats st2;
    CHECK(!epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[1], 1, &pages, &st2, &err,
                               [](const std::vector<epub::Page>&) { return false; }));
    CHECK(st2.stopped && pages.size() == 1);
    pages.clear();
    epub::ChapterStats st3;
    CHECK(epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[1], 1, &pages, &st3, &err));
    CHECK(!st3.stopped && pages.size() > 1);
}

// Books with nothing to show: content documents of encrypted (garbage) bytes,
// with and without a META-INF/encryption.xml that says so; a book whose
// encryption.xml only obfuscates a font, and one whose first chapters are
// unreadable, still have pages. The reader opens a book only when some
// chapter gives a page (docs/epub-ja.md 7.2); the copy protection message
// comes from Book::ContentEncrypted().
std::string Garbage(uint32_t seed, size_t n) {
    std::string out(n, '\0');
    for (size_t i = 0; i < n; ++i) {
        seed = seed * 1103515245u + 12345u;
        out[i] = static_cast<char>(seed >> 16);
    }
    return out;
}

std::string EncryptionXml(const std::vector<std::pair<std::string, std::string>>& entries) {
    std::string x =
        "<?xml version=\"1.0\"?>\n<encryption xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\" "
        "xmlns:enc=\"http://www.w3.org/2001/04/xmlenc#\">\n";
    for (const auto& e : entries) {
        x += "<enc:EncryptedData><enc:EncryptionMethod Algorithm=\"" + e.first +
             "\"/><enc:CipherData><enc:CipherReference URI=\"" + e.second +
             "\"/></enc:CipherData></enc:EncryptedData>\n";
    }
    return x + "</encryption>\n";
}

bool WriteSmallBook(const std::string& path, const std::vector<std::string>& chapters, const std::string& encryption) {
    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof(zip));
    if (!mz_zip_writer_init_file(&zip, path.c_str(), 0)) return false;
    auto add = [&](const std::string& name, const std::string& data) {
        return mz_zip_writer_add_mem(&zip, name.c_str(), data.data(), data.size(), MZ_NO_COMPRESSION) != 0;
    };
    std::string manifest, spine;
    for (size_t i = 0; i < chapters.size(); ++i) {
        const std::string id = "c" + std::to_string(i);
        manifest += "<item id=\"" + id + "\" href=\"" + id + ".xhtml\" media-type=\"application/xhtml+xml\"/>\n";
        spine += "<itemref idref=\"" + id + "\"/>";
    }
    const std::string container =
        "<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
        "<rootfiles><rootfile full-path=\"item/standard.opf\" media-type=\"application/oebps-package+xml\"/>"
        "</rootfiles></container>\n";
    const std::string opf =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">\n"
        "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>t</dc:title>"
        "<dc:identifier id=\"id\">x</dc:identifier></metadata>\n<manifest>\n" +
        manifest + "</manifest>\n<spine>" + spine + "</spine>\n</package>\n";
    bool ok = add("mimetype", "application/epub+zip") && add("META-INF/container.xml", container) &&
              add("item/standard.opf", opf);
    if (!encryption.empty()) ok = ok && add("META-INF/encryption.xml", encryption);
    for (size_t i = 0; i < chapters.size(); ++i) ok = ok && add("item/c" + std::to_string(i) + ".xhtml", chapters[i]);
    ok = mz_zip_writer_finalize_archive(&zip) && ok;
    mz_zip_writer_end(&zip);
    return ok;
}

// Pages of each chapter (-1: the book does not open).
std::vector<int> ChapterPages(const std::string& path, bool* encrypted) {
    epub::Book book;
    if (!book.Open(path)) return {-1};
    *encrypted = book.ContentEncrypted();
    FakeFonts fonts;
    epub::LayoutParams lp;
    lp.font_size = 60;
    epub::StyleCache styles(book);
    std::vector<int> out;
    for (size_t i = 0; i < book.Spine().size(); ++i) {
        std::vector<epub::Page> pages;
        epub::ChapterStats st;
        std::string err;
        epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[i], static_cast<int>(i), &pages, &st, &err);
        out.push_back(static_cast<int>(pages.size()));
    }
    return out;
}

void TestUnreadableBooks(const std::string& work) {
    const char* kAes = "http://www.w3.org/2001/04/xmlenc#aes128-cbc";
    const char* kIdpfFont = "http://www.idpf.org/2008/embedding";
    const char* kAdobeFont = "http://ns.adobe.com/pdf/enc#RC";
    // The rule alone.
    CHECK(!epub::Book::EncryptsContent(""));
    CHECK(!epub::Book::EncryptsContent(EncryptionXml({{kIdpfFont, "item/font/a.otf"}})));
    CHECK(!epub::Book::EncryptsContent(EncryptionXml({{kAdobeFont, "item/font/a.otf"}, {kIdpfFont, "b.ttf"}})));
    CHECK(epub::Book::EncryptsContent(EncryptionXml({{kAes, "item/c0.xhtml"}})));
    CHECK(epub::Book::EncryptsContent(EncryptionXml({{kIdpfFont, "item/font/a.otf"}, {kAes, "item/c0.xhtml"}})));
    CHECK(epub::Book::EncryptsContent("<EncryptionMethod Algorithm='http://www.w3.org/2001/04/xmlenc#aes256-cbc'/>"));
    const std::string text = fixture::Xhtml("<p>\xE6\x9C\xAC\xE6\x96\x87</p><p>\xE6\x9C\xAC\xE6\x96\x87</p>");  // made up
    bool enc = false;
    // Copy protection: every content document encrypted, encryption.xml says so.
    const std::string drm = work + "/drm.epub";
    CHECK(WriteSmallBook(drm, {Garbage(1, 4000), Garbage(2, 9000), Garbage(3, 300)},
                         EncryptionXml({{kAes, "item/c0.xhtml"}, {kAes, "item/c1.xhtml"}, {kAes, "item/c2.xhtml"}})));
    std::vector<int> pages = ChapterPages(drm, &enc);
    CHECK(pages.size() == 3 && enc);
    for (int n : pages) CHECK(n == 0);
    // Garbage without encryption.xml: no page, not named copy protection.
    const std::string junk = work + "/junk.epub";
    CHECK(WriteSmallBook(junk, {Garbage(4, 2000), Garbage(5, 2000)}, ""));
    enc = true;
    pages = ChapterPages(junk, &enc);
    CHECK(pages.size() == 2 && !enc);
    for (int n : pages) CHECK(n == 0);
    // An obfuscated font only: a readable book.
    const std::string font = work + "/obfuscated_font.epub";
    CHECK(WriteSmallBook(font, {text}, EncryptionXml({{kIdpfFont, "item/font/a.otf"}})));
    enc = true;
    pages = ChapterPages(font, &enc);
    CHECK(pages.size() == 1 && !enc && pages[0] > 0);
    // The first chapters unreadable, the last one readable: it has pages.
    const std::string late = work + "/late_text.epub";
    CHECK(WriteSmallBook(late, {Garbage(6, 500), Garbage(7, 500), text}, ""));
    pages = ChapterPages(late, &enc);
    CHECK(pages.size() == 3 && pages[0] == 0 && pages[1] == 0 && pages[2] > 0);
}

// The text keeps clear of the status bar's band (docs/epub-ja.md 3.1): for
// every size, margin and mode, the pages of a made-up text with full lines
// and many 、。 are drawn and their ink measured. Returns the smallest gap
// (white rows) between the ink and the band's tallest extent (44 px) at the
// bottom and at the top, over the pages drawn.
struct InkGaps {
    int bottom = 1 << 20;
    int top = 1 << 20;
};

InkGaps MeasureInk(text_font::FtFontProvider& fonts, const std::string& book_path, const epub::LayoutParams& lp) {
    InkGaps g;
    epub::Book book;
    if (!book.Open(book_path)) return g;
    epub::StyleCache styles(book);
    std::vector<epub::Page> pages;
    epub::ChapterStats st;
    std::string err;
    epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[0], 0, &pages, &st, &err);
    std::vector<uint8_t> native(1216 / 2 * 684, 0xFF);
    epub::Frame frame(native.data(), 1216, 684);
    epub::DrawOptions opt;
    const int band = 44;
    for (size_t i = 0; i < pages.size() && i < 4; ++i) {
        frame.Fill(15);
        epub::DrawPage(pages[i], lp, fonts, frame, opt);
        int low = -1, high = 1216;
        for (int y = 0; y < 1216; ++y) {
            for (int x = 0; x < 684; ++x) {
                if (frame.GetPixel(x, y) < 12) {
                    low = std::max(low, y);
                    high = std::min(high, y);
                    break;
                }
            }
        }
        if (low < 0) continue;
        g.bottom = std::min(g.bottom, 1216 - band - low - 1);
        g.top = std::min(g.top, high - band);
    }
    return g;
}

void TestStatusBand(const std::string& work, std::string font_path) {
    if (!font_path.empty() && font_path[0] == '?') font_path = font_path.substr(1);
    text_font::FtFontProvider fonts;
    if (!fonts.Open(font_path, "", "")) {
        std::printf("status band: font not opened, skipped\n");
        return;
    }
    // Made-up sentences: kanji and kana with 、。 and brackets.
    const char* kText =
        "\xE4\xBB\x8A\xE6\x97\xA5\xE3\x81\xAF\xE9\x9B\xA8\xE3\x81\x8C\xE9\x99\x8D\xE3\x81\xA3\xE3\x81\x9F\xE3\x80\x81"
        "\xE5\xAE\xB6\xE3\x81\xA7\xE6\x9C\xAC\xE3\x82\x92\xE8\xAA\xAD\xE3\x82\x93\xE3\x81\xA0\xE3\x80\x82"
        "\xE3\x80\x8C\xE5\x87\xBA\xE3\x81\x8B\xE3\x81\x91\xE3\x82\x88\xE3\x81\x86\xE3\x80\x8D\xE3\x81\xA8\xE8\xA8\x80"
        "\xE3\x81\xA3\xE3\x81\x9F\xE3\x80\x82\xE9\x81\x93\xE3\x81\xAF\xE9\x95\xB7\xE3\x81\x8F\xE3\x80\x81\xE4\xBD\x95"
        "\xE5\xBA\xA6\xE3\x82\x82\xE4\xBC\x91\xE3\x82\x93\xE3\x81\xA0\xE3\x80\x82";
    std::string body;
    for (int i = 0; i < 40; ++i) {
        body += "<p>";
        for (int k = 0; k <= i % 4; ++k) body += kText;
        body += "</p>";
    }
    const std::string path = work + "/status_band.epub";
    CHECK(WriteSmallBook(path, {fixture::Xhtml(body.c_str())}, ""));
    using Place = epub::TextSettings::StatusPlace;
    const int need = epub::TextSettings::kStatusGap;
    std::printf("status band (44 px): smallest white rows between the text's ink and the band (size:rows)\n");
    for (Place place : {Place::Bottom, Place::Top, Place::None}) {
        for (int vertical = 1; vertical >= 0; --vertical) {
            for (int margin = 0; margin < 3; ++margin) {
                std::printf("  bar %s, %s, margin %d:", place == Place::Bottom ? "bottom" : place == Place::Top ? "top" : "none",
                            vertical ? "vertical" : "horizontal", margin);
                for (int size = 0; size < epub::TextSettings::ValueCount(epub::TextField::Size); ++size) {
                    epub::TextSettings ts;
                    ts.mode = vertical ? 1 : 2;
                    ts.margin = static_cast<uint8_t>(margin);
                    ts.size = static_cast<uint8_t>(size);
                    const epub::LayoutParams lp = ts.Params(684, 1216, true, place);
                    // The line length is the margins' setting's (the area only moves).
                    CHECK(lp.margin_top + lp.margin_bottom == 2 * ts.Params(684, 1216, true, Place::None).margin_top);
                    const InkGaps g = MeasureInk(fonts, path, lp);
                    const int gap = place == Place::Top ? g.top : g.bottom;
                    std::printf(" %d:%d", lp.font_size, gap);
                    if (place != Place::None) CHECK(gap >= need);
                }
                std::printf("\n");
            }
        }
    }
}

// Odd pictures in a book (components/epub/image_sniff.h): the format is
// the content's, a format not drawn or a spacer gets no page, a broken
// picture keeps its page (the drawing fails quietly). The JPEGs are grey
// squares made for this test: 1 x 1 (160 B, a spacer), 8 x 8 and 32 x 32.
const uint8_t kJpeg1[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01,
    0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x08, 0x06, 0x06, 0x07, 0x06, 0x05, 0x08,
    0x07, 0x07, 0x07, 0x09, 0x09, 0x08, 0x0a, 0x0c, 0x14, 0x0d, 0x0c, 0x0b, 0x0b, 0x0c, 0x19, 0x12,
    0x13, 0x0f, 0x14, 0x1d, 0x1a, 0x1f, 0x1e, 0x1d, 0x1a, 0x1c, 0x1c, 0x20, 0x24, 0x2e, 0x27, 0x20,
    0x22, 0x2c, 0x23, 0x1c, 0x1c, 0x28, 0x37, 0x29, 0x2c, 0x30, 0x31, 0x34, 0x34, 0x34, 0x1f, 0x27,
    0x39, 0x3d, 0x38, 0x32, 0x3c, 0x2e, 0x33, 0x34, 0x32, 0xff, 0xc0, 0x00, 0x0b, 0x08, 0x00, 0x01,
    0x00, 0x01, 0x01, 0x01, 0x11, 0x00, 0xff, 0xc4, 0x00, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0xff, 0xc4, 0x00, 0x14,
    0x10, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0xff, 0xda, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x3f, 0x00, 0x3f, 0xbf, 0xff, 0xd9,
};
const uint8_t kJpeg8[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01,
    0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x08, 0x06, 0x06, 0x07, 0x06, 0x05, 0x08,
    0x07, 0x07, 0x07, 0x09, 0x09, 0x08, 0x0a, 0x0c, 0x14, 0x0d, 0x0c, 0x0b, 0x0b, 0x0c, 0x19, 0x12,
    0x13, 0x0f, 0x14, 0x1d, 0x1a, 0x1f, 0x1e, 0x1d, 0x1a, 0x1c, 0x1c, 0x20, 0x24, 0x2e, 0x27, 0x20,
    0x22, 0x2c, 0x23, 0x1c, 0x1c, 0x28, 0x37, 0x29, 0x2c, 0x30, 0x31, 0x34, 0x34, 0x34, 0x1f, 0x27,
    0x39, 0x3d, 0x38, 0x32, 0x3c, 0x2e, 0x33, 0x34, 0x32, 0xff, 0xc0, 0x00, 0x0b, 0x08, 0x00, 0x08,
    0x00, 0x08, 0x01, 0x01, 0x11, 0x00, 0xff, 0xc4, 0x00, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0xff, 0xc4, 0x00, 0x21,
    0x10, 0x00, 0x01, 0x03, 0x03, 0x04, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x01, 0x02, 0x03, 0x05, 0x04, 0x07, 0x11, 0x00, 0x12, 0x13, 0x21, 0x06, 0x23, 0x31, 0xff,
    0xda, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x3f, 0x00, 0x6e, 0x7e, 0x7e, 0xe4, 0x31, 0x79, 0x5a,
    0x8e, 0x8e, 0x66, 0x48, 0xf8, 0xb9, 0xad, 0xa4, 0x42, 0x96, 0x88, 0xd0, 0xb6, 0xb8, 0x94, 0x1b,
    0xe5, 0xf6, 0xec, 0x27, 0x19, 0x2b, 0xc9, 0xdd, 0xd7, 0x7f, 0x31, 0xaf, 0xff, 0xd9,
};
const uint8_t kJpeg32[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01,
    0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x08, 0x06, 0x06, 0x07, 0x06, 0x05, 0x08,
    0x07, 0x07, 0x07, 0x09, 0x09, 0x08, 0x0a, 0x0c, 0x14, 0x0d, 0x0c, 0x0b, 0x0b, 0x0c, 0x19, 0x12,
    0x13, 0x0f, 0x14, 0x1d, 0x1a, 0x1f, 0x1e, 0x1d, 0x1a, 0x1c, 0x1c, 0x20, 0x24, 0x2e, 0x27, 0x20,
    0x22, 0x2c, 0x23, 0x1c, 0x1c, 0x28, 0x37, 0x29, 0x2c, 0x30, 0x31, 0x34, 0x34, 0x34, 0x1f, 0x27,
    0x39, 0x3d, 0x38, 0x32, 0x3c, 0x2e, 0x33, 0x34, 0x32, 0xff, 0xc0, 0x00, 0x0b, 0x08, 0x00, 0x20,
    0x00, 0x20, 0x01, 0x01, 0x11, 0x00, 0xff, 0xc4, 0x00, 0x18, 0x00, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x06, 0x05, 0x07,
    0xff, 0xc4, 0x00, 0x23, 0x10, 0x00, 0x01, 0x03, 0x02, 0x05, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x06, 0x05, 0x11, 0x16, 0x21, 0x37,
    0x56, 0x75, 0x95, 0xb3, 0xd2, 0xff, 0xda, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x3f, 0x00, 0xf7,
    0xf0, 0x00, 0x20, 0x00, 0x5b, 0xf6, 0x27, 0x1e, 0x5b, 0x5d, 0xaa, 0x97, 0xd4, 0xd3, 0x40, 0x40,
    0x00, 0xb7, 0xec, 0x4e, 0x3c, 0xb6, 0xbb, 0x55, 0x2f, 0xa9, 0xa6, 0x80, 0xcf, 0xe8, 0x4b, 0x3f,
    0xa5, 0x30, 0x3f, 0x1d, 0x0f, 0xc8, 0xd0, 0x96, 0x7f, 0x4a, 0x60, 0x7e, 0x3a, 0x1f, 0x93, 0xb9,
    0x04, 0x10, 0xd2, 0xd3, 0xc5, 0x4f, 0x4f, 0x14, 0x70, 0xc1, 0x13, 0x11, 0x91, 0xc7, 0x1b, 0x51,
    0xad, 0x63, 0x51, 0x32, 0x44, 0x44, 0x4d, 0x91, 0x11, 0x36, 0xc8, 0xff, 0xd9,
};

void TestOddPictures(const std::string& work) {
    const std::string gif("GIF89a\x01\x00\x01\x00\x80\x00\x00\x00\x00\x00\xff\xff\xff!\xf9\x04\x01\x00\x00\x00\x00"
                          ",\x00\x00\x00\x00\x01\x00\x01\x00\x00\x02\x02" "D\x01\x00;", 43);
    const std::string svg = "<?xml version=\"1.0\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100\" height=\"100\">"
                            "<rect width=\"100\" height=\"100\"/></svg>\n";
    const std::vector<uint8_t> png_bytes = fixture::PicturePng(64, 48);
    const std::string png(png_bytes.begin(), png_bytes.end());
    const std::string j1(reinterpret_cast<const char*>(kJpeg1), sizeof(kJpeg1));
    const std::string j8(reinterpret_cast<const char*>(kJpeg8), sizeof(kJpeg8));
    const std::string j32(reinterpret_cast<const char*>(kJpeg32), sizeof(kJpeg32));
    const std::string cut = j32.substr(0, j32.size() / 2);  // the header whole, the scan cut
    // The header alone.
    auto sniff = [](const std::string& b) { return epub::SniffImage(reinterpret_cast<const uint8_t*>(b.data()), b.size()); };
    CHECK(sniff(gif).format == epub::ImageFormat::Gif && sniff(gif).width == 1 && sniff(gif).height == 1);
    CHECK(sniff(svg).format == epub::ImageFormat::Svg);
    CHECK(sniff(png).format == epub::ImageFormat::Png && sniff(png).width == 64 && sniff(png).height == 48);
    CHECK(sniff(j1).format == epub::ImageFormat::Jpeg && sniff(j1).width == 1 && sniff(j1).height == 1);
    CHECK(sniff(j32).width == 32 && sniff(j32).height == 32);
    CHECK(sniff(cut).format == epub::ImageFormat::Jpeg && sniff(cut).width == 32);
    CHECK(sniff("BM").format == epub::ImageFormat::Bmp && sniff("hello").format == epub::ImageFormat::Unknown);
    CHECK(sniff(j1.substr(0, 3)).format == epub::ImageFormat::Jpeg && sniff(j1.substr(0, 3)).width == 0);
    // Sizes past INT_MAX read as 0 (not known); a BMP's negative height (top-down rows) as its size.
    std::string png_big = png;
    png_big[16] = '\x80';  // width 0x80000040
    CHECK(sniff(png_big).format == epub::ImageFormat::Png && sniff(png_big).width == 0 && sniff(png_big).height == 48);
    std::string bmp(26, '\0');
    bmp[0] = 'B';
    bmp[1] = 'M';
    bmp[18] = 0x40;  // width 64
    bmp[22] = '\xD0';  // height -48 (0xFFFFFFD0)
    bmp[23] = bmp[24] = bmp[25] = '\xFF';
    CHECK(sniff(bmp).format == epub::ImageFormat::Bmp && sniff(bmp).width == 64 && sniff(bmp).height == 48);
    bmp[21] = '\x80';                                     // width 0x80000040: negative
    bmp[22] = bmp[23] = bmp[24] = '\0';
    bmp[25] = '\x80';                                     // height 0x80000000: the most negative
    CHECK(sniff(bmp).width == 0 && sniff(bmp).height == 0);
    // A book: one picture a chapter, text before and after.
    const std::string path = work + "/odd_pictures.epub";
    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof(zip));
    CHECK(mz_zip_writer_init_file(&zip, path.c_str(), 0));
    auto add = [&](const std::string& name, const std::string& data) {
        return mz_zip_writer_add_mem(&zip, name.c_str(), data.data(), data.size(), MZ_NO_COMPRESSION) != 0;
    };
    struct Case {
        const char* file;
        const std::string* data;
        int pages;  // picture pages laid out
    };
    const Case cases[] = {
        {"tiny.gif", &gif, 0},       // a format not drawn
        {"png-named.jpg", &png, 1},  // the content decides: a PNG
        {"jpeg-named.png", &j32, 1}, // a JPEG
        {"picture.svg", &svg, 0},    // not drawn
        {"cut.jpg", &cut, 1},        // broken: its page stays (the drawing fails)
        {"spacer.jpg", &j1, 0},      // 1 x 1: a spacer
        {"missing.png", nullptr, 0}, // not in the book
    };
    std::string manifest, spine;
    const int n = static_cast<int>(sizeof(cases) / sizeof(cases[0]));
    for (int i = 0; i < n; ++i) {
        const std::string id = "c" + std::to_string(i);
        manifest += "<item id=\"" + id + "\" href=\"" + id + ".xhtml\" media-type=\"application/xhtml+xml\"/>\n";
        spine += "<itemref idref=\"" + id + "\"/>";
    }
    const std::string container =
        "<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
        "<rootfiles><rootfile full-path=\"item/standard.opf\" media-type=\"application/oebps-package+xml\"/>"
        "</rootfiles></container>\n";
    const std::string opf =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">\n"
        "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>t</dc:title>"
        "<dc:identifier id=\"id\">x</dc:identifier></metadata>\n<manifest>\n" +
        manifest + "</manifest>\n<spine>" + spine + "</spine>\n</package>\n";
    bool ok = add("mimetype", "application/epub+zip") && add("META-INF/container.xml", container) &&
              add("item/standard.opf", opf) && add("item/gaiji.jpg", j8);
    for (int i = 0; i < n; ++i) {
        std::string body = "<p>\xE5\x89\x8D</p><div><img src=\"" + std::string(cases[i].file) + "\" alt=\"\"/></div><p>"
                           "\xE5\xBE\x8C<img class=\"gaiji\" src=\"gaiji.jpg\" alt=\"\"/></p>";  // made up: 前, 後
        ok = ok && add("item/c" + std::to_string(i) + ".xhtml", fixture::Xhtml(body.c_str()));
        if (cases[i].data) ok = ok && add(std::string("item/") + cases[i].file, *cases[i].data);
    }
    CHECK(ok);
    CHECK(mz_zip_writer_finalize_archive(&zip));
    mz_zip_writer_end(&zip);
    epub::Book book;
    if (!book.Open(path) || static_cast<int>(book.Spine().size()) != n) {
        CHECK(false);
        return;
    }
    FakeFonts fonts;
    epub::LayoutParams lp;
    epub::StyleCache styles(book);
    int unsupported = 0, tiny = 0, missing = 0;
    for (int i = 0; i < n; ++i) {
        std::vector<epub::Page> pages;
        epub::ChapterStats st;
        std::string err;
        CHECK(epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[i], i, &pages, &st, &err));
        int pictures = 0;
        for (const epub::Page& pg : pages) pictures += !pg.image.empty();
        CHECK(pictures == cases[i].pages && st.images == cases[i].pages);
        CHECK(st.inline_images == 1);  // the 8 x 8 gaiji stays in the text
        // No page without text or a picture (no empty page for a skipped picture).
        for (const epub::Page& pg : pages) CHECK(!pg.image.empty() || !pg.lines.empty());
        unsupported += st.images_unsupported;
        tiny += st.images_tiny;
        missing += st.images_missing;
    }
    CHECK(unsupported == 2 && tiny == 1 && missing == 1);
    std::printf("odd pictures: %s written (for epub_sample: the decoding)\n", path.c_str());
}

// The typesetting check book (tools/epub-check/, run from the repository's
// root): it opens, its table of contents has every chapter, and at the
// default settings (34 px, 普通, vertical) lines hang and emphasis marks are
// set; its unsupported picture gets no page. Skipped when the book is not there.
void TestCheckBook() {
    const std::string path = "tools/epub-check/cominkos-plus-typesetting-check.epub";
    epub::Book book;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        std::fclose(f);
    } else {
        std::printf("check book: not there, skipped\n");
        return;
    }
    CHECK(book.Open(path));
    CHECK(book.PrefersVertical() && book.Toc().size() == book.Spine().size() && book.Spine().size() >= 8);
    epub::TextSettings ts;  // the defaults
    const epub::LayoutParams lp = ts.Params(684, 1216, book.PrefersVertical());
    FakeFonts fonts;  // every character one em, as a CJK font
    epub::StyleCache styles(book);
    int hanging = 0, emphasis = 0, pictures = 0, skipped = 0, gaiji = 0;
    for (size_t s = 0; s < book.Spine().size(); ++s) {
        std::vector<epub::Page> pages;
        epub::ChapterStats st;
        std::string err;
        CHECK(epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[s], static_cast<int>(s), &pages, &st, &err));
        pictures += st.images;
        skipped += st.images_unsupported + st.images_tiny + st.images_missing;
        gaiji += st.inline_images;
        for (const epub::Page& pg : pages) {
            for (const epub::Line& l : pg.lines) {
                const epub::PlacedWord* w = pg.Words(l);
                for (int i = 0; i < l.word_count; ++i) emphasis += w[i].Emphasis() != epub::Emphasis::None;
                if (l.word_count > 0 && w[l.word_count - 1].pos + w[l.word_count - 1].size > lp.InlineLength()) ++hanging;
            }
        }
    }
    std::printf("check book: %d hanging lines, %d words with emphasis marks, %d full-page picture(s), %d skipped, "
                "%d gaiji at 34 px 普通 vertical\n", hanging, emphasis, pictures, skipped, gaiji);
    CHECK(hanging >= 6 && emphasis >= 20 && pictures == 1 && skipped == 1 && gaiji == 1);
    // The hanging chapter (spine 2) at every size and margin: some line hangs
    // wherever the margin leaves room for it.
    std::printf("check book, hanging lines in chapter 2 (size:lines):");
    for (uint8_t m = 0; m < 3; ++m) {
        std::printf(" margin %d:", m);
        for (uint8_t size = 0; size < 8; ++size) {
            epub::TextSettings t;
            t.margin = m;
            t.size = size;
            const epub::LayoutParams p = t.Params(684, 1216, true);
            std::vector<epub::Page> pages;
            epub::ChapterStats st;
            std::string err;
            epub::LayoutChapter(book, styles, fonts, p, book.Spine()[2], 2, &pages, &st, &err);
            int n = 0;
            for (const epub::Page& pg : pages) {
                for (const epub::Line& l : pg.lines) {
                    const epub::PlacedWord* w = pg.Words(l);
                    if (l.word_count > 0 && w[l.word_count - 1].pos + w[l.word_count - 1].size > p.InlineLength()) ++n;
                }
            }
            std::printf(" %d:%d", p.font_size, n);
            if ((p.font_size + 1) / 2 <= p.HangRoom()) CHECK(n >= 2);
        }
    }
    std::printf("\n");
}

// A file larger than the memory that can be had: ReadFile() is false (not an allocation that fails), and the callers
// take it as a chapter that cannot be read.
size_t g_can_alloc_limit = 0;
bool LimitedCanAlloc(size_t bytes) { return bytes <= g_can_alloc_limit; }
void* HostAlloc(size_t n) { return std::malloc(n); }
void* HostRealloc(void* p, size_t n) { return std::realloc(p, n); }
void HostFree(void* p) { std::free(p); }

void TestMemoryLimit(const std::string& path) {
    epub::Book book;
    if (!book.Open(path)) {
        CHECK(false);
        return;
    }
    std::string data;
    CHECK(book.ReadFile(book.Spine()[0], &data) && data.size() > 100);
    const size_t size = data.size();
    epub::MemoryHooks hooks;
    hooks.alloc = HostAlloc;
    hooks.realloc = HostRealloc;
    hooks.free = HostFree;
    hooks.can_alloc = LimitedCanAlloc;
    epub::SetMemoryHooks(hooks);
    g_can_alloc_limit = size;
    CHECK(book.ReadFile(book.Spine()[0], &data) && data.size() == size);  // just fits
    g_can_alloc_limit = size - 1;
    CHECK(!book.ReadFile(book.Spine()[0], &data) && data.empty());  // does not
    FakeFonts fonts;
    epub::LayoutParams lp;
    epub::StyleCache styles(book);
    std::vector<epub::Page> pages;
    epub::ChapterStats st;
    std::string err;
    CHECK(!epub::LayoutChapter(book, styles, fonts, lp, book.Spine()[0], 0, &pages, &st, &err) && !st.stopped &&
          pages.empty() && err.find("cannot read") != std::string::npos);
    // The entities' copy of a document asks too.
    epub::XmlWalk walk;
    g_can_alloc_limit = 12;  // the size of the first document
    CHECK(walk.Parse("<a>&amp;</a>") && !walk.Parse("<a>&hellip; and more text</a>"));
    CHECK(walk.Parse("<a>no entities, no copy at all</a>"));
    epub::SetMemoryHooks(epub::MemoryHooks());
    CHECK(epub::CanAlloc(size_t(1) << 40) && book.ReadFile(book.Spine()[0], &data));  // the defaults: always
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: epub_test WORK_DIR [FONT.ttf]\n");
        return 2;
    }
    const std::string book = std::string(argv[1]) + "/fixture.epub";
    if (!fixture::WriteEpub(book)) {
        std::printf("cannot write %s\n", book.c_str());
        return 1;
    }
    TestPaths();
    TestBook(book);
    TestCss();
    TestKinsoku();
    TestParagraph();
    TestChapters(book);
    TestVertTable();
    TestPositions(argv[1], book);
    TestTextSettings(argv[1]);
    TestFontCatalog();
    TestBookPosition();
    TestAnchorsAndTitle(book);
    TestMarksAndScripts(book);
    TestHanging();
    TestLongRuby();
    TestInlineImagesAndTables(book);
    TestLineInvariants(book);
    TestStoppedFlag(argv[1]);
    TestUnreadableBooks(argv[1]);
    TestTocChapters(argv[1]);
    TestOddPictures(argv[1]);
    TestCheckBook();
    TestMemoryLimit(book);
    for (int i = 2; i < argc; ++i) TestRealFont(argv[i]);
    if (argc > 2) TestFontCache(argv[2][0] == '?' ? argv[2] + 1 : argv[2]);
    if (argc > 2) TestStatusBand(argv[1], argv[2]);
    std::printf(g_failures == 0 ? "ALL OK\n" : "%d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
