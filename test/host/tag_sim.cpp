// A Tag on stdin/stdout for scripts/test_tag_sync.py: the real sync engine, block store and recorder
// over fake flash, so tag_sync.py runs end to end without hardware. One line per command, hex payloads:
//   W <hex>   a write to Control; replies "I <hex>" (indication) and "N <hex>" (Data notification) lines
//   D         the phone disconnected
//   M <n>     the link's max payload (ATT MTU - 3)
//   R <n>     record an outing of n seconds with the current keys (1 Hz, 3 m/s north, one stroke a second)
// Every command ends its reply with a line ".".
// cc -std=c99 -O2 -c lib/monocypher/monocypher.c -o .pio/monocypher.o && cc -std=c99 -O2 -c lib/monocypher/monocypher-ed25519.c -o .pio/monocypher-ed25519.o
// c++ -std=c++17 -Wall -I lib/power -I lib/track -I lib/tagcrypto -I lib/monocypher -I test/host lib/power/record_log.cpp lib/tagcrypto/tagcrypto.cpp lib/track/track_codec.cpp lib/track/key_store.cpp lib/track/block_store.cpp lib/track/transport_detector.cpp lib/track/outing_recorder.cpp lib/track/sync_engine.cpp test/host/tag_sim.cpp .pio/monocypher.o .pio/monocypher-ed25519.o -o .pio/tag_sim
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "block_store.h"
#include "fake_flash.h"
#include "key_store.h"
#include "outing_recorder.h"
#include "sync_engine.h"

static const uint32_t KEYS = 0x6C000, META = 0x6E000, BLOCKS = 0x70000, PAGES = 16;
static uint32_t utc = 1765000000;

struct SimRng : Rng {
    uint64_t x = 0x2545F4914F6CDD1Dull;
    void fill(uint8_t *p, size_t n) override {
        for (size_t i = 0; i < n; i++) {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            p[i] = (uint8_t)x;
        }
    }
};

static void hexLine(char tag, const uint8_t *p, size_t n) {
    printf("%c ", tag);
    for (size_t i = 0; i < n; i++) printf("%02x", p[i]);
    printf("\n");
}

struct StdoutLink : SyncLink {
    size_t max = 244;
    void indicate(const uint8_t *p, size_t n) override { hexLine('I', p, n); }
    bool notifyData(const uint8_t *p, size_t n) override {
        hexLine('N', p, n);
        return true;
    }
    size_t maxPayload() const override { return max; }
};

static std::vector<uint8_t> unhex(const char *s) {
    std::vector<uint8_t> out;
    for (; s[0] && s[1]; s += 2) {
        char b[3] = {s[0], s[1], 0};
        out.push_back((uint8_t)strtoul(b, nullptr, 16));
    }
    return out;
}

int main() {
    FakeFlash flash(KEYS, (4 + PAGES) * FLASH_PAGE);
    SimRng rng;
    KeyStore keys(flash, KEYS);
    RecordLog meta(flash, META, BLOCKS);
    BlockStore store(flash, BLOCKS, BLOCKS + PAGES * FLASH_PAGE, meta);
    keys.begin();
    meta.begin();
    store.begin();
    OutingRecorder rec(store, rng);
    const uint8_t tagId[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    SyncEngine engine(keys, store, rng, tagId);
    StdoutLink link;

    char line[2048];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == 'W') {
            std::vector<uint8_t> w = unhex(line + 2);
            engine.command(w.data(), w.size(), link);
            for (int i = 0; i < 100000; i++) engine.pump(link); // returns at once when no READ is running
        } else if (line[0] == 'D') {
            engine.disconnected();
        } else if (line[0] == 'M') {
            link.max = (size_t)atoi(line + 2);
        } else if (line[0] == 'R' && keys.claimed()) {
            engine.keysChanged();
            rec.start(keys.keys());
            int n = atoi(line + 2);
            for (int t = 0; t < n; t++, utc++) {
                TrackSecond s;
                s.utc_s = utc;
                s.fix = true;
                s.lat = -12.97 + 3.0 * t / 111320.0;
                s.lon = -38.51;
                s.speed_ms = 3.0f;
                s.hdop = 0.8f;
                s.sats = 10;
                s.rateValid = true;
                s.rate = 60.0f;
                s.strokes = 1;
                s.strokeAt[0] = 64;
                rec.second(s);
            }
            rec.end(EndReason::Quiet, utc);
            utc += 600;
        }
        printf(".\n");
        fflush(stdout);
    }
    return 0;
}
