// Team keys on the Tag (docs/tag_protocol.md): 128-byte entries appended to two flash pages
// used A/B. The valid entry with the largest entrySeq wins; a torn or corrupt entry is ignored.
// Plain C++ (host-testable).
#pragma once

#include <stdint.h>

#include "record_log.h"

struct TeamKeys {
    uint32_t keyGen = 0;
    uint8_t dataKey[32] = {}, adminKey[32] = {};
};

class KeyStore
{
  public:
    KeyStore(FlashIo &io, uint32_t start) : io_(io), start_(start) {} // uses [start, start + 2 pages)
    void begin();
    bool claimed() const { return claimed_; }
    const TeamKeys &keys() const { return keys_; } // valid when claimed()
    bool set(const TeamKeys &k);                   // appends an entry; A/B when a page is full
    bool erase();                                  // both pages; unclaimed

  private:
    static const uint32_t ENTRY = 128, PER_PAGE = FLASH_PAGE / ENTRY;
    uint32_t addr(int page, uint32_t slot) const { return start_ + page * FLASH_PAGE + slot * ENTRY; }

    FlashIo &io_;
    uint32_t start_;
    bool claimed_ = false;
    TeamKeys keys_;
    uint32_t seq_ = 0;  // largest entrySeq seen
    int page_ = 0;      // page appended to
    uint32_t next_ = 0; // next free slot in page_
};
