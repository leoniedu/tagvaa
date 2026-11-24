// NMEA 0183 parser for the AT6558R: RMC gives the fix and UTC, GGA adds satellites and HDOP.
// Plain C++ (no Arduino) so it also builds on the Mac for host tests.
#pragma once

#include <stdint.h>

struct Fix {
    double lat = 0, lon = 0;   // degrees, south / west negative
    float speed_ms = 0;        // over ground
    float course_deg = 0;
    float hdop = 99.9f;        // from the latest GGA
    uint8_t sats = 0;          // from the latest GGA
    uint32_t utc_s = 0;        // Unix seconds
};

class NmeaParser
{
  public:
    // Feed one byte. Returns true when a valid fix completed: an RMC with status A,
    // a valid checksum and a date. The fix is then in fix().
    bool feed(char c);
    const Fix &fix() const { return fix_; }
    uint32_t sentences() const { return sentences_; } // checksum-valid sentences seen

  private:
    bool parseLine();
    bool parseRmc(char **f, int n);
    void parseGga(char **f, int n);

    static constexpr int LINE_MAX = 96;
    char line_[LINE_MAX];
    int len_ = 0;
    bool inLine_ = false;
    Fix fix_;
    float hdop_ = 99.9f;
    uint8_t sats_ = 0;
    uint32_t sentences_ = 0;
};
