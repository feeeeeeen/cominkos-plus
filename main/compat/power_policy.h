/**
 * @file power_policy.h
 * @brief Skeleton stand-in for the vendor power_policy/power_policy.h.
 *
 * The skeleton has no standby, so the needs UsbVirtualDisk acquires and
 * releases have no effect; the count is kept for the log and later use.
 */

#pragma once

#include <atomic>

enum class PowerNeed {
    UsbVirtualDisk, // USB disk enabled: no idle standby
};

class PowerPolicy {
public:
    static PowerPolicy& GetInstance() {
        static PowerPolicy instance;
        return instance;
    }
    void Acquire(PowerNeed /*need*/) { held_.fetch_add(1); }
    void Release(PowerNeed /*need*/) { held_.fetch_sub(1); }
    /** @brief Whether any need is held (standby would be blocked). */
    bool AnyHeld() const { return held_.load() > 0; }

private:
    PowerPolicy() = default;
    std::atomic<int> held_{0};
};
