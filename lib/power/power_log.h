// M6 log records (32 bytes, layout in docs/superpowers/plans/2026-11-23-m6-power-battery-test.md),
// the 10 / 60 min window that fills them, and the CSV the "dump" command prints.
// Plain C++ (host-testable).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "mode_controller.h"
#include "record_log.h"

enum RecordType : uint8_t { REC_WINDOW = 1, REC_BOOT = 2, REC_CLEAR = 3, REC_LOW_BATTERY = 4 };

#pragma pack(push, 1)
struct Record {
    uint8_t type;
    uint8_t fixes_ok, fixes_failed, movement_fixes;
    uint16_t battery_mv, window_s;
    uint32_t uptime_s, utc_s;
    uint16_t paddle_strokes_s, paddle_anchor_s;
    uint16_t gnss_on_s, strokes;
    uint16_t lora_packets, ttff_mean_ds;
    uint16_t ttff_max_ds, activity_max_mg;
};
#pragma pack(pop)
static_assert(sizeof(Record) == RECORD_SIZE, "Record must be 32 bytes");

class WindowAccumulator
{
  public:
    void second(Mode m, Trigger t, bool gnssOn); // once per second
    void addStrokes(uint16_t n);
    void addLoraPacket();
    void motion(uint16_t stdMg);
    void idleFix(const IdleFixResult &r); // counts ok / failed / movement; TTFF over ok fixes
    // Window ends at 600 s if any paddling second was counted, else at 3600 s.
    bool due() const;
    // Builds the record and starts a new window.
    Record close(uint32_t uptimeS, uint32_t utcS, uint16_t batteryMv);

  private:
    uint32_t seconds_ = 0, paddleStrokes_ = 0, paddleAnchor_ = 0, gnssOn_ = 0;
    uint32_t strokes_ = 0, lora_ = 0, fixesOk_ = 0, fixesFailed_ = 0, movement_ = 0;
    uint32_t ttffSumMs_ = 0, ttffMaxMs_ = 0;
    uint16_t activityMax_ = 0;
};

Record makeEvent(RecordType t, uint32_t uptimeS, uint32_t utcS, uint16_t batteryMv);

extern const char CSV_HEADER[];
// One CSV line (with '\n'); torn = true prints type "torn" and the raw fields.
size_t formatCsv(const Record &r, bool torn, char *out, size_t n);
