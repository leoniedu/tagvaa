// Host test for lib/track/block_store: a flash ring of 512-byte sealed blocks, with confirmations.
// c++ -std=c++17 -Wall -I lib/power -I lib/track -I test/host lib/power/record_log.cpp lib/track/block_store.cpp test/host/block_store_test.cpp -o .pio/block_store_test && .pio/block_store_test
#include "block_store.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "fake_flash.h"

static const uint32_t META = 0x6E000, BLOCKS = 0x70000;

struct Rig {
    FakeFlash flash;
    uint32_t end;
    std::unique_ptr<RecordLog> meta;
    std::unique_ptr<BlockStore> store;
    explicit Rig(int pages = 4) : flash(META, (2 + pages) * FLASH_PAGE), end(BLOCKS + pages * FLASH_PAGE) { reload(); }
    void reload() {
        meta.reset(new RecordLog(flash, META, BLOCKS));
        meta->begin();
        store.reset(new BlockStore(flash, BLOCKS, end, *meta));
        store->begin();
    }
};

static std::vector<uint8_t> block(uint32_t seq, uint64_t id, uint32_t chunk, uint8_t flags, uint32_t keyGen = 1) {
    std::vector<uint8_t> b(BLOCK_SIZE, 0xFF);
    memset(b.data(), 0, BLOCK_HEADER);
    b[0] = 0xA7;
    b[1] = 1;
    b[2] = flags;
    for (int i = 0; i < 4; i++) {
        b[4 + i] = (uint8_t)(seq >> (8 * i));
        b[8 + i] = (uint8_t)(keyGen >> (8 * i));
        b[20 + i] = (uint8_t)(chunk >> (8 * i));
    }
    for (int i = 0; i < 8; i++) b[12 + i] = (uint8_t)(id >> (8 * i));
    b[24] = 100;
    for (int i = 0; i < 100; i++) b[BLOCK_HEADER + i] = (uint8_t)(seq * 31 + i);
    for (int i = 0; i < 16; i++) b[BLOCK_TAG_AT + i] = (uint8_t)(seq + i);
    return b;
}

// Appends an outing of n blocks with the store's sequence numbers; END in the last one if closed.
static void outing(BlockStore &s, uint64_t id, uint32_t n, bool withEnd = true, uint32_t fromChunk = 0) {
    for (uint32_t c = fromChunk; c < fromChunk + n; c++) {
        uint8_t flags = (c == 0 ? 1 : 0) | (withEnd && c == fromChunk + n - 1 ? 2 : 0);
        assert(s.append(block(s.nextBlockSeq(), id, c, flags).data()));
    }
}

static OutingInfo info(BlockStore &s, int i) {
    OutingInfo o;
    assert(s.outing(i, o));
    return o;
}

static void append_list_read() {
    Rig r;
    BlockStore &s = *r.store;
    outing(s, 0xA1, 3);
    outing(s, 0xB2, 2, false);
    assert(s.outingCount() == 2);
    OutingInfo a = info(s, 0), b = info(s, 1);
    assert(a.outingId == 0xA1 && a.blocks == 3 && a.firstBlockSeq == 0 && a.keyGen == 1);
    assert(a.hasEnd && a.closed && !a.confirmed);
    assert(a.lastChunk == 2 && b.lastChunk == 1);
    assert(b.outingId == 0xB2 && b.blocks == 2 && b.firstBlockSeq == 3 && !b.hasEnd && b.closed);
    uint8_t out[BLOCK_SIZE];
    assert(s.readBlock(0xA1, 1, out));
    assert(memcmp(out, block(1, 0xA1, 1, 0).data(), BLOCK_SIZE) == 0);
    assert(!s.readBlock(0xA1, 3, out));
    assert(!s.readBlock(0xC3, 0, out));
    s.setRecording(0xB2);
    assert(!info(s, 1).closed && info(s, 0).closed);
    s.setRecording(0);
    assert(info(s, 1).closed);
    assert(s.blocksUsed() == 5 && s.blocksTotal() == 32);
}

static void reload_finds_head() {
    Rig r;
    outing(*r.store, 0xA1, 3);
    outing(*r.store, 0xB2, 2);
    r.reload();
    BlockStore &s = *r.store;
    assert(s.outingCount() == 2 && info(s, 0).blocks == 3 && info(s, 1).blocks == 2);
    assert(s.nextBlockSeq() == 5);
    outing(s, 0xC3, 1);
    assert(r.flash.at(BLOCKS + 5 * BLOCK_SIZE) == 0xA7);
}

static void torn_block_skipped() {
    Rig r;
    outing(*r.store, 0xA1, 3, false);
    r.flash.tearNextWrite = true;
    assert(!r.store->append(block(3, 0xA1, 3, 0).data()));
    r.reload();
    BlockStore &s = *r.store;
    assert(s.outingCount() == 1 && info(s, 0).blocks == 3);
    assert(r.flash.at(BLOCKS + 3 * BLOCK_SIZE) == 0xFF && r.flash.at(BLOCKS + 3 * BLOCK_SIZE + 4) != 0xFF); // torn
    assert(s.append(block(s.nextBlockSeq(), 0xA1, 3, 2).data()));
    assert(r.flash.at(BLOCKS + 4 * BLOCK_SIZE) == 0xA7);
    r.reload();
    assert(r.store->outingCount() == 1 && info(*r.store, 0).blocks == 4 && info(*r.store, 0).hasEnd);
}

static void confirm_persists() {
    Rig r;
    outing(*r.store, 0xA1, 3);
    outing(*r.store, 0xB2, 2);
    assert(r.store->confirm(0xA1));
    r.reload();
    BlockStore &s = *r.store;
    assert(info(s, 0).confirmed && !info(s, 1).confirmed);
    assert(s.confirm(0xA1));
    assert(!s.confirm(0xC3));
}

static void wrap(bool confirmFirst) {
    Rig r; // 32 blocks
    BlockStore &s = *r.store;
    outing(s, 0xA1, 30);
    if (confirmFirst) assert(s.confirm(0xA1));
    outing(s, 0xB2, 12); // slots 30, 31, then pages 0 and 1 are erased
    assert(s.lostOutings() == (confirmFirst ? 0 : 1));
    for (int pass = 0; pass < 2; pass++) {
        BlockStore &t = *r.store;
        assert(t.outingCount() == 2);
        OutingInfo a = info(t, 0), b = info(t, 1);
        assert(a.outingId == 0xA1 && a.blocks == 14 && a.firstBlockSeq == 16 && a.hasEnd);
        assert(a.lastChunk == 29 && b.lastChunk == 11);
        assert(b.outingId == 0xB2 && b.blocks == 12);
        uint8_t out[BLOCK_SIZE];
        assert(t.readBlock(0xA1, 20, out));
        assert(memcmp(out, block(20, 0xA1, 20, 0).data(), BLOCK_SIZE) == 0);
        assert(!t.readBlock(0xA1, 3, out));
        assert(t.readBlock(0xB2, 11, out));
        assert(t.lostOutings() == (confirmFirst ? 0 : 1));
        assert(t.nextBlockSeq() == 42);
        r.reload();
    }
}

static void wrap_counts_lost_once_and_keeps_tail() { wrap(false); }
static void wrap_over_confirmed_is_not_lost() { wrap(true); }

static void meta_compaction() {
    Rig r; // meta: 2 pages = 256 records
    for (uint64_t id = 1; id <= 300; id++) {
        outing(*r.store, id, 1);
        assert(r.store->confirm(id));
    }
    r.reload();
    BlockStore &s = *r.store;
    assert(s.outingCount() > 0);
    for (int i = 0; i < s.outingCount(); i++) assert(info(s, i).confirmed);
    assert(info(s, s.outingCount() - 1).outingId == 300);
    assert(s.lostOutings() == 0);
}

static void erase_all() {
    Rig r;
    outing(*r.store, 0xA1, 30);
    outing(*r.store, 0xB2, 12);
    assert(r.store->lostOutings() == 1);
    assert(r.store->eraseAll());
    assert(r.store->outingCount() == 0 && r.store->lostOutings() == 0 && r.store->nextBlockSeq() == 0);
    r.reload();
    assert(r.store->outingCount() == 0 && r.store->lostOutings() == 0 && r.store->nextBlockSeq() == 0);
    outing(*r.store, 0xC3, 2);
    assert(r.store->outingCount() == 1 && r.flash.at(BLOCKS) == 0xA7);
}

// Claim and release erase the store while the phone waits: block pages already blank are
// skipped (the 2 meta pages are always erased).
static void erase_all_skips_blank_pages() {
    Rig r; // 4 block pages
    outing(*r.store, 0xA1, 3); // block page 0 only
    int before = r.flash.erases;
    assert(r.store->eraseAll());
    assert(r.flash.erases - before == 1 + 2);
    before = r.flash.erases;
    assert(r.store->eraseAll());
    assert(r.flash.erases - before == 2);
    r.reload();
    assert(r.store->outingCount() == 0 && r.store->nextBlockSeq() == 0);
}

int main() {
    append_list_read();
    reload_finds_head();
    torn_block_skipped();
    confirm_persists();
    wrap_counts_lost_once_and_keeps_tail();
    wrap_over_confirmed_is_not_lost();
    meta_compaction();
    erase_all();
    erase_all_skips_blank_pages();
    printf("block_store_test: all passed\n");
    return 0;
}
