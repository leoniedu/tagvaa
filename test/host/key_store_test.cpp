// Host test for lib/track/key_store: team keys in A/B flash pages.
// cc -std=c99 -O2 -c lib/monocypher/monocypher.c -o .pio/monocypher.o && cc -std=c99 -O2 -c lib/monocypher/monocypher-ed25519.c -o .pio/monocypher-ed25519.o
// c++ -std=c++17 -Wall -I lib/power -I lib/track -I lib/tagcrypto -I lib/monocypher -I test/host lib/power/record_log.cpp lib/tagcrypto/tagcrypto.cpp lib/track/key_store.cpp test/host/key_store_test.cpp .pio/monocypher.o .pio/monocypher-ed25519.o -o .pio/key_store_test && .pio/key_store_test
#include "key_store.h"

#include <cassert>
#include <cstdio>
#include <cstring>

#include "fake_flash.h"

static const uint32_t BASE = 0x6C000;

static TeamKeys keysFor(uint32_t gen) {
    TeamKeys k;
    k.keyGen = gen;
    for (int i = 0; i < 32; i++) {
        k.dataKey[i] = (uint8_t)(gen * 7 + i);
        k.adminKey[i] = (uint8_t)(gen * 13 + 100 + i);
    }
    return k;
}

static bool same(const TeamKeys &a, const TeamKeys &b) {
    return a.keyGen == b.keyGen && memcmp(a.dataKey, b.dataKey, 32) == 0 && memcmp(a.adminKey, b.adminKey, 32) == 0;
}

static TeamKeys reload(FakeFlash &f, bool *claimed) {
    KeyStore s(f, BASE);
    s.begin();
    *claimed = s.claimed();
    return s.keys();
}

static void empty_is_unclaimed() {
    FakeFlash f(BASE, 2 * FLASH_PAGE);
    KeyStore s(f, BASE);
    s.begin();
    assert(!s.claimed());
}

static void set_then_reload() {
    FakeFlash f(BASE, 2 * FLASH_PAGE);
    KeyStore s(f, BASE);
    s.begin();
    assert(s.set(keysFor(1)));
    assert(s.claimed() && same(s.keys(), keysFor(1)));
    bool claimed;
    TeamKeys k = reload(f, &claimed);
    assert(claimed && same(k, keysFor(1)));
}

static void latest_wins() {
    FakeFlash f(BASE, 2 * FLASH_PAGE);
    KeyStore s(f, BASE);
    s.begin();
    for (uint32_t g = 1; g <= 3; g++) assert(s.set(keysFor(g)));
    bool claimed;
    TeamKeys k = reload(f, &claimed);
    assert(claimed && k.keyGen == 3 && same(k, keysFor(3)));
}

static void page_flip() {
    FakeFlash f(BASE, 2 * FLASH_PAGE);
    KeyStore s(f, BASE);
    s.begin();
    for (uint32_t g = 1; g <= 40; g++) assert(s.set(keysFor(g)));
    assert(f.erases == 1);
    bool claimed;
    TeamKeys k = reload(f, &claimed);
    assert(claimed && same(k, keysFor(40)));
    // and keeps going after a reload
    KeyStore t(f, BASE);
    t.begin();
    for (uint32_t g = 41; g <= 70; g++) assert(t.set(keysFor(g)));
    k = reload(f, &claimed);
    assert(claimed && same(k, keysFor(70)));
}

static void torn_entry_ignored() {
    FakeFlash f(BASE, 2 * FLASH_PAGE);
    KeyStore s(f, BASE);
    s.begin();
    assert(s.set(keysFor(1)));
    f.tearNextWrite = true;
    assert(!s.set(keysFor(2)));
    bool claimed;
    TeamKeys k = reload(f, &claimed);
    assert(claimed && same(k, keysFor(1)));
    KeyStore t(f, BASE); // the torn slot is skipped, not reused
    t.begin();
    assert(t.set(keysFor(3)));
    k = reload(f, &claimed);
    assert(claimed && same(k, keysFor(3)));
}

static void corrupt_check_ignored() {
    FakeFlash f(BASE, 2 * FLASH_PAGE);
    KeyStore s(f, BASE);
    s.begin();
    assert(s.set(keysFor(1)));
    assert(s.set(keysFor(2)));
    f.at(BASE + 128 + 20) ^= 0x01; // a dataKey byte of the second entry
    bool claimed;
    TeamKeys k = reload(f, &claimed);
    assert(claimed && same(k, keysFor(1)));
}

static void erase_unclaims() {
    FakeFlash f(BASE, 2 * FLASH_PAGE);
    KeyStore s(f, BASE);
    s.begin();
    assert(s.set(keysFor(1)));
    assert(s.erase());
    assert(!s.claimed());
    bool claimed;
    reload(f, &claimed);
    assert(!claimed);
    assert(s.set(keysFor(1)));
    reload(f, &claimed);
    assert(claimed);
}

int main() {
    empty_is_unclaimed();
    set_then_reload();
    latest_wins();
    page_flip();
    torn_entry_ignored();
    corrupt_check_ignored();
    erase_unclaims();
    printf("key_store_test: all passed\n");
    return 0;
}
