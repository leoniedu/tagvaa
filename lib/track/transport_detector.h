// Car or trailer, not paddling: no stroke rate for 120 s and good fixes 60 s apart at least
// 420 m apart (7 m/s). Back to paddling after 10 s of stroke rate, or under 240 m per 60 s.
// Plain C++ (host-testable).
#pragma once

#include <stdint.h>

class TransportDetector
{
  public:
    void second(bool rateValid, bool goodFix, double lat, double lon); // once a second
    bool transport() const { return transport_; }

  private:
    struct Pos {
        double lat, lon;
        uint32_t t;
    };
    static const int N = 16; // good fixes >= 5 s apart, covering 70 s
    Pos ring_[N];
    int n_ = 0, head_ = 0;
    uint32_t t_ = 0, sinceRate_ = 0xFFFF, rateRun_ = 0;
    bool transport_ = false;
};
