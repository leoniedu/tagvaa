// SX1262 on the RAK4630, transmit only: 905.0 MHz (Brazil 902-907.5 MHz band, as Meshtastic
// BR_902), BW 125 kHz, SF9, CR 4/5, sync word 0x12, preamble 8, 22 dBm, TCXO 1.8 V on DIO3,
// DIO2 as RF switch. Pins from Meshtastic variants/nrf52840/rak_wismeshtag @ 6d41e27.
// The radio sleeps except while sending. Power level to be checked against ANATEL.
#pragma once

#include <stddef.h>
#include <stdint.h>

bool radioBegin();                          // power-enable pin, init, then sleep
bool radioSend(const uint8_t *p, size_t n); // blocking transmit, then sleep; true on success
