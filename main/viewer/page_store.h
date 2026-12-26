/**
 * @file page_store.h
 * @brief Prepared pages kept on the SD card (docs/page-pipeline-ja.md
 *        12.): a page shown once is read back next time
 *        instead of being decoded and converted again.
 *
 * One file per book, READER_DATA_DIR/pages/<FNV-1a of the path>.pgs:
 *   header (32 B): "CIPG", version, 3 spare, page count (u32), frame bytes
 *                  (u32), key (u64), 8 spare
 *   page table:    page count x (offset u32, CRC32 u32); offset 0 = none.
 *                  With 見開きの分割 on: two entries a page (the
 *                  first screen, the second half of a split image; the
 *                  second's offset 1 = the image is not split), and the
 *                  header's count is twice the pages. Off: as before, so
 *                  the files of books read without it stay valid.
 *   frames:        appended as they are made (FrameBytes() each, raw)
 * A frame is written first, then its table entry, then the file is synced,
 * so a power cut leaves that page missing, never wrong (the CRC is checked
 * on reading). The key covers what the frames depend on: the image
 * settings, the book file's size and time, the frame size and this
 * format's version; when it changes the file is started again (the old
 * frames are dropped, as in ComInkOS).
 *
 * Space: SetLimitBytes() for all books (2 GB by default); when a book is opened and the total is
 * over it, the books read longest ago lose their files first
 * (READER_DATA_DIR/pages/recent.txt keeps the order).
 *
 * Open / Close / SetSettings run on the main task, Load / Save on the page
 * cache worker; a mutex keeps them apart.
 */

#pragma once

#include <cstdint>

#include "page_view.h"

namespace viewer {
namespace page_store {

/** @brief Whether pages are stored at all (a setting). */
void SetEnabled(bool enabled);
bool Enabled();

/** @brief Space for all books' stored pages (device setting "保存の上限"); 0 = no limit. */
void SetLimitBytes(int64_t bytes);

/** @brief The book was opened: use (or start) its file; make room if needed. */
void Open(const char* book_path, int page_count, const ViewSettings& settings);

/** @brief The book is closed (the cache worker has stopped). */
void Close();

/** @brief Image settings changed: the stored frames no longer match; start again. */
void SetSettings(const ViewSettings& settings);

/** @brief The key frames made with `settings` are stored under. */
uint64_t KeyFor(const ViewSettings& settings);

/**
 * @brief Read page `page` made under `key` into `frame` (FrameBytes()).
 * @param ms Optional; receives the read time
 * @param half 1: the second half of a split image (見開きの分割 on)
 * @return False when it is not stored (or the key no longer matches, or it is damaged)
 */
bool Load(int page, uint64_t key, uint8_t* frame, int* ms = nullptr, int half = 0);

/** @brief Store page `page` made under `key` (skipped when the key changed meanwhile). */
bool Save(int page, uint64_t key, const uint8_t* frame, int* ms = nullptr, int half = 0);

/** @brief With 見開きの分割 on: record that page `page` is not split (it has no second half). */
bool MarkSingle(int page, uint64_t key);

/**
 * @brief With 見開きの分割 on: what the store knows of page `page`.
 * @return 2 = split (both halves stored), 1 = not split, 0 = not known
 */
int Halves(int page, uint64_t key);

/** @brief Delete every stored page (settings: clear the reading cache). Returns the files deleted. */
int DeleteAll();

} // namespace page_store
} // namespace viewer
