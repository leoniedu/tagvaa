// FlashIo for the nRF52840 with the SoftDevice running. Not the core's flash_nrf5x_write():
// that caches a page and rewrites it whole (erase + program) on every flush, so a
// brown-out could wipe a page of records. Here each write only clears bits in place.
// SoftDevice flash ops are asynchronous; completion is detected by reading back.
#pragma once

#include <Arduino.h>
#include <nrf_soc.h>
#include <record_log.h>
#include <string.h>

class NrfFlashIo : public FlashIo
{
  public:
    void read(uint32_t addr, void *dst, uint32_t len) override { memcpy(dst, (const void *)addr, len); }

    void write(uint32_t addr, const void *src, uint32_t len) override // addr, len: multiples of 4
    {
        static uint32_t buf[RECORD_SIZE / 4];
        memcpy(buf, src, len);
        for (int attempt = 0; attempt < 20; attempt++) {
            if (sd_flash_write((uint32_t *)addr, buf, len / 4) == NRF_SUCCESS && waitFor(addr, buf, len)) return;
            delay(5);
        }
    }

    void erasePage(uint32_t addr) override
    {
        for (int attempt = 0; attempt < 20; attempt++) {
            if (sd_flash_page_erase(addr / FLASH_PAGE) == NRF_SUCCESS && waitErased(addr)) return;
            delay(5);
        }
    }

  private:
    static bool waitFor(uint32_t addr, const void *want, uint32_t len)
    {
        for (int i = 0; i < 100; i++) {
            if (memcmp((const void *)addr, want, len) == 0) return true;
            delay(1);
        }
        return false;
    }

    static bool waitErased(uint32_t addr)
    {
        for (int i = 0; i < 200; i++) {
            const uint32_t *p = (const uint32_t *)addr;
            bool ff = true;
            for (uint32_t k = 0; k < FLASH_PAGE / 4 && ff; k++) ff = p[k] == 0xFFFFFFFF;
            if (ff) return true;
            delay(1);
        }
        return false;
    }
};
