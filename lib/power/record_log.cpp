#include "record_log.h"

bool RecordLog::isFree(uint32_t i) const
{
    uint8_t b[RECORD_SIZE];
    io_.read(addr(i), b, RECORD_SIZE);
    for (uint32_t k = 0; k < RECORD_SIZE; k++) {
        if (b[k] != 0xFF) return false;
    }
    return true;
}

void RecordLog::begin()
{
    next_ = 0;
    for (uint32_t i = slots(); i > 0; i--) {
        if (!isFree(i - 1)) {
            next_ = i;
            break;
        }
    }
}

bool RecordLog::append(const uint8_t rec[RECORD_SIZE])
{
    if (next_ >= slots()) return false;
    uint32_t a = addr(next_);
    io_.write(a + 4, rec + 4, RECORD_SIZE - 4);
    io_.write(a, rec, 4);
    next_++;
    return true;
}

bool RecordLog::read(uint32_t i, uint8_t out[RECORD_SIZE]) const
{
    if (i >= next_) return false;
    io_.read(addr(i), out, RECORD_SIZE);
    return true;
}

bool RecordLog::isTorn(uint32_t i) const
{
    if (i >= next_) return false;
    uint8_t type;
    io_.read(addr(i), &type, 1);
    return type == 0xFF && !isFree(i);
}

void RecordLog::clear()
{
    for (uint32_t a = start_; a < end_; a += FLASH_PAGE) io_.erasePage(a);
    next_ = 0;
}
