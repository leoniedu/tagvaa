// Host stand-in for the Arduino core, for test/host/flash_io_nrf_test.cpp.
#pragma once
#include <stdint.h>
void delay(uint32_t ms);
uint32_t millis();
