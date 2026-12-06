// The Tag's outing store (docs/tag_protocol.md): a flash ring of 512-byte sealed blocks, plus a
// RecordLog of confirmations and the lost-outing count. Blocks are opaque except for their
// 32-byte header; the store never decrypts. When the ring wraps, the page at the head is erased;
// an unconfirmed outing that loses its first chunk there counts once as lost.
// Plain C++ (host-testable).
#pragma once

#include <stdint.h>

#include "record_log.h"

constexpr uint32_t BLOCK_SIZE = 512, BLOCK_HEADER = 32, BLOCK_PT_MAX = 464, BLOCK_TAG_AT = 496;
constexpr int MAX_OUTINGS = 512;

struct OutingInfo {
    uint64_t outingId;
    uint32_t firstBlockSeq;
    uint16_t blocks;
    uint32_t keyGen;
    uint32_t lastChunk; // highest chunkIndex stored
    bool confirmed, closed, hasEnd;
};

class BlockStore
{
  public:
    BlockStore(FlashIo &io, uint32_t start, uint32_t end, RecordLog &meta)
        : io_(io), start_(start), slots_((end - start) / BLOCK_SIZE), meta_(meta) {}
    void begin(); // scan blocks and meta
    uint32_t nextBlockSeq() const { return nextSeq_; }
    bool append(const uint8_t block[BLOCK_SIZE]); // at the head; erases the head page first if needed
    int outingCount() const { return count_; }
    bool outing(int i, OutingInfo &o) const; // oldest first
    bool readBlock(uint64_t outingId, uint32_t chunkIndex, uint8_t out[BLOCK_SIZE]) const;
    bool confirm(uint64_t outingId);
    void setRecording(uint64_t outingId) { recording_ = outingId; } // 0 = none; that outing is not closed
    uint16_t lostOutings() const { return lost_; }
    uint32_t blocksUsed() const;
    uint32_t blocksTotal() const { return slots_; }
    bool eraseAll();

  private:
    struct Header {
        bool valid;
        uint8_t flags;
        uint32_t seq, keyGen, chunk;
        uint64_t id;
    };
    struct Entry {
        uint64_t id;
        uint32_t firstBlockSeq, keyGen, firstChunk, lastChunk;
        uint16_t blocks, firstSlot;
        bool confirmed, hasEnd;
    };
    static const uint32_t PER_PAGE = FLASH_PAGE / BLOCK_SIZE;

    uint32_t addr(uint32_t slot) const { return start_ + slot * BLOCK_SIZE; }
    Header header(uint32_t slot) const;
    bool isFree(uint32_t addr, uint32_t len) const;
    int find(uint64_t id) const;
    void addBlock(uint32_t slot, const Header &h);
    void remove(int i);
    bool dropPage(uint32_t firstSlot);
    bool metaWrite(const uint8_t rec[RECORD_SIZE]);
    bool compactMeta();

    FlashIo &io_;
    uint32_t start_, slots_;
    RecordLog &meta_;
    Entry e_[MAX_OUTINGS];
    int count_ = 0;
    uint32_t head_ = 0, nextSeq_ = 0;
    uint16_t lost_ = 0;
    uint64_t recording_ = 0;
};
