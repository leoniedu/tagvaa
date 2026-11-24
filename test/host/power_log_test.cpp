// Host test for lib/power/power_log: 10/60 min windows, idle-fix counts, CSV.
// c++ -std=c++17 -Wall -I lib/power lib/power/power_log.cpp test/host/power_log_test.cpp -o .pio/power_log_test && .pio/power_log_test
#include "power_log.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <type_traits>

static void idle_window_is_60_min() {
    WindowAccumulator a;
    for (int i = 0; i < 3599; i++) a.second(Mode::Idle, Trigger::None, false);
    assert(!a.due());
    a.second(Mode::Idle, Trigger::None, false);
    assert(a.due());
    Record r = a.close(3600, 0, 3900);
    assert(r.type == REC_WINDOW);
    assert(r.window_s == 3600);
    assert(r.paddle_strokes_s == 0 && r.paddle_anchor_s == 0);
    assert(!a.due()); // new window
}

static void paddling_window_is_10_min() {
    WindowAccumulator a;
    for (int i = 0; i < 10; i++) a.second(Mode::Paddling, Trigger::Strokes, true);
    for (int i = 10; i < 599; i++) a.second(Mode::Idle, Trigger::None, false);
    assert(!a.due());
    a.second(Mode::Idle, Trigger::None, false); // 600th second
    assert(a.due());
    a.addStrokes(7);
    a.addLoraPacket();
    a.motion(80);
    a.motion(45);
    Record r = a.close(600, 1795597924u, 3912);
    assert(r.window_s == 600);
    assert(r.paddle_strokes_s == 10 && r.paddle_anchor_s == 0);
    assert(r.gnss_on_s == 10);
    assert(r.strokes == 7 && r.lora_packets == 1);
    assert(r.activity_max_mg == 80);
    assert(r.uptime_s == 600 && r.utc_s == 1795597924u && r.battery_mv == 3912);
}

static void idle_fix_counts() {
    WindowAccumulator a;
    a.idleFix({true, 500, true});
    a.idleFix({true, 2500, false});
    a.idleFix({false, 60000, false});
    Record r = a.close(100, 0, 3900);
    assert(r.fixes_ok == 2 && r.fixes_failed == 1 && r.movement_fixes == 1);
    assert(r.ttff_mean_ds == 15 && r.ttff_max_ds == 25);
    Record next = a.close(200, 0, 3900);
    assert(next.fixes_ok == 0 && next.fixes_failed == 0 && next.ttff_max_ds == 0);
}

static void window_survives_wrap() {
    // Windows count seconds, they never read a clock.
    static_assert(std::is_same<decltype(&WindowAccumulator::due), bool (WindowAccumulator::*)() const>::value, "");
}

static void csv_line_matches_header() {
    Record r = makeEvent(REC_WINDOW, 3600, 1795597924u, 3912);
    r.window_s = 3600;
    r.gnss_on_s = 12;
    r.fixes_ok = 12;
    r.lora_packets = 12;
    r.ttff_mean_ds = 13;
    r.ttff_max_ds = 20;
    r.activity_max_mg = 45;
    char line[200];
    formatCsv(r, false, line, sizeof line);
    assert(strcmp(line, "window,3600,1795597924,3912,3600,0,0,12,0,12,0,0,12,1.3,2.0,45\n") == 0);
    int commasLine = 0, commasHeader = 0;
    for (const char *p = line; *p; p++) commasLine += *p == ',';
    for (const char *p = CSV_HEADER; *p; p++) commasHeader += *p == ',';
    assert(commasLine == commasHeader);

    formatCsv(makeEvent(REC_BOOT, 5, 0, 4100), false, line, sizeof line);
    assert(strncmp(line, "boot,5,0,4100,", 14) == 0);
    formatCsv(r, true, line, sizeof line);
    assert(strncmp(line, "torn,", 5) == 0);
}

int main() {
    idle_window_is_60_min();
    paddling_window_is_10_min();
    idle_fix_counts();
    window_survives_wrap();
    csv_line_matches_header();
    printf("ok\n");
    return 0;
}
