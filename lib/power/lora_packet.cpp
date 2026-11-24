#include "lora_packet.h"

#include <math.h>

static void put32(uint8_t *p, int32_t v)
{
    uint32_t u = (uint32_t)v;
    p[0] = u & 0xFF;
    p[1] = (u >> 8) & 0xFF;
    p[2] = (u >> 16) & 0xFF;
    p[3] = (u >> 24) & 0xFF;
}

static uint8_t clamp8(float v)
{
    if (v <= 0) return 0;
    if (v >= 255) return 255;
    return (uint8_t)lroundf(v);
}

void encodePacket(uint8_t out[LORA_PACKET_SIZE], const uint8_t id[6], Mode m, Trigger t, bool fixValid,
                  const Fix &f, float strokeRate, bool rateValid, uint16_t batteryMv)
{
    out[0] = 0x01;
    out[1] = id[0];
    out[2] = id[1];
    out[3] = (m == Mode::Paddling ? 0x01 : 0) | (fixValid ? 0x02 : 0) | (((uint8_t)t & 0x03) << 2);
    put32(out + 4, (int32_t)llround(f.lat * 1e7));
    put32(out + 8, (int32_t)llround(f.lon * 1e7));
    out[12] = clamp8(f.speed_ms * 10.0f);
    out[13] = rateValid ? clamp8(strokeRate) : 0;
    out[14] = batteryMv & 0xFF;
    out[15] = batteryMv >> 8;
}
