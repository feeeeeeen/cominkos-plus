/**
 * @file resume_book.h
 * @brief The book to open at the next start (docs/power-ja.md 2.2).
 *
 * READER_DATA_DIR/resume.txt: the book's full path on one line (UTF-8,
 * ending in "\n"). Written when the device sleeps or powers off while a book
 * is open (the settings screen over a book counts as reading); removed when
 * it sleeps or powers off from the bookshelf. Taken (read and removed) once
 * at boot, before the book is opened: a book that cannot be opened, or that
 * brings the device down, is not tried again at every start.
 *
 * The deep sleep keeps its own note in RTC memory (deep_sleep.h); this file
 * also covers a power off, a flat battery while asleep, and the power-off
 * timer ending the sleep. Not the bookshelf's bookmark (shelf/last_book.h).
 *
 * Main task only. No ESP-IDF calls but the log (the host test builds it).
 */

#pragma once

#include <string>

namespace resume_book {

/**
 * @brief Record `path` as the book to open at the next start.
 * @return False when the file could not be written (or `path` is not one line)
 */
bool Record(const std::string& path);

/** @brief No book at the next start (the file removed; true when there is none). */
bool Clear();

/** @brief The recorded book, or "" when there is none; the record is removed first. */
std::string Take();

} // namespace resume_book
