// Host test for lib/track/sync_port: radio callbacks to the sync engine without blocking loop().
// cc -std=c99 -O2 -c lib/monocypher/monocypher.c -o .pio/monocypher.o && cc -std=c99 -O2 -c lib/monocypher/monocypher-ed25519.c -o .pio/monocypher-ed25519.o
// c++ -std=c++17 -Wall -I lib/power -I lib/track -I lib/tagcrypto -I lib/monocypher -I test/host lib/power/record_log.cpp lib/tagcrypto/tagcrypto.cpp lib/track/key_store.cpp lib/track/block_store.cpp lib/track/sync_engine.cpp lib/track/sync_port.cpp test/host/sync_port_test.cpp .pio/monocypher.o .pio/monocypher-ed25519.o -o .pio/sync_port_test && .pio/sync_port_test
#include "sync_port.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>

#include "fake_flash.h"
#include "tagcrypto.h"

typedef std::vector<uint8_t> Bytes;
static const uint32_t KEYS = 0x6C000, META = 0x6E000, BLOCKS = 0x70000, PAGES = 4;
static const uint8_t OK = 0, NOT_AUTHENTICATED = 2, BUSY = 8;

struct TestRng : Rng {
    uint8_t n = 0;
    void fill(uint8_t *p, size_t len) override {
        for (size_t i = 0; i < len; i++) p[i] = n++;
    }
};

struct FakeRadio : SyncRadio {
    uint32_t t = 0, msPerFrame = 0;
    bool conn[4] = {}, keep[4] = {}, busyInd = false;
    std::vector<std::pair<uint16_t, Bytes>> ind, data;
    std::vector<uint16_t> disconnects;
    std::function<void()> midPoll; // runs once, while poll() checks connection 1
    Sent indicate(uint16_t c, const uint8_t *p, size_t n) override {
        if (!conn[c]) return GONE;
        if (busyInd) return BUSY;
        ind.push_back({c, Bytes(p, p + n)});
        return SENT;
    }
    bool notifyData(uint16_t c, const uint8_t *p, size_t n) override {
        t += msPerFrame;
        data.push_back({c, Bytes(p, p + n)});
        return true;
    }
    size_t maxPayload(uint16_t) const override { return 244; }
    bool connected(uint16_t c) const override {
        if (c == 1 && midPoll) {
            std::function<void()> f = midPoll;
            const_cast<FakeRadio *>(this)->midPoll = nullptr;
            f();
        }
        return c < 4 && conn[c];
    }
    bool keepConnection(uint16_t c) const override { return keep[c]; }
    void disconnect(uint16_t c) override { disconnects.push_back(c); }
    uint32_t nowMs() const override { return t; }
};

static Bytes dataKey() {
    Bytes k(32);
    for (int i = 0; i < 32; i++) k[i] = (uint8_t)i;
    return k;
}

struct Rig {
    FakeFlash flash{KEYS, (4 + PAGES) * FLASH_PAGE};
    TestRng rng;
    FakeRadio radio;
    std::unique_ptr<KeyStore> keys;
    std::unique_ptr<RecordLog> meta;
    std::unique_ptr<BlockStore> store;
    std::unique_ptr<SyncEngine> eng;
    std::unique_ptr<SyncPort> port;
    Rig() {
        keys.reset(new KeyStore(flash, KEYS));
        meta.reset(new RecordLog(flash, META, BLOCKS));
        store.reset(new BlockStore(flash, BLOCKS, BLOCKS + PAGES * FLASH_PAGE, *meta));
        keys->begin();
        meta->begin();
        store->begin();
        TeamKeys t;
        t.keyGen = 1;
        memcpy(t.dataKey, dataKey().data(), 32);
        memset(t.adminKey, 0x77, 32);
        assert(keys->set(t));
        const uint8_t id[6] = {1, 2, 3, 4, 5, 6};
        eng.reset(new SyncEngine(*keys, *store, rng, id));
        port.reset(new SyncPort(*eng, radio));
        radio.conn[0] = radio.conn[1] = true;
    }
    void write(uint16_t c, Bytes b) { assert(port->post(c, b.data(), b.size())); }
    const Bytes &last(uint16_t c) const {
        for (size_t i = radio.ind.size(); i-- > 0;)
            if (radio.ind[i].first == c) return radio.ind[i].second;
        assert(false);
        return radio.ind[0].second;
    }
    uint8_t auth(uint16_t c) {
        write(c, {0x01});
        port->poll();
        const uint8_t *challenge = last(c).data() + 2 + 14;
        uint8_t k[32], mac[32], nonce[16] = {};
        deriveKey(k, dataKey().data(), 32, INFO_AUTH);
        authMac(mac, k, challenge, nonce, 1);
        Bytes a = {0x02, 1};
        a.insert(a.end(), nonce, nonce + 16);
        a.insert(a.end(), mac, mac + 32);
        write(c, a);
        port->poll();
        assert(last(c)[0] == 0x82);
        return last(c)[1];
    }
    void outing(uint64_t id, uint32_t blocks) {
        for (uint32_t c = 0; c < blocks; c++) {
            uint8_t b[BLOCK_SIZE];
            memset(b, 0xFF, sizeof b);
            memset(b, 0, BLOCK_HEADER);
            b[0] = 0xA7;
            b[1] = 1;
            b[2] = (c == 0 ? 1 : 0) | (c + 1 == blocks ? 2 : 0);
            uint32_t seq = store->nextBlockSeq();
            for (int i = 0; i < 4; i++) {
                b[4 + i] = (uint8_t)(seq >> (8 * i));
                b[20 + i] = (uint8_t)(c >> (8 * i));
            }
            b[8] = 1;
            for (int i = 0; i < 8; i++) b[12 + i] = (uint8_t)(id >> (8 * i));
            b[24] = 10;
            assert(store->append(b));
        }
    }
};

static Bytes readReq(uint64_t id) {
    Bytes r = {0x04};
    for (int i = 0; i < 8; i++) r.push_back((uint8_t)(id >> (8 * i)));
    for (int i = 0; i < 4; i++) r.push_back(0);
    return r;
}

// Bluefruit's indicate() waits for the confirmation forever, and hangs if the phone drops:
// the port leaves a refused response pending, and the phone's next request waits behind it.
static void refused_indication_is_retried_in_order() {
    Rig r;
    r.radio.busyInd = true;
    r.write(0, {0x01});
    r.write(0, {0x03, 0, 0});
    r.port->poll();
    r.port->poll();
    assert(r.radio.ind.empty() && r.port->busy());
    r.radio.busyInd = false;
    r.port->poll();
    assert(r.radio.ind.size() == 2);
    assert(r.radio.ind[0].second[0] == 0x81 && r.radio.ind[0].second.size() == 2 + 36);
    assert(r.radio.ind[1].second == Bytes({0x83, NOT_AUTHENTICATED}));
}

// A response for a phone that is gone is dropped, not retried.
static void response_to_a_gone_phone_is_dropped() {
    Rig r;
    r.radio.busyInd = true;
    r.write(0, {0x01});
    r.port->poll();
    r.radio.conn[0] = false;
    r.radio.busyInd = false;
    r.port->poll();
    assert(r.radio.ind.empty());
}

// A disconnect reaches the engine from loop(): the next phone on the same handle starts with no
// auth, and requests the gone phone left in the queue are dropped.
static void disconnect_ends_the_session() {
    Rig r;
    assert(r.auth(0) == OK);
    r.write(0, {0x03, 0, 0});
    r.port->dropped(0);
    r.port->poll();
    size_t before = r.radio.ind.size();
    assert(r.radio.ind.back().second[0] == 0x82); // the queued LIST was dropped
    r.write(0, {0x03, 0, 0});
    r.port->poll();
    assert(r.radio.ind.size() == before + 1 && r.last(0) == Bytes({0x83, NOT_AUTHENTICATED}));
}

// A phone drops and a new one writes on the same handle while poll() runs: the write waits for the
// next poll(), after the old session (and its auth) is gone.
static void handle_reused_mid_poll() {
    Rig r;
    assert(r.auth(0) == OK);
    r.radio.midPoll = [&] {
        r.port->dropped(0);
        r.write(0, {0x03, 0, 0});
    };
    size_t before = r.radio.ind.size();
    r.port->poll();
    assert(r.radio.ind.size() == before);
    r.port->poll();
    assert(r.last(0) == Bytes({0x83, NOT_AUTHENTICATED}));
}

// One phone at a time: another phone gets BUSY while the session is active, and takes over
// once it has been quiet for SESSION_HOLD_MS.
static void second_phone_waits_for_the_session() {
    Rig r;
    assert(r.auth(0) == OK);
    r.radio.t = 1000;
    r.write(1, {0x01});
    r.port->poll();
    assert(r.last(1) == Bytes({0x81, BUSY}));
    r.write(0, {0x03, 0, 0});
    r.port->poll();
    assert(r.last(0)[0] == 0x83 && r.last(0)[1] == OK); // still authenticated
    r.radio.t = 1000 + SyncPort::SESSION_HOLD_MS;
    assert(!r.port->busy());
    r.write(1, {0x01});
    r.port->poll();
    assert(r.last(1)[0] == 0x81 && r.last(1).size() == 2 + 36);
    r.radio.t += 1000;
    r.write(0, {0x03, 0, 0});
    r.port->poll();
    assert(r.last(0) == Bytes({0x83, BUSY}));
}

// A READ goes out a slice per poll(): at most FRAMES_PER_POLL frames, and no more once SLICE_MS
// has passed, so the accelerometer FIFO (320 ms) is drained in time.
static void read_goes_out_in_slices() {
    Rig r;
    r.outing(0xB2, 3); // 9 frames of 238/238/36 bytes
    assert(r.auth(0) == OK);
    r.write(0, readReq(0xB2));
    r.port->poll();
    assert(r.radio.data.size() == (size_t)SyncPort::FRAMES_PER_POLL);
    assert(r.last(0)[0] == 0x82);
    r.port->poll();
    assert(r.radio.data.size() == 9 && r.last(0)[0] == 0x84 && r.last(0)[1] == OK);

    r.radio.data.clear();
    r.radio.msPerFrame = SyncPort::SLICE_MS / 2;
    r.write(0, readReq(0xB2));
    r.port->poll();
    assert(r.radio.data.size() == 2);
}

// Phones must not hold the head unit's slot: a connection that neither syncs nor listens to the
// cadence or the text stream is dropped after IDLE_DISCONNECT_MS.
static void idle_connections_are_dropped() {
    Rig r;
    r.radio.keep[1] = true; // the CS300
    r.port->poll();
    r.radio.t = SyncPort::IDLE_DISCONNECT_MS - 1;
    r.port->poll();
    assert(r.radio.disconnects.empty());
    r.radio.t = SyncPort::IDLE_DISCONNECT_MS;
    r.port->poll();
    r.port->poll();
    assert(r.radio.disconnects == std::vector<uint16_t>({0}));

    Rig s; // a request restarts the idle clock
    s.radio.keep[1] = true;
    s.port->poll();
    s.radio.t = 20000;
    s.write(0, {0x01});
    s.port->poll();
    s.radio.t = 20000 + SyncPort::IDLE_DISCONNECT_MS - 1;
    s.port->poll();
    assert(s.radio.disconnects.empty());
    s.radio.t = 20000 + SyncPort::IDLE_DISCONNECT_MS;
    s.port->poll();
    assert(s.radio.disconnects == std::vector<uint16_t>({0}));
}

int main() {
    refused_indication_is_retried_in_order();
    response_to_a_gone_phone_is_dropped();
    disconnect_ends_the_session();
    handle_reused_mid_poll();
    second_phone_waits_for_the_session();
    read_goes_out_in_slices();
    idle_connections_are_dropped();
    printf("sync_port_test: all passed\n");
    return 0;
}
