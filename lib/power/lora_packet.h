// 16-byte LoRa status packet, little-endian:
//   [0] 0x01 version  [1..2] tag id (factory id bytes 0, 1: the same bits as the name)
//   [3] flags: bit0 paddling, bit1 fix valid, bits 2-3 trigger (0 none, 1 strokes, 2 anchor)
//   [4..7] lat int32 1e-7 deg  [8..11] lon int32 1e-7 deg  [12] speed 0.1 m/s (max 255)
//   [13] stroke rate /min (0 when not valid)  [14..15] battery mV
// Plain C++ (host-testable).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "mode_controller.h"

constexpr size_t LORA_PACKET_SIZE = 16;

void encodePacket(uint8_t out[LORA_PACKET_SIZE], const uint8_t id[6], Mode m, Trigger t, bool fixValid,
                  const Fix &f, float strokeRate, bool rateValid, uint16_t batteryMv);
