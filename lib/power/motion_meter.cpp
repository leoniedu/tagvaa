#include "motion_meter.h"

#include <math.h>

bool MotionMeter::update(int16_t x_mg, int16_t y_mg, int16_t z_mg)
{
    double m = sqrt((double)x_mg * x_mg + (double)y_mg * y_mg + (double)z_mg * z_mg);
    sum_ += m;
    sumSq_ += m * m;
    if (++n_ < BLOCK) return false;
    double mean = sum_ / n_;
    double var = sumSq_ / n_ - mean * mean;
    double s = var > 0 ? sqrt(var) : 0;
    std_ = s > 65535 ? 65535 : (uint16_t)lround(s);
    sum_ = sumSq_ = 0;
    n_ = 0;
    return true;
}
