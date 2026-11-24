// Host test for lib/power/record_log: append-only 32-byte records in NOR flash.
// c++ -std=c++17 -Wall -I lib/power lib/power/record_log.cpp test/host/record_log_test.cpp -o .pio/record_log_test && .pio/record_log_test
#include "record_log.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

// NOR flash: erased = 0xFF, writes may only clear bits.
struct FakeFlash : FlashIo {
    uint32_t base;
    std::vector<uint8_t> mem;
    int erases = 0;
    bool failWrites = false, failErases = false;
    FakeFlash(uint32_t b, uint32_t size) : base(b), mem(size, 0xFF) {}
    void read(uint32_t addr, void *dst, uint32_t len) override { memcpy(dst, &mem[addr - base], len); }
    bool write(uint32_t addr, const void *src, uint32_t len) override {
        if (failWrites) return false;
        const uint8_t *s = (const uint8_t *)src;
        for (uint32_t i = 0; i < len; i++) {
            uint8_t &m = mem[addr - base + i];
            assert((s[i] & ~m) == 0); // would set a 0 bit to 1
            m = s[i];
        }
        return true;
    }
    bool erasePage(uint32_t addr) override {
        assert((addr - base) % FLASH_PAGE == 0);
        if (failErases) return false;
        memset(&mem[addr - base], 0xFF, FLASH_PAGE);
        erases++;
        return true;
    }
};

static const uint32_t BASE = 0xD0000;

static void rec(uint8_t out[RECORD_SIZE], uint8_t type, uint8_t fill) {
    memset(out, fill, RECORD_SIZE);
    out[0] = type;
}

static void append_and_read_back() {
    FakeFlash f(BASE, 2 * FLASH_PAGE);
    {
        RecordLog log(f, BASE, BASE + 2 * FLASH_PAGE);
        log.begin();
        uint8_t r[RECORD_SIZE];
        for (int i = 0; i < 3; i++) {
            rec(r, 1, (uint8_t)(0x10 + i));
            assert(log.append(r));
        }
    }
    RecordLog log(f, BASE, BASE + 2 * FLASH_PAGE);
    log.begin();
    assert(log.count() == 3);
    uint8_t out[RECORD_SIZE], want[RECORD_SIZE];
    for (int i = 0; i < 3; i++) {
        assert(log.read(i, out));
        rec(want, 1, (uint8_t)(0x10 + i));
        assert(memcmp(out, want, RECORD_SIZE) == 0);
        assert(!log.isTorn(i));
    }
    assert(!log.read(3, out));
}

static void torn_record_is_skipped() {
    FakeFlash f(BASE, FLASH_PAGE);
    uint8_t r[RECORD_SIZE];
    {
        RecordLog log(f, BASE, BASE + FLASH_PAGE);
        log.begin();
        rec(r, 1, 0x22);
        assert(log.append(r));
    }
    // brown-out: slot 1 got bytes 4..31 but not the type word
    rec(r, 1, 0x33);
    f.write(BASE + RECORD_SIZE + 4, r + 4, RECORD_SIZE - 4);

    RecordLog log(f, BASE, BASE + FLASH_PAGE);
    log.begin();
    assert(log.count() == 2);
    assert(!log.isTorn(0));
    assert(log.isTorn(1));
    rec(r, 2, 0x44);
    assert(log.append(r)); // goes to slot 2, no NOR violation
    assert(log.count() == 3);
    uint8_t out[RECORD_SIZE];
    assert(log.read(2, out) && out[0] == 2 && out[31] == 0x44);
}

static void full_returns_false() {
    FakeFlash f(BASE, FLASH_PAGE);
    RecordLog log(f, BASE, BASE + FLASH_PAGE);
    log.begin();
    uint8_t r[RECORD_SIZE];
    rec(r, 1, 0x55);
    for (int i = 0; i < 128; i++) assert(log.append(r));
    assert(!log.append(r));
    assert(log.count() == 128);
}

static void clear_erases_all_pages() {
    FakeFlash f(BASE, 3 * FLASH_PAGE);
    RecordLog log(f, BASE, BASE + 3 * FLASH_PAGE);
    log.begin();
    uint8_t r[RECORD_SIZE];
    rec(r, 1, 0x66);
    for (int i = 0; i < 5; i++) log.append(r);
    assert(log.clear());
    assert(f.erases == 3);
    assert(log.count() == 0);
    assert(log.append(r));
    assert(log.count() == 1);
}

// A failed write or erase must be reported, and a failed slot never reused (review finding).
static void failures_are_reported() {
    FakeFlash f(BASE, FLASH_PAGE);
    RecordLog log(f, BASE, BASE + FLASH_PAGE);
    log.begin();
    uint8_t r[RECORD_SIZE];
    rec(r, 1, 0x77);
    f.failWrites = true;
    assert(!log.append(r));
    assert(log.count() == 1); // the slot may be dirty: skip it
    assert(log.writeFailures() == 1);
    f.failWrites = false;
    assert(log.append(r));
    assert(log.count() == 2);
    f.failErases = true;
    assert(!log.clear());
}

int main() {
    append_and_read_back();
    torn_record_is_skipped();
    full_returns_false();
    clear_erases_all_pages();
    failures_are_reported();
    printf("ok\n");
    return 0;
}
