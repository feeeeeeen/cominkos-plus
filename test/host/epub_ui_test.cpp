// Layout checks of the EPUB reader's UI (docs/epub-ja.md):
// the text settings panel (tiles and every field's chips inside the sheet,
// not overlapping, the labels fitting), the table of contents (rows on the
// screen above the footer, taps back to the right entry), the slider's
// "目次" button (inside the band, clear of the touch band) and the status bar
// with the chapter number (drawn without overflow), and the large font:
// every name these screens draw in the large size is in it (the build
// collects the large font's characters from main/ and a few named files,
// components/ui_font/CMakeLists.txt; a name kept elsewhere was drawn from
// the small font). With an argument: PGMs of the panel, the
// chips and the table of contents into that folder.
#include <cstdio>
#include <string>
#include <vector>

#include "canvas.h"
#include "epub_status_notice.h"
#include "font_catalog.h"
#include "page_slider.h"
#include "status_bar.h"
#include "text_panel.h"
#include "toc_list.h"
#include "ui_font.h"

namespace ui {
struct TextPanelTest {
    static void Layout(const TextPanel& p, TextPanel::Layout* l) { p.BuildLayout(*l); }
    static void OpenList(TextPanel& p, epub::TextField f) { p.EnterList(f); }
    static int FontPage(const TextPanel& p) { return p.font_page_; }
};
}  // namespace ui

namespace {

int g_failures = 0;
#define CHECK(c)                                                       \
    do {                                                               \
        if (!(c)) {                                                    \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
            ++g_failures;                                              \
        }                                                              \
    } while (0)

bool Inside(const ui::Rect& in, const ui::Rect& r) {
    return r.x >= in.x && r.y >= in.y && r.x + r.w <= in.x + in.w && r.y + r.h <= in.y + in.h;
}

bool Overlap(const ui::Rect& a, const ui::Rect& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

void WritePgm(const std::string& path, const std::vector<uint8_t>& native) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P5\n684 1216\n255\n");
    for (int y = 0; y < 1216; ++y) {
        for (int x = 0; x < 684; ++x) {
            const int nx = y, ny = 684 - 1 - x;
            const uint8_t b = native[ny * (1216 / 2) + (nx >> 1)];
            std::fputc(((nx & 1) ? (b >> 4) : (b & 15)) * 17, f);
        }
    }
    std::fclose(f);
}

ui::TextPanel::Model Model() {
    ui::TextPanel::Model m;
    m.fonts = {"BIZ UDゴシック", "LINE Seed JP", "Noto Sans JP", "Noto Serif JP", "ずいぶん長い名前の書体 Extra Wide"};
    m.font = 2;
    m.weights[0] = m.weights[1] = m.weights[2] = true;
    return m;
}

void CheckPanel(const char* out) {
    std::vector<uint8_t> native(1216 / 2 * 684, 0xFF);
    ui::Canvas canvas(native.data(), 1216, 684);
    ui::TextPanel panel;
    panel.Open(Model());
    ui::TextPanel::Layout l;
    ui::TextPanelTest::Layout(panel, &l);
    const ui::Rect screen{0, 0, 684, 1216};
    CHECK(Inside(screen, l.sheet));
    int tiles = 0;
    for (int i = 0; i < l.item_count; ++i) {
        CHECK(Inside(l.sheet, l.items[i].rect));
        for (int j = i + 1; j < l.item_count; ++j) CHECK(!Overlap(l.items[i].rect, l.items[j].rect));
        tiles += l.items[i].kind == ui::TextPanel::ItemKind::Tile;
        if (l.items[i].kind == ui::TextPanel::ItemKind::Tile) {
            const char* name = epub::TextSettings::FieldLabel(l.items[i].field);
            CHECK(ui_font::TextWidth(name, ui_font::Size::Small) <= l.items[i].rect.w - 4);
        }
    }
    CHECK(tiles == 8);
    panel.Draw(canvas);
    if (out) WritePgm(std::string(out) + "/epub_ui_panel.pgm", native);
    // Each field's chips.
    for (int f = 0; f < epub::kTextFieldCount; ++f) {
        ui::TextPanel p2;
        p2.Open(Model());
        ui::TextPanelTest::OpenList(p2, static_cast<epub::TextField>(f));
        ui::TextPanel::Layout cl;
        ui::TextPanelTest::Layout(p2, &cl);
        int chips = 0;
        for (int i = 0; i < cl.item_count; ++i) {
            CHECK(Inside(cl.sheet, cl.items[i].rect));
            for (int j = i + 1; j < cl.item_count; ++j) {
                if (cl.items[i].kind == ui::TextPanel::ItemKind::Back || cl.items[j].kind == ui::TextPanel::ItemKind::Back)
                    continue;  // the header row's tap area
                CHECK(!Overlap(cl.items[i].rect, cl.items[j].rect));
            }
            chips += cl.items[i].kind == ui::TextPanel::ItemKind::Value;
        }
        const int want = f == 0 ? 5 : epub::TextSettings::ValueCount(static_cast<epub::TextField>(f));
        CHECK(chips == want);
        std::fill(native.begin(), native.end(), 0xFF);
        p2.Draw(canvas);  // every field's chips drawn (the large font check, CheckLargeFont())
        if (out && (f == 0 || f == 2)) {
            WritePgm(std::string(out) + (f == 0 ? "/epub_ui_fonts.pgm" : "/epub_ui_sizes.pgm"), native);
        }
    }
    // A family without Light / Medium: only 標準 offered.
    ui::TextPanel::Model m = Model();
    m.weights[0] = m.weights[2] = false;
    ui::TextPanel p3;
    p3.Open(m);
    ui::TextPanelTest::OpenList(p3, epub::TextField::Weight);
    ui::TextPanel::Layout wl;
    ui::TextPanelTest::Layout(p3, &wl);
    int chips = 0;
    for (int i = 0; i < wl.item_count; ++i) chips += wl.items[i].kind == ui::TextPanel::ItemKind::Value;
    CHECK(chips == 1);
    // A tap outside closes; a tile opens its chips; a chip changes the value.
    ui::TextPanel p4;
    p4.Open(Model());
    CHECK(p4.HandleTap(300, 100) == ui::TextPanel::Action::Close && !p4.IsOpen());
    p4.Open(Model());
    ui::TextPanel::Layout tl;
    ui::TextPanelTest::Layout(p4, &tl);
    const ui::Rect size_tile = tl.items[3].rect;  // close, then Font, Weight, Size
    CHECK(p4.HandleTap(size_tile.x + 5, size_tile.y + 5) == ui::TextPanel::Action::Redraw);
    ui::TextPanelTest::Layout(p4, &tl);
    const ui::Rect chip = tl.items[tl.item_count - 1].rect;  // 48 px
    CHECK(p4.HandleTap(chip.x + 5, chip.y + 5) == ui::TextPanel::Action::Changed);
    CHECK(p4.ChangedField() == epub::TextField::Size && p4.ChangedValue() == 7);
}

// The 書体 list with `n` families, the current one `current`.
ui::TextPanel::Model FontsModel(int n, int current) {
    ui::TextPanel::Model m;
    static const char* kNames[] = {"BIZ UDゴシック", "BIZ UD明朝", "LINE Seed JP", "Noto Sans JP", "Noto Serif JP",
                                   "M PLUS 1p", "Zen Kaku Gothic New", "IBMPlexSansJP", "源ノ角ゴシック",
                                   "MyVeryLongFontFileName_Condensed_2026_Final"};
    for (int i = 0; i < n; ++i) {
        const std::string name = kNames[i % 10];
        m.fonts.push_back(i < 10 ? name : name + " " + std::to_string(i / 10 + 1));
    }
    m.font = current;
    return m;
}

struct Chips {
    std::vector<uint8_t> values;
    std::vector<ui::Rect> rects;
    const ui::TextPanel::Item* prev = nullptr;
    const ui::TextPanel::Item* next = nullptr;
    ui::TextPanel::Layout layout;
};

void ReadChips(const ui::TextPanel& p, Chips* c) {
    ui::TextPanelTest::Layout(p, &c->layout);
    c->values.clear();
    c->rects.clear();
    c->prev = c->next = nullptr;
    const ui::TextPanel::Layout& l = c->layout;
    for (int i = 0; i < l.item_count; ++i) {
        const ui::TextPanel::Item& it = l.items[i];
        CHECK(Inside(l.sheet, it.rect));
        for (int j = i + 1; j < l.item_count; ++j) CHECK(!Overlap(it.rect, l.items[j].rect));
        if (it.kind == ui::TextPanel::ItemKind::Value) {
            c->values.push_back(it.value);
            c->rects.push_back(it.rect);
        }
        if (it.kind == ui::TextPanel::ItemKind::Prev) c->prev = &it;
        if (it.kind == ui::TextPanel::ItemKind::Next) c->next = &it;
    }
}

void CheckFontPages(const char* out) {
    const int per = ui::TextPanel::kFontFit - 1;
    // Up to kFontFit families: one page, no turners, every family a chip (as before).
    for (int n : {0, 1, 4, ui::TextPanel::kFontFit}) {
        ui::TextPanel p;
        p.Open(FontsModel(n, n > 0 ? n - 1 : -1));
        ui::TextPanelTest::OpenList(p, epub::TextField::Font);
        Chips c;
        ReadChips(p, &c);
        CHECK(static_cast<int>(c.values.size()) == n);
        CHECK(!c.prev && !c.next);
        for (int i = 0; i < n; ++i) CHECK(c.values[i] == i);
    }
    // One more than fits: two pages, `per` and the rest.
    {
        const int n = ui::TextPanel::kFontFit + 1;
        ui::TextPanel p;
        p.Open(FontsModel(n, 0));
        ui::TextPanelTest::OpenList(p, epub::TextField::Font);
        Chips c;
        ReadChips(p, &c);
        CHECK(static_cast<int>(c.values.size()) == per && c.prev && c.next);
        const ui::Rect next = c.next->rect;
        const ui::Rect prev = c.prev->rect;
        CHECK(Inside(c.layout.sheet, next) && next.y + next.h <= c.layout.sheet.y + 2 + 52);  // in the header
        CHECK(p.HandleTap(prev.x + 5, prev.y + 5) == ui::TextPanel::Action::None);  // the first page
        CHECK(p.HandleTap(next.x + 5, next.y + 5) == ui::TextPanel::Action::Redraw);
        ReadChips(p, &c);
        CHECK(static_cast<int>(c.values.size()) == n - per && c.values[0] == per);
        CHECK(p.HandleTap(next.x + 5, next.y + 5) == ui::TextPanel::Action::None);  // the last page
        // Tap mapping on page 2: the chip gives the family's index.
        CHECK(p.HandleTap(c.rects[0].x + 5, c.rects[0].y + 5) == ui::TextPanel::Action::Changed);
        CHECK(p.ChangedField() == epub::TextField::Font && p.ChangedValue() == per);
        CHECK(p.HandleTap(prev.x + 5, prev.y + 5) == ui::TextPanel::Action::Redraw);
        CHECK(ui::TextPanelTest::FontPage(p) == 0);
    }
    // Many (20), the current family on page 3: the list opens there; the chips
    // keep one width on every page and the labels fit them.
    {
        const int n = 20;
        const int current = 2 * per + 1;
        ui::TextPanel p;
        p.Open(FontsModel(n, current));
        ui::TextPanelTest::OpenList(p, epub::TextField::Font);
        CHECK(ui::TextPanelTest::FontPage(p) == 2);
        Chips c;
        ReadChips(p, &c);
        CHECK(static_cast<int>(c.values.size()) == per && c.values[0] == 2 * per && c.values[1] == current);
        const int chip_w = c.rects[0].w;
        CHECK(chip_w >= 200);  // three a row
        std::vector<uint8_t> native(1216 / 2 * 684, 0xFF);
        ui::Canvas canvas(native.data(), 1216, 684);
        p.Draw(canvas);
        if (out) WritePgm(std::string(out) + "/epub_ui_fonts_paged_p3.pgm", native);
        // Every page: chips in the sheet, one width; the last page holds the rest.
        int seen = 0;
        p.Open(FontsModel(n, 0));
        ui::TextPanelTest::OpenList(p, epub::TextField::Font);
        while (true) {
            ReadChips(p, &c);
            for (size_t i = 0; i < c.values.size(); ++i) {
                CHECK(c.values[i] == seen + static_cast<int>(i));
                CHECK(c.rects[i].w == chip_w);
            }
            seen += static_cast<int>(c.values.size());
            const ui::Rect next = c.next->rect;
            if (p.HandleTap(next.x + 5, next.y + 5) != ui::TextPanel::Action::Redraw) break;
        }
        CHECK(seen == n);
        CHECK(ui::TextPanelTest::FontPage(p) == (n + per - 1) / per - 1);
        std::fill(native.begin(), native.end(), 0xFF);
        p.Draw(canvas);
        if (out) WritePgm(std::string(out) + "/epub_ui_fonts_paged_last.pgm", native);
        // Back to the tiles and in again: the page of the current family.
        CHECK(p.HandleTap(40, c.layout.header.y + 10) == ui::TextPanel::Action::Redraw);  // "← 書体"
        p.Open(FontsModel(n, 0));
        ui::TextPanelTest::OpenList(p, epub::TextField::Font);
        CHECK(ui::TextPanelTest::FontPage(p) == 0);
        std::fill(native.begin(), native.end(), 0xFF);
        p.Draw(canvas);
        if (out) WritePgm(std::string(out) + "/epub_ui_fonts_paged_p1.pgm", native);
    }
    // The current family not on the card: page 1.
    {
        ui::TextPanel p;
        p.Open(FontsModel(30, -1));
        ui::TextPanelTest::OpenList(p, epub::TextField::Font);
        CHECK(ui::TextPanelTest::FontPage(p) == 0);
    }
    // More than kMaxFonts: only kMaxFonts offered.
    {
        ui::TextPanel p;
        p.Open(FontsModel(300, 254));
        ui::TextPanelTest::OpenList(p, epub::TextField::Font);
        Chips c;
        ReadChips(p, &c);
        CHECK(ui::TextPanelTest::FontPage(p) == 254 / per);
        CHECK(!c.values.empty() && c.values.back() == 254);
    }
    // The other fields: never paged (文字の大きさ keeps its 8 chips).
    {
        ui::TextPanel p;
        p.Open(FontsModel(20, 0));
        ui::TextPanelTest::OpenList(p, epub::TextField::Size);
        Chips c;
        ReadChips(p, &c);
        CHECK(static_cast<int>(c.values.size()) == epub::TextSettings::ValueCount(epub::TextField::Size));
        CHECK(!c.prev && !c.next);
    }
}

// A label wider than its chip: shortened with "…", the start and the end kept.
void CheckLabelFit() {
    const std::string name = "MyVeryLongFontFileName_Condensed_2026_Final";
    const int room = 196;
    const std::string fit = ui::FitTextMiddle(name, room, ui_font::Size::Small);
    CHECK(ui_font::TextWidth(fit.c_str(), ui_font::Size::Small) <= room);
    CHECK(fit.find("…") != std::string::npos);
    CHECK(fit.compare(0, 4, "MyVe") == 0);
    CHECK(fit.size() >= 5 && fit.compare(fit.size() - 5, 5, "Final") == 0);
    CHECK(ui::FitTextMiddle("Noto Serif JP", room, ui_font::Size::Small) == "Noto Serif JP");
    CHECK(ui::FitTextMiddle("BIZ UDゴシック", room, ui_font::Size::Small) == "BIZ UDゴシック");
}

// The lines of a book that did not open (epub_view.cc, OpenBook() and
// AnswerNoPage(); kept the same here) in the message screen's 636 x 120 px
// (MessageDraw(): wrapped, centred): the two of a book without a page in
// one line, the one without a font in at most three.
void CheckNotOpenedLines() {
    for (const char* line : {"コピー防止（DRM）のある本なので、表示できません", "この本には表示できるページがありません"}) {
        CHECK(ui_font::TextWidth(line, ui_font::Size::Small) <= 636);
    }
    CHECK(ui_font::TextWidth("SD の /fonts/ に書体（NotoSansJP-Regular.ttf など）がありません", ui_font::Size::Small) <=
          2 * 636);
    CHECK(3 * ui_font::LineHeight(ui_font::Size::Small) <= 120);
}

void CheckToc(const char* out) {
    std::vector<ui::TocList::Entry> e;
    for (int i = 0; i < 40; ++i) {
        e.push_back({"第" + std::to_string(i + 1) + "章　とても長い章の題名がここに入ってもはみ出さないこと", i % 3});
    }
    ui::TocList toc;
    toc.Open(e, 25);
    const int rows = ui::TocList::RowsPerPage();
    CHECK(rows >= 10);
    CHECK(toc.Page() == 25 / rows && toc.PageCount() == (40 + rows - 1) / rows);
    const ui::Rect last = ui::TocList::RowRect(rows - 1);
    CHECK(last.y + last.h <= 1216 - ui::TocList::kFooterH);
    CHECK(ui::TocList::RowRect(0).y >= ui::TocList::kHeaderH);
    int index = -1;
    const ui::Rect r = ui::TocList::RowRect(2);
    CHECK(toc.HitTest(300, r.y + 10, &index) == ui::TocList::Hit::Entry && index == toc.Page() * rows + 2);
    CHECK(toc.HitTest(20, 20, &index) == ui::TocList::Hit::Back);
    CHECK(!toc.Turn(+10) || toc.Page() == toc.PageCount() - 1);
    std::vector<uint8_t> native(1216 / 2 * 684, 0xFF);
    ui::Canvas canvas(native.data(), 1216, 684);
    toc.Open(e, 25);
    toc.Draw(canvas);
    if (out) WritePgm(std::string(out) + "/epub_ui_toc.pgm", native);
    ui::TocList empty;
    empty.Open({}, -1);
    CHECK(empty.PageCount() == 1);
    empty.Draw(canvas);
}

std::string Label(int p) {
    return std::to_string(p / 10) + "%";
}
std::string Caption(int) {
    return "第十二章　ずいぶん長い章の名前";
}

void CheckSliderAndStatus(const char* out) {
    ui::PageSlider s;
    s.SetFirstOnLeft(false);
    s.SetLabel(Label);
    s.SetCaption(Caption);
    s.SetButton("目次");
    s.Open(437, 1001);
    const ui::Rect panel = s.PanelRect();
    const ui::Rect b = s.ButtonRect();
    CHECK(b.w > 0 && Inside(panel, b));
    // The button is above the touch band (a tap on it is not a drag).
    CHECK(s.TouchDown(b.x + b.w / 2, b.y + b.h - 1) == ui::PageSlider::Action::None && !s.Dragging());
    CHECK(s.TouchUp(b.x + b.w / 2, b.y + b.h - 1, false) == ui::PageSlider::Action::Button);
    // A drag to the right end in a right-to-left book: the start (0).
    s.TouchDown(684 - 30, panel.y + panel.h - 40);
    s.TouchHeld(684 - 5, panel.y + panel.h - 40);
    CHECK(s.Target() == 0);
    std::vector<uint8_t> native(1216 / 2 * 684, 0xFF);
    ui::Canvas canvas(native.data(), 1216, 684);
    s.Draw(canvas);
    // The status bar with a chapter, the share and an unknown page count.
    ui::StatusBarStyle style;
    style.title = true;
    style.clock = true;
    ui::ReadingStatus st;
    st.page = 11;
    st.page_count = 12;
    st.page_count_known = false;
    st.chapter = 3;
    st.chapter_count = 33;
    st.permille = 437;
    st.title = "テストの本";
    st.battery = 80;
    st.hour = 21;
    st.minute = 5;
    st.right_to_left = false;
    ui::DrawStatusBar(canvas, st, style);
    if (out) WritePgm(std::string(out) + "/epub_ui_slider_status.pgm", native);
    const ui::Rect band = ui::StatusBarRect(style);
    CHECK(band.h > 0 && band.y + band.h == 1216);
}

// Every character of `text` in the large font, regular and bold.
bool AllLarge(const char* text) {
    bool ok = true;
    uint32_t cp = 0;
    for (const char* s = ui_font::NextCodepoint(text, &cp); s != nullptr; s = ui_font::NextCodepoint(s, &cp)) {
        if (cp == ' ') continue;
        const bool has = ui_font::HasGlyph(cp, ui_font::Size::Large, ui_font::Weight::Regular) &&
                         ui_font::HasGlyph(cp, ui_font::Size::Large, ui_font::Weight::Bold);
        if (!has) std::printf("  U+%04X of \"%s\" not in the large font\n", static_cast<unsigned>(cp), text);
        ok = ok && has;
    }
    return ok;
}

// The names the EPUB screens take from outside main/ (the field and value
// names, the font family labels): all in the large font. The field names
// are drawn in it (the chip list's header); the others in the small size
// today, kept in it in case they move. Then: nothing drawn above (every
// panel state, the table of contents, the slider, the status bar) fell
// back to the small font.
void CheckLargeFont() {
    for (int f = 0; f < epub::kTextFieldCount; ++f) {
        const epub::TextField field = static_cast<epub::TextField>(f);
        CHECK(AllLarge(epub::TextSettings::FieldLabel(field)));
        if (field == epub::TextField::Font) continue;
        for (int v = 0; v < epub::TextSettings::ValueCount(field); ++v) {
            CHECK(AllLarge(epub::TextSettings::ValueLabel(field, static_cast<uint8_t>(v))));
        }
    }
    const std::vector<std::string> files = {"BIZUDGothic-Regular.ttf", "BIZUDMincho-Regular.ttf", "NotoSansJP-Regular.ttf",
                                            "NotoSerifJP-Regular.ttf", "LINESeedJP_A_TTF_Rg.ttf"};
    for (const text_font::FontFamily& fam : text_font::GroupFonts(files)) CHECK(AllLarge(fam.label.c_str()));
    const int fallbacks = ui_font::LargeFallbackCount();
    if (fallbacks != 0) std::printf("  %d characters drawn in the large size from the small font\n", fallbacks);
    CHECK(fallbacks == 0);
}

// The status bar after the chapter is laid out (main/viewer/epub_status_notice.h,
// docs/epub-ja.md): a page shown without its page count
// gets the bar drawn again once, when the notice names that page; a notice
// of another page (the reader moved on) changes nothing.
void CheckStatusNotice() {
    using epub_view::StatusNumbers;
    StatusNumbers shown;
    shown.spine = 2;
    shown.page = 6;
    shown.page_count = -1;  // shown before the chapter was laid out
    shown.chapter = 3;      // provisional (the item's first entry)
    shown.chapter_count = 29;
    shown.permille = 120;
    StatusNumbers done = shown;
    done.page_count = 287;
    done.chapter = 4;  // an entry's anchor before the page, known now
    done.permille = 131;
    int redraws = 0;
    StatusNumbers s = shown;
    redraws += epub_view::ApplyStatusNotice(&s, done);
    CHECK(redraws == 1 && s.page_count == 287 && s.chapter == 4 && s.permille == 131);
    redraws += epub_view::ApplyStatusNotice(&s, done);  // the same notice again: nothing
    CHECK(redraws == 1);
    // The reader turned on before the notice: not that page.
    StatusNumbers moved = shown;
    moved.page = 7;
    CHECK(!epub_view::ApplyStatusNotice(&moved, done) && moved.page_count == -1);
    StatusNumbers other = shown;
    other.spine = 3;
    CHECK(!epub_view::ApplyStatusNotice(&other, done) && other.page_count == -1);
    // Already shown with the count (turned to after the layout): nothing.
    StatusNumbers known = done;
    CHECK(!epub_view::ApplyStatusNotice(&known, done));
}

}  // namespace

int main(int argc, char** argv) {
    const char* out = argc > 1 ? argv[1] : nullptr;
    CheckPanel(out);
    CheckFontPages(out);
    CheckLabelFit();
    CheckNotOpenedLines();
    CheckToc(out);
    CheckSliderAndStatus(out);
    CheckLargeFont();
    CheckStatusNotice();
    std::printf(g_failures == 0 ? "ALL OK\n" : "%d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
