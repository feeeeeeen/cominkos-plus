/**
 * @file psram_gate.h
 * @brief Keeps heavy PSRAM traffic out of panel work.
 *
 * A panel update reads the difference frame from PSRAM for every phase
 * (about 68 MB/s of the ~100 MB/s PSRAM gives). Background page work that
 * streams PSRAM at full speed starves its line feeders: "line buffer
 * underrun", the update fails midway (docs/display-ja.md). Every
 * failure whose background stage was logged came during the resize
 *, which runs on two tasks at once.
 *
 * Heavy steps: each chunk of rows of the resize passes (both workers;
 * page_image::g_rowChunkBegin / End) and the PPA shrink (hw_image.cc).
 * Holds: each panel update (viewer/page_view.cc). While a hold is in, heavy
 * steps wait; a hold waits for the heavy steps in progress (a chunk of rows:
 * about a millisecond; the PPA shrink: tens of ms). Heavy steps may run
 * together.
 *
 * Do not wait for the page cache worker while holding.
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void PsramGate_HeavyBegin(void);
void PsramGate_HeavyEnd(void);
void PsramGate_HoldBegin(void);
void PsramGate_HoldEnd(void);
/** @brief For the log: microseconds heavy steps spent in PsramGate_HeavyBegin() since boot. */
unsigned PsramGate_HeavyWaitUs(void);

#ifdef __cplusplus
}

/** @brief A heavy step for a scope. */
class PsramGateScope {
public:
    PsramGateScope() { PsramGate_HeavyBegin(); }
    ~PsramGateScope() { PsramGate_HeavyEnd(); }
    PsramGateScope(const PsramGateScope&) = delete;
    PsramGateScope& operator=(const PsramGateScope&) = delete;
};
#endif
