// The Bluetooth side of the sync service, between the radio's callbacks and the SyncEngine, so that
// nothing in loop() ever waits on a phone:
// - Control writes and disconnects arrive in the radio's callback task (post(), dropped()) and are
//   handled in loop() (poll()), in order. A disconnect reaches the engine there too.
// - A response the radio refuses (the previous indication is still waiting for its confirmation)
//   stays pending and is retried; that phone's next request waits behind it.
// - One phone at a time: while a session is active (a request or READ frame in the last
//   SESSION_HOLD_MS), another phone's requests get BUSY.
// - A READ goes out a slice per poll(): FRAMES_PER_POLL frames or SLICE_MS, whichever comes first.
// - A connection that neither syncs nor listens to anything the radio wants kept (the cadence, the
//   text stream) for IDLE_DISCONNECT_MS is disconnected, so phones never hold the head unit's slot.
#pragma once

#include <atomic>
#include <stddef.h>
#include <stdint.h>

#include "sync_engine.h"

class SyncRadio
{
  public:
    enum Sent { SENT, BUSY, GONE };
    virtual Sent indicate(uint16_t conn, const uint8_t *p, size_t n) = 0; // BUSY: try again later
    virtual bool notifyData(uint16_t conn, const uint8_t *p, size_t n) = 0;
    virtual size_t maxPayload(uint16_t conn) const = 0;
    virtual bool connected(uint16_t conn) const = 0;
    virtual bool keepConnection(uint16_t conn) const = 0;
    virtual void disconnect(uint16_t conn) = 0;
    virtual uint32_t nowMs() const = 0;

  protected:
    ~SyncRadio() = default;
};

class SyncPort
{
  public:
    static const uint16_t MAX_CONN = 4; // connection handles 0..3
    static const uint32_t SESSION_HOLD_MS = 15000, IDLE_DISCONNECT_MS = 30000, SLICE_MS = 20;
    static const int FRAMES_PER_POLL = 8;

    SyncPort(SyncEngine &engine, SyncRadio &radio) : engine_(engine), radio_(radio) {}

    // The radio's callback task (one task):
    bool post(uint16_t conn, const uint8_t *p, size_t n); // false: dropped (queue full, too long)
    void dropped(uint16_t conn);                          // the connection ended

    // loop():
    void poll();
    bool busy() const; // a session or an unsent response: poll often

  private:
    static const uint8_t QUEUE = 6;
    static const size_t WRITE_MAX = 244, RESPONSE_MAX = 232;
    static const uint16_t NONE = 0xFFFF;
    struct Write {
        uint16_t conn, len;
        uint32_t gen;
        uint8_t data[WRITE_MAX];
    };
    class Link;

    void handle(const Write &w, uint32_t now);
    void respond(uint16_t conn, const uint8_t *p, size_t n);
    void flush(uint16_t conn);
    void endSession();

    SyncEngine &engine_;
    SyncRadio &radio_;

    Write queue_[QUEUE];
    std::atomic<uint8_t> head_{0}, tail_{0};
    std::atomic<uint32_t> gen_[MAX_CONN] = {};

    uint32_t seenGen_[MAX_CONN] = {};
    bool seen_[MAX_CONN] = {};
    uint32_t lastActive_[MAX_CONN] = {};
    uint8_t pending_[MAX_CONN][RESPONSE_MAX];
    size_t pendingLen_[MAX_CONN] = {};

    uint16_t session_ = NONE;
    uint32_t lastSession_ = 0;
    int framesLeft_ = 0;
    uint32_t sliceStart_ = 0;
};
