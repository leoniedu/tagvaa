// Host test for lib/power/motion_meter: 1 s standard deviation of |a|.
// c++ -std=c++17 -Wall -I lib/power lib/power/motion_meter.cpp test/host/motion_meter_test.cpp -o .pio/motion_meter_test && .pio/motion_meter_test
#include "motion_meter.h"

#include <cassert>
#include <cmath>
#include <cstdio>

static void still_is_zero() {
    MotionMeter m;
    for (int i = 0; i < 99; i++) assert(!m.update(0, 0, 1000));
    assert(m.update(0, 0, 1000));
    assert(m.stdMg() == 0);
}

static void sine_200mg() {
    MotionMeter m;
    bool done = false;
    for (int n = 0; n < 100; n++) {
        int16_t z = (int16_t)lround(1000 + 200 * std::sin(2 * M_PI * 2 * n / 100.0));
        done = m.update(0, 0, z);
    }
    assert(done);
    assert(std::abs((int)m.stdMg() - 141) <= 3);
}

int main() {
    still_is_zero();
    sine_200mg();
    printf("ok\n");
    return 0;
}
