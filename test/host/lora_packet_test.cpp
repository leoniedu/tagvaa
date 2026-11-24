// Host test for lib/power/lora_packet: the 16-byte status packet.
// c++ -std=c++17 -Wall -I lib/power lib/power/lora_packet.cpp test/host/lora_packet_test.cpp -o .pio/lora_packet_test && .pio/lora_packet_test
#include "lora_packet.h"

#include <cassert>
#include <cstdio>

static int32_t i32(const uint8_t *p) { return (int32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24); }

static const uint8_t ID[6] = {0xC5, 0x03, 0x11, 0x22, 0x33, 0x44};

static Fix sample(float speed) {
    Fix f;
    f.lat = -12.9731200;
    f.lon = -38.5166700;
    f.speed_ms = speed;
    return f;
}

static void encodes_layout() {
    uint8_t p[LORA_PACKET_SIZE];
    encodePacket(p, ID, Mode::Paddling, Trigger::Strokes, true, sample(2.91f), 42.4f, true, 3912);
    assert(p[0] == 0x01);
    assert(p[1] == 0xC5 && p[2] == 0x03);
    assert(p[3] == 0b0111);
    assert(i32(p + 4) == -129731200);
    assert(i32(p + 8) == -385166700);
    assert(p[12] == 29);
    assert(p[13] == 42);
    assert((p[14] | p[15] << 8) == 3912);
}

static void saturates_speed() {
    uint8_t p[LORA_PACKET_SIZE];
    encodePacket(p, ID, Mode::Idle, Trigger::None, true, sample(40.0f), 0, false, 3900);
    assert(p[12] == 255);
    assert(p[3] == 0b0010);
}

static void invalid_rate_is_zero() {
    uint8_t p[LORA_PACKET_SIZE];
    encodePacket(p, ID, Mode::Paddling, Trigger::Anchor, false, sample(1.0f), 55.0f, false, 3900);
    assert(p[13] == 0);
    assert(p[3] == 0b1001);
}

int main() {
    encodes_layout();
    saturates_speed();
    invalid_rate_is_zero();
    printf("ok\n");
    return 0;
}
