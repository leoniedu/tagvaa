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
    next_++; // even on failure: the slot may be partly written and must not be reused
    bool ok = io_.write(a + 4, rec + 4, RECORD_SIZE - 4) && io_.write(a, rec, 4);
    if (!ok) writeFailures_++;
    return ok;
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

bool RecordLog::clear()
{
    bool ok = true;
    for (uint32_t a = start_; a < end_; a += FLASH_PAGE) ok = io_.erasePage(a) && ok;
    begin(); // a failed erase leaves old records: count them
    return ok;
}
