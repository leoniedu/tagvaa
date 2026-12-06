// Host test for src/m6_power and src/m7_track flash_io_nrf.h, over a fake SoftDevice that runs a
// flash operation some time after accepting it, reading the source buffer only then.
// c++ -std=c++17 -Wall -Wno-int-to-pointer-cast -I test/host/nrf_stub -I lib/power -I lib/track -I src/m7_track test/host/flash_io_nrf_test.cpp -o .pio/flash_io_nrf_test && .pio/flash_io_nrf_test
// c++ -std=c++17 -Wall -Wno-int-to-pointer-cast -I test/host/nrf_stub -I lib/power -I src/m6_power test/host/flash_io_nrf_test.cpp -o .pio/flash_io_nrf_test && .pio/flash_io_nrf_test
#include <cassert>
#include <cstdio>
#include <cstring>

#include "Arduino.h"
#include "nrf_soc.h"

static const uint32_t BASE = 0x70000, SIZE = 4096;
static uint8_t flash[SIZE];
static uint32_t now = 0, latency = 1;
static struct {
    bool on;
    uint32_t dst, words, doneAt;
    const uint32_t *src;
} op;

static uint8_t *host(uint32_t addr) { return flash + (addr - BASE); }

// The header reads flash back at its absolute address, which a 64-bit host cannot map.
static int flashMemcmp(const void *a, const void *b, size_t n) {
    uintptr_t p = (uintptr_t)a;
    if (p >= BASE && p < BASE + SIZE) a = host((uint32_t)p);
    return memcmp(a, b, n);
}
#define memcmp flashMemcmp
#include "flash_io_nrf.h"
#undef memcmp

uint32_t sd_flash_write(uint32_t *dst, const uint32_t *src, uint32_t words) {
    if (op.on) return NRF_ERROR_BUSY;
    op.on = true;
    op.dst = (uint32_t)(uintptr_t)dst;
    op.src = src;
    op.words = words;
    op.doneAt = now + latency;
    return NRF_SUCCESS;
}
uint32_t sd_flash_page_erase(uint32_t) { return NRF_ERROR_BUSY; }
uint32_t millis() { return now; }
void delay(uint32_t ms) {
    now += ms;
    if (op.on && now >= op.doneAt) { // programming only clears bits
        for (uint32_t i = 0; i < op.words * 4; i++) host(op.dst)[i] &= ((const uint8_t *)op.src)[i];
        op.on = false;
    }
}

// The SoftDevice runs a write after write() has stopped waiting for it (500 ms) and returned
// false. The next write must not reuse the buffer that late write is still to read.
static void late_write_keeps_its_data() {
    memset(flash, 0xFF, sizeof flash);
    NrfFlashIo io;
    const uint32_t a[4] = {0x11111111, 0x22222222, 0x33333333, 0x44444444};
    const uint32_t b[4] = {0x55555555, 0x66666666, 0x77777777, 0x88888888};
    latency = 600;
    assert(!io.write(BASE, a, sizeof a));
    latency = 1;
    assert(io.write(BASE + 16, b, sizeof b));
    assert(memcmp(host(BASE), a, sizeof a) == 0);
    assert(memcmp(host(BASE + 16), b, sizeof b) == 0);
}

int main() {
    late_write_keeps_its_data();
    printf("flash_io_nrf_test: all passed\n");
    return 0;
}
