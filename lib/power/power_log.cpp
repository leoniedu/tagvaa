#include "power_log.h"

#include <stdio.h>
#include <string.h>

const char CSV_HEADER[] = "type,uptime_s,utc_s,battery_mv,window_s,paddle_strokes_s,paddle_anchor_s,gnss_on_s,"
                          "strokes,fixes_ok,fixes_failed,movement_fixes,lora_packets,ttff_mean_s,ttff_max_s,"
                          "activity_max_mg";

static uint16_t sat16(uint32_t v) { return v > 65535 ? 65535 : (uint16_t)v; }
static uint8_t sat8(uint32_t v) { return v > 255 ? 255 : (uint8_t)v; }

void WindowAccumulator::second(Mode m, Trigger t, bool gnssOn)
{
    seconds_++;
    if (m == Mode::Paddling) {
        if (t == Trigger::Anchor) paddleAnchor_++;
        else paddleStrokes_++;
    }
    if (gnssOn) gnssOn_++;
}

void WindowAccumulator::addStrokes(uint16_t n) { strokes_ += n; }
void WindowAccumulator::addLoraPacket() { lora_++; }

void WindowAccumulator::motion(uint16_t stdMg)
{
    if (stdMg > activityMax_) activityMax_ = stdMg;
}

void WindowAccumulator::idleFix(const IdleFixResult &r)
{
    if (r.movement) movement_++;
    if (!r.ok) {
        fixesFailed_++;
        return;
    }
    fixesOk_++;
    ttffSumMs_ += r.ttffMs;
    if (r.ttffMs > ttffMaxMs_) ttffMaxMs_ = r.ttffMs;
}

bool WindowAccumulator::due() const
{
    return seconds_ >= 3600 || (seconds_ >= 600 && paddleStrokes_ + paddleAnchor_ > 0);
}

Record WindowAccumulator::close(uint32_t uptimeS, uint32_t utcS, uint16_t batteryMv)
{
    Record r = makeEvent(REC_WINDOW, uptimeS, utcS, batteryMv);
    r.window_s = sat16(seconds_);
    r.paddle_strokes_s = sat16(paddleStrokes_);
    r.paddle_anchor_s = sat16(paddleAnchor_);
    r.gnss_on_s = sat16(gnssOn_);
    r.strokes = sat16(strokes_);
    r.lora_packets = sat16(lora_);
    r.fixes_ok = sat8(fixesOk_);
    r.fixes_failed = sat8(fixesFailed_);
    r.movement_fixes = sat8(movement_);
    r.ttff_mean_ds = fixesOk_ ? sat16((ttffSumMs_ / fixesOk_ + 50) / 100) : 0;
    r.ttff_max_ds = sat16((ttffMaxMs_ + 50) / 100);
    r.activity_max_mg = activityMax_;
    *this = WindowAccumulator();
    return r;
}

Record makeEvent(RecordType t, uint32_t uptimeS, uint32_t utcS, uint16_t batteryMv)
{
    Record r;
    memset(&r, 0, sizeof r);
    r.type = t;
    r.uptime_s = uptimeS;
    r.utc_s = utcS;
    r.battery_mv = batteryMv;
    return r;
}

static const char *typeName(uint8_t t)
{
    switch (t) {
    case REC_WINDOW: return "window";
    case REC_BOOT: return "boot";
    case REC_CLEAR: return "clear";
    case REC_LOW_BATTERY: return "low_battery";
    default: return "unknown";
    }
}

size_t formatCsv(const Record &r, bool torn, char *out, size_t n)
{
    int len = snprintf(out, n, "%s,%lu,%lu,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u.%u,%u.%u,%u\n",
                       torn ? "torn" : typeName(r.type), (unsigned long)r.uptime_s, (unsigned long)r.utc_s,
                       r.battery_mv, r.window_s, r.paddle_strokes_s, r.paddle_anchor_s, r.gnss_on_s, r.strokes,
                       r.fixes_ok, r.fixes_failed, r.movement_fixes, r.lora_packets, r.ttff_mean_ds / 10,
                       r.ttff_mean_ds % 10, r.ttff_max_ds / 10, r.ttff_max_ds % 10, r.activity_max_mg);
    return len < 0 ? 0 : (size_t)len;
}
