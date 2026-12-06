// Host test for lib/track/track_codec: 1 Hz track records (KEY, DELTA, END).
// c++ -std=c++17 -Wall -I lib/track lib/track/track_codec.cpp test/host/track_codec_test.cpp -o .pio/track_codec_test && .pio/track_codec_test
// Writes test/host/fixtures/buoy_turn_chunk.bin and .csv (the C++ decode of it) for scripts/test_tag_sync.py.
#include "track_codec.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

static const double C_LAT = -12.97, C_LON = -38.51, M_PER_DEG = 111320.0;
static const uint32_t T0 = 1765000000;

static std::vector<TrackPoint> decodeAll(const std::vector<uint8_t> &b, DecodeResult *res = nullptr) {
    std::vector<TrackPoint> pts;
    DecodeResult r = decodeChunk(
        b.data(), b.size(), [](const TrackPoint &p, void *ctx) { ((std::vector<TrackPoint> *)ctx)->push_back(p); },
        &pts);
    if (res) *res = r;
    return pts;
}

static void append(std::vector<uint8_t> &b, TrackEncoder &e, const TrackSecond &s, bool transport = false) {
    uint8_t tmp[64];
    size_t n = e.second(s, transport, tmp, sizeof tmp);
    assert(n > 0);
    b.insert(b.end(), tmp, tmp + n);
}

static TrackSecond paddling(uint32_t utc, double lat, double lon) {
    TrackSecond s;
    s.utc_s = utc;
    s.fix = true;
    s.lat = lat;
    s.lon = lon;
    s.speed_ms = 2.0f;
    s.course_deg = 90.0f;
    s.hdop = 0.9f;
    s.sats = 9;
    s.rateValid = true;
    s.rate = 60.0f;
    s.strokes = 1;
    s.strokeAt[0] = 128;
    return s;
}

// 2 m/s eastwards from the centre, t seconds after T0.
static TrackSecond straight(uint32_t t) { return paddling(T0 + t, C_LAT, C_LON + 2.0 * t / (M_PER_DEG * cos(C_LAT * M_PI / 180))); }

static TrackSecond circle(uint32_t t) {
    const double r = 25, w = 2.0 / r, th = w * t;
    double east = r * cos(th), north = r * sin(th);
    double ve = -r * w * sin(th), vn = r * w * cos(th);
    TrackSecond s = paddling(T0 + t, C_LAT + north / M_PER_DEG, C_LON + east / (M_PER_DEG * cos(C_LAT * M_PI / 180)));
    double course = atan2(ve, vn) * 180 / M_PI;
    s.course_deg = (float)(course < 0 ? course + 360 : course);
    s.speed_ms = 2.0f;
    return s;
}

static double angleDiff(double a, double b) {
    double d = fmod(fabs(a - b), 360.0);
    return d > 180 ? 360 - d : d;
}

static void delta_sizes() {
    TrackEncoder e;
    e.restart();
    uint8_t out[64];
    TrackSecond s = straight(0);
    assert(e.second(s, false, out, sizeof out) == 21); // KEY, 1 stroke
    assert(out[0] == 0x01);
    assert(e.second(straight(1), false, out, sizeof out) == 8);
    assert(out[0] & 0x80);
    TrackSecond nofix = straight(2);
    nofix.fix = false;
    nofix.strokes = 0;
    assert(e.second(nofix, false, out, sizeof out) == 2);
    e.restart();
    TrackSecond two = straight(3);
    two.strokes = 2;
    two.strokeAt[1] = 200;
    assert(e.second(two, false, out, sizeof out) == 22);
}

static void buoy_turn_round_trip() {
    TrackEncoder e;
    e.restart();
    std::vector<uint8_t> b;
    std::vector<TrackSecond> in;
    for (uint32_t t = 0; t < 120; t++) {
        in.push_back(circle(t));
        append(b, e, in.back());
    }
    DecodeResult r;
    auto pts = decodeAll(b, &r);
    assert(r.ok && !r.ended && r.points == 120 && pts.size() == 120);
    for (size_t i = 0; i < 120; i++) {
        const TrackPoint &p = pts[i];
        assert(p.utc_s == T0 + i);
        assert(p.fix && !p.transport);
        assert(fabs(p.lat - in[i].lat) <= 5.0001e-7);
        assert(fabs(p.lon - in[i].lon) <= 5.0001e-7);
        assert(fabs(p.speed_ms - in[i].speed_ms) <= 0.0251);
        assert(angleDiff(p.course_deg, in[i].course_deg) <= 0.71);
        assert(p.rateValid && fabs(p.rate - 60) <= 0.25);
        assert(p.strokes == 1 && p.strokeAt[0] == 128);
        assert(p.sats == 9 && fabs(p.hdop - 1.0) < 1e-6); // 0.9 * 2 rounds to 2 -> 1.0
    }
    assert(b.size() < 120 * 9); // about 8 bytes a second

    // The first 464-byte chunk, for the Python decoder.
    TrackEncoder c;
    c.restart();
    uint8_t chunk[464];
    size_t used = 0;
    for (uint32_t t = 0;; t++) {
        size_t n = c.second(circle(t), false, chunk + used, sizeof chunk - used);
        if (n == 0) break;
        used += n;
    }
    FILE *f = fopen("test/host/fixtures/buoy_turn_chunk.bin", "wb");
    assert(f);
    fwrite(chunk, 1, used, f);
    fclose(f);
    auto cpts = decodeAll(std::vector<uint8_t>(chunk, chunk + used));
    f = fopen("test/host/fixtures/buoy_turn_chunk.csv", "w");
    assert(f);
    fprintf(f, "utc,fix,lat,lon,speed_ms,course_deg,sats,hdop,rate_valid,rate,strokes,stroke_at,transport\n");
    for (const TrackPoint &p : cpts)
        fprintf(f, "%u,%d,%.7f,%.7f,%.2f,%.5f,%u,%.1f,%d,%.1f,%u,%u,%d\n", p.utc_s, p.fix, p.lat, p.lon, p.speed_ms,
                p.course_deg, p.sats, p.hdop, p.rateValid, p.rate, p.strokes, p.strokes ? p.strokeAt[0] : 0,
                p.transport);
    fclose(f);
}

static void key_every_60s() {
    TrackEncoder e;
    e.restart();
    uint8_t out[64];
    std::vector<uint32_t> keys;
    for (uint32_t t = 0; t < 200; t++) {
        assert(e.second(straight(t), false, out, sizeof out) > 0);
        if (out[0] == 0x01) keys.push_back(t);
    }
    assert((keys == std::vector<uint32_t>{0, 60, 120, 180}));
}

static void key_on_jump() {
    TrackEncoder e;
    e.restart();
    uint8_t out[64];
    for (uint32_t t = 0; t < 5; t++) e.second(straight(t), false, out, sizeof out);
    TrackSecond j = straight(5);
    j.lat += 20.0 / M_PER_DEG;
    e.second(j, false, out, sizeof out);
    assert(out[0] == 0x01);
    TrackSecond k = straight(6);
    k.lat = j.lat;
    e.second(k, false, out, sizeof out);
    assert(out[0] & 0x80);
}

static void key_on_time_gap() {
    TrackEncoder e;
    e.restart();
    std::vector<uint8_t> b;
    append(b, e, straight(0));
    append(b, e, straight(1));
    size_t before = b.size();
    append(b, e, straight(3));
    assert(b[before] == 0x01);
    auto pts = decodeAll(b);
    assert(pts.size() == 3 && pts[2].utc_s == T0 + 3);
}

static void unknown_time_then_fix() {
    TrackEncoder e;
    e.restart();
    std::vector<uint8_t> b;
    uint8_t out[64];
    for (int i = 0; i < 5; i++) {
        TrackSecond s;
        s.rateValid = true;
        s.rate = 58;
        size_t n = e.second(s, false, out, sizeof out);
        assert(n == 20 && out[0] == 0x01 && (out[1] & 0x01) == 0);
        assert(out[2] == 0 && out[3] == 0 && out[4] == 0 && out[5] == 0);
        b.insert(b.end(), out, out + n);
    }
    size_t n = e.second(straight(0), false, out, sizeof out);
    assert(out[0] == 0x01 && (out[1] & 0x01));
    b.insert(b.end(), out, out + n);
    n = e.second(straight(1), false, out, sizeof out);
    assert(out[0] & 0x80);
    b.insert(b.end(), out, out + n);
    auto pts = decodeAll(b);
    assert(pts.size() == 7);
    for (int i = 0; i < 5; i++) assert(pts[i].utc_s == 0 && !pts[i].fix && pts[i].rateValid);
    assert(pts[5].utc_s == T0 && pts[5].fix && pts[6].utc_s == T0 + 1);
}

static void transport_key() {
    TrackEncoder e;
    e.restart();
    std::vector<uint8_t> b;
    append(b, e, straight(0));
    size_t before = b.size();
    TrackSecond s = straight(1);
    s.rateValid = false;
    s.strokes = 0;
    s.speed_ms = 20;
    append(b, e, s, true);
    assert(b[before] == 0x01 && (b[before + 1] & 0x04));
    auto pts = decodeAll(b);
    assert(pts.size() == 2 && !pts[0].transport && pts[1].transport);
    assert(fabs(pts[1].speed_ms - 20) < 0.01);
}

static void end_record() {
    TrackEncoder e;
    e.restart();
    std::vector<uint8_t> b;
    for (uint32_t t = 0; t < 3; t++) append(b, e, straight(t));
    uint8_t out[16];
    size_t n = e.end(EndReason::LowBattery, T0 + 3, out, sizeof out);
    assert(n == 6 && out[0] == 0x02 && out[1] == 3);
    b.insert(b.end(), out, out + n);
    DecodeResult r;
    auto pts = decodeAll(b, &r);
    assert(r.ok && r.ended && r.endReason == EndReason::LowBattery && r.endUtc == T0 + 3);
    assert(r.points == 3 && pts.size() == 3);
    assert(e.end(EndReason::Quiet, T0, out, 5) == 0);
}

static void does_not_fit() {
    uint8_t out[64], ref[64];
    TrackEncoder a, b;
    a.restart();
    b.restart();
    assert(a.second(straight(0), false, out, 20) == 0); // KEY with a stroke needs 21
    size_t n = a.second(straight(0), false, out, sizeof out);
    size_t m = b.second(straight(0), false, ref, sizeof ref);
    assert(n == 21 && m == 21 && memcmp(out, ref, n) == 0);
    assert(a.second(straight(1), false, out, 7) == 0); // DELTA needs 8
    n = a.second(straight(1), false, out, sizeof out);
    m = b.second(straight(1), false, ref, sizeof ref);
    assert(n == 8 && m == 8 && memcmp(out, ref, n) == 0);
}

static void truncated_input() {
    TrackEncoder e;
    e.restart();
    std::vector<uint8_t> b;
    for (uint32_t t = 0; t < 10; t++) append(b, e, straight(t));
    DecodeResult r;
    decodeAll(std::vector<uint8_t>(b.begin(), b.end() - 1), &r);
    assert(!r.ok);
    decodeAll(std::vector<uint8_t>(b.begin() + 21, b.end()), &r); // starts with a DELTA
    assert(!r.ok);
    decodeAll(b, &r);
    assert(r.ok && r.points == 10);
}

int main() {
    delta_sizes();
    buoy_turn_round_trip();
    key_every_60s();
    key_on_jump();
    key_on_time_gap();
    unknown_time_then_fix();
    transport_key();
    end_record();
    does_not_fit();
    truncated_input();
    printf("track_codec_test: all passed\n");
    return 0;
}
