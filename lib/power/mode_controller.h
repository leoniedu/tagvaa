// Paddling / idle modes for M6 (spec: docs/superpowers/specs/2026-11-23-m6-power-battery-test-design.md).
//
// Paddling: GNSS on. Entered when the stroke tracker has a rate for 10 s, or when an idle
// fix lands outside the anchor circle. Left after 3 min with no rate and no movement, where
// moving means a good fix >= 30 m from the good fix of 60 s before (GPS speed reads up to
// 1.65 m/s at rest, so it is not used).
// Only good fixes (>= minSats, HDOP <= maxHdop) set or trip the anchor or count as moving:
// under weak sky the position wanders more than the anchor radius (t_gnss, 2026-12-04).
// Idle: GNSS asleep, one fix every 15 min (60 s timeout, back-off 15/30/60 min after
// failures), plus an immediate fix on strong movement: at least movementGapMs after the
// last idle fix ended, or idleEveryMs after a failed one. A poor fix is scheduled like a
// failure: no good fix means not in open water (indoors, under a roof), so fix rarely.
// All times are millis() values; comparisons are wrap-safe. Plain C++ (host-testable).
#pragma once

#include <stdint.h>

#include "nmea.h"

enum class Mode : uint8_t { Idle, Paddling };
enum class Trigger : uint8_t { None = 0, Strokes = 1, Anchor = 2 };

struct ModeParams {
    uint32_t rateOnMs = 10000, quietMs = 180000;
    float anchorRadiusM = 200.0f;
    uint32_t moveWindowMs = 60000;
    float moveMinM = 30.0f;
    uint8_t minSats = 6;
    float maxHdop = 2.0f;
    uint32_t idleEveryMs = 900000, maxIdleEveryMs = 3600000, fixTimeoutMs = 60000, movementGapMs = 60000;
    uint16_t strongMotionMg = 100; // starting value; tuned from activity_max_mg
};

struct ModeStats { // cumulative, for the status line
    uint32_t fixesOk = 0, fixesFailed = 0, movementFixes = 0;
};

struct IdleFixResult {
    bool ok = false;
    uint32_t ttffMs = 0; // time to fix, or the timeout
    bool movement = false;
};

class ModeController
{
  public:
    explicit ModeController(const ModeParams &p = ModeParams()) : P(p) {}
    void tick(uint32_t nowMs, bool rateValid);   // once per second
    void motion(uint32_t nowMs, uint16_t stdMg); // once per MotionMeter block
    void fix(uint32_t nowMs, const Fix &f);      // every valid fix while GNSS is awake
    Mode mode() const { return mode_; }
    Trigger trigger() const { return trigger_; } // what entered Paddling; None in Idle
    bool gnssWanted() const { return mode_ == Mode::Paddling || running_; }
    // True once after each idle fix ends (ok or failed): for the LoRa send and the log.
    bool idleFixEnded(IdleFixResult &r);
    bool anchorSet() const { return anchorSet_; }
    float anchorDistanceM(const Fix &f) const; // -1 without an anchor (for the log)
    const ModeStats &stats() const { return stats_; }

  private:
    struct Pos {
        double lat, lon;
        uint32_t t;
    };
    void enterPaddling(Trigger t, uint32_t now);
    void enterIdle(uint32_t now);
    void startIdleFix(uint32_t now, bool movement);
    void endIdleFix(uint32_t now, bool ok, uint32_t ttffMs);
    void backOff(uint32_t now);
    static bool reached(uint32_t now, uint32_t due) { return (int32_t)(now - due) >= 0; }
    bool good(const Fix &f) const { return f.sats >= P.minSats && f.hdop <= P.maxHdop; }

    ModeParams P;
    Mode mode_ = Mode::Idle;
    Trigger trigger_ = Trigger::None;
    ModeStats stats_;
    bool started_ = false;

    bool rateWasValid_ = false;
    uint32_t rateStart_ = 0, lastRate_ = 0, lastMoving_ = 0;
    Pos ring_[3];
    int ringN_ = 0, ringHead_ = 0;
    static const int MOVE_N = 16;           // good fixes >= 5 s apart, covering moveWindowMs + 10 s
    static const uint32_t MOVE_STEP_MS = 5000;
    Pos move_[MOVE_N];
    int moveN_ = 0, moveHead_ = 0;

    bool anchorSet_ = false;
    double anchorLat_ = 0, anchorLon_ = 0;
    Pos samples_[3];
    int sampleN_ = 0;

    bool running_ = false, runningMovement_ = false;
    uint32_t fixStart_ = 0, nextDue_ = 0, intervalMs_ = 0;
    bool fixEnded_ = false, lastFixOk_ = false;
    uint32_t lastFixEnd_ = 0;

    bool pending_ = false;
    IdleFixResult result_;
};
