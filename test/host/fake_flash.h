// NOR flash for host tests: erased = 0xFF, writes may only clear bits.
#pragma once

#include <cassert>
#include <cstring>
#include <vector>

#include "record_log.h"

struct FakeFlash : FlashIo {
    uint32_t base;
    std::vector<uint8_t> mem;
    int erases = 0;
    bool failWrites = false, failErases = false;
    bool tearNextWrite = false; // the next write stores only its first half and fails (power lost)
    FakeFlash(uint32_t b, uint32_t size) : base(b), mem(size, 0xFF) {}
    void read(uint32_t addr, void *dst, uint32_t len) override { memcpy(dst, &mem[addr - base], len); }
    bool write(uint32_t addr, const void *src, uint32_t len) override {
        if (failWrites) return false;
        assert(addr % 4 == 0 && len % 4 == 0);
        uint32_t n = tearNextWrite ? len / 2 : len;
        const uint8_t *s = (const uint8_t *)src;
        for (uint32_t i = 0; i < n; i++) {
            uint8_t &m = mem[addr - base + i];
            assert((s[i] & ~m) == 0); // would set a 0 bit to 1
            m = s[i];
        }
        if (tearNextWrite) {
            tearNextWrite = false;
            return false;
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
    uint8_t &at(uint32_t addr) { return mem[addr - base]; }
};
