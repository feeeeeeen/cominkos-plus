// PC check of main/app/kept_screen (MSVC, see build.cmd): the light sleep's
// kept screen (docs/power-ja.md). When the kept frame is
// shown at the wake, and when the page the book opens at (without an update)
// counts as the one on the panel, or is redrawn.
#include <cstdio>
#include <string>

#include "kept_screen.h"

using kept_screen::Kind;
using kept_screen::Meta;

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

bool Shown(const Meta& m, bool there, uint32_t crc_now, const std::string& book) {
    return kept_screen::WhyNotShown(m, there, crc_now, book)[0] == '\0';
}

Meta BookPage() {
    Meta m;
    m.kind = Kind::Book;
    m.book = "/sdcard/comics/a.cbz";
    m.page = 12;
    m.half = 0;
    m.split = false;
    m.page_count = 200;
    m.crc = 0x12345678u;
    return m;
}

} // namespace

int main() {
    const std::string book = "/sdcard/comics/a.cbz";

    // Showing at the wake.
    Meta none;
    Check(!Shown(none, false, 0, book), "nothing kept: the usual path");
    Check(!Shown(none, true, 0, ""), "nothing kept (a frame without a kind): the usual path");

    Meta m = BookPage();
    Check(Shown(m, true, m.crc, book), "book page kept, unchanged, same book: shown");
    Check(!Shown(m, false, m.crc, book), "book page, the frame gone: not shown");
    Check(!Shown(m, true, m.crc ^ 1u, book), "book page, the frame's CRC changed: not shown");
    Check(!Shown(m, true, m.crc, "/sdcard/comics/b.cbz"), "book page, another book to open: not shown");
    Check(!Shown(m, true, m.crc, ""), "book page, no book to open: not shown");
    Meta out = m;
    out.page = 200;
    Check(!Shown(out, true, out.crc, book), "page past the end: not shown");
    Meta half = m;
    half.half = 1;
    Check(!Shown(half, true, half.crc, book), "second half of an image not split: not shown");
    half.split = true;
    Check(Shown(half, true, half.crc, book), "second half of a split image: shown");

    Meta shelf;
    shelf.kind = Kind::Shelf;
    shelf.crc = 7;
    Check(Shown(shelf, true, 7, ""), "bookshelf kept, no book: shown");
    Check(!Shown(shelf, true, 7, book), "bookshelf kept, a book left open under it: not shown");
    Check(!Shown(shelf, true, 8, ""), "bookshelf, the frame's CRC changed: not shown");

    Meta home;
    home.kind = Kind::Home;
    home.crc = 9;
    Check(Shown(home, true, 9, ""), "home screen kept, no book: shown");
    Check(!Shown(home, true, 9, book), "home screen kept, a book left open under it: not shown");
    Check(!Shown(home, true, 10, ""), "home screen, the frame's CRC changed: not shown");
    Check(!kept_screen::SameScreen(home, 0, 0, true, home.crc), "the home screen is never a book page");

    // After the book opened without an update.
    Check(kept_screen::SameScreen(m, 12, 0, true, m.crc), "same page, half and frame: kept as it is");
    Check(!kept_screen::SameScreen(m, 12, 0, true, m.crc ^ 1u), "another frame (settings, store): redrawn");
    Check(!kept_screen::SameScreen(m, 13, 0, true, m.crc), "opened at another page: redrawn");
    Check(!kept_screen::SameScreen(half, 12, 0, true, half.crc), "the image no longer split: redrawn");
    Check(kept_screen::SameScreen(half, 12, 1, true, half.crc), "the second half again: kept as it is");
    Check(!kept_screen::SameScreen(m, 12, 0, false, m.crc), "the page not taken: redrawn");
    Check(!kept_screen::SameScreen(shelf, 0, 0, true, shelf.crc), "the bookshelf is never a book page");

    std::printf(g_failures == 0 ? "ALL OK\n" : "%d FAILED\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
