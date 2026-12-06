#include "sync_port.h"

#include <string.h>

static const uint8_t STATUS_BUSY = 8;

// The engine's view of one connection: responses go through the pending slot, Data frames through
// this poll's slice.
class SyncPort::Link : public SyncLink
{
  public:
    Link(SyncPort &port, uint16_t conn) : port_(port), conn_(conn) {}
    void indicate(const uint8_t *p, size_t n) override { port_.respond(conn_, p, n); }
    bool notifyData(const uint8_t *p, size_t n) override
    {
        SyncPort &s = port_;
        if (s.framesLeft_ <= 0 || s.radio_.nowMs() - s.sliceStart_ >= SLICE_MS) return false;
        if (!s.radio_.notifyData(conn_, p, n)) return false;
        s.framesLeft_--;
        s.lastSession_ = s.lastActive_[conn_] = s.radio_.nowMs();
        return true;
    }
    size_t maxPayload() const override { return port_.radio_.maxPayload(conn_); }

  private:
    SyncPort &port_;
    uint16_t conn_;
};

bool SyncPort::post(uint16_t conn, const uint8_t *p, size_t n)
{
    if (conn >= MAX_CONN || n == 0 || n > WRITE_MAX) return false;
    uint8_t h = head_.load(std::memory_order_relaxed), next = (h + 1) % QUEUE;
    if (next == tail_.load(std::memory_order_acquire)) return false; // full: the phone times out
    Write &w = queue_[h];
    w.conn = conn;
    w.len = (uint16_t)n;
    w.gen = gen_[conn].load(std::memory_order_relaxed);
    memcpy(w.data, p, n);
    head_.store(next, std::memory_order_release);
    return true;
}

void SyncPort::dropped(uint16_t conn)
{
    if (conn < MAX_CONN) gen_[conn].fetch_add(1, std::memory_order_release);
}

bool SyncPort::busy() const
{
    for (uint16_t h = 0; h < MAX_CONN; h++)
        if (pendingLen_[h]) return true;
    return session_ != NONE && radio_.nowMs() - lastSession_ < SESSION_HOLD_MS;
}

void SyncPort::endSession()
{
    if (session_ == NONE) return;
    engine_.disconnected();
    session_ = NONE;
}

void SyncPort::respond(uint16_t conn, const uint8_t *p, size_t n)
{
    if (conn >= MAX_CONN || n > RESPONSE_MAX || pendingLen_[conn]) return; // one request, one response
    memcpy(pending_[conn], p, n);
    pendingLen_[conn] = n;
    flush(conn);
}

void SyncPort::flush(uint16_t conn)
{
    if (!pendingLen_[conn]) return;
    if (radio_.indicate(conn, pending_[conn], pendingLen_[conn]) != SyncRadio::BUSY) pendingLen_[conn] = 0;
}

void SyncPort::handle(const Write &w, uint32_t now)
{
    lastActive_[w.conn] = now;
    if (session_ != NONE && w.conn != session_ && now - lastSession_ < SESSION_HOLD_MS) {
        uint8_t r[2] = {(uint8_t)(w.data[0] | 0x80), STATUS_BUSY};
        respond(w.conn, r, sizeof r);
        return;
    }
    if (w.conn != session_) { // a new phone starts over
        endSession();
        session_ = w.conn;
    }
    lastSession_ = now;
    Link link(*this, w.conn);
    engine_.command(w.data, w.len, link);
}

void SyncPort::poll()
{
    uint32_t now = radio_.nowMs();
    framesLeft_ = FRAMES_PER_POLL;
    sliceStart_ = now;
    for (uint16_t h = 0; h < MAX_CONN; h++) {
        uint32_t g = gen_[h].load(std::memory_order_acquire);
        if (g != seenGen_[h]) { // that connection ended
            seenGen_[h] = g;
            seen_[h] = false;
            pendingLen_[h] = 0;
            if (h == session_) endSession();
        }
        if (radio_.connected(h) && !seen_[h]) {
            seen_[h] = true;
            lastActive_[h] = now;
        }
        flush(h);
    }

    uint8_t t = tail_.load(std::memory_order_relaxed);
    while (t != head_.load(std::memory_order_acquire)) {
        const Write &w = queue_[t];
        if (gen_[w.conn].load(std::memory_order_acquire) != seenGen_[w.conn]) break; // ended just now: next poll
        if (w.gen == seenGen_[w.conn]) { // else it came from a connection that has ended
            if (pendingLen_[w.conn]) break; // its previous response is not out yet
            handle(w, now);
        }
        t = (t + 1) % QUEUE;
        tail_.store(t, std::memory_order_release);
    }

    if (session_ != NONE && !pendingLen_[session_]) {
        Link link(*this, session_);
        engine_.pump(link);
    }

    for (uint16_t h = 0; h < MAX_CONN; h++) {
        if (seen_[h] && radio_.connected(h) && !radio_.keepConnection(h) && now - lastActive_[h] >= IDLE_DISCONNECT_MS) {
            radio_.disconnect(h);
            lastActive_[h] = now; // once per idle period
        }
    }
}
