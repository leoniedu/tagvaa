#include "nmea.h"

#include <stdlib.h>
#include <string.h>

static int hexVal(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// "ddmm.mmmm" / "dddmm.mmmm" + hemisphere -> signed degrees.
static double coord(const char *v, const char *hemi)
{
    double raw = strtod(v, nullptr);
    int deg = (int)(raw / 100);
    double d = deg + (raw - deg * 100) / 60.0;
    return (hemi[0] == 'S' || hemi[0] == 'W') ? -d : d;
}

// Days since 1970-01-01 for a civil date (Howard Hinnant's days_from_civil).
static int32_t daysFromCivil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

bool NmeaParser::feed(char c)
{
    if (c == '$') {
        inLine_ = true;
        len_ = 0;
        return false;
    }
    if (!inLine_) return false;
    if (c == '\r' || c == '\n') {
        inLine_ = false;
        line_[len_] = '\0';
        return parseLine();
    }
    if (len_ >= LINE_MAX - 1) { // too long: drop the line
        inLine_ = false;
        return false;
    }
    line_[len_++] = c;
    return false;
}

bool NmeaParser::parseLine()
{
    char *star = strchr(line_, '*');
    if (!star || star[1] == '\0' || star[2] == '\0') return false;
    int hi = hexVal(star[1]), lo = hexVal(star[2]);
    if (hi < 0 || lo < 0) return false;
    unsigned char sum = 0;
    for (char *p = line_; p < star; p++) sum ^= (unsigned char)*p;
    if (sum != (unsigned)(hi * 16 + lo)) return false;
    *star = '\0';
    sentences_++;

    char *f[24];
    int n = 0;
    char *p = line_;
    f[n++] = p;
    while (*p && n < 24) {
        if (*p == ',') {
            *p = '\0';
            f[n++] = p + 1;
        }
        p++;
    }
    if (strlen(f[0]) != 5) return false; // talker (2) + type (3)
    const char *type = f[0] + 2;
    if (strcmp(type, "GGA") == 0) {
        parseGga(f, n);
        return false;
    }
    if (strcmp(type, "RMC") == 0) return parseRmc(f, n);
    return false;
}

void NmeaParser::parseGga(char **f, int n)
{
    if (n < 9) return;
    sats_ = (uint8_t)atoi(f[7]);
    hdop_ = f[8][0] ? (float)strtod(f[8], nullptr) : 99.9f;
}

bool NmeaParser::parseRmc(char **f, int n)
{
    // 1 time, 2 status, 3 lat, 4 N/S, 5 lon, 6 E/W, 7 speed kn, 8 course, 9 date
    if (n < 10) return false;
    if (f[2][0] != 'A') return false;
    if (strlen(f[1]) < 6 || strlen(f[9]) != 6 || !f[3][0] || !f[5][0]) return false;
    auto two = [](const char *s) { return (s[0] - '0') * 10 + (s[1] - '0'); };
    int hh = two(f[1]), mm = two(f[1] + 2), ss = two(f[1] + 4);
    int dd = two(f[9]), mo = two(f[9] + 2), yy = two(f[9] + 4);
    if (mo < 1 || mo > 12 || dd < 1 || dd > 31) return false;

    Fix x;
    x.lat = coord(f[3], f[4]);
    x.lon = coord(f[5], f[6]);
    x.speed_ms = (float)(strtod(f[7], nullptr) * 0.514444);
    x.course_deg = (float)strtod(f[8], nullptr);
    x.hdop = hdop_;
    x.sats = sats_;
    x.utc_s = (uint32_t)(daysFromCivil(2000 + yy, mo, dd) * 86400 + hh * 3600 + mm * 60 + ss);
    fix_ = x;
    return true;
}
