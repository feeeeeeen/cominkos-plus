/**
 * @file sd_access.h
 * @brief Skeleton stand-in for the vendor sd_access (storage/sd_access.h).
 *
 * The vendor gate also wraps every FatFS / VFS call (-Wl,--wrap) to drain
 * file access before standby or a USB switch. The skeleton keeps only the
 * part SdCardManager and UsbVirtualDisk need: Transition serializes mount
 * changes across tasks. The app itself must close its files before it asks
 * for a USB switch (see viewer::ReaderClose).
 */

#pragma once

namespace sd_access {

/** @brief Always false: the skeleton has no standby drain. */
inline bool IsQuiescing() { return false; }

/** @brief Mount state notification; nothing to invalidate in the skeleton. */
inline void SetMounted(bool /*mounted*/) {}

/** @brief Exclusive mount transition (recursive, so nested use in one task works). */
class Transition {
public:
    explicit Transition(unsigned timeout_ms = 1000);
    ~Transition();
    explicit operator bool() const { return acquired_; }
    Transition(const Transition&) = delete;
    Transition& operator=(const Transition&) = delete;

private:
    bool acquired_ = false;
};

/** @brief File access admission; always admitted in the skeleton. */
class Permit {
public:
    // User-provided so a scoped `Permit permit;` is not an unused variable.
    Permit() {}
    ~Permit() {}
    explicit operator bool() const { return true; }
    Permit(const Permit&) = delete;
    Permit& operator=(const Permit&) = delete;
};

} // namespace sd_access
