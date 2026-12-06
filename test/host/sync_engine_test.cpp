// Host test for lib/track/sync_engine: the Bluetooth sync protocol (docs/tag_protocol.md).
// The test phone here builds its requests with tagcrypto: it is the reference for the app.
// cc -std=c99 -O2 -c lib/monocypher/monocypher.c -o .pio/monocypher.o && cc -std=c99 -O2 -c lib/monocypher/monocypher-ed25519.c -o .pio/monocypher-ed25519.o
// c++ -std=c++17 -Wall -I lib/power -I lib/track -I lib/tagcrypto -I lib/monocypher -I test/host lib/power/record_log.cpp lib/tagcrypto/tagcrypto.cpp lib/track/key_store.cpp lib/track/block_store.cpp lib/track/sync_engine.cpp test/host/sync_engine_test.cpp .pio/monocypher.o .pio/monocypher-ed25519.o -o .pio/sync_engine_test && .pio/sync_engine_test
#include "sync_engine.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <vector>

#include "fake_flash.h"
#include "tagcrypto.h"

using Bytes = std::vector<uint8_t>;

static const uint32_t KEYS = 0x6C000, META = 0x6E000, BLOCKS = 0x70000, PAGES = 8;
static const uint8_t TAG_ID[6] = {1, 2, 3, 4, 5, 6};
enum : uint8_t { OK = 0, BAD_REQUEST, NOT_AUTHENTICATED, AUTH_FAILED, NOT_CLAIMED, ALREADY_CLAIMED, NOT_FOUND, STALE_KEYGEN, BUSY, STORE_ERROR };

static Bytes hex(const char *s) {
    Bytes v;
    for (; s[0] && s[1]; s += 2) {
        unsigned b;
        sscanf(s, "%2x", &b);
        v.push_back((uint8_t)b);
    }
    return v;
}
static Bytes seq(uint8_t from, size_t n) {
    Bytes v(n);
    for (size_t i = 0; i < n; i++) v[i] = (uint8_t)(from + i);
    return v;
}
static void put(Bytes &b, uint64_t v, int n) {
    for (int i = 0; i < n; i++) b.push_back((uint8_t)(v >> (8 * i)));
}
static uint64_t get(const uint8_t *p, int n) {
    uint64_t v = 0;
    for (int i = n - 1; i >= 0; i--) v = v << 8 | p[i];
    return v;
}

static const Bytes DATA_KEY = seq(0x00, 32), ADMIN_KEY = seq(0x20, 32);
static const Bytes CLAIM_SEALED =
    hex("7615be6432889f5c58e4c3d75f16ef8798e0e01aff6b5541ce6161653679c9fc8e13d0317ef712b2de7b2abf82e2418"
        "3c7a5070cd8582e5e416a27b855f122c0cf2d0e6fc3032d13b77a1fe6c19f45e709a3b564");
static const Bytes REKEY_SEALED =
    hex("be096225897bbb1124c74ea59d1424d8e1943ca899827c24c4c30b5f97b1359181dcacb1f755fe8abe93e6f6f826b88"
        "a90935469ba7481008e6cd4f9ada0e84f5c8b6fc2c447d5fd5631ef95faedd791cf199c52");

struct TestRng : Rng {
    std::deque<Bytes> queued;
    uint8_t next = 0x40;
    void fill(uint8_t *p, size_t n) override {
        if (!queued.empty()) {
            assert(queued.front().size() == n);
            memcpy(p, queued.front().data(), n);
            queued.pop_front();
            return;
        }
        for (size_t i = 0; i < n; i++) p[i] = next++;
    }
};

struct FakeLink : SyncLink {
    std::vector<Bytes> ind, data;
    int refuse = 0;
    size_t max = 244; // ATT MTU 247
    size_t maxPayload() const override { return max; }
    void indicate(const uint8_t *p, size_t n) override {
        assert(n <= max);
        ind.emplace_back(p, p + n);
    }
    bool notifyData(const uint8_t *p, size_t n) override {
        assert(n <= max);
        if (refuse > 0) {
            refuse--;
            return false;
        }
        data.emplace_back(p, p + n);
        return true;
    }
};

struct Rig {
    FakeFlash flash{KEYS, (4 + PAGES) * FLASH_PAGE};
    TestRng rng;
    FakeLink link;
    std::unique_ptr<KeyStore> keys;
    std::unique_ptr<RecordLog> meta;
    std::unique_ptr<BlockStore> store;
    std::unique_ptr<SyncEngine> eng;
    Rig() {
        keys.reset(new KeyStore(flash, KEYS));
        keys->begin();
        meta.reset(new RecordLog(flash, META, BLOCKS));
        meta->begin();
        store.reset(new BlockStore(flash, BLOCKS, BLOCKS + PAGES * FLASH_PAGE, *meta));
        store->begin();
        eng.reset(new SyncEngine(*keys, *store, rng, TAG_ID));
    }
    // Sends a request; returns the one indication it produced.
    Bytes req(const Bytes &b) {
        size_t before = link.ind.size();
        eng->command(b.data(), b.size(), link);
        assert(link.ind.size() == before + 1);
        Bytes r = link.ind.back();
        assert(r.size() >= 2 && r[0] == (b[0] | 0x80));
        return r;
    }
    void claim(uint32_t keyGen = 1) {
        TeamKeys k;
        k.keyGen = keyGen;
        memcpy(k.dataKey, DATA_KEY.data(), 32);
        memcpy(k.adminKey, ADMIN_KEY.data(), 32);
        assert(keys->set(k));
    }
    Bytes hello() { return req({0x01}); }
    // HELLO then AUTH with the given key; returns AUTH's status.
    uint8_t auth(uint8_t role, const Bytes &teamKey, bool spoil = false) {
        Bytes h = hello();
        const uint8_t *challenge = h.data() + 2 + 14;
        uint8_t kAuth[32], mac[32];
        deriveKey(kAuth, teamKey.data(), 32, role == 1 ? INFO_AUTH : INFO_ADMIN);
        Bytes nonce = seq(0xb0, 16);
        authMac(mac, kAuth, challenge, nonce.data(), role);
        if (spoil) mac[0] ^= 1;
        Bytes a = {0x02, role};
        a.insert(a.end(), nonce.begin(), nonce.end());
        a.insert(a.end(), mac, mac + 32);
        return req(a)[1];
    }
};

static Bytes kOut() {
    Bytes k(32);
    deriveKey(k.data(), DATA_KEY.data(), 32, INFO_OUTING);
    return k;
}

// A block sealed as the recorder seals it, with a small plaintext.
static Bytes sealedBlock(uint32_t blockSeq, uint64_t id, uint32_t chunk, uint8_t flags) {
    Bytes b(BLOCK_SIZE, 0xFF);
    memset(b.data(), 0, BLOCK_HEADER);
    b[0] = 0xA7;
    b[1] = 1;
    b[2] = flags;
    Bytes h;
    put(h, blockSeq, 4);
    put(h, 1, 4);
    put(h, id, 8);
    put(h, chunk, 4);
    put(h, 40, 2);
    memcpy(b.data() + 4, h.data(), h.size());
    Bytes pt = seq((uint8_t)chunk, 40), nonce(b.begin() + 12, b.begin() + 24), k = kOut();
    aeadSeal(b.data() + BLOCK_HEADER, b.data() + BLOCK_TAG_AT, k.data(), nonce.data(), b.data(), BLOCK_HEADER,
             pt.data(), pt.size());
    return b;
}

static void addOuting(Rig &r, uint64_t id, uint32_t blocks) {
    for (uint32_t c = 0; c < blocks; c++)
        assert(r.store->append(sealedBlock(r.store->nextBlockSeq(), id, c, (c == 0 ? 1 : 0) | (c + 1 == blocks ? 2 : 0)).data()));
}

static void hello_unclaimed() {
    Rig r;
    Bytes h = r.hello();
    assert(h.size() == 38 && h[1] == OK);
    assert(h[2] == 1 && get(&h[3], 2) == 0x0701);
    assert(memcmp(&h[5], TAG_ID, 6) == 0);
    assert(h[11] == 0 && get(&h[12], 4) == 0);
    assert(get(&h[32], 2) == 0 && get(&h[34], 2) == PAGES * 8 && get(&h[36], 2) == 0);
    Bytes h2 = r.hello();
    assert(memcmp(&h[16], &h2[16], 16) != 0); // a new challenge each time
}

static void claim_flow() {
    Rig r;
    r.rng.queued.push_back(hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb")); // RFC 7748 Bob
    Bytes b = {0x10};
    Bytes alicePub = hex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
    b.insert(b.end(), alicePub.begin(), alicePub.end());
    Bytes resp = r.req(b);
    assert(resp[1] == OK && resp.size() == 34);
    assert(Bytes(resp.begin() + 2, resp.end()) == hex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"));
    Bytes k = {0x11};
    k.insert(k.end(), CLAIM_SEALED.begin(), CLAIM_SEALED.end());
    assert(r.req(k)[1] == OK);
    assert(r.keys->claimed() && r.keys->keys().keyGen == 1);
    assert(memcmp(r.keys->keys().dataKey, DATA_KEY.data(), 32) == 0);
    assert(memcmp(r.keys->keys().adminKey, ADMIN_KEY.data(), 32) == 0);
    assert(r.eng->keysChanged() && !r.eng->keysChanged());
    Bytes h = r.hello();
    assert(h[11] == 1 && get(&h[12], 4) == 1);
}

static void claim_when_claimed_refused() {
    Rig r;
    r.claim();
    Bytes b = {0x10};
    Bytes pub(32, 9);
    b.insert(b.end(), pub.begin(), pub.end());
    assert(r.req(b)[1] == ALREADY_CLAIMED);
}

static void claim_keys_without_begin_refused() {
    Rig r;
    Bytes k = {0x11};
    k.insert(k.end(), CLAIM_SEALED.begin(), CLAIM_SEALED.end());
    assert(r.req(k)[1] == BAD_REQUEST);
    assert(!r.keys->claimed());
}

static void disconnect_mid_claim_leaves_unclaimed() {
    Rig r;
    r.rng.queued.push_back(hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb"));
    Bytes b = {0x10};
    Bytes alicePub = hex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
    b.insert(b.end(), alicePub.begin(), alicePub.end());
    assert(r.req(b)[1] == OK);
    r.eng->disconnected();
    Bytes k = {0x11};
    k.insert(k.end(), CLAIM_SEALED.begin(), CLAIM_SEALED.end());
    assert(r.req(k)[1] == BAD_REQUEST);
    assert(!r.keys->claimed() && !r.eng->keysChanged());
}

static void auth_data_ok() {
    Rig r;
    r.claim();
    assert(r.auth(1, DATA_KEY) == OK);
    assert(r.req({0x03, 0, 0})[1] == OK);
}

static void auth_wrong_mac() {
    Rig r;
    r.claim();
    assert(r.auth(1, DATA_KEY, true) == AUTH_FAILED);
    assert(r.auth(2, DATA_KEY) == AUTH_FAILED); // admin role needs the admin key
    assert(r.req({0x03, 0, 0})[1] == NOT_AUTHENTICATED);
}

static void auth_twice_needs_new_hello() {
    Rig r;
    r.claim();
    assert(r.auth(1, DATA_KEY, true) == AUTH_FAILED);
    Bytes a = {0x02, 1};
    a.resize(2 + 16 + 32, 0);
    assert(r.req(a)[1] == BAD_REQUEST); // the challenge was spent
}

static void list_without_auth() {
    Rig r;
    r.claim();
    assert(r.req({0x03, 0, 0})[1] == NOT_AUTHENTICATED);
    Rig u; // unclaimed: AUTH is refused
    Bytes a = {0x02, 1};
    a.resize(2 + 16 + 32, 0);
    u.hello();
    assert(u.req(a)[1] == NOT_CLAIMED);
}

static void list_pages() {
    Rig r;
    r.claim();
    for (uint64_t id = 1; id <= 15; id++) addOuting(r, 0x100 + id, id == 3 ? 2 : 1);
    assert(r.auth(1, DATA_KEY) == OK);
    Bytes p1 = r.req({0x03, 0, 0});
    assert(p1[1] == OK && get(&p1[2], 2) == 15 && p1[4] == 11 && p1.size() == 5 + 11 * 20);
    for (int i = 0; i < 11; i++) assert(get(&p1[5 + 20 * i], 8) == 0x101u + i);
    const uint8_t *e3 = &p1[5 + 20 * 2]; // outing 0x103: blocks 2, firstBlockSeq 2
    assert(get(e3 + 8, 4) == 2 && get(e3 + 12, 2) == 2 && get(e3 + 14, 4) == 1 && e3[18] == 0x06 && e3[19] == 0);
    Bytes p2 = r.req({0x03, 11, 0});
    assert(p2[1] == OK && get(&p2[2], 2) == 15 && p2[4] == 4 && p2.size() == 5 + 4 * 20);
    assert(get(&p2[5], 8) == 0x10C);
    Bytes p3 = r.req({0x03, 15, 0});
    assert(p3[1] == OK && p3[4] == 0);
}

static Bytes readReq(uint64_t id, uint32_t from) {
    Bytes b = {0x04};
    put(b, id, 8);
    put(b, from, 4);
    return b;
}

// Reassembles data frames [chunkIndex u32][offset u16][bytes] into blocks; every frame but a
// block's last is as large as the link allows.
static std::vector<std::pair<uint32_t, Bytes>> blocksOf(const std::vector<Bytes> &frames, size_t max = 244) {
    std::vector<std::pair<uint32_t, Bytes>> out;
    for (size_t i = 0; i < frames.size(); i++) {
        const Bytes &f = frames[i];
        uint32_t chunk = (uint32_t)get(f.data(), 4);
        uint16_t offset = (uint16_t)get(f.data() + 4, 2);
        if (offset == 0) out.push_back({chunk, Bytes()});
        assert(out.back().first == chunk && out.back().second.size() == offset);
        out.back().second.insert(out.back().second.end(), f.begin() + 6, f.end());
        assert(f.size() == max || out.back().second.size() == BLOCK_SIZE);
    }
    for (auto &b : out) assert(b.second.size() == BLOCK_SIZE);
    return out;
}

static void checkOpens(const Bytes &b) {
    Bytes k = kOut();
    uint8_t pt[BLOCK_PT_MAX];
    uint16_t len = (uint16_t)get(&b[24], 2);
    assert(aeadOpen(pt, k.data(), &b[12], b.data(), BLOCK_HEADER, &b[BLOCK_HEADER], len, &b[BLOCK_TAG_AT]));
}

static void read_streams_blocks() {
    Rig r;
    r.claim();
    addOuting(r, 0xA1, 1);
    addOuting(r, 0xB2, 3);
    assert(r.auth(1, DATA_KEY) == OK);
    size_t before = r.link.ind.size();
    r.eng->command(readReq(0xB2, 0).data(), 13, r.link);
    assert(r.link.data.size() == 9); // 238 + 238 + 36 bytes a block
    assert(r.link.data[0].size() == 244 && r.link.data[2].size() == 42);
    auto blocks = blocksOf(r.link.data);
    for (uint32_t c = 0; c < 3; c++) {
        assert(blocks[c].first == c);
        checkOpens(blocks[c].second);
    }
    assert(r.link.ind.size() == before + 1);
    Bytes done = r.link.ind.back();
    assert(done[0] == 0x84 && done[1] == OK && get(&done[2], 8) == 0xB2 && get(&done[10], 4) == 3);
    assert(r.req(readReq(0xC3, 0))[1] == NOT_FOUND);
}

static void read_waits_for_buffer() {
    Rig r;
    r.claim();
    addOuting(r, 0xB2, 3);
    assert(r.auth(1, DATA_KEY) == OK);
    size_t before = r.link.ind.size();
    r.link.refuse = 5;
    r.eng->command(readReq(0xB2, 0).data(), 13, r.link);
    for (int i = 0; i < 10; i++) r.eng->pump(r.link);
    auto blocks = blocksOf(r.link.data);
    assert(blocks.size() == 3);
    assert(r.link.ind.size() == before + 1 && get(&r.link.ind.back()[10], 4) == 3);
    r.eng->pump(r.link); // nothing more
    assert(r.link.data.size() == 9 && r.link.ind.size() == before + 1);
}

// The firmware hands the engine a link that takes a few frames per loop() pass: a long READ
// must not hold the loop (accelerometer FIFO, loop guard).
static void read_in_slices() {
    Rig r;
    r.claim();
    addOuting(r, 0xB2, 3);
    assert(r.auth(1, DATA_KEY) == OK);
    size_t before = r.link.ind.size();
    BudgetLink first(r.link, 4);
    r.eng->command(readReq(0xB2, 0).data(), 13, first);
    assert(r.link.data.size() == 4 && r.link.ind.size() == before);
    BudgetLink second(r.link, 4);
    r.eng->pump(second);
    assert(r.link.data.size() == 8 && r.link.ind.size() == before);
    BudgetLink third(r.link, 4);
    r.eng->pump(third);
    assert(r.link.data.size() == 9 && r.link.ind.size() == before + 1);
    assert(blocksOf(r.link.data).size() == 3 && get(&r.link.ind.back()[10], 4) == 3);
}

static void read_resumes_from_chunk() {
    Rig r;
    r.claim();
    addOuting(r, 0xB2, 3);
    assert(r.auth(1, DATA_KEY) == OK);
    r.eng->command(readReq(0xB2, 2).data(), 13, r.link);
    auto blocks = blocksOf(r.link.data);
    assert(blocks.size() == 1 && blocks[0].first == 2);
    assert(get(&r.link.ind.back()[10], 4) == 1);
}

// iPhones often negotiate ATT MTU 185: frames and LIST pages shrink to fit.
static void small_mtu() {
    Rig r;
    r.link.max = 182;
    r.claim();
    for (uint64_t id = 1; id <= 15; id++) addOuting(r, 0x100 + id, id == 3 ? 3 : 1);
    assert(r.auth(1, DATA_KEY) == OK);
    Bytes p1 = r.req({0x03, 0, 0});
    assert(p1[1] == OK && get(&p1[2], 2) == 15 && p1[4] == 8 && p1.size() == 5 + 8 * 20);
    r.eng->command(readReq(0x103, 0).data(), 13, r.link);
    assert(r.link.data.size() == 9 && r.link.data[0].size() == 182 && r.link.data[2].size() == 6 + 160);
    auto blocks = blocksOf(r.link.data, 182);
    assert(blocks.size() == 3);
    for (auto &b : blocks) checkOpens(b.second);
}

static Bytes confirmReq(uint64_t id) {
    Bytes b = {0x05};
    put(b, id, 8);
    return b;
}

static void confirm_flow() {
    Rig r;
    r.claim();
    addOuting(r, 0xA1, 2);
    addOuting(r, 0xB2, 1);
    assert(r.auth(1, DATA_KEY) == OK);
    assert(r.req(confirmReq(0xA1))[1] == OK);
    assert(r.req(confirmReq(0xA1))[1] == OK);
    Bytes l = r.req({0x03, 0, 0});
    assert(l[5 + 18] & 1);
    assert(!(l[5 + 20 + 18] & 1));
    r.store->setRecording(0xB2);
    assert(r.req(confirmReq(0xB2))[1] == BAD_REQUEST);
    assert(r.req(confirmReq(0xC3))[1] == NOT_FOUND);
}

static Bytes rekeyReq(const Bytes &sealed) {
    Bytes b = {0x12};
    Bytes nonce = seq(0xc0, 12);
    b.insert(b.end(), nonce.begin(), nonce.end());
    b.insert(b.end(), sealed.begin(), sealed.end());
    return b;
}

static void rekey_by_member_phone() {
    Rig r;
    r.claim(1);
    assert(r.auth(1, DATA_KEY) == OK);
    Bytes bad = REKEY_SEALED;
    bad[5] ^= 1;
    assert(r.req(rekeyReq(bad))[1] == AUTH_FAILED);
    assert(r.req(rekeyReq(REKEY_SEALED))[1] == OK);
    assert(r.keys->keys().keyGen == 2);
    assert(memcmp(r.keys->keys().dataKey, seq(0x40, 32).data(), 32) == 0);
    assert(memcmp(r.keys->keys().adminKey, seq(0x60, 32).data(), 32) == 0);
    assert(r.eng->keysChanged());
    // Replayed after it was applied: no longer opens under the new admin key.
    assert(r.req(rekeyReq(REKEY_SEALED))[1] == AUTH_FAILED);
    // Opens, but does not move keyGen forward.
    uint8_t kRekey[32], pt[68], sealed[84];
    Bytes newAdmin = seq(0x60, 32);
    deriveKey(kRekey, newAdmin.data(), 32, INFO_REKEY);
    memcpy(pt, seq(0x90, 64).data(), 64);
    pt[64] = 2;
    pt[65] = pt[66] = pt[67] = 0;
    Bytes ad = {2, 0, 0, 0}, nonce = seq(0xc0, 12);
    aeadSeal(sealed, sealed + 68, kRekey, nonce.data(), ad.data(), 4, pt, 68);
    assert(r.req(rekeyReq(Bytes(sealed, sealed + 84)))[1] == STALE_KEYGEN);
    assert(r.keys->keys().keyGen == 2);
}

static void release_needs_admin() {
    Rig r;
    r.claim();
    addOuting(r, 0xA1, 2);
    assert(r.auth(1, DATA_KEY) == OK);
    assert(r.req({0x13})[1] == NOT_AUTHENTICATED);
    assert(r.keys->claimed());
    assert(r.auth(2, ADMIN_KEY) == OK);
    assert(r.req({0x03, 0, 0})[1] == OK); // admin also grants data
    assert(r.req({0x13})[1] == OK);
    assert(!r.keys->claimed() && r.store->outingCount() == 0 && r.eng->keysChanged());
    assert(r.req({0x03, 0, 0})[1] == NOT_AUTHENTICATED);
}

static void bad_requests() {
    Rig r;
    assert(r.req({0x7f})[1] == BAD_REQUEST);
    assert(r.req({0x10, 1, 2})[1] == BAD_REQUEST); // short public key
    r.claim();
    assert(r.auth(1, DATA_KEY) == OK);
    assert(r.req({0x05, 1})[1] == BAD_REQUEST); // short outingId
}

int main() {
    hello_unclaimed();
    claim_flow();
    claim_when_claimed_refused();
    claim_keys_without_begin_refused();
    disconnect_mid_claim_leaves_unclaimed();
    auth_data_ok();
    auth_wrong_mac();
    auth_twice_needs_new_hello();
    list_without_auth();
    list_pages();
    read_streams_blocks();
    read_waits_for_buffer();
    read_in_slices();
    read_resumes_from_chunk();
    small_mtu();
    confirm_flow();
    rekey_by_member_phone();
    release_needs_admin();
    bad_requests();
    printf("sync_engine_test: all passed\n");
    return 0;
}
