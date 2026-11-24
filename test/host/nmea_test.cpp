// Host test for lib/power/nmea: RMC/GGA parsing into fixes and UTC.
// c++ -std=c++17 -Wall -I lib/power lib/power/nmea.cpp test/host/nmea_test.cpp -o .pio/nmea_test && .pio/nmea_test
#include "nmea.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <string>

static std::string withChecksum(const std::string &body) {
    unsigned char c = 0;
    for (char ch : body) c ^= (unsigned char)ch;
    char tail[8];
    snprintf(tail, sizeof tail, "*%02X\r\n", c);
    return "$" + body + tail;
}

// Feeds a string; returns how many times feed() returned true.
static int feedAll(NmeaParser &p, const std::string &s) {
    int n = 0;
    for (char c : s) n += p.feed(c) ? 1 : 0;
    return n;
}

static const std::string GGA = "GNGGA,091204.00,1258.3872,S,03831.0000,W,1,08,1.2,10.0,M,0.0,M,,";
static const std::string RMC = "GNRMC,091204.00,A,1258.3872,S,03831.0000,W,5.66,181.0,251126,,,A";

static void parses_rmc_fix() {
    NmeaParser p;
    assert(feedAll(p, withChecksum(GGA)) == 0);
    std::string rmc = withChecksum(RMC);
    int trueAt = -1, count = 0;
    for (size_t i = 0; i < rmc.size(); i++) {
        if (p.feed(rmc[i])) {
            count++;
            trueAt = (int)i;
        }
    }
    assert(count == 1);
    assert(rmc[trueAt] == '\n' || rmc[trueAt] == '\r');
    const Fix &f = p.fix();
    assert(std::fabs(f.lat - -12.97312) < 1e-5);
    assert(std::fabs(f.lon - -38.516667) < 1e-5);
    assert(std::fabs(f.speed_ms - 2.91f) < 0.01f);
    assert(f.course_deg == 181.0f);
    assert(f.sats == 8);
    assert(std::fabs(f.hdop - 1.2f) < 1e-4f);
    assert(f.utc_s == 1795597924u); // 2026-11-25 09:12:04 UTC
    assert(p.sentences() == 2);
}

static void rejects_bad_checksum() {
    NmeaParser p;
    std::string bad = withChecksum(RMC);
    bad[bad.size() - 3] = (bad[bad.size() - 3] == '0') ? '1' : '0'; // corrupt checksum digit
    assert(feedAll(p, bad) == 0);
    assert(p.sentences() == 0);
}

static void void_status_is_no_fix() {
    NmeaParser p;
    std::string v = RMC;
    v.replace(v.find(",A,"), 3, ",V,");
    assert(feedAll(p, withChecksum(v)) == 0);
    assert(p.sentences() == 1);
}

static void no_date_is_no_fix() {
    NmeaParser p;
    std::string v = RMC;
    v.replace(v.find("251126"), 6, "");
    assert(feedAll(p, withChecksum(v)) == 0);
}

static void survives_garbage() {
    NmeaParser p;
    std::string junk;
    for (int i = 0; i < 200; i++) junk += (char)((i * 37) % 251 + 1);
    junk += "$" + std::string(300, 'X');
    assert(feedAll(p, junk) == 0);
    assert(feedAll(p, withChecksum(RMC)) == 1);
}

int main() {
    parses_rmc_fix();
    rejects_bad_checksum();
    void_status_is_no_fix();
    no_date_is_no_fix();
    survives_garbage();
    printf("ok\n");
    return 0;
}
