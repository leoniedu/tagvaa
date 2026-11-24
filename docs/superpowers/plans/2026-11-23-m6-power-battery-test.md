# M6 Power Management + Battery Test Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Find out whether the Tag's GNSS can sleep between fixes, then build `m6_power` (paddling / idle modes with GNSS, LoRa, BLE and LEDs managed for power, logging to flash) and run two battery tests.

**Architecture:** All decision logic is plain C++ in `lib/power/` (NMEA parsing, mode state machine, motion meter, log records, append-only flash log, LoRa packet), tested on the Mac with `c++` like `test/host/tag_name_test.cpp`. Hardware glue lives in `src/m6_power/` (GNSS control, SX1262 via RadioLib, flash I/O, main loop built from `src/m5_acf/main.cpp`). A bench test firmware `t_gnss` decides first whether idle GNSS uses standby or the rail. An R reader turns the USB dump into a table and estimates current per mode.

**Tech Stack:** C++17 (Adafruit nRF52 core, PlatformIO, pinned as in `platformio.ini`), RadioLib, R (tidyverse, base `stopifnot` tests as in `test/r/`).

**Spec:** `docs/superpowers/specs/2026-11-23-m6-power-battery-test-design.md`

## Global Constraints

- Paddling starts when the ACF tracker reports a rate (`acf.valid()`) for 10 s, **or** an idle fix is outside the anchor circle.
- Idle starts when there has been no rate for 3 min **and** no fix with speed ≥ 0.5 m/s for 3 min.
- Anchor circle: reference = median (lat and lon separately) of 3 fixes; radius 50 m.
- Idle fix every 5 min; 60 s timeout; after a failure the interval doubles (5, 10, 20, 40, 60 min, max 60); a valid fix resets it to 5 min.
- Strong movement takes an idle fix right away and resets the interval to 5 min; at most one movement fix per minute; it never by itself keeps GNSS on.
- LoRa: 16-byte packet, SF9, BW 125 kHz; every 15 s while paddling; one after each idle fix (valid or failed).
- BLE: paddling = as `m5_acf` (CSC + Nordic UART, advertising interval 32–244); idle = advertising ~1.28 s (interval 2048 units), connections allowed.
- LEDs: paddling = green blink on each ACF stroke; idle = green blink every 30 s. Blue stays off.
- Log window: 10 min if any paddling happened in it, else 60 min. Must hold ≥ 30 days of run 2.
- Below 3.40 V: write a `low_battery` record and stop writing. Below 3.30 V: system off.
- USB serial commands: `dump`, `clear`, `dfu`.
- `t_gnss` decision rule: fixes after 5 and 15 min standby ≤ 5 s → standby (B); otherwise rail off (A).
- All time comparisons on `millis()` must be wrap-safe (`(int32_t)(a - b)` or unsigned differences).

## Fixed data (decided here, used by several tasks)

**Log record**, 32 bytes, little-endian, packed (`static_assert(sizeof(Record) == 32)`):

| Offset | Field | Type | Notes |
|---|---|---|---|
| 0 | `type` | u8 | 1 window, 2 boot, 3 clear, 4 low_battery; 0xFF = empty |
| 1 | `fixes_ok` | u8 | idle fixes in window |
| 2 | `fixes_failed` | u8 | |
| 3 | `movement_fixes` | u8 | idle fixes started by strong movement |
| 4 | `battery_mv` | u16 | at window end |
| 6 | `window_s` | u16 | |
| 8 | `uptime_s` | u32 | at window end |
| 12 | `utc_s` | u32 | Unix seconds at window end, 0 = unknown |
| 16 | `paddle_strokes_s` | u16 | s in paddling entered by strokes |
| 18 | `paddle_anchor_s` | u16 | s in paddling entered by anchor circle |
| 20 | `gnss_on_s` | u16 | |
| 22 | `strokes` | u16 | ACF stroke events |
| 24 | `lora_packets` | u16 | |
| 26 | `ttff_mean_ds` | u16 | idle fixes, deciseconds |
| 28 | `ttff_max_ds` | u16 | |
| 30 | `activity_max_mg` | u16 | max 1 s motion std in window |

**CSV header** (dump and R): `type,uptime_s,utc_s,battery_mv,window_s,paddle_strokes_s,paddle_anchor_s,gnss_on_s,strokes,fixes_ok,fixes_failed,movement_fixes,lora_packets,ttff_mean_s,ttff_max_s,activity_max_mg` — `type` as text (`window`, `boot`, `clear`, `low_battery`, `torn`), TTFF in seconds with one decimal.

**Flash log region:** `0xD0000`–`0xED000` (29 pages of 4096 B = 3712 records ≈ 80 days at ~45 records/day). Ends where InternalFS (bonding) starts. The `m6_power` image must end below `0xD0000` (checked in Task 7).

**LoRa packet** (16 bytes, little-endian): `[0]` 0x01 version; `[1..2]` tag id = factory id bytes `id[0], id[1]` (same bits as the name); `[3]` flags: bit0 paddling, bit1 fix valid, bits 2–3 trigger (0 none, 1 strokes, 2 anchor); `[4..7]` lat int32 1e-7°; `[8..11]` lon int32 1e-7°; `[12]` speed u8 0.1 m/s (saturates at 255); `[13]` stroke rate u8 /min (0 if not valid); `[14..15]` battery mV u16.

**Radio:** 905.0 MHz (Brazil 902–907.5 MHz band, as Meshtastic `BR_902`), BW 125 kHz, SF9, CR 4/5, sync word 0x12, preamble 8, 22 dBm, TCXO 1.8 V on DIO3, DIO2 as RF switch. SX1262 pins (RAK4631): NSS 42, DIO1 47, RESET 38, BUSY 46, power enable 37 HIGH. Verify these against Meshtastic `variants/nrf52840/rak_wismeshtag/variant.h` @ 6d41e27 before first transmit.

**Host test build** (from repo root): `c++ -std=c++17 -Wall -I lib/power lib/power/<unit>.cpp test/host/<unit>_test.cpp -o .pio/<unit>_test && .pio/<unit>_test` — prints `ok` and exits 0. Each test file has this line as its top comment.

## Review Focus

1. **Battery dies mid-write** → all earlier records still dump; a torn record shows as `torn`, and the next boot appends after it (Task 4 test `torn_record_is_skipped`).
2. **No sky at all (shed, indoors)** → idle fixes back off to one per 60 min and GNSS is never left on (Task 3 test `backoff_caps_at_60_min`).
3. **Chop at the mooring trips "strong movement" every second** → at most one movement fix per minute, never paddling by itself (Task 3 test `movement_rate_limited`).
4. **`millis()` wraps after 49.7 days** (run 1 may run long) → modes and windows keep working (Task 3 test `survives_millis_wrap`, Task 5 test `window_survives_wrap`).
5. **Bad NMEA** (checksum wrong, status `V`, no date yet) → not a fix, no UTC (Task 1 tests `rejects_bad_checksum`, `void_status_is_no_fix`).

---

### Task 1: NMEA parser

**Files:**
- Create: `lib/power/nmea.h`, `lib/power/nmea.cpp`
- Test: `test/host/nmea_test.cpp`

**Interfaces:**
- Produces:
  ```cpp
  struct Fix { double lat, lon; float speed_ms, course_deg, hdop; uint8_t sats; uint32_t utc_s; };
  class NmeaParser {
   public:
    // Feed one byte. Returns true when a valid fix completed (an RMC with status A,
    // valid checksum and date). The fix is then in fix().
    bool feed(char c);
    const Fix &fix() const;
    uint32_t sentences() const;  // checksum-valid sentences seen (for t_gnss "is it talking")
  };
  ```
  Talker ids `GP`, `GN`, `BD` are all accepted. `hdop` and `sats` come from the latest checksum-valid GGA (0 / 99.9 if none yet). `utc_s` = Unix seconds from RMC date + time (days-from-civil).

- [ ] **Step 1: Write the failing tests** `test/host/nmea_test.cpp`:
  - `parses_rmc_fix`: feed `$GNGGA,091204.00,1258.3872,S,03831.0000,W,1,08,1.2,10.0,M,0.0,M,,*CS` then `$GNRMC,091204.00,A,1258.3872,S,03831.0000,W,5.66,181.0,251126,,,A*CS` (compute real checksums in the test with a helper `withChecksum(body)`). Assert `feed` returns true exactly once (on the RMC's last byte), `lat ≈ -12.97312`, `lon ≈ -38.51667` (±1e-5), `speed_ms ≈ 2.91` (5.66 kn ×0.514444, ±0.01), `course_deg == 181.0`, `sats == 8`, `hdop ≈ 1.2`, `utc_s == 1795597924` (2026-11-25 09:12:04 UTC).
  - `rejects_bad_checksum`: same RMC with a wrong checksum → never returns true; `sentences()` doesn't count it.
  - `void_status_is_no_fix`: RMC with status `V` → false.
  - `no_date_is_no_fix`: RMC status `A` with empty date field → false.
  - `survives_garbage`: random bytes and a 300-char line without `\n` before a good RMC → the good RMC still returns true.
- [ ] **Step 2: Run it, expect a compile failure** (`nmea.h` missing). Command per "Host test build" with `<unit>` = `nmea`.
- [ ] **Step 3: Implement** `NmeaParser` in `lib/power/nmea.{h,cpp}`: fixed 96-byte line buffer, reset on `$`, overflow discards the line; split on commas in place; no heap, no `sscanf` of floats needed beyond `strtod`.
- [ ] **Step 4: Run, expect `ok`.**
- [ ] **Step 5: Commit** `feat(power): NMEA RMC/GGA parser for fixes and UTC`.

---

### Task 2: `t_gnss` — can the AT6558R sleep? (bench test, hardware gate)

**Files:**
- Create: `src/t_gnss/main.cpp`
- Modify: `platformio.ini` (add `t_gnss` to `default_envs` and an `[env:t_gnss]` with `build_src_filter = +<t_gnss/>`), `docs/hardware.md` (result section)

**Interfaces:**
- Consumes: `NmeaParser`, `Fix` (Task 1); `delayPolling`, `batteryMillivolts`.
- Produces: in `docs/hardware.md`, a "GNSS standby test (`t_gnss.uf2`)" section stating: the exact standby command bytes, the exact wake method, measured times to fix, and the decision **B (standby)** or **A (rail)**. Task 7 uses exactly these bytes.

- [ ] **Step 1: Find the commands.** Read the "Low Power Setting" section of the AT6558 datasheet (https://wiki.millerjs.org/_media/at6558_datasheet.pdf) and Meshtastic `src/gps/GPS.cpp` + `variants/nrf52840/rak_wismeshtag/variant.h` @ 6d41e27 (any GNSS standby / wake pin, how Meshtastic sleeps this GNSS). Write down candidate standby command(s) (CASIC `$PCAS…` sentences with checksum) and wake method(s) (UART byte, timed standby, pin) in the test's header comment.
- [ ] **Step 2: Write `src/t_gnss/main.cpp`** (style of `src/t_rail/main.cpp`, USB serial output only, green LED = GNSS awake):
  1. Rail on (`PIN_3V3_EN` HIGH), `Serial1.begin(9600)`; print time to first fix (`feed()` true), sats, hdop.
  2. Track 120 s.
  3. Send standby; print bytes received in the next 10 s (expect 0 = asleep).
  4. For sleep times 5, 15, 60 min: sleep, wake, print `# ttff sleep_min=<n> s=<t>` (timeout 120 s → `s=NA`). Re-track 60 s between rounds.
  5. Rail off 5 min, rail on: print `# ttff rail_off_min=5 s=<t>`.
  6. Print `# done` and the decision by the rule in Global Constraints.
  If a candidate command doesn't stop output, try the next candidate and print which one worked.
- [ ] **Step 3: Build**: `pio run -e t_gnss` → `firmware/t_gnss.uf2` exists.
- [ ] **Step 4: Run on the Tag (Eduardo).** Flash, place by a window or outdoors, USB serial monitor ~2 h (`pio device monitor`). Save the output to `experiments/t_gnss_2026-11-xx.txt`.
- [ ] **Step 5: Record the result** in `docs/hardware.md` (commands, wake method, times, decision) and commit with the log: `test(gnss): AT6558R standby vs rail-off fix times`.

**Gate:** Tasks 3–6 are hardware-independent and may proceed in parallel; Task 7 needs this result.

---

### Task 3: Motion meter + mode controller

**Files:**
- Create: `lib/power/motion_meter.{h,cpp}`, `lib/power/mode_controller.{h,cpp}`
- Test: `test/host/motion_meter_test.cpp`, `test/host/mode_controller_test.cpp`

**Interfaces:**
- Consumes: `Fix` (Task 1).
- Produces:
  ```cpp
  class MotionMeter {   // 1 s blocks of 100 Hz samples
   public:
    // Returns true at the end of each 100-sample block; stdMg() is then that block's
    // standard deviation of |a| in mg.
    bool update(int16_t x_mg, int16_t y_mg, int16_t z_mg);
    uint16_t stdMg() const;
  };

  enum class Mode : uint8_t { Idle, Paddling };
  enum class Trigger : uint8_t { None = 0, Strokes = 1, Anchor = 2 };
  struct ModeParams {
    uint32_t rateOnMs = 10000, quietMs = 180000;
    float stillSpeed = 0.5f, anchorRadiusM = 50.0f;
    uint32_t idleEveryMs = 300000, maxIdleEveryMs = 3600000, fixTimeoutMs = 60000, movementGapMs = 60000;
    uint16_t strongMotionMg = 100;   // starting value; tuned from activity_max_mg
  };
  struct ModeStats { uint32_t fixesOk, fixesFailed, movementFixes; };  // cumulative, for the status line
  struct IdleFixResult { bool ok; uint32_t ttffMs; bool movement; };   // ttffMs = time to fix, or the timeout
  class ModeController {
   public:
    explicit ModeController(const ModeParams &p = ModeParams());
    void tick(uint32_t nowMs, bool rateValid);   // once per second
    void motion(uint32_t nowMs, uint16_t stdMg); // once per MotionMeter block
    void fix(uint32_t nowMs, const Fix &f);      // every valid fix while GNSS is awake
    Mode mode() const;
    Trigger trigger() const;                     // what entered Paddling; None in Idle
    bool gnssWanted() const;                     // Paddling, or an idle fix in progress
    // True once after each idle fix ends (ok or failed): for the LoRa send and the log.
    bool idleFixEnded(IdleFixResult &r);
    bool anchorSet() const;
    const ModeStats &stats() const;
  };
  ```
- Behaviour (exact): boot = Idle, no anchor, first idle fix due immediately. In Paddling, keep the last 3 fixes; on entering Idle the anchor = median of those 3 if all came within the last `quietMs`, else the anchor is built from the next 3 valid idle fixes (no anchor check until set). An idle fix ends at the first valid fix (counts ok, TTFF = now − start) or at `fixTimeoutMs` (counts failed, interval doubles up to `maxIdleEveryMs`). A valid idle fix farther than `anchorRadiusM` from the anchor → Paddling/Anchor. `motion()` with `stdMg ≥ strongMotionMg`, no idle fix running, and ≥ `movementGapMs` since the last movement fix → start an idle fix now (counts `movementFixes`) and reset the interval to `idleEveryMs`. Distance: equirectangular approximation.

- [ ] **Step 1: Write the failing tests.**
  `motion_meter_test.cpp`: `still_is_zero` (100 × (0,0,1000) → returns true on the 100th call only, `stdMg() == 0`); `sine_200mg` (z = 1000 + 200·sin(2π·2·n/100) → `stdMg()` 141 ± 3).
  `mode_controller_test.cpp`, driving a simulated clock with helpers `run(c, fromMs, toMs, rateValid)` (calls `tick` each 1000 ms) and `fixAt(lat, lon, speed)`:
  - `strokes_enter_paddling_after_10s`: rate valid 9 s → Idle; 10 s → Paddling, `trigger()==Strokes`, `gnssWanted()`.
  - `idle_after_3_quiet_minutes`: Paddling, then rate invalid and fixes at speed 0.2 every s: Idle at exactly +180 s, `anchorSet()` true (median of last 3 fixes).
  - `moving_without_strokes_stays_paddling`: rate invalid but fixes at 1.0 m/s → stays Paddling.
  - `anchor_trips_outside_50m`: anchor at (−12.97, −38.51); idle fix 40 m away → Idle; 60 m away (lat + 0.00054) → Paddling, `trigger()==Anchor`.
  - `idle_fix_every_5_min`: no fixes needed beyond the anchor; `gnssWanted()` turns true at +300 s, +600 s after each ok fix.
  - `backoff_caps_at_60_min`: idle fixes never get a fix → failures at intervals 5, 10, 20, 40, 60, 60 min; `gnssWanted()` never true longer than 60 s at a time; `stats().fixesFailed` counts them.
  - `movement_rate_limited`: `motion(now, 500)` every second for 10 min → `movementFixes == 10` at most, mode stays Idle (fixes returned inside the anchor).
  - `movement_resets_backoff`: after 3 failures, a movement fix that succeeds → next idle fix due 5 min later.
  - `survives_millis_wrap`: run `strokes_enter_paddling_after_10s` and `idle_fix_every_5_min` starting at `0xFFFFFFFF − 5000`.
  - `idle_fix_ended_once`: `idleFixEnded(r)` true exactly once per ended idle fix, with `r.ok`, `r.ttffMs` (= time from start to fix) and `r.movement` correct for an ok fix, a timeout, and a movement fix.
- [ ] **Step 2: Run both, expect compile failures.** (`<unit>` = `motion_meter`, `mode_controller`.)
- [ ] **Step 3: Implement** both classes in their files. Median of 3 = sort 3 values.
- [ ] **Step 4: Run both, expect `ok`.**
- [ ] **Step 5: Commit** `feat(power): mode controller with anchor circle and idle-fix back-off`.

---

### Task 4: Append-only flash record log

**Files:**
- Create: `lib/power/record_log.{h,cpp}`
- Test: `test/host/record_log_test.cpp`

**Interfaces:**
- Produces:
  ```cpp
  class FlashIo {   // implemented on the Tag in Task 7, faked in the test
   public:
    virtual ~FlashIo() = default;
    virtual void read(uint32_t addr, void *dst, uint32_t len) = 0;
    virtual void write(uint32_t addr, const void *src, uint32_t len) = 0;  // NOR: only clears bits
    virtual void erasePage(uint32_t addr) = 0;                            // sets a page to 0xFF
  };
  constexpr uint32_t RECORD_SIZE = 32, FLASH_PAGE = 4096;
  class RecordLog {
   public:
    RecordLog(FlashIo &io, uint32_t start, uint32_t end);
    void begin();                         // scan for the first free slot
    bool append(const uint8_t rec[RECORD_SIZE]);  // false when full
    uint32_t count() const;               // slots used, torn ones included
    bool read(uint32_t i, uint8_t out[RECORD_SIZE]) const;
    bool isTorn(uint32_t i) const;        // type byte 0xFF but slot not all 0xFF
    void clear();                         // erase every page in [start, end)
  };
  ```
- Rules: a slot is free only if all 32 bytes are 0xFF. `append` writes bytes 4–31 first, then bytes 0–3 (so the type byte lands last). `begin` takes the first free slot after the last non-free one.

- [ ] **Step 1: Write the failing tests** with `FakeFlash` (a `std::vector<uint8_t>` filled with 0xFF; `write` asserts it never sets a 0 bit to 1; counts erases):
  - `append_and_read_back`: append 3 records, new `RecordLog` on the same flash + `begin()` → `count()==3`, contents equal.
  - `torn_record_is_skipped`: write only bytes 4–31 of slot 1 (simulated brown-out), `begin()` → `count()==2`, `isTorn(1)`; the next `append` goes to slot 2; no NOR violation.
  - `full_returns_false`: region of 1 page → 128 appends succeed, the 129th returns false.
  - `clear_erases_all_pages`: 3-page region, `clear()` → 3 erases, `count()==0`.
- [ ] **Step 2: Run, expect compile failure.** (`<unit>` = `record_log`.)
- [ ] **Step 3: Implement** in `lib/power/record_log.{h,cpp}`.
- [ ] **Step 4: Run, expect `ok`.**
- [ ] **Step 5: Commit** `feat(power): append-only flash log that survives brown-out`.

---

### Task 5: Log records, window accumulator, CSV

**Files:**
- Create: `lib/power/power_log.{h,cpp}`
- Test: `test/host/power_log_test.cpp`

**Interfaces:**
- Consumes: `Mode`, `Trigger`, `IdleFixResult` (Task 3); `RECORD_SIZE` (Task 4).
- Produces:
  ```cpp
  enum RecordType : uint8_t { REC_WINDOW = 1, REC_BOOT = 2, REC_CLEAR = 3, REC_LOW_BATTERY = 4 };
  #pragma pack(push, 1)
  struct Record { /* fields exactly as in "Log record" above */ };
  #pragma pack(pop)
  static_assert(sizeof(Record) == RECORD_SIZE, "");
  class WindowAccumulator {
   public:
    void second(Mode m, Trigger t, bool gnssOn);  // once per second
    void addStrokes(uint16_t n);
    void addLoraPacket();
    void motion(uint16_t stdMg);
    void idleFix(const IdleFixResult &r);       // counts ok / failed / movement; TTFF mean and max over ok fixes
    // Window ends at 600 s if any paddling second was counted, else at 3600 s.
    bool due() const;
    // Builds the record and starts a new window.
    Record close(uint32_t uptimeS, uint32_t utcS, uint16_t batteryMv);
  };
  Record makeEvent(RecordType t, uint32_t uptimeS, uint32_t utcS, uint16_t batteryMv);
  extern const char CSV_HEADER[];   // exactly the header in "Fixed data"
  // One CSV line (with '\n'); torn = true prints type "torn" and the raw fields.
  size_t formatCsv(const Record &r, bool torn, char *out, size_t n);
  ```

- [ ] **Step 1: Write the failing tests:**
  - `idle_window_is_60_min`: 3599 idle seconds → `!due()`; 3600 → `due()`; `close()` gives `window_s==3600`, `paddle_*_s==0`.
  - `paddling_window_is_10_min`: 10 paddling (Strokes) seconds then idle → `due()` at the 600th second; `paddle_strokes_s==10`.
  - `idle_fix_counts`: `idleFix` {ok, 500 ms, movement}, {ok, 2500 ms, no}, {failed, 60000 ms, no} → `fixes_ok==2`, `fixes_failed==1`, `movement_fixes==1`, `ttff_mean_ds==15`, `ttff_max_ds==25` (failed fixes don't count in TTFF); the next window starts at 0.
  - `window_survives_wrap`: counting is by `second()` calls, not clock; assert window logic has no clock input (compile-level: `due()` takes no time).
  - `csv_line_matches_header`: `formatCsv` of a known record → exactly `window,3600,1795597924,3912,3600,0,0,12,0,12,0,0,12,1.3,2.0,45\n`; field count equals `CSV_HEADER`'s.
- [ ] **Step 2: Run, expect compile failure.** (`<unit>` = `power_log`.)
- [ ] **Step 3: Implement** in `lib/power/power_log.{h,cpp}`.
- [ ] **Step 4: Run, expect `ok`.**
- [ ] **Step 5: Commit** `feat(power): log records, 10/60 min windows and CSV`.

---

### Task 6: LoRa packet + SX1262 driver

**Files:**
- Create: `lib/power/lora_packet.{h,cpp}`, `src/m6_power/radio.h`, `src/m6_power/radio.cpp`
- Test: `test/host/lora_packet_test.cpp`
- Modify: `platformio.ini` (new `[env:m6_power]`, `build_src_filter = +<m6_power/>`, `lib_deps = jgromes/RadioLib@<the exact version Meshtastic pins in platformio.ini @ 6d41e27>`; add `m6_power` to `default_envs`)

**Interfaces:**
- Consumes: `Fix`, `Mode`, `Trigger`.
- Produces:
  ```cpp
  constexpr size_t LORA_PACKET_SIZE = 16;
  void encodePacket(uint8_t out[LORA_PACKET_SIZE], const uint8_t id[6], Mode m, Trigger t,
                    bool fixValid, const Fix &f, float strokeRate, bool rateValid, uint16_t batteryMv);
  // src/m6_power/radio.h
  bool radioBegin();                         // power-enable pin, SX1262 init with "Radio" settings, then sleep
  bool radioSend(const uint8_t *p, size_t n); // blocking transmit, then sleep; true on success
  ```

- [ ] **Step 1: Write the failing test** `lora_packet_test.cpp`: `encodes_layout`: id {0xC5,0x03,…}, Paddling, Strokes, fix lat −12.9731200 lon −38.5166700 speed 2.91, rate 42.4 valid, 3912 mV → bytes `[0]=0x01 [1]=0xC5 [2]=0x03 [3]=0b0111`, lat int32 −129731200, lon −385166700, `[12]=29`, `[13]=42`, mV 3912. `saturates_speed`: speed 40 m/s → 255. `invalid_rate_is_zero`.
- [ ] **Step 2: Run, expect compile failure.** (`<unit>` = `lora_packet`.)
- [ ] **Step 3: Implement** `encodePacket` (round to nearest for lat/lon/speed/rate).
- [ ] **Step 4: Run, expect `ok`.**
- [ ] **Step 5: Implement `radio.{h,cpp}`** with RadioLib `SX1262` + `Module(42, 47, 38, 46)` and the "Radio" settings in Fixed data; `setDio2AsRfSwitch(true)`; `sleep()` after init and after each send.
- [ ] **Step 6: Build check**: a temporary `src/m6_power/main.cpp` that calls `radioBegin()` and sends one packet every 15 s with a fake fix; `pio run -e m6_power` succeeds. Flash; serial prints `# lora sent n=<k>` with `radioSend()==true`. (This file is replaced in Task 7.)
- [ ] **Step 7: Commit** `feat(radio): 16-byte LoRa status packet and SX1262 send`.

---

### Task 7: `m6_power` firmware

**Files:**
- Create: `src/m6_power/gnss.h`, `src/m6_power/gnss.cpp`, `src/m6_power/flash_io_nrf.h`
- Replace: `src/m6_power/main.cpp` (start from a copy of `src/m5_acf/main.cpp`)
- Modify: `lib/dfu_escape/dfu_escape.h` (line buffer 16; optional handler for other lines)

**Interfaces:**
- Consumes: everything above; the standby bytes / wake method / decision from `docs/hardware.md` (Task 2).
- Produces:
  ```cpp
  // gnss.h
  constexpr bool GNSS_STANDBY = /* true if Task 2 chose B */;
  void gnssBegin();              // rail on/off per mode, Serial1 9600
  void gnssWake();
  void gnssSleep();              // standby command (B) or rail off + Serial1.end() (A)
  bool gnssPoll(Fix &out);       // drains Serial1 into NmeaParser; true on a new valid fix
  // flash_io_nrf.h
  class NrfFlashIo : public FlashIo { /* flash_nrf5x_read / _write / _erase, _flush after write and erase */ };
  // dfu_escape.h
  inline void setSerialCommandHandler(void (*h)(const char *line)); // lines other than "dfu"
  ```
  Existing firmwares keep calling `dfuEscapePoll()` unchanged.

- [ ] **Step 1: dfu_escape hook.** Buffer 16; lines other than `dfu` go to the handler if set. Build all envs: `pio run` → every env succeeds.
- [ ] **Step 2: gnss + flash I/O** as above (`flash/flash_nrf5x.h` from the core's InternalFileSystem library).
- [ ] **Step 3: main loop** from `m5_acf` plus:
  - every FIFO sample → `MotionMeter`; each block → `ctrl.motion()`, `acc.motion()`
  - every 1 s: `ctrl.tick(now, acf.valid())`, `acc.second(...)`; GNSS awake iff `ctrl.gnssWanted()`; `gnssPoll` → `ctrl.fix()`, keep last fix and UTC (UTC known = last fix's `utc_s` + seconds since)
  - `ctrl.idleFixEnded(r)` → `acc.idleFix(r)` and one LoRa packet; Paddling: one LoRa packet every 15 s; `acc.addLoraPacket()` per packet
  - BLE advertising interval switches with mode (Global Constraints); LED rules
  - FIFO poll interval: 50 ms Paddling, 250 ms Idle
  - battery every 60 s (read when the radio is idle); 3 consecutive readings < 3400 → `REC_LOW_BATTERY`, stop logging; < 3300 → `systemOff(PIN_BUTTON1, LOW)`
  - log: `REC_BOOT` at boot; `acc.due()` → append `acc.close(...)`
  - commands: `dump` prints `CSV_HEADER` then every record (`isTorn` → torn); `clear` → `log.clear()`, append `REC_CLEAR`, print `# cleared`
  - Nordic UART header gains: `# m6 status run_s=<since boot> mv=<> mode=<idle|paddling> strokes=<> paddle_strokes_s=<> paddle_anchor_s=<> fixes_ok=<> fixes_failed=<>` (totals since boot)
- [ ] **Step 4: Build and check the image end**: `pio run -e m6_power`; the reported flash use must put the image end below `0xD0000` (app starts at `0x26000`, so < 696 KB). Record the size in the commit message.
- [ ] **Step 5: On-device checks (Eduardo + implementer), each with its expected output in USB serial:**
  1. Boot by a window → idle fix within 60 s, `dump` shows `boot`.
  2. Shake rhythmically ~1 Hz for 15 s → `paddling` (strokes); CS300 shows cadence; stop 3 min → idle.
  3. `clear`, wait 61 min idle → `dump` has one `window` row with `window_s=3600`, `fixes_ok≈12`.
  4. Phone (Bluefruit / recorder) connects in idle → status line arrives.
  5. Reflash `m5_acf` afterwards still works (dfu path intact).
- [ ] **Step 6: Commit** `feat(m6): power-managed firmware with flash log and LoRa`.

---

### Task 8: R reader and power fit

**Files:**
- Create: `analysis/read_power_log.R`, `test/r/test_read_power_log.R`, `test/r/fixtures/power_log_sample.csv`

**Interfaces:**
- Consumes: the dump CSV (header in Fixed data; lines starting with `#` ignored).
- Produces:
  ```r
  read_power_log(path)  # tibble, one row per record; adds `time` (POSIXct, America/Bahia) and `segment` (boot count)
  power_fit(log)        # tibble: term (idle, paddling), ma — mean current by mode
  ```
  `time`: per segment, offset = `utc_s - uptime_s` from the first row with `utc_s > 0`; rows before it get `uptime_s + offset`. Battery % from mV with the firmware's OCV table (`4160, 4020, …, 2990` → 100 … 0 %). `power_fit`: `lm(d_mah ~ 0 + idle_h + paddle_h)` over window rows, where `d_mah = -diff(pct) * 10` (1000 mAh), `paddle_h = (paddle_strokes_s + paddle_anchor_s)/3600`, `idle_h = window_s/3600 - paddle_h`; coefficients are mA.

- [ ] **Step 1: Write the fixture** (two segments, a `clear`, 6 windows, one `torn`, one `low_battery`) and `test/r/test_read_power_log.R` asserting: 9 non-torn rows (torn rows dropped with a message), `segment` 1 then 2, times increase within each segment, first-segment time equals the fixture's UTC − 3 h, `power_fit` returns 2 rows with finite positive `ma` (fixture made with idle 0.3 mA, paddling 30 mA → estimates within 20 %).
- [ ] **Step 2: Run** `Rscript test/r/test_read_power_log.R` → error (function missing).
- [ ] **Step 3: Implement** `analysis/read_power_log.R` (readr + dplyr, `|>`).
- [ ] **Step 4: Run** → no error.
- [ ] **Step 5: Commit** `feat(analysis): read_power_log() and power_fit()`.

---

### Task 9: The two runs (Eduardo) + devlog

**Files:**
- Modify: `docs/devlog.md` (milestone 6 row → `m6_power`, results section)
- Create: `experiments/power_run1_<date>.csv`, `experiments/power_run2_<date>.csv`

- [ ] **Step 1: Run 1 (idle).** Charge full, flash `m6_power`, `clear`, by a window. Expected idle draw is very low (~0.2–0.4 mA if standby works), so a run to empty could take months: stop after 7 days, `dump`, and extrapolate with `power_fit`. If Task 2 chose A, run to empty.
- [ ] **Step 2: ANATEL check** of the 902–907.5 MHz limits before the Tag goes on the water; lower `22 dBm` in `radio.cpp` if needed and note it.
- [ ] **Step 3: Run 2 (real use).** Charge full, `clear`, Tag in a small sealed IP67 case zip-tied to the front iako of the club OC6 (~0.5 m off the hull). Note class/training times. After the first 1–2 days of sessions, connect from the phone: if `strokes` stays near 0 while sessions happened, move the Tag into the hull and note the time. Run until the log stops (`low_battery`), then `dump`.
- [ ] **Step 4: Analyse** with `read_power_log()` / `power_fit()`; compare paddling periods with the club's schedule; fix-time distribution.
- [ ] **Step 5: Devlog**: results, which thresholds changed, and the box decision (type a / b). Commit `docs: M6 battery runs and box decision`.
