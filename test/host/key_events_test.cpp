// key_events_test.exe: the key presses kept while the main loop is blocked
// (main/app/key_events.h): the keys task's record (Pending), the
// loop's edges from it (EdgesFor) and its roles (Press), put together as in
// MainLoop() (app_main.cc). Times in ms here (the firmware's are us).

#include <cstdio>
#include <string>
#include <vector>

#include "key_events.h"

namespace ke = key_events;

namespace {

int g_failures = 0;

void Check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

constexpr int64_t kHold = 800; // the long press (kLongPressUs)

// One key and the main loop that reads it, as MainLoop() does.
struct Sim {
    ke::Pending pending;
    bool key_down = false; // the loop's
    ke::Press press;
    bool short_at_release = true; // BOOT; a volume key with a long role
    int64_t hold = kHold;         // 0: no long role
    std::vector<char> roles;      // 'S' short, 'L' long

    void Run(ke::Action a) {
        if (a == ke::Action::Short) roles.push_back('S');
        if (a == ke::Action::Long) roles.push_back('L');
    }
    // The keys task saw an edge.
    void Edge(bool down, int64_t t) { pending.OnEdge(down, t); }
    // One pass of the loop at `now`: the held check first, then the events.
    void Look(int64_t now) {
        if (key_down) Run(press.WhileDown(now, hold));
        const ke::Taken t = pending.Take();
        ke::Edge edges[ke::kMaxEdges];
        const int n = ke::EdgesFor(key_down, t, now, edges);
        for (int e = 0; e < n; ++e) {
            key_down = edges[e].down;
            Run(edges[e].down ? press.OnDown(edges[e].at_us, short_at_release)
                              : press.OnUp(edges[e].at_us, hold));
        }
    }
    std::string Roles() const { return std::string(roles.begin(), roles.end()); }
};

} // namespace

int main() {
    {
        Sim s; // press and release both while the loop was blocked
        s.Edge(true, 100);
        s.Edge(false, 250);
        s.Look(600);
        Check(s.Roles() == "S" && !s.key_down, "down+up while blocked: one short role (BOOT)");
    }
    {
        Sim s; // the same for a volume key without a long role (short at the press)
        s.short_at_release = false;
        s.hold = 0;
        s.Edge(true, 100);
        s.Edge(false, 200);
        s.Look(600);
        Check(s.Roles() == "S" && !s.key_down, "down+up while blocked: one short role (volume key)");
    }
    {
        Sim s; // two quick presses while blocked: one
        s.Edge(true, 100);
        s.Edge(false, 180);
        s.Edge(true, 260);
        s.Edge(false, 330);
        s.Look(600);
        Check(s.Roles() == "S" && !s.key_down, "two quick presses while blocked: one short role");
        s.Look(700);
        Check(s.Roles() == "S", "  nothing more at the next look");
    }
    {
        Sim s; // four volume presses while blocked: one page turn
        s.short_at_release = false;
        s.hold = 0;
        for (int i = 0; i < 4; ++i) {
            s.Edge(true, 100 + i * 100);
            s.Edge(false, 150 + i * 100);
        }
        s.Look(600);
        Check(s.Roles() == "S", "four volume presses while blocked: one");
    }
    {
        Sim s; // held past the long time and released, all while blocked
        s.Edge(true, 100);
        s.Edge(false, 1000);
        s.Look(1100);
        Check(s.Roles() == "L" && !s.key_down, "held 900 ms while blocked: the long role once, no short");
        s.Look(1200);
        Check(s.Roles() == "L", "  nothing more at the next look");
    }
    {
        Sim s; // held past the long time while blocked, still held when seen
        s.Edge(true, 100);
        s.Look(1000); // down seen with its recorded time
        Check(s.Roles() == "" && s.key_down, "held while blocked, seen down: nothing yet");
        s.Look(1010); // the held check at the next pass
        Check(s.Roles() == "L", "  the long role at the next pass (from the recorded time)");
        s.Edge(false, 1500);
        s.Look(1520);
        Check(s.Roles() == "L" && !s.key_down, "  the release does nothing");
    }
    {
        Sim s; // press seen, release seen later (as before)
        s.Edge(true, 100);
        s.Look(110);
        Check(s.Roles() == "" && s.key_down, "press seen at once: BOOT waits for the release");
        s.Edge(false, 300);
        s.Look(310);
        Check(s.Roles() == "S" && !s.key_down, "  release seen at once: one short role");
    }
    {
        Sim s; // a long press seen while held (as before)
        s.Edge(true, 100);
        s.Look(110);
        s.Look(500);
        Check(s.Roles() == "", "held 400 ms: nothing");
        s.Look(910);
        Check(s.Roles() == "L", "held 810 ms: the long role");
        s.Look(1500);
        Check(s.Roles() == "L", "  once");
        s.Edge(false, 1600);
        s.Look(1610);
        Check(s.Roles() == "L" && !s.key_down, "  the release does nothing");
    }
    {
        Sim s; // down-up-down while blocked: one press, the key ends down
        s.Edge(true, 100);
        s.Edge(false, 200);
        s.Edge(true, 300);
        s.Look(600);
        Check(s.Roles() == "" && s.key_down, "down-up-down while blocked: ends down, nothing yet");
        s.Look(1150);
        Check(s.Roles() == "L", "  the long role counts from the last press (300 -> 1150)");
    }
    {
        Sim s; // a held key's release and a new press while blocked
        s.Edge(true, 100);
        s.Look(110);
        s.Edge(false, 300);
        s.Edge(true, 400);
        s.Edge(false, 500);
        s.Look(800);
        Check(s.Roles() == "SS" && !s.key_down, "held, then up-down-up while blocked: its release and one press");
    }
    {
        Sim s; // a held key's release, then a press still held
        s.Edge(true, 100);
        s.Look(110);
        s.Edge(false, 300);
        s.Edge(true, 400);
        s.Look(800);
        Check(s.Roles() == "S" && s.key_down, "held, then up-down while blocked: its release, ends down");
        s.Edge(false, 900);
        s.Look(910);
        Check(s.Roles() == "SS" && !s.key_down, "  then its own release");
    }
    {
        Sim s; // the loop thinks the key is down, the keys task was reset (a wake)
        s.Edge(true, 100);
        s.Look(110);
        s.pending.Reset(false); // MetalioKeys_ResumeAfterSleep() with the key up
        s.Look(5000);
        Check(!s.key_down, "reset with the key up: the loop ends up");
    }
    {
        Sim s; // a press before the sleep is not done at the wake
        s.Edge(true, 100);
        s.Edge(false, 200);
        s.pending.Reset(false); // MetalioKeys_MaskForSleep() / ResumeAfterSleep()
        s.Look(5000);
        Check(s.Roles() == "" && !s.key_down, "press before the sleep: dropped at the wake");
    }
    {
        Sim s; // a key held across the reset: only a state, its release does nothing new
        s.pending.Reset(true);
        s.Look(100);
        Check(s.key_down, "held at the reset: the loop sees it down");
        s.Edge(false, 400);
        s.Look(410);
        Check(!s.key_down, "  its release brings it up");
    }
    {
        // EdgesFor: the order and the times
        ke::Pending p;
        p.OnEdge(true, 10);
        p.OnEdge(false, 20);
        ke::Edge e[ke::kMaxEdges];
        const int n = ke::EdgesFor(false, p.Take(), 99, e);
        Check(n == 2 && e[0].down && e[0].at_us == 10 && !e[1].down && e[1].at_us == 20,
              "EdgesFor: down at 10, then up at 20");
        Check(!p.Any() && !p.Take().DownNow(), "  nothing left, the key up");
    }
    {
        // a second down or up without the other between (a lost edge): no stuck key
        ke::Pending p;
        p.OnEdge(true, 10);
        p.OnEdge(true, 20);
        ke::Taken t = p.Take();
        Check(t.pressed && t.pressed_us == 10 && t.DownNow(), "second down: ignored");
        p.OnEdge(false, 30);
        p.OnEdge(false, 40);
        t = p.Take();
        Check(t.released && t.released_us == 30 && !t.DownNow(), "second up: ignored");
    }

    std::printf("%s (%d failed)\n", g_failures == 0 ? "all ok" : "FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
