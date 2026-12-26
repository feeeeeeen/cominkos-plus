/**
 * @file compat.cc
 * @brief Implementations behind the skeleton stand-ins in main/compat/.
 */

#include "book_library.h"
#include "sd_access.h"

#include <atomic>
#include <chrono>
#include <mutex>

namespace sd_access {

namespace {
std::recursive_timed_mutex s_transition_mutex;
} // namespace

Transition::Transition(unsigned timeout_ms) {
    acquired_ = s_transition_mutex.try_lock_for(std::chrono::milliseconds(timeout_ms));
}

Transition::~Transition() {
    if (acquired_) s_transition_mutex.unlock();
}

} // namespace sd_access

namespace reader {

namespace {
std::atomic<bool> s_library_changed{false};
} // namespace

void InvalidateBookLibraryCache() {
    s_library_changed.store(true);
}

bool TakeBookLibraryChanged() {
    return s_library_changed.exchange(false);
}

} // namespace reader
