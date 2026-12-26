/**
 * @file screen_cycle.h
 * @brief Where the role ホーム goes from a top screen (stage E4,
 *        docs/home-ja.md 6.): home ->
 *        the comics' bookshelf -> the EPUB bookshelf ("書籍") -> home. The
 *        home screen is left out while the history is empty, the EPUB
 *        bookshelf while its folder holds no EPUB (then home <-> the
 *        comics' bookshelf, as before stage E4). Reading: home, as before
 *        (not here). Header only (the host tests check it).
 */
#pragma once

namespace screen_cycle {

enum class Screen { Home, Comics, Books };

/**
 * @brief The screen after `from`. Comics when neither of the others is
 *        there (the comics' bookshelf's top folder, as before: the caller
 *        goes there, or stays when it is there).
 */
inline Screen Next(Screen from, bool has_history, bool has_books) {
    switch (from) {
        case Screen::Home:
            return Screen::Comics;
        case Screen::Comics:
            if (has_books) return Screen::Books;
            return has_history ? Screen::Home : Screen::Comics;
        case Screen::Books:
            return has_history ? Screen::Home : Screen::Comics;
    }
    return Screen::Comics;
}

/** @brief The screen at a start without a book to reopen (the setting "起動時の画面": 0 home, 1 本棚, 2 書籍). */
inline Screen AtStart(int setting, bool has_history, bool has_books) {
    if (setting == 0 && has_history) return Screen::Home;
    if (setting == 2 && has_books) return Screen::Books;
    return Screen::Comics;
}

}  // namespace screen_cycle
