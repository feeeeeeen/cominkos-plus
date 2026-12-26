// What a key did while the main loop was not looking (a panel update blocks
// it for about 0.5 s), kept so that a short press made in that time is not
// lost. Pure logic, no ESP-IDF: the keys task (metalio_keys.cc) records the
// edges, the main loop takes them (MainLoop() in app_main.cc); both parts
// are tested on the PC (test/host/key_events_test.cpp).
//
// One pending press per key (by design): presses
// made while the loop is blocked collapse into one, so the volume keys'
// page turns do not run on afterwards. What is kept since the last take:
//  - the release of a hold the loop already saw (it was down at the take);
//  - one press (the latest down edge) and, if it ended, its release.
// The key's state at the end is known from these, so the loop can always
// end in the key's real state (it never stays "down").

#pragma once

#include <stdint.h>

namespace key_events {

// What one key did since the last Take().
struct Taken {
    bool down_at_take = false; // the state the previous Take() left
    bool released = false;     // the hold seen at the previous take ended
    int64_t released_us = 0;
    bool pressed = false;      // a press began (the latest one, if several)
    int64_t pressed_us = 0;
    bool press_ended = false;  // that press was released too
    int64_t press_ended_us = 0;

    bool DownNow() const { return pressed ? !press_ended : down_at_take && !released; }
    bool Any() const { return released || pressed; }
};

// The keys task's side: one per key, changed under its lock.
class Pending {
public:
    // Forgets everything: the key is `down` now (init, the wake from a sleep).
    void Reset(bool down) {
        t_ = Taken();
        t_.down_at_take = down;
    }

    // A debounced edge of the key at `now_us`.
    void OnEdge(bool down, int64_t now_us) {
        if (down) {
            if (t_.DownNow()) return; // (a second down: nothing new)
            // A new press; an earlier one since the take (released) is
            // folded into it: one pending press.
            t_.pressed = true;
            t_.pressed_us = now_us;
            t_.press_ended = false;
            t_.press_ended_us = 0;
            return;
        }
        if (!t_.DownNow()) return; // (a second up)
        if (t_.pressed) {
            t_.press_ended = true;
            t_.press_ended_us = now_us;
        } else {
            t_.released = true;
            t_.released_us = now_us;
        }
    }

    // Hands what happened to the loop and starts again from the key's state.
    Taken Take() {
        const Taken out = t_;
        Reset(out.DownNow());
        return out;
    }

    bool Any() const { return t_.Any(); }

private:
    Taken t_;
};

// The main loop's side: the edges to run, in order, from the loop's own
// state `loop_down` to the key's state. Each edge changes the state; a
// missing edge (the loop and the keys task disagreed, e.g. after a wake)
// is made up at `now_us` so the loop ends in the key's state.
struct Edge {
    bool down;
    int64_t at_us;
};
constexpr int kMaxEdges = 4;

inline int EdgesFor(bool loop_down, const Taken& t, int64_t now_us, Edge out[kMaxEdges]) {
    int n = 0;
    bool cur = loop_down;
    const auto add = [&](bool down, int64_t at_us) {
        if (down == cur) return;
        out[n++] = Edge{down, at_us};
        cur = down;
    };
    if (t.released) add(false, t.released_us);
    if (t.pressed) {
        add(false, t.pressed_us); // (the loop thought it down: a release first)
        add(true, t.pressed_us);
        if (t.press_ended) add(false, t.press_ended_us);
    }
    add(t.DownNow(), now_us);
    return n;
}

// The main loop's press of a role key (BOOT, VOL+, VOL-): when it went
// down, whether its short role waits for the release (BOOT always; a
// volume key with a long role), and whether its long role was done (the
// release then does nothing).
enum class Action { None, Short, Long };

struct Press {
    int64_t down_us = 0;
    bool at_release = false;
    bool long_done = false;

    // The key went down at `at_us`: the short role now, unless it waits.
    Action OnDown(int64_t at_us, bool short_at_release) {
        down_us = at_us;
        at_release = short_at_release;
        long_done = false;
        return at_release ? Action::None : Action::Short;
    }

    // Still down at `now_us`: the long role (`hold_us` > 0; 0 = none) once
    // its time is up.
    Action WhileDown(int64_t now_us, int64_t hold_us) {
        if (hold_us <= 0 || long_done || now_us - down_us < hold_us) return Action::None;
        long_done = true;
        return Action::Long;
    }

    // The key went up at `at_us`. A release seen late (the loop was blocked)
    // of a press held long enough does the long role once, as if it had
    // been seen while held, and not the short one.
    Action OnUp(int64_t at_us, int64_t hold_us) {
        if (WhileDown(at_us, hold_us) == Action::Long) {
            long_done = false;
            return Action::Long;
        }
        if (long_done) {
            long_done = false;
            return Action::None;
        }
        return at_release ? Action::Short : Action::None;
    }
};

} // namespace key_events
