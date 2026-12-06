// The Tag side of the Bluetooth sync protocol (docs/tag_protocol.md): requests written to the
// Control characteristic, one indication back per request, outing blocks streamed as Data
// notifications. Plain C++ (host-testable); the Tag supplies SyncLink.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "block_store.h"
#include "key_store.h"
#include "outing_recorder.h" // Rng

class SyncLink
{
  public:
    virtual ~SyncLink() = default;
    virtual void indicate(const uint8_t *p, size_t n) = 0;   // Control response
    virtual bool notifyData(const uint8_t *p, size_t n) = 0; // false: no buffer now, retry later
    virtual size_t maxPayload() const { return 244; }        // ATT MTU - 3
};

// Passes at most `frames` Data frames to another link, then reports it busy, so pump() returns
// and the caller's loop runs between slices of a long READ.
class BudgetLink : public SyncLink
{
  public:
    BudgetLink(SyncLink &inner, int frames) : inner_(inner), left_(frames) {}
    void indicate(const uint8_t *p, size_t n) override { inner_.indicate(p, n); }
    bool notifyData(const uint8_t *p, size_t n) override { return left_-- > 0 && inner_.notifyData(p, n); }
    size_t maxPayload() const override { return inner_.maxPayload(); }

  private:
    SyncLink &inner_;
    int left_;
};

class SyncEngine
{
  public:
    SyncEngine(KeyStore &keys, BlockStore &store, Rng &rng, const uint8_t tagId[6], uint16_t fw = 0x0701);
    ~SyncEngine();
    void disconnected(); // clears the session
    void command(const uint8_t *p, size_t n, SyncLink &link);
    void pump(SyncLink &link); // continues a READ
    bool keysChanged();        // true once after CLAIM_KEYS, REKEY or RELEASE

  private:
    void respond(SyncLink &link, uint8_t op, uint8_t status, const uint8_t *payload = nullptr, size_t n = 0);
    void hello(SyncLink &link);
    uint8_t auth(const uint8_t *p, size_t n);
    void list(const uint8_t *p, size_t n, SyncLink &link);
    void read(const uint8_t *p, size_t n, SyncLink &link);
    uint8_t confirm(const uint8_t *p, size_t n);
    void claimBegin(const uint8_t *p, size_t n, SyncLink &link);
    uint8_t claimKeys(const uint8_t *p, size_t n);
    uint8_t rekey(const uint8_t *p, size_t n);
    uint8_t release();
    bool findOuting(uint64_t id, OutingInfo &o) const;
    void clearSession();

    KeyStore &keys_;
    BlockStore &store_;
    Rng &rng_;
    uint8_t tagId_[6];
    uint16_t fw_;
    bool keysChanged_ = false;

    uint8_t challenge_[16] = {};
    bool challengeFresh_ = false, authData_ = false, authAdmin_ = false;
    bool claimBegun_ = false;
    uint8_t claimSecret_[32] = {}, claimTagPub_[32] = {}, claimPhonePub_[32] = {};

    bool reading_ = false, loaded_ = false;
    uint64_t readId_ = 0;
    uint32_t readChunk_ = 0, lastChunk_ = 0, chunksSent_ = 0;
    uint16_t offset_ = 0;
    uint8_t block_[BLOCK_SIZE];
};
