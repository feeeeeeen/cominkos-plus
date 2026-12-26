// home_sample: the home screen, the books read lately, drawn by the
// firmware's own part (main/shelf/home_view,
// docs/home-ja.md) on 684 x 1216 screens, with checks.
//
//   home_sample OUT_DIR [COVER_DIR]
//
// COVER_DIR (home_look_png.py makes it from image/sample/free/ only):
// thumb_NN.pgm (200 x 280), big_NN.pgm (300 x 420), small_NN.pgm (100 x 140),
// 16 levels; gray patterns without it. Writes OUT_DIR/home_<case>.pgm and
// compare.pgm, and checks that nothing overlaps or leaves the screen, what
// taps hit, the selection and the pages, and the picture helpers.

#include "canvas.h"
#include "home_view.h"
#include "thumbs.h"
#include "ui_font.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <map>
#include <random>
#include <string>
#include <vector>

#include <direct.h>

namespace viewer {
// comic_reader.cc (panel code) is not built here (thumbs.cc asks for it).
bool ReaderEnsureDataDir() {
    _mkdir(READER_DATA_DIR);
    return true;
}
} // namespace viewer

namespace {

constexpr int kW = 684;
constexpr int kH = 1216;
constexpr uint8_t kWhite = 15;
constexpr uint8_t kBlack = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

struct Frame {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(static_cast<size_t>(kH) / 2 * kW);
    ui::Canvas canvas{bytes.data(), kH, kW};
};

void WritePgm(const ui::Canvas& c, const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) {
        Check(false, "write " + path);
        return;
    }
    std::fprintf(f, "P5\n%d %d\n255\n", kW, kH);
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) std::fputc(c.GetPixel(x, y) * 17, f);
    std::fclose(f);
}

// ---- Pictures: 16 levels, packed two a byte (left pixel high) -------------

using Packed = std::vector<uint8_t>;

Packed ReadPgm(const std::string& path, int w, int h) {
    Packed p;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) return p;
    int fw = 0, fh = 0, max = 0;
    if (std::fscanf(f, "P5 %d %d %d", &fw, &fh, &max) == 3 && fw == w && fh == h && max == 255) {
        std::fgetc(f);
        std::vector<uint8_t> gray(static_cast<size_t>(w) * h);
        if (std::fread(gray.data(), 1, gray.size(), f) == gray.size()) {
            p.assign(gray.size() / 2, 0);
            for (size_t i = 0; i < gray.size(); ++i) {
                const uint8_t v = static_cast<uint8_t>((gray[i] + 8) / 17);
                p[i / 2] |= (i & 1) ? v : static_cast<uint8_t>(v << 4);
            }
        }
    }
    std::fclose(f);
    return p;
}

Packed Pattern(int w, int h, int seed) {
    Packed p(static_cast<size_t>(w) * h / 2, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int i = y * w + x;
            const uint8_t v = static_cast<uint8_t>(4 + ((x + y * (seed % 3 + 1)) / 24 + seed) % 10);
            p[i / 2] |= (i & 1) ? v : static_cast<uint8_t>(v << 4);
        }
    return p;
}

uint8_t LevelAt(const Packed& p, int w, int x, int y) {
    const int i = y * w + x;
    return (i & 1) ? (p[i / 2] & 0x0F) : (p[i / 2] >> 4);
}

// The pictures of each made-up book (by path), as the card would hold them.
std::map<std::string, Packed> g_thumbs, g_covers;
bool g_no_covers = false; // the large covers not made yet

bool SampleThumb(const std::string& book, uint8_t* packed) {
    const auto it = g_thumbs.find(book);
    if (it == g_thumbs.end()) return false;
    std::copy(it->second.begin(), it->second.end(), packed);
    return true;
}

bool SampleCover(const std::string& book, uint8_t* packed) {
    const auto it = g_covers.find(book);
    if (g_no_covers || it == g_covers.end()) return false;
    std::copy(it->second.begin(), it->second.end(), packed);
    return true;
}

// ---- The pictures' helpers before 2026-11-28 (double per pixel, about 0.5 s
// a cover on the device): kept here to compare the integer ones with.

void PutLevel(Packed& p, int w, int x, int y, uint8_t v) {
    const int i = y * w + x;
    p[i / 2] = (i & 1) ? static_cast<uint8_t>((p[i / 2] & 0xF0) | v) : static_cast<uint8_t>((p[i / 2] & 0x0F) | (v << 4));
}

Packed ShrinkDouble(const Packed& src, int sw, int sh, int dw, int dh) {
    Packed dst(static_cast<size_t>(dw) * dh / 2);
    const double sx = static_cast<double>(sw) / dw;
    const double sy = static_cast<double>(sh) / dh;
    for (int y = 0; y < dh; ++y) {
        const double y0 = y * sy, y1 = y0 + sy;
        const int py_end = std::min(sh, static_cast<int>(std::ceil(y1)));
        for (int x = 0; x < dw; ++x) {
            const double x0 = x * sx, x1 = x0 + sx;
            const int px_end = std::min(sw, static_cast<int>(std::ceil(x1)));
            double sum = 0, weight = 0;
            for (int py = static_cast<int>(y0); py < py_end; ++py) {
                const double wy = std::min<double>(py + 1, y1) - std::max<double>(py, y0);
                for (int px = static_cast<int>(x0); px < px_end; ++px) {
                    const double wx = std::min<double>(px + 1, x1) - std::max<double>(px, x0);
                    sum += wx * wy * LevelAt(src, sw, px, py);
                    weight += wx * wy;
                }
            }
            PutLevel(dst, dw, x, y, static_cast<uint8_t>(std::lround(weight > 0 ? sum / weight : 15)));
        }
    }
    return dst;
}

Packed StretchDouble(const Packed& src, int sw, int sh, int dw, int dh) {
    Packed dst(static_cast<size_t>(dw) * dh / 2);
    for (int y = 0; y < dh; ++y) {
        const double fy = std::clamp((y + 0.5) * sh / dh - 0.5, 0.0, sh - 1.0);
        const int y0 = static_cast<int>(fy);
        const int y1 = std::min(y0 + 1, sh - 1);
        const double ty = fy - y0;
        for (int x = 0; x < dw; ++x) {
            const double fx = std::clamp((x + 0.5) * sw / dw - 0.5, 0.0, sw - 1.0);
            const int x0 = static_cast<int>(fx);
            const int x1 = std::min(x0 + 1, sw - 1);
            const double tx = fx - x0;
            const double top = LevelAt(src, sw, x0, y0) * (1 - tx) + LevelAt(src, sw, x1, y0) * tx;
            const double bottom = LevelAt(src, sw, x0, y1) * (1 - tx) + LevelAt(src, sw, x1, y1) * tx;
            PutLevel(dst, dw, x, y, static_cast<uint8_t>(std::lround(top * (1 - ty) + bottom * ty)));
        }
    }
    return dst;
}

// The largest difference of two pictures in levels, and how many pixels differ.
std::pair<int, int> Difference(const Packed& a, const Packed& b, int w, int h) {
    int most = 0, count = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int d = std::abs(LevelAt(a, w, x, y) - LevelAt(b, w, x, y));
            most = std::max(most, d);
            count += d != 0;
        }
    return {most, count};
}

int g_reads = 0;
bool CountingThumb(const std::string& book, uint8_t* packed);

bool CountingThumb(const std::string& book, uint8_t* packed) {
    ++g_reads;
    return SampleThumb(book, packed);
}

// ---- Made-up books: long titles, [author] and (label) parts, volumes, folders ----

constexpr const char* kRoot = "/sdcard/comics";

std::vector<shelf::HomeView::Book> History(int count, bool clock) {
    static const char* const kPaths[] = {
        "/sdcard/comics/[作者A] 冒険の物語/[作者A] 冒険の物語 第03巻.cbz",
        "/sdcard/comics/(一般コミック) [作者C] 海辺の町の、とても長い題名の物語 特装版 第12巻.cbz",
        "/sdcard/comics/星の図書館/[作者B] 星の図書館 第07巻.cbz",
        "/sdcard/comics/Long English Title Example Vol.2.cbz",
        "/sdcard/comics/とても長い名前のフォルダの例・その二/短い本.cbz",
        "/sdcard/comics/[作者A] 冒険の物語/外伝/[作者A] 冒険の物語 外伝 第01巻.cbz",
        "/sdcard/comics/雑誌/月刊コミック 2026年12月号.cbz",
        "/sdcard/comics/[作者D] 机の上の小さな宇宙 (1).cbz",
        "/sdcard/comics/星の図書館/[作者B] 星の図書館 第06巻.cbz",
        "/sdcard/comics/画集/春の色.cbz",
        "/sdcard/comics/[作者E] 夜明けのゲーム実況者 第02巻 [DL版].cbz",
        "/sdcard/comics/読み切り集 その一.cbz",
        "/sdcard/comics/[作者A] 冒険の物語/[作者A] 冒険の物語 第02巻.cbz",
        "/sdcard/comics/英語/Another Very Long English Title for Checking the Wrap Vol.10.cbz",
        "/sdcard/comics/短編/猫と時計.cbz",
        "/sdcard/comics/星の図書館/[作者B] 星の図書館 第05巻.cbz",
        "/sdcard/comics/[作者F] 図書委員の放課後 上.cbz",
        "/sdcard/comics/[作者F] 図書委員の放課後 下.cbz",
        "/sdcard/comics/短編/雨の日の図書館.cbz",
        "/sdcard/comics/[作者G] 最後の一冊.cbz",
    };
    static const int kPages[][2] = {{11, 64},  {189, 190}, {0, 172},  {44, 120}, {9, 10},  {30, 180},  {200, 312},
                                    {-1, 0},   {171, 172}, {15, 40},  {87, 210}, {5, 99},  {63, 64},   {12, 230},
                                    {3, 24},   {171, 172}, {50, 160}, {0, 160},  {7, 30},  {101, 140}};
    static const char* const kWhen[] = {"2026-11-28 21:05", "2026-11-28 08:12", "2026-11-27 23:40",
                                        "2026-11-27 19:02", "2026-11-26 22:15", "2026-11-25 07:30"};
    std::vector<shelf::HomeView::Book> books;
    for (int i = 0; i < count && i < 20; ++i) {
        shelf::HomeView::Book b;
        b.path = kPaths[i];
        b.page = kPages[i][0];
        b.page_count = kPages[i][1];
        b.when = clock ? kWhen[i % 6] : "-";
        books.push_back(b);
    }
    return books;
}

bool Overlap(const ui::Rect& a, const ui::Rect& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

void CheckLayout(const std::string& name, const shelf::HomeView& home) {
    const auto parts = home.Parts();
    bool inside = true, apart = true;
    std::string where;
    for (size_t i = 0; i < parts.size(); ++i) {
        const ui::Rect& r = parts[i].second;
        if (r.x < 0 || r.y < 0 || r.x + r.w > kW || r.y + r.h > kH) {
            inside = false;
            where += " " + parts[i].first + "(off)";
        }
        for (size_t j = i + 1; j < parts.size(); ++j) {
            if (Overlap(r, parts[j].second)) {
                apart = false;
                where += " " + parts[i].first + "/" + parts[j].first;
            }
        }
    }
    Check(inside, name + ": everything on the screen" + (inside ? "" : where));
    Check(apart, name + ": nothing overlaps" + (apart ? "" : where));
}

const ui::Rect* Part(const std::vector<std::pair<std::string, ui::Rect>>& parts, const std::string& name) {
    for (const auto& p : parts)
        if (p.first == name) return &p.second;
    return nullptr;
}

struct Case {
    std::string name;
    int count;
    int selected;
    bool clock;
    bool covers; // the large covers made (else the thumbnails stretched)
};

} // namespace

int main(int argc, char** argv) {
    if (argc != 2 && argc != 3) {
        std::fprintf(stderr, "usage: home_sample OUT_DIR [COVER_DIR]\n");
        return 2;
    }
    const std::string out = std::string(argv[1]) + "/";
    const std::vector<shelf::HomeView::Book> all = History(20, true);
    std::vector<Packed> smalls;
    for (int i = 0; i < 20; ++i) {
        const int n = i % 18;
        char name[32];
        Packed t, b, s;
        if (argc == 3) {
            std::snprintf(name, sizeof(name), "/thumb_%02d.pgm", n);
            t = ReadPgm(argv[2] + std::string(name), shelf::kThumbW, shelf::kThumbH);
            std::snprintf(name, sizeof(name), "/big_%02d.pgm", n);
            b = ReadPgm(argv[2] + std::string(name), shelf::kCoverW, shelf::kCoverH);
            std::snprintf(name, sizeof(name), "/small_%02d.pgm", n);
            s = ReadPgm(argv[2] + std::string(name), 100, 140);
        }
        if (t.empty()) t = Pattern(shelf::kThumbW, shelf::kThumbH, n);
        if (b.empty()) b = Pattern(shelf::kCoverW, shelf::kCoverH, n);
        g_thumbs[all[static_cast<size_t>(i)].path] = t;
        g_covers[all[static_cast<size_t>(i)].path] = b;
        smalls.push_back(s);
    }
    // One book without a thumbnail yet (its title instead).
    g_thumbs.erase(all[16].path);

    const Case cases[] = {
        {"reading", 20, 0, true, true},
        {"finished_noclock", 20, 1, false, true},   // 190 / 190
        {"page2", 20, 13, true, true},              // a long English title, the second page
        {"few", 2, 1, true, true},
        {"stretched_cover", 20, 0, true, false},    // no large cover yet: the thumbnail stretched
        {"top_folder_book", 20, 3, true, true},     // in the bookshelf's top folder: no folder name
        {"never_opened", 20, 7, true, true},        // no saved place: no pages line
        {"no_thumb", 20, 16, true, false},          // neither picture: the title
    };
    for (const Case& k : cases) {
        shelf::HomeView home;
        home.SetLoaders(SampleThumb, SampleCover);
        home.SetRoot(kRoot);
        home.SetBattery(84, false);
        home.SetClock(k.clock ? 21 : -1, k.clock ? 5 : -1);
        home.SetBooks(History(k.count, k.clock));
        home.Select(k.selected);
        g_no_covers = !k.covers;
        Frame f;
        home.Draw(f.canvas);
        CheckLayout(k.name, home);
        WritePgm(f.canvas, out + "home_" + k.name + ".pgm");
    }
    g_no_covers = false;

    // ---- The part's behaviour.
    {
        shelf::HomeView home;
        home.SetLoaders(SampleThumb, SampleCover);
        home.SetRoot(kRoot);
        home.SetBooks(History(20, true));
        Check(home.Selected() == 0 && home.Page() == 0 && home.PageCount() == 2, "20 books: 2 pages, the newest selected");
        const auto parts = home.Parts();
        const ui::Rect* cover = Part(parts, "cover");
        const ui::Rect* show = Part(parts, "show in shelf");
        const ui::Rect* shelf_button = Part(parts, "shelf button");
        const ui::Rect* first = Part(parts, "cover 1");
        const ui::Rect* seventh = Part(parts, "cover 7");
        Check(cover && show && shelf_button && first && seventh, "the parts are named");
        using K = shelf::HomeView::HitKind;
        if (cover && show && shelf_button && first && seventh) {
            Check(home.HitTest(cover->x + 50, cover->y + 50).kind == K::Open, "a tap on the large cover opens");
            Check(home.HitTest(500, 300).kind == K::Open, "a tap on the information side opens");
            Check(home.HitTest(show->x + 10, show->y + 10).kind == K::ShowInShelf, "本棚で見る");
            Check(home.HitTest(shelf_button->x + 5, shelf_button->y + 5).kind == K::Shelf, "the header's 本棚 button");
            Check(home.HitTest(30, 30).kind == K::None, "the header's title: nothing");
            const shelf::HomeView::Hit h = home.HitTest(seventh->x + 20, seventh->y + 20);
            Check(h.kind == K::Book && h.index == 6, "a tap on the seventh cover hits it");
            Check(home.HitTest(first->x + 10, first->y + 10).index == 0, "...and the first");
            // A tap: the selected cover (the first, on coming) opens; another selects.
            Check(home.Selected() == 0, "coming to the screen: the first book selected");
            const shelf::HomeView::Hit t0 = home.TapTarget(first->x + 10, first->y + 10);
            Check(t0.kind == K::Open && t0.index == 0, "a tap on the selected cover opens it");
            const shelf::HomeView::Hit t6 = home.TapTarget(seventh->x + 20, seventh->y + 20);
            Check(t6.kind == K::Book && t6.index == 6, "a tap on another cover selects it");
            Check(home.TapTarget(cover->x + 50, cover->y + 50).kind == K::Open, "the large cover still opens");
            Check(home.HitTest(first->x + 10, first->y + 10).kind == K::Book, "a hold on the selected cover: still the book (its menu)");
            if (home.Select(6)) {
                Check(home.TapTarget(seventh->x + 20, seventh->y + 20).kind == K::Open, "the seventh selected: its tap opens");
                Check(home.TapTarget(first->x + 10, first->y + 10).kind == K::Book, "...and the first only selects");
            } else {
                Check(false, "select the seventh");
            }
            home.SelectNewest();
        }
        Check(home.Select(6) && home.Selected() == 6 && !home.Select(6) && !home.Select(20), "select; again or out of range: no");
        Check(home.Turn(+1) && home.Selected() == 10 && home.Page() == 1, "the next page: its first book selected");
        Check(!home.Turn(+1) && home.Turn(-1) && home.Selected() == 0, "no page after the last; back to the first");
        Check(home.WantedThumbs().size() == 10u && home.Paths().size() == 20u, "the page's thumbnails, every book's cover");
        home.Select(13);
        std::vector<shelf::HomeView::Book> fewer = History(20, true);
        fewer.erase(fewer.begin()); // the newest removed from the history
        home.SetBooks(fewer);
        Check(home.Selected() == 12 && home.SelectedBook()->path == History(20, true)[13].path,
              "a new list keeps the selected book");
        fewer.erase(fewer.begin() + 12); // the selected one removed
        home.SetBooks(fewer);
        Check(home.Selected() == 0, "the selected book gone: the newest selected");

        // Which book is selected (docs/home-ja.md).
        // Coming to the screen: the newest, page 1, whatever was selected before.
        std::vector<shelf::HomeView::Book> books = History(20, true);
        home.SetBooks(books);
        home.Select(13);
        home.SetBooks(books); // the history read again (a book read meanwhile)
        home.SelectNewest();
        Check(home.Selected() == 0 && home.Page() == 0, "coming to the screen: the newest book, page 1");
        // Staying on it (a panel, the settings, a sleep): the history read
        // again keeps the selected book and its page.
        home.Select(13);
        home.SetBooks(books);
        Check(home.Selected() == 13 && home.Page() == 1, "staying on the screen: the same book, the same page");
        // The selected book removed from the history: the book now at its place.
        std::vector<shelf::HomeView::Book> removed = books;
        removed.erase(removed.begin() + 13);
        home.SetBooks(removed, shelf::HomeView::WhenGone::SamePlace);
        Check(home.Selected() == 13 && home.SelectedBook()->path == books[14].path,
              "the selected book removed: the next one, at its place");
        // ...the last one removed: the one before.
        home.SetBooks(books);
        home.Select(19);
        removed = books;
        removed.pop_back();
        home.SetBooks(removed, shelf::HomeView::WhenGone::SamePlace);
        Check(home.Selected() == 18 && home.SelectedBook()->path == books[18].path,
              "the last book selected and removed: the one before");
        // Another book removed: the selection stays on its book.
        home.SetBooks(books);
        home.Select(13);
        removed = books;
        removed.erase(removed.begin() + 2);
        home.SetBooks(removed, shelf::HomeView::WhenGone::SamePlace);
        Check(home.Selected() == 12 && home.SelectedBook()->path == books[13].path,
              "another book removed: the same book stays selected");
        // The count lowered (the selected book cut off): the newest.
        home.SetBooks(books);
        home.Select(15);
        home.SetBooks(std::vector<shelf::HomeView::Book>(books.begin(), books.begin() + 10));
        Check(home.Selected() == 0, "the count lowered past the selected book: the newest");
        shelf::HomeView empty;
        empty.SetBooks({});
        Check(empty.Empty() && empty.SelectedBook() == nullptr && empty.PageCount() == 1 &&
                  empty.HitTest(300, 300).kind == K::None,
              "no books: nothing selected, taps do nothing");
    }
    Check(shelf::HomeFolderName("/sdcard/comics/a.cbz", "/sdcard/comics").empty() &&
              shelf::HomeFolderName("/sdcard/comics/a.cbz", "/sdcard/comics/").empty(),
          "a book in the bookshelf's top folder: no folder name");
    Check(shelf::HomeFolderName("/sdcard/comics/星の図書館/b.cbz", "/sdcard/comics") == "星の図書館" &&
              shelf::HomeFolderName("/other/x/c.cbz", "/sdcard/comics") == "x",
          "a book in a folder: the folder's name");
    {
        // A flat gray stays the same gray through the shrink and the stretch.
        Packed gray(shelf::kThumbBytes, 0x77), small(120 * 168 / 2), big(shelf::kCoverBytes);
        shelf::ShrinkPacked(gray.data(), shelf::kThumbW, shelf::kThumbH, small.data(), 120, 168);
        shelf::StretchPacked(gray.data(), shelf::kThumbW, shelf::kThumbH, big.data(), shelf::kCoverW, shelf::kCoverH);
        Check(std::all_of(small.begin(), small.end(), [](uint8_t v) { return v == 0x77; }) &&
                  std::all_of(big.begin(), big.end(), [](uint8_t v) { return v == 0x77; }),
              "shrink and stretch keep a flat gray");
        // Black up to x 102, white after: the pixel over the edge (100..101.7)
        // is black for 1 px of 1.67 (15 * 0.67 / 1.67 = 6).
        Packed halves(shelf::kThumbBytes);
        for (int y = 0; y < shelf::kThumbH; ++y)
            for (int x = 0; x < shelf::kThumbW; x += 2) halves[(y * shelf::kThumbW + x) / 2] = x < 100 ? 0x00 : x == 100 ? 0x0F : 0xFF;
        shelf::ShrinkPacked(halves.data(), shelf::kThumbW, shelf::kThumbH, small.data(), 120, 168);
        Check(LevelAt(small, 120, 10, 80) == 0 && LevelAt(small, 120, 110, 80) == 15 && LevelAt(small, 120, 60, 80) == 6,
              "the shrink: black, white, and the area average over the edge");
    }

    // ---- The integer shrink and stretch (F1 / F4) against the
    // double ones they replaced: at most 1 level apart, on the samples'
    // thumbnails and on noise; and the time of 10 shrinks (one page).
    {
        std::vector<Packed> pictures;
        for (int i = 0; i < 16; ++i) pictures.push_back(g_thumbs[all[static_cast<size_t>(i)].path]);
        std::mt19937 rng(7);
        for (int k = 0; k < 4; ++k) {
            Packed noise(shelf::kThumbBytes);
            for (uint8_t& v : noise) v = static_cast<uint8_t>(rng());
            pictures.push_back(noise);
        }
        int shrink_most = 0, stretch_most = 0;
        long shrink_count = 0, stretch_count = 0;
        Packed small(120 * 168 / 2), big(shelf::kCoverBytes);
        for (const Packed& p : pictures) {
            shelf::ShrinkPacked(p.data(), shelf::kThumbW, shelf::kThumbH, small.data(), 120, 168);
            const auto d = Difference(small, ShrinkDouble(p, shelf::kThumbW, shelf::kThumbH, 120, 168), 120, 168);
            shrink_most = std::max(shrink_most, d.first);
            shrink_count += d.second;
            shelf::StretchPacked(p.data(), shelf::kThumbW, shelf::kThumbH, big.data(), shelf::kCoverW, shelf::kCoverH);
            const auto e = Difference(big, StretchDouble(p, shelf::kThumbW, shelf::kThumbH, shelf::kCoverW, shelf::kCoverH),
                                      shelf::kCoverW, shelf::kCoverH);
            stretch_most = std::max(stretch_most, e.first);
            stretch_count += e.second;
        }
        std::printf("     shrink: %ld pixels differ from the double version (most %d level); stretch: %ld (most %d)\n",
                    shrink_count, shrink_most, stretch_count, stretch_most);
        Check(shrink_most <= 1, "the integer shrink: within 1 level of the double one (" + std::to_string(pictures.size()) + " pictures)");
        Check(stretch_most <= 1, "the integer stretch: within 1 level of the double one");
        using Clock = std::chrono::steady_clock;
        const auto t0 = Clock::now();
        for (int i = 0; i < 10; ++i) shelf::ShrinkPacked(pictures[i].data(), shelf::kThumbW, shelf::kThumbH, small.data(), 120, 168);
        const auto t1 = Clock::now();
        for (int i = 0; i < 10; ++i) small = ShrinkDouble(pictures[i], shelf::kThumbW, shelf::kThumbH, 120, 168);
        const auto t2 = Clock::now();
        for (int i = 0; i < 10; ++i) shelf::StretchPacked(pictures[i].data(), shelf::kThumbW, shelf::kThumbH, big.data(), shelf::kCoverW, shelf::kCoverH);
        const auto t3 = Clock::now();
        for (int i = 0; i < 10; ++i) big = StretchDouble(pictures[i], shelf::kThumbW, shelf::kThumbH, shelf::kCoverW, shelf::kCoverH);
        const auto t4 = Clock::now();
        auto us = [](Clock::duration d) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(d).count()); };
        std::printf("     PC time, 10 pictures: shrink %lld us (double %lld us), stretch %lld us (double %lld us)\n",
                    us(t1 - t0), us(t2 - t1), us(t3 - t2), us(t4 - t3));
    }

    // ---- The kept pictures (F2): a second draw reads nothing; a picture
    // made later is found by RefreshPictures() (F5).
    {
        shelf::HomeView home;
        home.SetLoaders(CountingThumb, SampleCover);
        home.SetRoot(kRoot);
        home.SetBooks(History(20, true));
        Frame f;
        home.Draw(f.canvas);
        const int first_reads = g_reads;
        const shelf::HomeView::DrawStats first = home.LastStats();
        home.Draw(f.canvas);
        const shelf::HomeView::DrawStats second = home.LastStats();
        Check(first.thumbs_read == 10 && first_reads == 10, "the first draw reads the page's 10 thumbnails");
        Check(g_reads == first_reads && second.thumbs_read == 0 && second.thumbs_kept == 10 && second.cover_kept,
              "the second draw reads nothing (the small covers and the large cover kept)");
        Check(home.RefreshPictures() == 0 && g_reads == first_reads, "nothing missing: nothing read again");
        home.Select(16);
        home.Draw(f.canvas); // (page 2: book 17 has no thumbnail)
        const std::string missing = all[16].path;
        g_thumbs[missing] = Pattern(shelf::kThumbW, shelf::kThumbH, 3);
        const int changed = home.RefreshPictures();
        Check((changed & shelf::HomeView::kBottom) != 0, "a thumbnail made for the page: the covers drawn again");
        g_thumbs.erase(missing);
        home.Select(10);
        home.Draw(f.canvas);
        Check(home.RefreshPictures() == 0, "a large cover of a book not selected: nothing to draw");
        g_no_covers = true;
        home.ForgetPictures();
        home.Draw(f.canvas); // the top: the thumbnail stretched
        g_no_covers = false;
        Check(home.RefreshPictures() == shelf::HomeView::kTop, "the selected book's large cover made: the top drawn again");
    }

    // The small covers side by side at x2, for home_look_thumbs_compare.png:
    // S2 from the thumbnail (the area average, as the screen makes them),
    // and 100 x 140 from the picture directly (the samples' S1, for scale).
    {
        Frame z;
        z.canvas.Fill(kWhite);
        const char* const heads[] = {"S2 サムネイルから（採用）", "S1 元の絵から（参考）"};
        const int xs[] = {8, 330};
        for (int col = 0; col < 2; ++col) z.canvas.DrawText(xs[col], 4, heads[col], kBlack, ui_font::Size::Small);
        for (int row = 0; row < 3; ++row) {
            const int i = row * 4 + 1;
            const int y = 44 + row * 380;
            Packed small(120 * 168 / 2);
            shelf::ShrinkPacked(g_thumbs[all[static_cast<size_t>(i)].path].data(), shelf::kThumbW, shelf::kThumbH,
                                small.data(), 120, 168);
            for (int py = 0; py < 168; ++py)
                for (int px = 0; px < 120; ++px) z.canvas.FillRect({xs[0] + px * 2, y + py * 2, 2, 2}, LevelAt(small, 120, px, py));
            if (!smalls[static_cast<size_t>(i)].empty()) {
                for (int py = 0; py < 140; ++py)
                    for (int px = 0; px < 100; ++px)
                        z.canvas.FillRect({xs[1] + px * 2, y + py * 2, 2, 2}, LevelAt(smalls[static_cast<size_t>(i)], 100, px, py));
            }
        }
        WritePgm(z.canvas, out + "compare.pgm");
    }
    std::printf(g_failures == 0 ? "ALL OK\n" : "%d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
