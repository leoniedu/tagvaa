// FlashIo for the nRF52840 with the SoftDevice running (copy of m6_power's, with room for a
// 512-byte block). Not the core's flash_nrf5x_write(): that caches a page and rewrites it whole
// (erase + program) on every flush, so a brown-out could wipe a page. Here each write only
// clears bits in place. SoftDevice flash ops are asynchronous; completion is detected by
// reading back. A busy SoftDevice is retried; an operation that was accepted is never issued
// twice (a word may be programmed only twice between erases).
#pragma once

#include <Arduino.h>
#include <block_store.h>
#include <nrf_soc.h>
#include <record_log.h>
#include <string.h>

class NrfFlashIo : public FlashIo
{
  public:
    volatile uint32_t *aliveMs = nullptr; // fed after each erase: claim and release erase ~125 pages

    void read(uint32_t addr, void *dst, uint32_t len) override { memcpy(dst, (const void *)addr, len); }

    bool write(uint32_t addr, const void *src, uint32_t len) override // addr, len: multiples of 4
    {
        if (len > BLOCK_SIZE || len % 4 != 0 || addr % 4 != 0) return false;
        uint32_t *buf = buf_[next_];
        memcpy(buf, src, len);
        if (!issue([&] { return sd_flash_write((uint32_t *)addr, buf, len / 4); })) return false;
        next_ ^= 1;
        for (int i = 0; i < 500; i++) {
            if (memcmp((const void *)addr, buf, len) == 0) return true;
            delay(1);
        }
        return false;
    }

    bool erasePage(uint32_t addr) override
    {
        if (!issue([&] { return sd_flash_page_erase(addr / FLASH_PAGE); })) return false;
        for (int i = 0; i < 500; i++) {
            const uint32_t *p = (const uint32_t *)addr;
            bool ff = true;
            for (uint32_t k = 0; k < FLASH_PAGE / 4 && ff; k++) ff = p[k] == 0xFFFFFFFF;
            if (ff) {
                if (aliveMs) *aliveMs = millis();
                return true;
            }
            delay(1);
        }
        return false;
    }

  private:
    // An accepted write reads its buffer when the SoftDevice runs it, which can be after write() has
    // stopped waiting. The SoftDevice runs one flash operation at a time, so only the last accepted
    // write can still be pending: alternating two buffers never reuses one it may still read.
    uint32_t buf_[2][BLOCK_SIZE / 4];
    uint8_t next_ = 0;

    template <typename F> static bool issue(F op)
    {
        for (int attempt = 0; attempt < 50; attempt++) {
            uint32_t err = op();
            if (err == NRF_SUCCESS) return true;
            if (err != NRF_ERROR_BUSY) return false;
            delay(5);
        }
        return false;
    }
};
