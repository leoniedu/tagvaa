#include "outing_recorder.h"

#include <string.h>

#include "tagcrypto.h"

static const uint32_t TRANSPORT_EVERY_S = 30;

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

OutingRecorder::~OutingRecorder() { wipe(kOut_, sizeof kOut_); }

void OutingRecorder::start(const TeamKeys &k) {
    do {
        uint8_t b[8];
        rng_.fill(b, sizeof b);
        id_ = 0;
        for (int i = 7; i >= 0; i--) id_ = id_ << 8 | b[i];
    } while (id_ == 0);
    keyGen_ = k.keyGen;
    deriveKey(kOut_, k.dataKey, 32, INFO_OUTING);
    chunk_ = 0;
    len_ = 0;
    enc_.restart();
    det_ = TransportDetector();
    wasTransport_ = false;
    active_ = true;
    store_.setRecording(id_);
}

void OutingRecorder::second(const TrackSecond &s) {
    if (!active_) return;
    det_.second(s.rateValid, s.fix && s.sats >= 6 && s.hdop <= 2.0f, s.lat, s.lon);
    if (!det_.transport()) {
        wasTransport_ = false;
        record(s, false);
        return;
    }
    if (!wasTransport_) sinceTransportPoint_ = TRANSPORT_EVERY_S; // first transport second: record it
    wasTransport_ = true;
    if (sinceTransportPoint_ < TRANSPORT_EVERY_S) sinceTransportPoint_++;
    if (sinceTransportPoint_ < TRANSPORT_EVERY_S || !s.fix) return;
    sinceTransportPoint_ = 0;
    record(s, true);
}

void OutingRecorder::record(const TrackSecond &s, bool transport) {
    size_t n = enc_.second(s, transport, buf_ + len_, sizeof buf_ - len_);
    if (n == 0) {
        seal(false);
        enc_.restart();
        n = enc_.second(s, transport, buf_, sizeof buf_);
    }
    len_ += n;
}

void OutingRecorder::end(EndReason r, uint32_t utc_s) {
    if (!active_) return;
    size_t n = enc_.end(r, utc_s, buf_ + len_, sizeof buf_ - len_);
    if (n == 0) {
        seal(false);
        n = enc_.end(r, utc_s, buf_, sizeof buf_);
    }
    len_ += n;
    seal(true);
    active_ = false;
    store_.setRecording(0);
    wipe(kOut_, sizeof kOut_);
}

void OutingRecorder::abandon() {
    active_ = false;
    len_ = 0;
    store_.setRecording(0);
    wipe(kOut_, sizeof kOut_);
}

void OutingRecorder::seal(bool last) {
    if (len_ == 0) return;
    uint8_t b[BLOCK_SIZE];
    memset(b, 0, BLOCK_HEADER);
    memset(b + BLOCK_HEADER, 0xFF, BLOCK_SIZE - BLOCK_HEADER);
    b[0] = 0xA7;
    b[1] = 1;
    b[2] = (chunk_ == 0 ? 1 : 0) | (last ? 2 : 0);
    put32(b + 4, store_.nextBlockSeq());
    put32(b + 8, keyGen_);
    put32(b + 12, (uint32_t)id_);
    put32(b + 16, (uint32_t)(id_ >> 32));
    put32(b + 20, chunk_);
    b[24] = len_ & 0xFF;
    b[25] = len_ >> 8;
    uint8_t nonce[12];
    memcpy(nonce, b + 12, 8);
    memcpy(nonce + 8, b + 20, 4);
    aeadSeal(b + BLOCK_HEADER, b + BLOCK_TAG_AT, kOut_, nonce, b, BLOCK_HEADER, buf_, len_);
    if (!store_.append(b) && !store_.append(b)) writeFailures_++; // a retry goes to the next slot
    chunk_++;
    len_ = 0;
}
