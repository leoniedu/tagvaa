#include "sync_engine.h"

#include <string.h>

#include "tagcrypto.h"

enum : uint8_t { HELLO = 0x01, AUTH = 0x02, LIST = 0x03, READ = 0x04, CONFIRM = 0x05,
                 CLAIM_BEGIN = 0x10, CLAIM_KEYS = 0x11, REKEY = 0x12, RELEASE = 0x13 };
enum : uint8_t { OK = 0, BAD_REQUEST, NOT_AUTHENTICATED, AUTH_FAILED, NOT_CLAIMED, ALREADY_CLAIMED, NOT_FOUND,
                 STALE_KEYGEN, BUSY, STORE_ERROR };
static const uint8_t PROTO = 1, LIST_MAX = 11, FRAME_HEADER = 6;
static const char CLAIM_AD[] = "tagvaa claim";

static void put(uint8_t *p, uint64_t v, int n) {
    for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint64_t get(const uint8_t *p, int n) {
    uint64_t v = 0;
    for (int i = n - 1; i >= 0; i--) v = v << 8 | p[i];
    return v;
}

SyncEngine::SyncEngine(KeyStore &keys, BlockStore &store, Rng &rng, const uint8_t tagId[6], uint16_t fw)
    : keys_(keys), store_(store), rng_(rng), fw_(fw) {
    memcpy(tagId_, tagId, 6);
}

SyncEngine::~SyncEngine() { clearSession(); }

void SyncEngine::clearSession() {
    challengeFresh_ = authData_ = authAdmin_ = claimBegun_ = false;
    reading_ = loaded_ = false;
    wipe(claimSecret_, sizeof claimSecret_);
}

void SyncEngine::disconnected() { clearSession(); }

bool SyncEngine::keysChanged() {
    bool c = keysChanged_;
    keysChanged_ = false;
    return c;
}

void SyncEngine::respond(SyncLink &link, uint8_t op, uint8_t status, const uint8_t *payload, size_t n) {
    uint8_t r[2 + 5 + LIST_MAX * 20];
    r[0] = op | 0x80;
    r[1] = status;
    if (n) memcpy(r + 2, payload, n);
    link.indicate(r, 2 + n);
}

bool SyncEngine::findOuting(uint64_t id, OutingInfo &o) const {
    for (int i = 0; i < store_.outingCount(); i++)
        if (store_.outing(i, o) && o.outingId == id) return true;
    return false;
}

void SyncEngine::command(const uint8_t *p, size_t n, SyncLink &link) {
    if (n == 0) return;
    uint8_t op = p[0];
    const uint8_t *a = p + 1;
    size_t an = n - 1;
    switch (op) {
    case HELLO: hello(link); return;
    case AUTH: respond(link, op, auth(a, an)); return;
    case LIST: list(a, an, link); return;
    case READ: read(a, an, link); return;
    case CONFIRM: respond(link, op, confirm(a, an)); return;
    case CLAIM_BEGIN: claimBegin(a, an, link); return;
    case CLAIM_KEYS: respond(link, op, claimKeys(a, an)); return;
    case REKEY: respond(link, op, rekey(a, an)); return;
    case RELEASE: respond(link, op, release()); return;
    default: respond(link, op, BAD_REQUEST); return;
    }
}

void SyncEngine::hello(SyncLink &link) {
    rng_.fill(challenge_, sizeof challenge_);
    challengeFresh_ = true;
    authData_ = authAdmin_ = false;
    reading_ = loaded_ = false; // a READ the phone could not receive (Data not subscribed)
    uint8_t r[36];
    r[0] = PROTO;
    put(r + 1, fw_, 2);
    memcpy(r + 3, tagId_, 6);
    r[9] = keys_.claimed() ? 1 : 0;
    put(r + 10, keys_.claimed() ? keys_.keys().keyGen : 0, 4);
    memcpy(r + 14, challenge_, 16);
    put(r + 30, store_.blocksUsed(), 2);
    put(r + 32, store_.blocksTotal(), 2);
    put(r + 34, store_.lostOutings(), 2);
    respond(link, HELLO, OK, r, sizeof r);
}

uint8_t SyncEngine::auth(const uint8_t *p, size_t n) {
    if (n != 1 + 16 + 32) return BAD_REQUEST;
    if (!keys_.claimed()) return NOT_CLAIMED;
    if (!challengeFresh_) return BAD_REQUEST;
    challengeFresh_ = false; // one attempt per HELLO
    uint8_t role = p[0];
    if (role != 1 && role != 2) return BAD_REQUEST;
    uint8_t k[32];
    if (role == 1) deriveKey(k, keys_.keys().dataKey, 32, INFO_AUTH);
    else deriveKey(k, keys_.keys().adminKey, 32, INFO_ADMIN);
    bool ok = authCheck(k, challenge_, p + 1, role, p + 17);
    wipe(k, sizeof k);
    if (!ok) return AUTH_FAILED;
    authData_ = true;
    authAdmin_ = role == 2;
    return OK;
}

void SyncEngine::list(const uint8_t *p, size_t n, SyncLink &link) {
    if (n != 2) return respond(link, LIST, BAD_REQUEST);
    if (!authData_) return respond(link, LIST, NOT_AUTHENTICATED);
    int start = (int)get(p, 2), total = store_.outingCount();
    size_t fit = (link.maxPayload() - 5) / 20;
    uint8_t max = fit < LIST_MAX ? (uint8_t)fit : LIST_MAX;
    uint8_t r[3 + LIST_MAX * 20];
    put(r, total, 2);
    uint8_t count = 0;
    for (int i = start; i < total && count < max; i++) {
        OutingInfo o;
        if (!store_.outing(i, o)) break;
        uint8_t *e = r + 3 + 20 * count++;
        put(e, o.outingId, 8);
        put(e + 8, o.firstBlockSeq, 4);
        put(e + 12, o.blocks, 2);
        put(e + 14, o.keyGen, 4);
        e[18] = (o.confirmed ? 1 : 0) | (o.closed ? 2 : 0) | (o.hasEnd ? 4 : 0);
        e[19] = 0;
    }
    r[2] = count;
    respond(link, LIST, OK, r, 3 + 20 * count);
}

void SyncEngine::read(const uint8_t *p, size_t n, SyncLink &link) {
    if (n != 12) return respond(link, READ, BAD_REQUEST);
    if (!authData_) return respond(link, READ, NOT_AUTHENTICATED);
    if (reading_) return respond(link, READ, BUSY);
    OutingInfo o;
    if (!findOuting(get(p, 8), o)) return respond(link, READ, NOT_FOUND);
    reading_ = true;
    loaded_ = false;
    readId_ = o.outingId;
    readChunk_ = (uint32_t)get(p + 8, 4);
    lastChunk_ = o.lastChunk;
    chunksSent_ = 0;
    pump(link);
}

void SyncEngine::pump(SyncLink &link) {
    while (reading_) {
        if (!loaded_) {
            while (readChunk_ <= lastChunk_ && !store_.readBlock(readId_, readChunk_, block_)) readChunk_++;
            if (readChunk_ > lastChunk_) {
                reading_ = false;
                uint8_t r[12];
                put(r, readId_, 8);
                put(r + 8, chunksSent_, 4);
                respond(link, READ, OK, r, sizeof r);
                return;
            }
            loaded_ = true;
            offset_ = 0;
        }
        uint8_t f[FRAME_HEADER + 244];
        size_t room = link.maxPayload() < sizeof f ? link.maxPayload() : sizeof f;
        size_t len = room - FRAME_HEADER < BLOCK_SIZE - offset_ ? room - FRAME_HEADER : BLOCK_SIZE - offset_;
        put(f, readChunk_, 4);
        put(f + 4, offset_, 2);
        memcpy(f + FRAME_HEADER, block_ + offset_, len);
        if (!link.notifyData(f, FRAME_HEADER + len)) return; // retried from loop()
        offset_ += len;
        if (offset_ == BLOCK_SIZE) {
            loaded_ = false;
            chunksSent_++;
            readChunk_++;
        }
    }
}

uint8_t SyncEngine::confirm(const uint8_t *p, size_t n) {
    if (n != 8) return BAD_REQUEST;
    if (!authData_) return NOT_AUTHENTICATED;
    OutingInfo o;
    if (!findOuting(get(p, 8), o)) return NOT_FOUND;
    if (!o.closed) return BAD_REQUEST; // still being recorded
    return store_.confirm(o.outingId) ? OK : STORE_ERROR;
}

void SyncEngine::claimBegin(const uint8_t *p, size_t n, SyncLink &link) {
    if (n != 32) return respond(link, CLAIM_BEGIN, BAD_REQUEST);
    if (keys_.claimed()) return respond(link, CLAIM_BEGIN, ALREADY_CLAIMED);
    rng_.fill(claimSecret_, sizeof claimSecret_);
    x25519Public(claimTagPub_, claimSecret_);
    memcpy(claimPhonePub_, p, 32);
    claimBegun_ = true;
    respond(link, CLAIM_BEGIN, OK, claimTagPub_, 32);
}

uint8_t SyncEngine::claimKeys(const uint8_t *p, size_t n) {
    if (n != 84) return BAD_REQUEST;
    if (keys_.claimed()) return ALREADY_CLAIMED;
    if (!claimBegun_) return BAD_REQUEST;
    uint8_t k[32], pt[68], nonce[12] = {};
    claimKey(k, claimSecret_, claimTagPub_, claimPhonePub_);
    bool opened = aeadOpen(pt, k, nonce, (const uint8_t *)CLAIM_AD, strlen(CLAIM_AD), p, 68, p + 68);
    wipe(k, sizeof k);
    if (!opened) return AUTH_FAILED;
    TeamKeys t;
    memcpy(t.dataKey, pt, 32);
    memcpy(t.adminKey, pt + 32, 32);
    t.keyGen = (uint32_t)get(pt + 64, 4);
    wipe(pt, sizeof pt);
    if (t.keyGen == 0) {
        wipe(&t, sizeof t);
        return BAD_REQUEST;
    }
    // Start clean: whatever is in the store (another firmware's data) is not this team's.
    bool ok = store_.eraseAll() && keys_.set(t);
    wipe(&t, sizeof t);
    if (!ok) return STORE_ERROR;
    clearSession();
    keysChanged_ = true;
    return OK;
}

uint8_t SyncEngine::rekey(const uint8_t *p, size_t n) {
    if (n != 12 + 84) return BAD_REQUEST;
    if (!keys_.claimed()) return NOT_CLAIMED;
    const TeamKeys &cur = keys_.keys();
    uint8_t k[32], pt[68], ad[4];
    deriveKey(k, cur.adminKey, 32, INFO_REKEY);
    put(ad, cur.keyGen, 4);
    bool opened = aeadOpen(pt, k, p, ad, sizeof ad, p + 12, 68, p + 12 + 68);
    wipe(k, sizeof k);
    if (!opened) return AUTH_FAILED;
    TeamKeys t;
    memcpy(t.dataKey, pt, 32);
    memcpy(t.adminKey, pt + 32, 32);
    t.keyGen = (uint32_t)get(pt + 64, 4);
    wipe(pt, sizeof pt);
    uint8_t status = t.keyGen <= cur.keyGen ? STALE_KEYGEN : keys_.set(t) ? OK : STORE_ERROR;
    wipe(&t, sizeof t);
    if (status == OK) {
        clearSession();
        keysChanged_ = true;
    }
    return status;
}

uint8_t SyncEngine::release() {
    if (!authAdmin_) return NOT_AUTHENTICATED;
    bool ok = keys_.erase();
    ok = store_.eraseAll() && ok;
    clearSession();
    keysChanged_ = true;
    return ok ? OK : STORE_ERROR;
}
