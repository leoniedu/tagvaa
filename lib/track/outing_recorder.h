// Records one outing (docs/tag_protocol.md): 1 Hz track records packed into 464-byte chunks,
// each sealed with K_out into a 512-byte block in the store. In transport (car, trailer) one
// point every 30 s. Plain C++ (host-testable); the Tag supplies Rng.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "block_store.h"
#include "key_store.h"
#include "track_codec.h"
#include "transport_detector.h"

class Rng
{
  public:
    virtual ~Rng() = default;
    virtual void fill(uint8_t *p, size_t n) = 0;
};

class OutingRecorder
{
  public:
    OutingRecorder(BlockStore &store, Rng &rng) : store_(store), rng_(rng) {}
    ~OutingRecorder();
    void start(const TeamKeys &k); // new random outingId, chunk 0
    bool active() const { return active_; }
    uint64_t outingId() const { return id_; }
    void second(const TrackSecond &s);     // 1 Hz
    void end(EndReason r, uint32_t utc_s); // END, seal the last chunk (flag bit1)
    void abandon();                        // stop without writing (the store was erased)
    uint32_t writeFailures() const { return writeFailures_; }

  private:
    void record(const TrackSecond &s, bool transport);
    void seal(bool last);

    BlockStore &store_;
    Rng &rng_;
    TrackEncoder enc_;
    TransportDetector det_;
    bool active_ = false;
    uint64_t id_ = 0;
    uint32_t keyGen_ = 0, chunk_ = 0, writeFailures_ = 0;
    uint8_t kOut_[32] = {};
    uint8_t buf_[BLOCK_PT_MAX];
    size_t len_ = 0;
    uint32_t sinceTransportPoint_ = 0;
    bool wasTransport_ = false;
};
