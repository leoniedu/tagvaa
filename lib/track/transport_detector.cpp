#include "transport_detector.h"

#include <math.h>

static const uint32_t NO_RATE_S = 120, WINDOW_S = 60, STEP_S = 5, RATE_RUN_S = 10;
static const float ENTER_M = 420, LEAVE_M = 240;

static float distanceM(double lat1, double lon1, double lat2, double lon2) {
    const double R = 6371000.0, D2R = M_PI / 180.0;
    double x = (lon2 - lon1) * D2R * cos((lat1 + lat2) * 0.5 * D2R);
    double y = (lat2 - lat1) * D2R;
    return (float)(R * sqrt(x * x + y * y));
}

void TransportDetector::second(bool rateValid, bool goodFix, double lat, double lon) {
    t_++;
    rateRun_ = rateValid ? rateRun_ + 1 : 0;
    sinceRate_ = rateValid ? 0 : (sinceRate_ < 0xFFFF ? sinceRate_ + 1 : sinceRate_);
    if (transport_ && rateRun_ >= RATE_RUN_S) transport_ = false;
    if (!goodFix) return;

    const Pos *ref = nullptr;
    for (int i = 0; i < n_; i++) {
        uint32_t age = t_ - ring_[i].t;
        if (age >= WINDOW_S && age <= WINDOW_S + 10 && (!ref || age < t_ - ref->t)) ref = &ring_[i];
    }
    if (ref) {
        float d = distanceM(ref->lat, ref->lon, lat, lon);
        if (!transport_ && sinceRate_ >= NO_RATE_S && d >= ENTER_M) transport_ = true;
        else if (transport_ && d < LEAVE_M) transport_ = false;
    }
    int newest = (head_ + N - 1) % N;
    if (n_ == 0 || t_ - ring_[newest].t >= STEP_S) {
        ring_[head_] = {lat, lon, t_};
        head_ = (head_ + 1) % N;
        if (n_ < N) n_++;
    }
}
