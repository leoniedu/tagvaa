#include "track_codec.h"

#include <math.h>
#include <string.h>

static const uint8_t KEY = 0x01, END = 0x02, DELTA = 0x80;
static const size_t KEY_SIZE = 20;

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static long clampRound(double v, long lo, long hi) {
    long r = lround(v);
    return r < lo ? lo : r > hi ? hi : r;
}
static uint8_t courseByte(float deg) {
    double c = fmod(deg, 360.0);
    if (c < 0) c += 360;
    return (uint8_t)(lround(c * 256 / 360) & 0xFF);
}
static uint8_t quality(const TrackSecond &s) {
    long h = clampRound(s.hdop * 2, 0, 15);
    return (uint8_t)((s.sats > 15 ? 15 : s.sats) << 4 | h);
}

size_t TrackEncoder::second(const TrackSecond &s, bool transport, uint8_t *out, size_t cap) {
    uint8_t rec[KEY_SIZE + 3];
    size_t n = 0;
    uint8_t strokes = s.strokes > 3 ? 3 : s.strokes;
    uint8_t rate = s.rateValid ? (uint8_t)clampRound(s.rate * 2, 0, 255) : 0;
    long dlat = 0, dlon = 0;
    bool key = !haveKey_ || s.utc_s == 0 || s.utc_s != prevUtc_ + 1 || (s.fix && !prevFix_) || transport ||
               s.utc_s - lastKeyUtc_ >= 60;
    if (!key && s.fix) {
        dlat = lround((s.lat * 1e7 - refLat_) / 10.0);
        dlon = lround((s.lon * 1e7 - refLon_) / 10.0);
        key = dlat < -127 || dlat > 127 || dlon < -127 || dlon > 127;
    }
    int64_t lat = refLat_, lon = refLon_;
    if (key) {
        memset(rec, 0, KEY_SIZE);
        rec[0] = KEY;
        rec[1] = (s.fix ? 1 : 0) | (s.rateValid ? 2 : 0) | (transport ? 4 : 0);
        put32(rec + 2, s.utc_s);
        if (s.fix) {
            lat = llround(s.lat * 1e7);
            lon = llround(s.lon * 1e7);
            put32(rec + 6, (uint32_t)(int32_t)lat);
            put32(rec + 10, (uint32_t)(int32_t)lon);
            uint16_t sp = (uint16_t)clampRound(s.speed_ms * 100, 0, 65535);
            rec[14] = sp & 0xFF;
            rec[15] = sp >> 8;
            rec[16] = courseByte(s.course_deg);
            rec[18] = quality(s);
        }
        rec[17] = rate;
        rec[19] = strokes;
        n = KEY_SIZE;
    } else {
        rec[n++] = DELTA | (s.fix ? 0x40 : 0) | (s.rateValid ? 0x20 : 0) | strokes;
        if (s.fix) {
            rec[n++] = (uint8_t)(int8_t)dlat;
            rec[n++] = (uint8_t)(int8_t)dlon;
            rec[n++] = (uint8_t)clampRound(s.speed_ms / 0.05, 0, 255);
            rec[n++] = courseByte(s.course_deg);
            rec[n++] = quality(s);
            lat += 10 * dlat;
            lon += 10 * dlon;
        }
        if (s.rateValid) rec[n++] = rate;
    }
    for (uint8_t i = 0; i < strokes; i++) rec[n++] = s.strokeAt[i];
    if (n > cap) return 0;
    memcpy(out, rec, n);
    if (key) lastKeyUtc_ = s.utc_s;
    haveKey_ = true;
    prevUtc_ = s.utc_s;
    prevFix_ = s.fix;
    refLat_ = lat;
    refLon_ = lon;
    return n;
}

size_t TrackEncoder::end(EndReason r, uint32_t utc_s, uint8_t *out, size_t cap) {
    if (cap < 6) return 0;
    out[0] = END;
    out[1] = (uint8_t)r;
    put32(out + 2, utc_s);
    return 6;
}

DecodeResult decodeChunk(const uint8_t *p, size_t n, void (*onPoint)(const TrackPoint &, void *), void *ctx) {
    DecodeResult r;
    bool seenKey = false, prevFix = false;
    uint32_t prevUtc = 0;
    int64_t refLat = 0, refLon = 0;
    size_t i = 0;
    while (i < n) {
        TrackPoint pt;
        uint8_t head = p[i];
        uint8_t strokes;
        if (head == KEY) {
            if (n - i < KEY_SIZE) return r;
            const uint8_t *k = p + i;
            strokes = k[19];
            if (strokes > 3 || n - i < KEY_SIZE + strokes) return r;
            pt.fix = k[1] & 1;
            pt.rateValid = k[1] & 2;
            pt.transport = k[1] & 4;
            pt.utc_s = get32(k + 2);
            if (pt.fix) {
                refLat = (int32_t)get32(k + 6);
                refLon = (int32_t)get32(k + 10);
                pt.speed_ms = (k[14] | k[15] << 8) / 100.0f;
                pt.course_deg = k[16] * 360.0f / 256;
                pt.sats = k[18] >> 4;
                pt.hdop = (k[18] & 15) / 2.0f;
            }
            if (pt.rateValid) pt.rate = k[17] / 2.0f;
            i += KEY_SIZE;
            seenKey = true;
        } else if (head & DELTA) {
            strokes = head & 3;
            bool fix = head & 0x40, rateValid = head & 0x20;
            size_t len = 1 + (fix ? 5 : 0) + (rateValid ? 1 : 0) + strokes;
            if (!seenKey || (head & 0x1C) || prevUtc == 0 || (fix && !prevFix) || n - i < len) return r;
            const uint8_t *d = p + i + 1;
            pt.fix = fix;
            pt.rateValid = rateValid;
            pt.utc_s = prevUtc + 1;
            if (fix) {
                refLat += 10 * (int8_t)d[0];
                refLon += 10 * (int8_t)d[1];
                pt.speed_ms = d[2] * 0.05f;
                pt.course_deg = d[3] * 360.0f / 256;
                pt.sats = d[4] >> 4;
                pt.hdop = (d[4] & 15) / 2.0f;
                d += 5;
            }
            if (rateValid) pt.rate = *d++ / 2.0f;
            i += len - strokes;
        } else if (head == END) {
            if (n - i != 6) return r;
            r.ended = true;
            r.endReason = (EndReason)p[i + 1];
            r.endUtc = get32(p + i + 2);
            r.ok = true;
            return r;
        } else {
            return r;
        }
        for (uint8_t s = 0; s < strokes; s++) pt.strokeAt[s] = p[i + s];
        pt.strokes = strokes;
        i += strokes;
        if (pt.fix) {
            pt.lat = refLat / 1e7;
            pt.lon = refLon / 1e7;
        }
        prevUtc = pt.utc_s;
        prevFix = pt.fix;
        r.points++;
        if (onPoint) onPoint(pt, ctx);
    }
    r.ok = true;
    return r;
}
