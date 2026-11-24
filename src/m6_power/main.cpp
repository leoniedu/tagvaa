// Temporary (Task 6 check, replaced by the M6 firmware in Task 7): send one fake status
// packet every 15 s and report the result on USB serial.
#include <Adafruit_TinyUSB.h>
#include <Arduino.h>
#include <battery.h>
#include <dfu_escape.h>
#include <lora_packet.h>

#include "radio.h"

static const uint8_t ID[6] = {0, 0, 0, 0, 0, 0};

void setup()
{
    Serial.begin(115200);
    while (!Serial && millis() < 3000) delay(10);
    Serial.printf("# radio begin %s\n", radioBegin() ? "ok" : "FAILED");
}

void loop()
{
    static uint32_t n = 0;
    Fix f;
    f.lat = -12.97;
    f.lon = -38.51;
    uint8_t p[LORA_PACKET_SIZE];
    encodePacket(p, ID, Mode::Idle, Trigger::None, true, f, 0, false, batteryMillivolts());
    uint32_t t0 = millis();
    bool ok = radioSend(p, sizeof p);
    Serial.printf("# lora sent n=%lu ok=%d airtime_ms=%lu\n", (unsigned long)++n, ok, (unsigned long)(millis() - t0));
    delayPolling(15000);
}
