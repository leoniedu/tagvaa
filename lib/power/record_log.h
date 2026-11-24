// Append-only log of 32-byte records in a raw NOR flash region. Never rewrites a slot, so a
// brown-out can at worst tear the record being written; earlier records stay readable.
// A slot is free only if all its bytes are 0xFF. Bytes 4..31 are written first and the
// first word (type byte) last, so a torn slot has type 0xFF but other bytes set.
// Plain C++ (host-testable); the Tag supplies FlashIo.
#pragma once

#include <stdint.h>

class FlashIo
{
  public:
    virtual ~FlashIo() = default;
    virtual void read(uint32_t addr, void *dst, uint32_t len) = 0;
    virtual bool write(uint32_t addr, const void *src, uint32_t len) = 0; // NOR: only clears bits; false on failure
    virtual bool erasePage(uint32_t addr) = 0;                           // sets a page to 0xFF; false on failure
};

constexpr uint32_t RECORD_SIZE = 32, FLASH_PAGE = 4096;

class RecordLog
{
  public:
    RecordLog(FlashIo &io, uint32_t start, uint32_t end) : io_(io), start_(start), end_(end) {}
    void begin();                                // scan for the first free slot
    bool append(const uint8_t rec[RECORD_SIZE]); // false when full or the write failed (slot skipped)
    uint32_t count() const { return next_; }     // slots used, torn ones included
    bool read(uint32_t i, uint8_t out[RECORD_SIZE]) const;
    bool isTorn(uint32_t i) const;               // type byte 0xFF but slot not all 0xFF
    bool clear();                                // erase every page in [start, end); false if one failed
    uint32_t writeFailures() const { return writeFailures_; }

  private:
    uint32_t slots() const { return (end_ - start_) / RECORD_SIZE; }
    uint32_t addr(uint32_t i) const { return start_ + i * RECORD_SIZE; }
    bool isFree(uint32_t i) const;

    FlashIo &io_;
    uint32_t start_, end_;
    uint32_t next_ = 0;
    uint32_t writeFailures_ = 0;
};
