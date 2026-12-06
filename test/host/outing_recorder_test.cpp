// Host test for lib/track/outing_recorder and transport_detector: sealed 1 Hz outings in the block store.
// cc -std=c99 -O2 -c lib/monocypher/monocypher.c -o .pio/monocypher.o && cc -std=c99 -O2 -c lib/monocypher/monocypher-ed25519.c -o .pio/monocypher-ed25519.o
// c++ -std=c++17 -Wall -I lib/power -I lib/track -I lib/tagcrypto -I lib/monocypher -I test/host lib/power/record_log.cpp lib/tagcrypto/tagcrypto.cpp lib/track/track_codec.cpp lib/track/block_store.cpp lib/track/transport_detector.cpp lib/track/outing_recorder.cpp test/host/outing_recorder_test.cpp .pio/monocypher.o .pio/monocypher-ed25519.o -o .pio/outing_recorder_test && .pio/outing_recorder_test
#include "outing_recorder.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <utility>
#include <vector>

#include "fake_flash.h"
#include "tagcrypto.h"

static const uint32_t META = 0x6E000, BLOCKS = 0x70000, PAGES = 16;
static const double LAT0 = -12.97, LON0 = -38.51, M_PER_DEG = 111320.0;
static const uint32_t T0 = 1765000000;

struct TestRng : Rng {
    uint64_t x = 0x9E3779B97F4A7C15ull;
    void fill(uint8_t *p, size_t n) override {
        for (size_t i = 0; i < n; i++) {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            p[i] = (uint8_t)x;
        }
    }
};

struct Rig {
    FakeFlash flash{META, (2 + PAGES) * FLASH_PAGE};
    TestRng rng;
    std::unique_ptr<RecordLog> meta;
    std::unique_ptr<BlockStore> store;
    std::unique_ptr<OutingRecorder> rec;
    Rig() { reboot(); }
    void reboot() {
        rec.reset();
        meta.reset(new RecordLog(flash, META, BLOCKS));
        meta->begin();
        store.reset(new BlockStore(flash, BLOCKS, BLOCKS + PAGES * FLASH_PAGE, *meta));
        store->begin();
        rec.reset(new OutingRecorder(*store, rng));
    }
};

static TeamKeys keys(uint32_t gen) {
    TeamKeys k;
    k.keyGen = gen;
    for (int i = 0; i < 32; i++) {
        k.dataKey[i] = (uint8_t)(gen * 3 + i);
        k.adminKey[i] = (uint8_t)(0x80 + i);
    }
    return k;
}

// t seconds after T0, moving north at v m/s.
static TrackSecond moving(uint32_t t, double v, bool rate) {
    TrackSecond s;
    s.utc_s = T0 + t;
    s.fix = true;
    s.lat = LAT0 + v * t / M_PER_DEG;
    s.lon = LON0;
    s.speed_ms = (float)v;
    s.course_deg = 0;
    s.hdop = 0.8f;
    s.sats = 10;
    s.rateValid = rate;
    s.rate = rate ? 60.0f : 0;
    s.strokes = rate ? 1 : 0;
    s.strokeAt[0] = 64;
    return s;
}

struct Decoded {
    OutingInfo info;
    std::vector<TrackPoint> points;
    std::vector<uint32_t> chunks;
    std::vector<uint8_t> flags;
    size_t plaintext = 0;
    bool ended = false;
    EndReason reason{};
};

static Decoded decode(BlockStore &s, int i, const TeamKeys &k) {
    Decoded d;
    assert(s.outing(i, d.info));
    assert(d.info.keyGen == k.keyGen);
    uint8_t kOut[32];
    deriveKey(kOut, k.dataKey, 32, INFO_OUTING);
    uint8_t b[BLOCK_SIZE], pt[BLOCK_PT_MAX];
    uint32_t found = 0;
    for (uint32_t c = 0; found < d.info.blocks && c < 10000; c++) {
        if (!s.readBlock(d.info.outingId, c, b)) continue;
        found++;
        uint32_t chunk = b[20] | b[21] << 8 | b[22] << 16 | (uint32_t)b[23] << 24;
        assert(chunk == c);
        uint16_t len = b[24] | b[25] << 8;
        assert(len > 0 && len <= BLOCK_PT_MAX);
        uint8_t nonce[12];
        memcpy(nonce, b + 12, 8);
        memcpy(nonce + 8, b + 20, 4);
        assert(aeadOpen(pt, kOut, nonce, b, BLOCK_HEADER, b + BLOCK_HEADER, len, b + BLOCK_TAG_AT));
        for (uint32_t j = BLOCK_HEADER + len; j < BLOCK_TAG_AT; j++) assert(b[j] == 0xFF);
        DecodeResult r = decodeChunk(
            pt, len, [](const TrackPoint &p, void *ctx) { ((std::vector<TrackPoint> *)ctx)->push_back(p); },
            &d.points);
        assert(r.ok);
        if (r.ended) {
            d.ended = true;
            d.reason = r.endReason;
        }
        d.chunks.push_back(c);
        d.flags.push_back(b[2]);
        d.plaintext += len;
    }
    assert(found == d.info.blocks);
    return d;
}

static void outing_round_trip() {
    Rig r;
    r.rec->start(keys(1));
    assert(r.rec->active());
    for (uint32_t t = 0; t < 900; t++) r.rec->second(moving(t, 3.0, true));
    r.rec->end(EndReason::Quiet, T0 + 900);
    assert(!r.rec->active() && r.rec->writeFailures() == 0);
    assert(r.store->outingCount() == 1);
    Decoded d = decode(*r.store, 0, keys(1));
    for (size_t i = 0; i < d.chunks.size(); i++) assert(d.chunks[i] == i);
    assert(d.flags.front() & 1);
    assert(d.flags.back() & 2);
    for (size_t i = 1; i + 1 < d.flags.size(); i++) assert(d.flags[i] == 0);
    assert(d.ended && d.reason == EndReason::Quiet && d.info.hasEnd && d.info.closed);
    assert(d.points.size() == 900);
    for (size_t i = 0; i < 900; i++) assert(d.points[i].utc_s == T0 + i && !d.points[i].transport);
    assert(d.plaintext >= 7 * 900 && d.plaintext <= 9 * 900);
}

static void trailer_trip_is_sparse() {
    Rig r;
    r.rec->start(keys(1));
    for (uint32_t t = 0; t < 600; t++) r.rec->second(moving(t, 20.0, false));
    r.rec->end(EndReason::Quiet, T0 + 600);
    Decoded d = decode(*r.store, 0, keys(1));
    size_t first = 0;
    while (first < d.points.size() && !d.points[first].transport) first++;
    assert(first < d.points.size());
    assert(d.points[first].utc_s - T0 <= 180);
    for (size_t i = first; i < d.points.size(); i++) {
        assert(d.points[i].transport && d.points[i].fix);
        if (i > first) assert(d.points[i].utc_s - d.points[i - 1].utc_s == 30);
    }
    size_t n = d.points.size() - first;
    uint32_t span = 600 - (d.points[first].utc_s - T0);
    assert(n >= span / 30 && n <= span / 30 + 1);
}

static void downwind_with_strokes_is_not_transport() {
    Rig r;
    r.rec->start(keys(1));
    for (uint32_t t = 0; t < 600; t++) r.rec->second(moving(t, 6.0, true));
    r.rec->end(EndReason::Quiet, T0 + 600);
    Decoded d = decode(*r.store, 0, keys(1));
    assert(d.points.size() == 600);
    for (const TrackPoint &p : d.points) assert(!p.transport);
}

static void reboot_mid_outing() {
    Rig r;
    r.rec->start(keys(1));
    uint64_t id = r.rec->outingId();
    for (uint32_t t = 0; t < 300; t++) r.rec->second(moving(t, 3.0, true));
    uint32_t sealed = r.store->blocksUsed();
    assert(sealed >= 4);
    r.reboot(); // no end(): the open chunk is lost
    assert(r.store->outingCount() == 1);
    Decoded d = decode(*r.store, 0, keys(1));
    assert(d.info.outingId == id && d.info.blocks == sealed && !d.info.hasEnd && d.info.closed && !d.ended);
    assert(d.points.size() > 250 && d.points.size() < 300);
    r.rec->start(keys(1));
    assert(r.rec->outingId() != id && r.rec->outingId() != 0);
    r.rec->second(moving(400, 3.0, true));
    r.rec->end(EndReason::Quiet, T0 + 401);
    assert(r.store->outingCount() == 2);
}

static void rekey_mid_outing_starts_new_outing() {
    Rig r;
    r.rec->start(keys(1));
    for (uint32_t t = 0; t < 120; t++) r.rec->second(moving(t, 3.0, true));
    r.rec->end(EndReason::KeyChange, T0 + 120);
    r.rec->start(keys(2));
    for (uint32_t t = 120; t < 240; t++) r.rec->second(moving(t, 3.0, true));
    r.rec->end(EndReason::Quiet, T0 + 240);
    assert(r.store->outingCount() == 2);
    Decoded a = decode(*r.store, 0, keys(1)), b = decode(*r.store, 1, keys(2));
    assert(a.ended && a.reason == EndReason::KeyChange && a.points.size() == 120);
    assert(b.ended && b.reason == EndReason::Quiet && b.points.size() == 120);
    assert(b.points.front().utc_s == T0 + 120);
}

static void nonce_never_repeats() {
    Rig r;
    std::set<std::pair<uint64_t, uint32_t>> nonces;
    size_t blocks = 0;
    for (int o = 0; o < 3; o++) {
        r.rec->start(keys(1));
        for (uint32_t t = 0; t < 200; t++) r.rec->second(moving(o * 1000 + t, 3.0, true));
        r.rec->end(EndReason::Quiet, T0 + o * 1000 + 200);
    }
    uint8_t b[BLOCK_SIZE];
    for (int i = 0; i < r.store->outingCount(); i++) {
        OutingInfo o;
        r.store->outing(i, o);
        for (uint32_t c = 0; c < o.blocks; c++) {
            assert(r.store->readBlock(o.outingId, c, b));
            uint64_t id = 0;
            for (int k = 7; k >= 0; k--) id = id << 8 | b[12 + k];
            uint32_t chunk = b[20] | b[21] << 8 | b[22] << 16 | (uint32_t)b[23] << 24;
            nonces.insert({id, chunk});
            blocks++;
        }
    }
    assert(r.store->outingCount() == 3 && blocks > 6 && nonces.size() == blocks);
}

// RELEASE erases the store mid-outing: the recorder stops without writing another block.
static void abandon_writes_nothing() {
    Rig r;
    r.rec->start(keys(1));
    for (uint32_t t = 0; t < 100; t++) r.rec->second(moving(t, 3.0, true));
    uint32_t used = r.store->blocksUsed();
    assert(r.store->eraseAll());
    r.rec->abandon();
    assert(!r.rec->active());
    r.rec->second(moving(100, 3.0, true));
    r.rec->end(EndReason::Quiet, T0 + 101);
    assert(used > 0 && r.store->blocksUsed() == 0 && r.store->outingCount() == 0);
}

// A block write that fails is retried once in the next slot, so a minute of track is not lost.
static void failed_append_is_retried() {
    Rig r;
    r.rec->start(keys(1));
    r.flash.tearNextWrite = true;
    for (uint32_t t = 0; t < 120; t++) r.rec->second(moving(t, 3.0, true));
    r.rec->end(EndReason::Quiet, T0 + 120);
    assert(r.rec->writeFailures() == 0);
    Decoded d = decode(*r.store, 0, keys(1));
    assert(d.points.size() == 120 && d.chunks.front() == 0);
}

int main() {
    outing_round_trip();
    trailer_trip_is_sparse();
    downwind_with_strokes_is_not_transport();
    reboot_mid_outing();
    rekey_mid_outing_starts_new_outing();
    nonce_never_repeats();
    abandon_writes_nothing();
    failed_append_is_retried();
    printf("outing_recorder_test: all passed\n");
    return 0;
}
