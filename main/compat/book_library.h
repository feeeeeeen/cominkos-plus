/**
 * @file book_library.h
 * @brief Skeleton stand-in for the vendor reader/book_library.h.
 *
 * UsbVirtualDisk calls InvalidateBookLibraryCache() when the SD card comes
 * back from the USB host, since the PC may have changed the books.
 */

#pragma once

namespace reader {

/** @brief Mark the book list as possibly changed (called by UsbVirtualDisk). */
void InvalidateBookLibraryCache();

/** @brief Whether the list was marked changed since the last call (clears the mark). */
bool TakeBookLibraryChanged();

} // namespace reader
