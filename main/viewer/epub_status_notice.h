/**
 * @file epub_status_notice.h
 * @brief The status bar of the EPUB page on screen once its chapter is laid
 *        out (docs/epub-ja.md). A page shown before its
 *        chapter is laid out has no page count ("7" for "7/287") and a
 *        provisional chapter number; when the worker finishes the chapter it
 *        sends the page's numbers again, and the main task redraws the status
 *        bar's band alone when they changed and the page is still on screen.
 *
 * Header only, no device code: test/host/epub_ui_test.cpp checks it.
 */
#pragma once

namespace epub_view {

/** @brief What the status bar shows of a page. */
struct StatusNumbers {
    int spine = -1;
    int page = -1;
    int page_count = -1;  // -1: the chapter still being laid out
    int first_char = 0;
    int chapter = 0;
    int chapter_count = 0;
    int permille = 0;
};

/**
 * @brief A notice from the worker (`notice`, the numbers of the page it
 *        names) onto the page on screen (`shown`).
 * @return true when it is that page and its numbers changed (`shown` takes
 *         them): the bar on screen is out of date. false: another page (the
 *         reader moved on; its own numbers came with it) or nothing new.
 */
inline bool ApplyStatusNotice(StatusNumbers* shown, const StatusNumbers& notice) {
    if (notice.spine != shown->spine || notice.page != shown->page) return false;
    if (notice.page_count == shown->page_count && notice.chapter == shown->chapter &&
        notice.chapter_count == shown->chapter_count && notice.permille == shown->permille) {
        return false;
    }
    *shown = notice;
    return true;
}

}  // namespace epub_view
