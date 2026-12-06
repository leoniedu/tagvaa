// Track format v1 (docs/tag_protocol.md): one record per second of an outing. KEY holds the full
// state, DELTA a 1e-6 degree step from the previous reconstructed position, END closes the outing.
// Every chunk starts with a KEY, so each chunk decodes on its own. Plain C++ (host-testable).
#pragma once

#include <stddef.h>
#include <stdint.h>

enum class EndReason : uint8_t { Quiet = 1, UsbPower = 2, LowBattery = 3, KeyChange = 4 };

struct TrackSecond {
    uint32_t utc_s = 0;      // 0 = time unknown
    bool fix = false;        // a fresh fix this second
    double lat = 0, lon = 0; // degrees
    float speed_ms = 0, course_deg = 0, hdop = 99.9f;
    uint8_t sats = 0;
    bool rateValid = false;
    float rate = 0;           // strokes/min
    uint8_t strokes = 0;      // 0..3
    uint8_t strokeAt[3] = {}; // 1/256 s into the second
};

struct TrackPoint : TrackSecond {
    bool transport = false;
};

class TrackEncoder
{
  public:
    void restart() { haveKey_ = false; } // the next record is a KEY
    // Bytes written; 0 if the record doesn't fit in cap (state unchanged).
    size_t second(const TrackSecond &s, bool transport, uint8_t *out, size_t cap);
    size_t end(EndReason r, uint32_t utc_s, uint8_t *out, size_t cap);

  private:
    bool haveKey_ = false, prevFix_ = false;
    uint32_t prevUtc_ = 0, lastKeyUtc_ = 0;
    int64_t refLat_ = 0, refLon_ = 0; // 1e-7 degrees, as the decoder reconstructs them
};

struct DecodeResult {
    bool ok = false, ended = false;
    EndReason endReason{};
    uint32_t endUtc = 0;
    size_t points = 0;
};

DecodeResult decodeChunk(const uint8_t *p, size_t n, void (*onPoint)(const TrackPoint &, void *), void *ctx);
