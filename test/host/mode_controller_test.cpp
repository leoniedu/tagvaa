// Host test for lib/power/mode_controller: paddling / idle, anchor circle, idle-fix back-off.
// c++ -std=c++17 -Wall -I lib/power lib/power/mode_controller.cpp test/host/mode_controller_test.cpp -o .pio/mode_controller_test && .pio/mode_controller_test
#include "mode_controller.h"

#include <cassert>
#include <cstdio>
#include <vector>

static const double LAT0 = -12.97, LON0 = -38.51;

static Fix fixAt(double lat, double lon, float speed) {
    Fix f;
    f.lat = lat;
    f.lon = lon;
    f.speed_ms = speed;
    f.sats = 8;
    f.hdop = 1.0f;
    return f;
}

// Most tests were written for 5 min idle fixes; the default is now 15 min.
static ModeParams fiveMin() {
    ModeParams p;
    p.idleEveryMs = 300000;
    return p;
}

// Simulated clock, one step = 1 s: optional fix (when GNSS is awake), then tick.
struct Sim {
    ModeController c;
    uint32_t t;
    explicit Sim(uint32_t start = 0, const ModeParams &p = fiveMin()) : c(p), t(start) {}
    void step(bool rate, const Fix *f = nullptr) {
        if (f && c.gnssWanted()) c.fix(t, *f);
        c.tick(t, rate);
        t += 1000;
    }
    void run(uint32_t seconds, bool rate, const Fix *f = nullptr) {
        for (uint32_t i = 0; i < seconds; i++) step(rate, f);
    }
};

// Paddle 20 s, then sit still at (lat, lon) until idle. Returns with c in Idle, anchor set.
static void paddleThenRest(Sim &s, double lat, double lon) {
    s.run(20, true);
    Fix still = fixAt(lat, lon, 0.2f);
    for (int i = 0; i < 400 && s.c.mode() == Mode::Paddling; i++) s.step(false, &still);
    assert(s.c.mode() == Mode::Idle);
    assert(s.c.anchorSet());
}

static void strokes_enter_paddling_after_10s(uint32_t start) {
    Sim s(start);
    s.run(10, true); // ticks at +0 .. +9 s
    assert(s.c.mode() == Mode::Idle);
    s.step(true); // +10 s
    assert(s.c.mode() == Mode::Paddling);
    assert(s.c.trigger() == Trigger::Strokes);
    assert(s.c.gnssWanted());
}

static void idle_after_3_quiet_minutes() {
    Sim s;
    s.run(21, true); // rate valid +0 .. +20 s, paddling from +10 s
    assert(s.c.mode() == Mode::Paddling);
    // rate gone; fixes at 0.2 m/s, three different points so the median is checkable
    double lats[3] = {LAT0 + 0.00002, LAT0, LAT0 - 0.00001};
    int k = 0;
    while (s.t < 199000) {
        Fix f = fixAt(lats[k++ % 3], LON0, 0.2f);
        s.step(false, &f);
    }
    assert(s.c.mode() == Mode::Paddling); // last tick at +198 s
    Fix f = fixAt(lats[k++ % 3], LON0, 0.2f);
    s.step(false, &f); // +199 s
    assert(s.c.mode() == Mode::Paddling);
    f = fixAt(lats[k++ % 3], LON0, 0.2f);
    s.step(false, &f); // +200 s = last valid rate (+20 s) + 180 s
    assert(s.c.mode() == Mode::Idle);
    assert(s.c.trigger() == Trigger::None);
    assert(s.c.anchorSet());
    assert(!s.c.gnssWanted());
}


// 200 m: by a window, good-looking fixes landed more than 50 m off (2026-12-05).
static void anchor_trips_outside_200m() {
    Sim s;
    paddleThenRest(s, LAT0, LON0);
    Fix near = fixAt(LAT0 + 0.00171, LON0, 0.0f); // ~190 m
    s.run(301, false, &near);
    assert(s.c.mode() == Mode::Idle);
    assert(s.c.stats().fixesOk == 1);
    Fix far = fixAt(LAT0 + 0.00189, LON0, 0.0f); // ~210 m
    s.run(301, false, &far);
    assert(s.c.mode() == Mode::Paddling);
    assert(s.c.trigger() == Trigger::Anchor);
}

static void anchor_distance_for_the_log() {
    Sim s;
    Fix f = fixAt(LAT0 + 0.00171, LON0, 0.0f); // ~190 m north
    assert(s.c.anchorDistanceM(f) < 0);      // no anchor yet
    paddleThenRest(s, LAT0, LON0);
    float d = s.c.anchorDistanceM(f);
    assert(d > 188 && d < 192);
}

// Weak sky (4 satellites, HDOP 2.2 by a window, 2026-12-04): fixes wander more than 50 m.
static Fix poorFixAt(double lat, double lon, float speed) {
    Fix f = fixAt(lat, lon, speed);
    f.sats = 4;
    f.hdop = 2.2f;
    return f;
}

static void poor_fix_does_not_trip_anchor() {
    Sim s;
    paddleThenRest(s, LAT0, LON0);
    Fix far = poorFixAt(LAT0 + 0.00270, LON0, 0.0f); // ~300 m
    s.run(301, false, &far);
    assert(s.c.stats().fixesOk == 1); // still a fix for time and the log
    assert(s.c.mode() == Mode::Idle);
}

static void poor_fixes_do_not_set_anchor() {
    Sim s;
    Fix poor = poorFixAt(LAT0, LON0, 0.0f);
    while (s.c.stats().fixesOk < 3) s.step(false, &poor);
    assert(!s.c.anchorSet());
    Fix good = fixAt(LAT0, LON0, 0.0f);
    while (s.c.stats().fixesOk < 6) s.step(false, &good);
    assert(s.c.anchorSet());
}

static void poor_fix_speed_does_not_keep_paddling() {
    Sim s;
    s.run(21, true);
    assert(s.c.mode() == Mode::Paddling);
    Fix noisy = poorFixAt(LAT0, LON0, 1.0f);
    s.run(181, false, &noisy);
    assert(s.c.mode() == Mode::Idle);
}

static void poor_fixes_do_not_anchor_on_idle_entry() {
    Sim s;
    s.run(21, true);
    Fix poor = poorFixAt(LAT0, LON0, 0.2f);
    while (s.c.mode() == Mode::Paddling) s.step(false, &poor);
    assert(!s.c.anchorSet());
}

// GPS speed reads up to 1.65 m/s at rest (M6 devlog): only displacement counts as moving.
static void still_with_noisy_speed_goes_idle() {
    Sim s;
    s.run(21, true); // last rate at +20 s
    for (int i = 0; s.c.mode() == Mode::Paddling && s.t <= 20000 + 180000 + 61000; i++) {
        double dn = (i * 37 % 11 - 5), de = (i * 53 % 11 - 5); // +-5 m
        Fix f = fixAt(LAT0 + dn / 111320.0, LON0 + de / 108450.0, 1.65f);
        s.step(false, &f);
    }
    assert(s.c.mode() == Mode::Idle);
}

static void slow_drift_stays_paddling() {
    Sim s;
    s.run(21, true);
    for (int i = 0; i < 600; i++) {
        Fix f = fixAt(LAT0 + i * 1.0 / 111320.0, LON0, 1.0f); // 1 m/s north
        s.step(false, &f);
    }
    assert(s.c.mode() == Mode::Paddling);
}

static void poor_fixes_ignored_for_moving() {
    Sim s;
    s.run(21, true);
    for (int i = 0; i < 181; i++) {
        Fix f = poorFixAt(LAT0 + i * 1.0 / 111320.0, LON0, 1.0f);
        s.step(false, &f);
    }
    assert(s.c.mode() == Mode::Idle);
}

// Under a roof a fix may come, but poor: schedule it like a failure (5, 10, 20 ... min).
static void poor_fix_backs_off_like_a_failure() {
    Sim s;
    Fix poor = poorFixAt(LAT0, LON0, 0.0f);
    std::vector<uint32_t> starts;
    bool was = false;
    while (starts.size() < 4) {
        bool w = s.c.gnssWanted();
        if (w && !was) starts.push_back(s.t);
        was = w;
        s.step(false, &poor); // the fix arrives 1 s after the GNSS wakes
    }
    assert(starts[1] - starts[0] == 301000);  // fix at +1 s, then 5 min
    assert(starts[2] - starts[1] == 601000);  // 10 min
    assert(starts[3] - starts[2] == 1201000); // 20 min
    Fix good = fixAt(LAT0, LON0, 0.0f);
    while (!s.c.gnssWanted()) s.step(false);
    s.step(false, &good);
    uint32_t fixAtMs = s.t - 1000;
    while (!s.c.gnssWanted()) s.step(false);
    assert(s.t - 1000 - fixAtMs == 300000); // a good fix resets to 5 min
}

static void default_idle_fix_every_15_min() {
    Sim s(0, ModeParams());
    Fix f = fixAt(LAT0, LON0, 0.0f);
    s.step(false);     // boot: the first idle fix starts at 0
    s.step(false, &f); // fix at +1 s
    assert(!s.c.gnssWanted());
    s.run(899, false); // up to +900 s
    assert(!s.c.gnssWanted());
    s.step(false); // +901 s = fix + 15 min
    assert(s.c.gnssWanted());
}

static void idle_fix_every_5_min(uint32_t start) {
    Sim s(start);
    paddleThenRest(s, LAT0, LON0);
    uint32_t idleAt = s.t - 1000; // tick that entered idle
    s.run(299, false);           // ticks up to idleAt + 299 s
    assert(!s.c.gnssWanted());
    s.step(false); // idleAt + 300 s
    assert(s.c.gnssWanted());
    Fix f = fixAt(LAT0, LON0, 0.0f);
    s.step(false, &f); // fix at idleAt + 301 s
    assert(!s.c.gnssWanted());
    s.run(299, false); // up to idleAt + 600 s
    assert(!s.c.gnssWanted());
    s.step(false); // idleAt + 601 s = fix + 300 s
    assert(s.c.gnssWanted());
    (void)idleAt;
}

static void backoff_caps_at_60_min() {
    Sim s;
    std::vector<uint32_t> starts, ends;
    bool was = false;
    while (s.t <= 13000000) {
        s.step(false); // never a fix
        uint32_t now = s.t - 1000;
        bool w = s.c.gnssWanted();
        if (w && !was) starts.push_back(now);
        if (!w && was) ends.push_back(now);
        was = w;
    }
    assert(starts.size() >= 7);
    assert(starts[0] == 0);
    for (size_t i = 0; i < ends.size(); i++) assert(ends[i] - starts[i] == 60000);
    const uint32_t gaps[6] = {300000, 600000, 1200000, 2400000, 3600000, 3600000};
    for (int i = 0; i < 6; i++) assert(starts[i + 1] - ends[i] == gaps[i]);
    assert(s.c.stats().fixesFailed == ends.size());
    assert(s.c.stats().fixesOk == 0);
}

static void movement_rate_limited() {
    Sim s;
    paddleThenRest(s, LAT0, LON0);
    uint32_t before = s.c.stats().movementFixes;
    Fix f = fixAt(LAT0, LON0, 0.0f);
    for (int i = 0; i < 600; i++) {
        s.c.motion(s.t, 500);
        s.step(false, &f);
    }
    uint32_t n = s.c.stats().movementFixes - before;
    assert(n >= 9 && n <= 10);
    assert(s.c.mode() == Mode::Idle);
}

static void movement_resets_backoff() {
    Sim s;
    while (s.c.stats().fixesFailed < 3) s.step(false); // ends at +1080 s, next due +2280 s
    // after a failed fix, movement may start a fix only 5 min after it ended
    while (s.t < 1379000) {
        s.c.motion(s.t, 500);
        s.step(false);
    }
    assert(!s.c.gnssWanted());
    s.c.motion(s.t, 500); // +1379 s: too early
    assert(!s.c.gnssWanted());
    s.step(false);
    s.c.motion(s.t, 500); // +1380 s = end + 300 s
    assert(s.c.gnssWanted());
    s.step(false);
    Fix f = fixAt(LAT0, LON0, 0.0f);
    s.step(false, &f); // fix at +1381 s: back-off reset
    assert(!s.c.gnssWanted());
    while (s.t < 1681000) s.step(false); // ticks up to +1680 s
    assert(!s.c.gnssWanted());
    s.step(false); // +1681 s = fix + 300 s
    assert(s.c.gnssWanted());
}

// Strong motion every second and no sky: movement fixes must stay rare (review finding).
static void movement_without_sky_stays_rare() {
    Sim s;
    uint32_t onSeconds = 0, lastEnd = 0;
    bool was = false, ended = false;
    for (int i = 0; i < 7200; i++) {
        s.c.motion(s.t, 500);
        bool w = s.c.gnssWanted();
        if (w && !was && ended) assert(s.t - lastEnd >= 60000); // gap counted from the end of the last fix
        if (!w && was) {
            lastEnd = s.t;
            ended = true;
        }
        was = w;
        onSeconds += w;
        s.step(false);
    }
    assert(onSeconds <= 7200 / 5); // at most 20 % on
    assert(s.c.stats().fixesOk == 0);
}

static void idle_fix_ended_once() {
    Sim s;
    IdleFixResult r;
    s.step(false); // boot: idle fix starts at 0
    assert(!s.c.idleFixEnded(r));
    s.step(false);
    s.step(false);
    Fix f = fixAt(LAT0, LON0, 0.0f);
    s.step(false, &f); // fix at +3 s
    assert(s.c.idleFixEnded(r));
    assert(r.ok && r.ttffMs == 3000 && !r.movement);
    assert(!s.c.idleFixEnded(r));

    while (!s.c.gnssWanted()) s.step(false); // next idle fix, let it time out
    while (s.c.gnssWanted()) s.step(false);
    assert(s.c.idleFixEnded(r));
    assert(!r.ok && r.ttffMs == 60000 && !r.movement);
    assert(!s.c.idleFixEnded(r));

    s.run(299, false); // after a failed fix, movement waits 5 min
    s.c.motion(s.t, 500);
    s.step(false, &f);
    s.step(false, &f);
    assert(s.c.idleFixEnded(r));
    assert(r.ok && r.movement);
    assert(!s.c.idleFixEnded(r));
}

static void survives_millis_wrap() {
    strokes_enter_paddling_after_10s(0xFFFFFFFFu - 5000);
    idle_fix_every_5_min(0xFFFFFFFFu - 5000);
}

int main() {
    strokes_enter_paddling_after_10s(0);
    idle_after_3_quiet_minutes();
    anchor_trips_outside_200m();
    anchor_distance_for_the_log();
    poor_fix_does_not_trip_anchor();
    poor_fixes_do_not_set_anchor();
    poor_fix_speed_does_not_keep_paddling();
    poor_fixes_do_not_anchor_on_idle_entry();
    idle_fix_every_5_min(0);
    poor_fix_backs_off_like_a_failure();
    default_idle_fix_every_15_min();
    backoff_caps_at_60_min();
    movement_rate_limited();
    movement_resets_backoff();
    movement_without_sky_stays_rare();
    idle_fix_ended_once();
    survives_millis_wrap();
    slow_drift_stays_paddling();
    poor_fixes_ignored_for_moving();
    still_with_noisy_speed_goes_idle();
    printf("ok\n");
    return 0;
}
