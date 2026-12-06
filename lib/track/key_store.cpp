#include "key_store.h"

#include <string.h>

#include "tagcrypto.h"

static const uint8_t TYPE = 0x4B, VERSION = 1;

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static bool allFF(const uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; i++)
        if (p[i] != 0xFF) return false;
    return true;
}

static bool valid(const uint8_t e[128]) {
    if (e[0] != TYPE) return false;
    uint8_t check[16];
    sha512Check16(check, e, 112);
    return memcmp(check, e + 112, 16) == 0;
}

void KeyStore::begin() {
    claimed_ = false;
    seq_ = 0;
    page_ = 0;
    next_ = 0;
    uint32_t used[2] = {0, 0};
    uint8_t e[ENTRY];
    for (int p = 0; p < 2; p++) {
        for (uint32_t s = 0; s < PER_PAGE; s++) {
            io_.read(addr(p, s), e, ENTRY);
            if (allFF(e, ENTRY)) continue;
            used[p] = s + 1;
            if (!valid(e)) continue;
            uint32_t seq = get32(e + 8);
            if (claimed_ && seq <= seq_) continue;
            claimed_ = true;
            seq_ = seq;
            page_ = p;
            keys_.keyGen = get32(e + 4);
            memcpy(keys_.dataKey, e + 16, 32);
            memcpy(keys_.adminKey, e + 48, 32);
        }
    }
    if (!claimed_ && used[0] == 0 && used[1] > 0) page_ = 1; // only torn entries in B
    next_ = used[page_];
    memset(e, 0, sizeof e);
}

bool KeyStore::set(const TeamKeys &k) {
    if (next_ >= PER_PAGE) {
        int other = 1 - page_;
        if (!io_.erasePage(start_ + other * FLASH_PAGE)) return false;
        page_ = other;
        next_ = 0;
    }
    uint8_t e[ENTRY];
    memset(e, 0, sizeof e);
    e[0] = TYPE;
    e[1] = VERSION;
    put32(e + 4, k.keyGen);
    put32(e + 8, seq_ + 1);
    memcpy(e + 16, k.dataKey, 32);
    memcpy(e + 48, k.adminKey, 32);
    sha512Check16(e + 112, e, 112);
    uint32_t a = addr(page_, next_++);
    bool ok = io_.write(a + 4, e + 4, ENTRY - 4) && io_.write(a, e, 4);
    memset(e, 0, sizeof e);
    if (!ok) return false;
    seq_++;
    keys_ = k;
    claimed_ = true;
    return true;
}

bool KeyStore::erase() {
    bool okA = io_.erasePage(start_);
    bool okB = io_.erasePage(start_ + FLASH_PAGE);
    claimed_ = false;
    keys_ = TeamKeys();
    seq_ = 0;
    page_ = 0;
    next_ = 0;
    return okA && okB;
}
