// Host stand-in for the SoftDevice's flash calls, for test/host/flash_io_nrf_test.cpp.
#pragma once
#include <stdint.h>
#define NRF_SUCCESS 0
#define NRF_ERROR_BUSY 17
uint32_t sd_flash_write(uint32_t *dst, const uint32_t *src, uint32_t words);
uint32_t sd_flash_page_erase(uint32_t page);
