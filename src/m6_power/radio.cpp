#include "radio.h"

#include <Arduino.h>
#include <RadioLib.h>

constexpr int PIN_LORA_NSS = 42, PIN_LORA_DIO1 = 47, PIN_LORA_RESET = 38, PIN_LORA_BUSY = 46;
constexpr float LORA_FREQ_MHZ = 905.0f, LORA_BW_KHZ = 125.0f, LORA_TCXO_V = 1.8f;
constexpr uint8_t LORA_SF = 9, LORA_CR = 5, LORA_SYNC = 0x12;
constexpr int8_t LORA_POWER_DBM = 22;
constexpr uint16_t LORA_PREAMBLE = 8;

static SX1262 radio = new Module(PIN_LORA_NSS, PIN_LORA_DIO1, PIN_LORA_RESET, PIN_LORA_BUSY);

bool radioBegin()
{
    pinMode(SX126X_POWER_EN, OUTPUT);
    digitalWrite(SX126X_POWER_EN, HIGH);
    delay(10);
    int st = radio.begin(LORA_FREQ_MHZ, LORA_BW_KHZ, LORA_SF, LORA_CR, LORA_SYNC, LORA_POWER_DBM, LORA_PREAMBLE,
                         LORA_TCXO_V, false);
    if (st != RADIOLIB_ERR_NONE) return false;
    if (radio.setDio2AsRfSwitch(true) != RADIOLIB_ERR_NONE) return false;
    return radio.sleep() == RADIOLIB_ERR_NONE;
}

bool radioSend(const uint8_t *p, size_t n)
{
    int st = radio.transmit(const_cast<uint8_t *>(p), n);
    radio.sleep();
    return st == RADIOLIB_ERR_NONE;
}
