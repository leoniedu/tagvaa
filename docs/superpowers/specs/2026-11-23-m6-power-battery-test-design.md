# M6 power management + Tag battery test — design

Status: approved 2026-11-23.

## Why

The club wants a box on each canoe that sends position and stroke rate to
shore over LoRa (see "Context: the LoRa box" below). Whether that box needs
solar, an extra battery, or nothing but the Tag depends on how long the Tag's
own 1000 mAh battery lasts with GPS, LoRa and the accelerometer all working
but managed for power. Today every figure is an estimate (~30 mA with GNSS
always on, ~0.5 Wh/day managed). This project replaces the estimates with
measurements before any box parts are bought.

**Firmware path (Eduardo, 2026-11-23):** our own transmit-only LoRa firmware,
not a Meshtastic module. Meshtastic's draw was its apps; its always-listening
radio (~5 mA floor, estimate) would roughly halve battery life and force solar
on every boat. The app need moves to the club service (live map on the web).

The largest unknown is whether the AT6558R GNSS can sleep between fixes and
get a fix again within seconds. That is tested first, on its own.

## Goals

1. **GNSS sleep test (`t_gnss`)**: find out whether the AT6558R on the Tag can
   be put into standby by command and woken again, and how long a fix takes
   after 5, 15 and 60 minutes asleep, compared with powering the rail off.
2. **M6 firmware (`m6_power`)**: two modes, paddling and idle, switched by
   the Tag itself, with GNSS, LoRa, Bluetooth and LEDs managed for power, and
   a log in the Tag's flash.
3. **Two battery runs** from full to empty:
   - Run 1, idle: the Tag lying still by a window.
   - Run 2, real use: the Tag on a club OC6 that stays on its mooring between
     classes and training (about 2 h a day, up to 4 h).
4. Numbers to decide the box: hours to empty per run, energy split between
   paddling and idle, real GNSS fix times, and whether paddling detection
   matches the club's real sessions.

## Non-goals

- The shore receiver, the club service, time slots between boats.
- The box itself, solar, wireless charging, the iako clamp (except a simple
  sealed case for run 2).
- Changes to the iOS recorder app.
- Sending real data that anyone depends on: LoRa packets in this project
  exist to cost energy realistically.

## Anti-goals

- Losing the log: a run that dies with nothing readable afterwards.
- Breaking the CS300 cadence during classes: while paddling, the Tag behaves
  as `m5_acf` does today.
- Draining the battery in a way that hides the result (e.g. GNSS stuck on
  because "movement" fires all the time on a moored boat in chop).

## Constraints and facts

- Hardware: WisMesh Tag (RAK4630: nRF52840 + SX1262), LIS2DH at 0x19,
  AT6558R GNSS on UART1 (9600 baud) behind `PIN_3V3_EN`; the accelerometer is
  not on that rail (`t_rail`, 2026-11-17).
- AT6558 datasheet: tracking < 23 mA, standby < 10 µA (at 3.3 V), hot-start
  fix ≤ 1 s, cold-start fix ≤ 32 s. Its "Low Power Setting" section has the
  standby command and wake method; not yet read for this board.
- Latest stroke firmware is `m5_acf`: `AcfTracker` gives a continuous rate
  and blanks when there is no steady rhythm (outside 30–110/min).
- Battery voltage: `batteryMillivolts()` in `lib/battery`.
- No USB power meter, and none will be bought: currents come from the
  battery runs only.
- Radio: 915–928 MHz in Brazil; ANATEL power and channel rules not checked.

## Approaches considered

For switching GNSS off while idle:

- **A. Cut the rail** (`PIN_3V3_EN` LOW). Known to work. Every idle fix is a
  cold start (up to ~32 s or more at ~23 mA).
- **B. Standby by command**, rail stays on. Fixes in ~1–5 s, standby < 10 µA,
  if this module supports it and can be woken.
- **C. A first, B later.**

**Chosen: B first** (Eduardo's call): it is the largest unknown and decides
the shape of M6. `t_gnss` answers it before any M6 code. If B fails, M6 uses A.

## Design

### Step 1 — `t_gnss` (bench test)

A test firmware like `t_rail`, run by a window or outdoors, printing to USB
serial:

1. Rail on; time to first valid fix (RMC status `A`), satellites, HDOP.
2. Keep tracking 2 min (so ephemeris is complete).
3. Put the GNSS into standby by the datasheet's command; confirm NMEA stops.
4. After 5 min, wake it by the datasheet's method; time to valid fix.
   Repeat for 15 and 60 min.
5. For comparison: rail off for 5 min, rail on; time to valid fix.

Result goes in `docs/hardware.md` like the `t_rail` result. Decision rule:
if fixes after 5 and 15 min standby take ≤ 5 s, M6 uses standby (B);
otherwise M6 uses the rail (A). Standby current is not measured (no meter);
the datasheet's < 10 µA is assumed and checked indirectly by run 1.

### Step 2 — `m6_power` firmware

Built from `m5_acf`. New PlatformIO env `m6_power`.

**Modes**

| | Paddling | Idle |
|---|---|---|
| Enters when | the ACF tracker reports a rate for 10 s; **or** a fix is outside the anchor circle (below) | no rate for 3 min and speed < 0.5 m/s for 3 min |
| Accelerometer | 100 Hz, stroke detection | 100 Hz, stroke detection (same code) |
| GNSS | on, 1 Hz | standby (or rail off); one fix every 5 min |
| Bluetooth | as `m5_acf`: CSC for the CS300 + Nordic UART, fast advertising | slow advertising (~1.3 s) so a phone can see it and read battery %; connections allowed |
| LoRa | one dummy packet every 15 s | one dummy packet after each idle fix |
| LEDs | brief green on each stroke, as today | brief green blink every 30 s |

Paddling is detected from the stroke rhythm within ~10 s, so a session
never waits for the next 5-minute fix.

**Anchor circle.** On entering idle, the reference position is the median of
the first 3 valid idle fixes; radius 50 m (larger than a boat swinging on its
mooring line plus GNSS jitter). Any later fix outside the circle switches to
paddling mode (GNSS on, packets every 15 s); the next idle sets a new
reference. This catches a boat towed, carried away, or drifting loose
however slowly, since drift accumulates against a fixed point. No speed
threshold.

**Strong movement** (accelerometer activity above a threshold: the boat
carried, launched, boarded) takes an idle fix right away and resets the
back-off below, so GNSS is ready when the strokes start, even after hours
under cover. At most one movement fix per minute. It does not by itself
keep GNSS on, so chop at the mooring costs at most one short fix a minute;
the log records how often it fires, to tune the threshold.

**Idle fixes.** Wake GNSS, wait for a valid fix with a 60 s timeout, then
standby. After a failed fix the wait doubles (5, 10, 20, 40, 60 min, max
60); a valid fix resets it to 5 min. This keeps a Tag indoors or in a shed
from burning the battery.

**LoRa dummy packet.** SX1262 via a library (RadioLib is the usual choice
for RAK4631). 16 bytes, SF9, BW 125 kHz, at the power Meshtastic uses for
this board in Brazil, after checking ANATEL. Content is real (Tag id, mode,
battery mV, last position) so a receiver could log it later, but nothing
depends on it. Radio sleeps between packets.

**Log in flash.** One fixed-size record per window; window = 10 min if any
paddling happened in it, otherwise 60 min. Each record:

- time (UTC from GNSS once known; uptime before that, flagged)
- battery mV at the end of the window
- seconds in paddling mode (split by trigger: strokes or anchor circle),
  seconds GNSS on
- idle fixes OK / failed, mean and max time to fix
- strokes counted, LoRa packets sent
- a crude accelerometer activity figure (to learn mooring motion)

Must hold at least 30 days of run 2. Also logged: idle fixes started by
strong movement. Plus event records for "log cleared",
"boot", and "low battery". Below 3.40 V: write a final record and stop
writing (so flash writes never happen during brown-out); below 3.30 V: deep
sleep.

**Serial commands** (USB): `dump` (CSV of all records), `clear` (start a
new run), plus the existing `dfu`. On Nordic UART subscribe, the header
adds a status line: run time, battery mV, strokes, paddling seconds by
trigger, fixes OK / failed.

### Step 3 — the runs

For each run: charge until the charger LED says full, flash `m6_power`,
`clear`, note the start time, leave it until it stops, plug into USB, `dump`.

- **Run 1, idle**: lying still by a window (sky view for idle fixes).
- **Run 2, real use**: in a small sealed case (off-the-shelf IP67 case;
  the Tag is only splash-proof and its magnetic contacts must stay dry),
  zip-tied to the front iako of a club OC6, about 0.5 m off the hull. The
  club's class/training times are noted to check paddling detection.
  One Tag only. After the first day or two of sessions, connect from the
  phone (Nordic UART): the header shows a status line (strokes counted,
  paddling time by trigger, battery). If strokes stay near zero while
  sessions happened, the Tag moves into the hull (note the time) and the run
  continues.

### Analysis

An R reader for the dump (next to `analysis/read_accel.R`) and a short
report: hours to 3.40 V, mean current per run, a fit of battery use against
paddling time and GNSS-on time, fix-time distribution, detected paddling vs.
the club's schedule. Results and the box decision go in `docs/devlog.md`.

## Left to the builder

- Exact standby/wake commands and the wake method (from the AT6558 datasheet
  and the `t_gnss` result).
- LoRa library and radio parameters within the above; how the radio is put
  to sleep.
- Flash layout (Adafruit InternalFS vs. raw pages) as long as 30 days fit and
  a brown-out can't corrupt older records.
- How the main loop sleeps (FIFO read interval in idle, etc.), as long as
  stroke detection still works.
- Thresholds (10 s, 3 min, 50 m anchor radius, 0.5 m/s) are starting values; change them if
  run data says so, and say so in the devlog.

## Context: the LoRa box (parked until the runs report)

Agreed so far, recorded so it isn't lost:

- Two modes as above; idle position every 5 min; paddling sends position,
  speed, heading, stroke rate, battery and mode every 15 s.
- Receiver at the top of the elevator at Yacht Clube da Bahia (outdoor
  antenna, LoRa board, always-on computer); expected 5–10 km over open water;
  the Farol da Barra headland shadows the Atlantic side.
- Shared channel with time slots from GPS time: 15 s cycle, 250 ms slots
  (~60 boats); slots assigned by the club and stored in each Tag; fallback
  derived from the factory id and changed every cycle.
- Two box types: (a) no solar, battery only (OC1, V1; maybe just the Tag);
  (b) solar panel ~2× the Tag's area, no extra battery (OC6 on moorings).
- Charging in place through the lid with a magnetic Qi power bank; the coil
  beside the Tag, never over it. White lid, no window.
- Mounting: clamp on the front iako ~0.5 m off the hull, for all boats; box
  slides on a dovetail rail and is pinned and leashed. In a capsize on its
  side, a box there is ~0.7 m above water (estimate).
- Sketches: https://claude.ai/artifact/QZpzD5HUJqBUgFRB3yACGF
