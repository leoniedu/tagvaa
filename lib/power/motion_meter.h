// Motion level for "strong movement": standard deviation of |a| over 1 s blocks of
// 100 Hz samples. Plain C++ (host-testable).
#pragma once

#include <stdint.h>

class MotionMeter
{
  public:
    // Returns true at the end of each 100-sample block; stdMg() is then that block's
    // standard deviation of |a| in mg.
    bool update(int16_t x_mg, int16_t y_mg, int16_t z_mg);
    uint16_t stdMg() const { return std_; }

  private:
    static constexpr int BLOCK = 100;
    double sum_ = 0, sumSq_ = 0;
    int n_ = 0;
    uint16_t std_ = 0;
};
