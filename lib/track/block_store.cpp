#include "block_store.h"

#include <string.h>

static const uint8_t BLOCK_TYPE = 0xA7, BLOCK_VERSION = 1, META_CONFIRM = 0x01, META_LOST = 0x02;

static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }

BlockStore::Header BlockStore::header(uint32_t slot) const {
    uint8_t b[BLOCK_HEADER];
    io_.read(addr(slot), b, sizeof b);
    Header h;
    h.valid = b[0] == BLOCK_TYPE && b[1] == BLOCK_VERSION;
    h.flags = b[2];
    h.seq = get32(b + 4);
    h.keyGen = get32(b + 8);
    h.id = get64(b + 12);
    h.chunk = get32(b + 20);
    return h;
}

bool BlockStore::isFree(uint32_t a, uint32_t len) const {
    uint8_t b[64];
    for (uint32_t off = 0; off < len; off += sizeof b) {
        io_.read(a + off, b, sizeof b);
        for (uint8_t x : b)
            if (x != 0xFF) return false;
    }
    return true;
}

int BlockStore::find(uint64_t id) const {
    for (int i = count_ - 1; i >= 0; i--)
        if (e_[i].id == id) return i;
    return -1;
}

void BlockStore::addBlock(uint32_t slot, const Header &h) {
    int i = find(h.id);
    if (i >= 0) {
        e_[i].blocks++;
        e_[i].hasEnd = e_[i].hasEnd || (h.flags & 2);
        if (h.chunk > e_[i].lastChunk) e_[i].lastChunk = h.chunk;
        return;
    }
    if (count_ == MAX_OUTINGS) remove(0); // its blocks stay until the ring reaches them
    Entry &e = e_[count_++];
    e.id = h.id;
    e.firstBlockSeq = h.seq;
    e.keyGen = h.keyGen;
    e.firstChunk = h.chunk;
    e.lastChunk = h.chunk;
    e.blocks = 1;
    e.firstSlot = (uint16_t)slot;
    e.confirmed = false;
    e.hasEnd = h.flags & 2;
}

void BlockStore::remove(int i) {
    memmove(&e_[i], &e_[i + 1], (count_ - i - 1) * sizeof(Entry));
    count_--;
}

void BlockStore::begin() {
    count_ = 0;
    lost_ = 0;
    head_ = 0;
    nextSeq_ = 0;
    bool any = false;
    uint32_t newest = 0;
    for (uint32_t s = 0; s < slots_; s++) {
        Header h = header(s);
        if (h.valid && (!any || h.seq - nextSeq_ < 0x80000000u)) {
            any = true;
            nextSeq_ = h.seq + 1;
            newest = s;
        }
    }
    if (any) {
        head_ = (newest + 1) % slots_;
        // Oldest to newest: the ring from just after the newest block.
        for (uint32_t k = 1; k <= slots_; k++) {
            uint32_t s = (newest + k) % slots_;
            Header h = header(s);
            if (h.valid) addBlock(s, h);
        }
    }
    // Skip torn slots after the newest block: the next block goes after them.
    for (uint32_t k = 0; k < slots_; k++) {
        uint8_t type;
        io_.read(addr(head_), &type, 1);
        if (type != 0xFF || isFree(addr(head_), BLOCK_SIZE)) break;
        head_ = (head_ + 1) % slots_;
    }
    uint8_t rec[RECORD_SIZE];
    for (uint32_t i = 0; i < meta_.count(); i++) {
        if (meta_.isTorn(i) || !meta_.read(i, rec)) continue;
        if (rec[0] == META_LOST) lost_ = rec[4] | rec[5] << 8;
        if (rec[0] == META_CONFIRM) {
            int k = find(get64(rec + 4));
            if (k >= 0) e_[k].confirmed = true;
        }
    }
}

bool BlockStore::dropPage(uint32_t first) {
    int affected[PER_PAGE];
    int n = 0;
    uint16_t lost = lost_;
    for (uint32_t s = first; s < first + PER_PAGE; s++) {
        Header h = header(s);
        int i = h.valid ? find(h.id) : -1;
        if (i < 0) continue;
        if ((h.flags & 1) && !e_[i].confirmed) lost++;
        bool seen = false;
        for (int k = 0; k < n; k++) seen = seen || affected[k] == i;
        if (!seen) affected[n++] = i;
    }
    if (!io_.erasePage(addr(first))) return false;
    for (int k = 0; k < n; k++) { // recount from the ring: the first surviving block of each
        Entry &e = e_[affected[k]];
        e.blocks = 0;
        bool firstFound = false;
        for (uint32_t j = 0; j < slots_; j++) {
            uint32_t s = (first + PER_PAGE + j) % slots_;
            Header h = header(s);
            if (!h.valid || h.id != e.id) continue;
            if (!firstFound) {
                firstFound = true;
                e.firstSlot = (uint16_t)s;
                e.firstChunk = h.chunk;
                e.firstBlockSeq = h.seq;
            }
            e.blocks++;
        }
    }
    for (int i = count_ - 1; i >= 0; i--)
        if (e_[i].blocks == 0) remove(i);
    if (lost != lost_) {
        lost_ = lost;
        uint8_t rec[RECORD_SIZE] = {META_LOST};
        rec[4] = lost_ & 0xFF;
        rec[5] = lost_ >> 8;
        metaWrite(rec);
    }
    return true;
}

bool BlockStore::append(const uint8_t block[BLOCK_SIZE]) {
    for (uint32_t k = 0;; k++) {
        if (k > slots_) return false;
        if (head_ % PER_PAGE == 0) {
            if (!isFree(addr(head_), FLASH_PAGE) && !dropPage(head_)) return false;
            break;
        }
        if (isFree(addr(head_), BLOCK_SIZE)) break;
        head_ = (head_ + 1) % slots_; // a damaged slot mid-page: skip it
    }
    uint32_t slot = head_;
    head_ = (head_ + 1) % slots_; // even on failure: the slot may be partly written
    if (!io_.write(addr(slot) + 4, block + 4, BLOCK_SIZE - 4) || !io_.write(addr(slot), block, 4)) return false;
    Header h = header(slot);
    if (!h.valid) return false;
    addBlock(slot, h);
    nextSeq_ = h.seq + 1;
    return true;
}

bool BlockStore::outing(int i, OutingInfo &o) const {
    if (i < 0 || i >= count_) return false;
    const Entry &e = e_[i];
    o.outingId = e.id;
    o.firstBlockSeq = e.firstBlockSeq;
    o.blocks = e.blocks;
    o.keyGen = e.keyGen;
    o.lastChunk = e.lastChunk;
    o.confirmed = e.confirmed;
    o.closed = e.id != recording_;
    o.hasEnd = e.hasEnd;
    return true;
}

bool BlockStore::readBlock(uint64_t id, uint32_t chunk, uint8_t out[BLOCK_SIZE]) const {
    int i = find(id);
    if (i < 0 || chunk < e_[i].firstChunk) return false;
    uint32_t hint = (e_[i].firstSlot + (chunk - e_[i].firstChunk)) % slots_;
    for (uint32_t j = 0; j <= slots_; j++) {
        uint32_t s = j == 0 ? hint : j - 1;
        Header h = header(s);
        if (h.valid && h.id == id && h.chunk == chunk) {
            io_.read(addr(s), out, BLOCK_SIZE);
            return true;
        }
    }
    return false;
}

bool BlockStore::confirm(uint64_t id) {
    int i = find(id);
    if (i < 0) return false;
    if (e_[i].confirmed) return true;
    e_[i].confirmed = true;
    uint8_t rec[RECORD_SIZE] = {META_CONFIRM};
    for (int k = 0; k < 8; k++) rec[4 + k] = (uint8_t)(id >> (8 * k));
    if (metaWrite(rec)) return true;
    e_[i].confirmed = false;
    return false;
}

bool BlockStore::metaWrite(const uint8_t rec[RECORD_SIZE]) {
    uint32_t failures = meta_.writeFailures();
    if (meta_.append(rec)) return true;
    if (meta_.writeFailures() != failures) return false;
    return compactMeta(); // full: the state already holds rec
}

// Rewrites the log from the state: the lost count, then confirmations newest first while they fit.
// Confirmations that don't fit only cause re-uploads, which the service ignores by outingId.
bool BlockStore::compactMeta() {
    if (!meta_.clear()) return false;
    uint8_t rec[RECORD_SIZE] = {META_LOST};
    rec[4] = lost_ & 0xFF;
    rec[5] = lost_ >> 8;
    if (!meta_.append(rec)) return false;
    for (int i = count_ - 1; i >= 0; i--) {
        if (!e_[i].confirmed) continue;
        memset(rec, 0, sizeof rec);
        rec[0] = META_CONFIRM;
        for (int k = 0; k < 8; k++) rec[4 + k] = (uint8_t)(e_[i].id >> (8 * k));
        if (!meta_.append(rec)) break;
    }
    return true;
}

uint32_t BlockStore::blocksUsed() const {
    uint32_t n = 0;
    for (int i = 0; i < count_; i++) n += e_[i].blocks;
    return n;
}

bool BlockStore::eraseAll() {
    bool ok = true;
    for (uint32_t s = 0; s < slots_; s += PER_PAGE)
        if (!isFree(addr(s), FLASH_PAGE)) ok = io_.erasePage(addr(s)) && ok;
    ok = meta_.clear() && ok;
    count_ = 0;
    head_ = 0;
    nextSeq_ = 0;
    lost_ = 0;
    recording_ = 0;
    return ok;
}
