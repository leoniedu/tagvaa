#include "mode_controller.h"

#include <math.h>

static double median3(double a, double b, double c)
{
    if (a > b) { double t = a; a = b; b = t; }
    if (b > c) { double t = b; b = c; c = t; }
    if (a > b) { double t = a; a = b; b = t; }
    return b;
}

static float distanceM(double lat1, double lon1, double lat2, double lon2)
{
    const double R = 6371000.0, D2R = M_PI / 180.0;
    double x = (lon2 - lon1) * D2R * cos((lat1 + lat2) * 0.5 * D2R);
    double y = (lat2 - lat1) * D2R;
    return (float)(R * sqrt(x * x + y * y));
}

void ModeController::tick(uint32_t now, bool rateValid)
{
    if (!started_) {
        started_ = true;
        nextDue_ = now; // first idle fix right away (time and position)
        intervalMs_ = P.idleEveryMs;
    }
    if (rateValid) {
        if (!rateWasValid_) rateStart_ = now;
        lastRate_ = now;
    }
    rateWasValid_ = rateValid;

    if (mode_ == Mode::Idle) {
        if (rateValid && now - rateStart_ >= P.rateOnMs) {
            enterPaddling(Trigger::Strokes, now);
            return;
        }
        if (running_) {
            if (now - fixStart_ >= P.fixTimeoutMs) endIdleFix(now, false, P.fixTimeoutMs);
            if (!running_) backOff(now);
        } else if (reached(now, nextDue_)) {
            startIdleFix(now, false);
        }
    } else if (now - lastRate_ >= P.quietMs && now - lastMoving_ >= P.quietMs) {
        enterIdle(now);
    }
}

void ModeController::motion(uint32_t now, uint16_t stdMg)
{
    if (mode_ != Mode::Idle || running_ || stdMg < P.strongMotionMg) return;
    // Gap counted from the end of the last idle fix; after a failed one (no sky) wait as
    // long as a regular fix would, so motion without sky can't keep GNSS on.
    if (fixEnded_ && now - lastFixEnd_ < (lastFixOk_ ? P.movementGapMs : P.idleEveryMs)) return;
    stats_.movementFixes++;
    startIdleFix(now, true);
}

void ModeController::fix(uint32_t now, const Fix &f)
{
    if (mode_ == Mode::Paddling) {
        if (!good(f)) return;
        ring_[ringHead_] = {f.lat, f.lon, now};
        ringHead_ = (ringHead_ + 1) % 3;
        if (ringN_ < 3) ringN_++;
        const Pos *ref = nullptr;
        for (int i = 0; i < moveN_; i++) {
            uint32_t age = now - move_[i].t;
            if (age >= P.moveWindowMs && age <= P.moveWindowMs + 10000 && (!ref || age < now - ref->t)) ref = &move_[i];
        }
        if (ref && distanceM(ref->lat, ref->lon, f.lat, f.lon) >= P.moveMinM) lastMoving_ = now;
        int newest = (moveHead_ + MOVE_N - 1) % MOVE_N;
        if (moveN_ == 0 || now - move_[newest].t >= MOVE_STEP_MS) {
            move_[moveHead_] = {f.lat, f.lon, now};
            moveHead_ = (moveHead_ + 1) % MOVE_N;
            if (moveN_ < MOVE_N) moveN_++;
        }
        return;
    }
    if (!running_) return;
    endIdleFix(now, true, now - fixStart_);
    if (!good(f)) {
        lastFixOk_ = false; // movement waits as after a failure
        backOff(now);
        return;
    }
    intervalMs_ = P.idleEveryMs;
    nextDue_ = now + P.idleEveryMs;

    if (!anchorSet_) {
        samples_[sampleN_++] = {f.lat, f.lon, now};
        if (sampleN_ == 3) {
            anchorLat_ = median3(samples_[0].lat, samples_[1].lat, samples_[2].lat);
            anchorLon_ = median3(samples_[0].lon, samples_[1].lon, samples_[2].lon);
            anchorSet_ = true;
        }
        return;
    }
    if (distanceM(anchorLat_, anchorLon_, f.lat, f.lon) > P.anchorRadiusM) {
        enterPaddling(Trigger::Anchor, now);
        fix(now, f);
    }
}

float ModeController::anchorDistanceM(const Fix &f) const
{
    return anchorSet_ ? distanceM(anchorLat_, anchorLon_, f.lat, f.lon) : -1.0f;
}

bool ModeController::idleFixEnded(IdleFixResult &r)
{
    if (!pending_) return false;
    r = result_;
    pending_ = false;
    return true;
}

void ModeController::enterPaddling(Trigger t, uint32_t now)
{
    mode_ = Mode::Paddling;
    trigger_ = t;
    running_ = false; // a running idle fix is superseded by continuous GNSS
    ringN_ = ringHead_ = 0;
    moveN_ = moveHead_ = 0;
    lastRate_ = lastMoving_ = now;
}

void ModeController::enterIdle(uint32_t now)
{
    mode_ = Mode::Idle;
    trigger_ = Trigger::None;
    sampleN_ = 0;
    anchorSet_ = false;
    if (ringN_ == 3) {
        bool recent = true;
        for (int i = 0; i < 3; i++) recent = recent && now - ring_[i].t <= P.quietMs;
        if (recent) {
            anchorLat_ = median3(ring_[0].lat, ring_[1].lat, ring_[2].lat);
            anchorLon_ = median3(ring_[0].lon, ring_[1].lon, ring_[2].lon);
            anchorSet_ = true;
        }
    }
    intervalMs_ = P.idleEveryMs;
    nextDue_ = now + P.idleEveryMs;
}

void ModeController::backOff(uint32_t now)
{
    nextDue_ = now + intervalMs_;
    intervalMs_ = intervalMs_ * 2 > P.maxIdleEveryMs ? P.maxIdleEveryMs : intervalMs_ * 2;
}

void ModeController::startIdleFix(uint32_t now, bool movement)
{
    running_ = true;
    runningMovement_ = movement;
    fixStart_ = now;
}

void ModeController::endIdleFix(uint32_t now, bool ok, uint32_t ttffMs)
{
    running_ = false;
    fixEnded_ = true;
    lastFixOk_ = ok;
    lastFixEnd_ = now;
    if (ok) stats_.fixesOk++;
    else stats_.fixesFailed++;
    result_ = {ok, ttffMs, runningMovement_};
    pending_ = true;
}
