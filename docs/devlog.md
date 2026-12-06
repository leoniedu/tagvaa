# Development log

Milestone by milestone: what was built, how it was verified, and what went
wrong along the way. Hardware notes and the rail test are in
[hardware.md](hardware.md); the logger and analysis scripts in
[analysis.md](analysis.md).

## Milestones

| # | Env / UF2 | What it does | Status |
|---|---|---|---|
| 1 | `m1_hello` | USB serial + LED blink | ✅ verified 2026-11-17 (serial, both LEDs, button, `dfu` escape) |
| 2 | `m2_accel` | I2C scan, LIS2DH WHO_AM_I, x/y/z at 10 Hz | ✅ verified 2026-11-17 (0x19, 0x33, \|a\| ≈ 0.99 g at rest) |
| 3 | `m3_csc` | BLE CSC sensor, fixed 60 rpm (go/no-go) | ✅ **GO** 2026-11-17: CS300 shows 60 rpm |
| 4 | `m4_logger` | 100 Hz accel over BLE UART (FIFO) + battery lines + R script | ✅ 2026-11-17: Mac and iPhone (Bluefruit Connect), 0 lost, ~100.6 Hz; boat session pending |
| 5 | `m5_stroke` | On-device stroke detector → CSC cadence, GNSS off | replay-tested; bench ✅; **CS300 shows cadence** ✅ 2026-11-19; smoothing added; water pending |
| 5b | `m5_acf` | Same, but the rate comes from a running-autocorrelation tracker; blanks outside 24–110/min (was 30) | flashed 2026-11-19; bench: firmware == Mac replay; real session pending |
| 6 | `m6_power` | Power management: paddling/idle modes, GNSS managed, flash log, 16-byte LoRa packet every 15 s while paddling; keeps `m5_acf` cadence | ✅ on device 2026-12-04/05 ([below](#6--power-management-m6_poweruf2)); battery runs pending |
| 7 | `m7_track` | Team sessions: a claimed Tag records each outing by itself (1 Hz track + strokes), sealed with the team key in flash; a team phone syncs it over Bluetooth ([below](#7--team-sessions-track-m7_trackuf2), [protocol](tag_protocol.md)); keeps the `m6_power` cadence and modes, LoRa off | built and host-tested 2026-12-06; bench and water pending |
| — | — | Pilot uplink: packet v2 (sequence, encryption), channel hopping (ANATEL, [below](#anatel-the-lora-uplink-must-hop)), `m7_base` receiver on a second Tag, range check | ⏸ paused 2026-12-05 until the Tag is homologated ([below](#paused-2026-12-05-no-homologated-tag)) |
| — | `service/` | Na Esteira club service on a Raspberry Pi: fleet map, outing history ([below](#possible-future-a-private-club-tracking-service), [deck](proposta-ycb/README.md)) | ⏸ paused 2026-12-05, as M7 |
| — | `docs/junction_box.md` | Sidequest: solar + battery junction box | paper design |
| — | — | Idea: stroke rate as a Meshtastic module ([below](#possible-future-a-meshtastic-module)) | dropped 2026-11-23: own LoRa firmware instead |
| T | `t_rail` | Test: what is on the switched 3.3 V rail | ✅ run 2026-11-17: GNSS on the rail, accelerometer not |
| T | `t_gnss` | Test: AT6558R standby by command vs rail off, fix times | ✅ run 2026-12-04: `$PCAS12` ignored → rail off (A); 45 s fix after 5 min off, by a window |

### 5 — Stroke detector + cadence (`m5_stroke.uf2`)

- `lib/stroke/stroke_detector.{h,cpp}`: causal port of `analysis/stroke_rate.R`
  (gravity EMA → horizontal part → surge axis tracked by EMA covariance +
  power iteration → 0.5–2 Hz band-pass → adaptive-threshold peaks with a
  minimum gap of ≥ 0.6 s and ≥ 60 % of the recent median interval, capped
  at 1 s; a peak past 0.6 s that is at least 80 % of the recent typical
  peak still counts, so sudden speed-ups don't lock at half rate). Plain
  C++, no Arduino.
- Replay on the Mac (`test/host/stroke_replay.cpp`) of the 45-min OC6
  session: **1833 strokes vs 1828 in R**, 94 % within 0.3 s of an R stroke.
- **Half-rate lock (2026-11-19):** on the CS300 the rate could not get past
  ~50/min when speeding up. After a slower stretch the adaptive minimum gap
  (60 % of the recent interval) rejected every other faster stroke, so the
  detector saw half the real rate and the gap never shrank. Fix: a peak
  past the fixed 0.6 s gap counts if it is ≥ 80 % of the recent median peak
  (split peaks at side switches are weaker). Simulated steps 40, 80, 45, 65,
  90, 40/min: detected 41, 81, 45, 64, 90, 40 (before: 37, 32, 45, 64, 90,
  38). Threshold 0.8 chosen from 0.6–0.9: fewest extra strokes on the water
  session while all steps stay correct. Without the 1 s cap, a few
  early misses inflated the gap and locked it at every other stroke (375
  strokes); the surge axis also settles faster now (running mean until the
  20 s EMA takes over).

  ```sh
  c++ -std=c++17 -O2 -I lib/stroke lib/stroke/stroke_detector.cpp test/host/stroke_replay.cpp -o .pio/stroke_replay
  .pio/stroke_replay < data/<session>_window.csv     # lines seq,t_ms,x_mg,y_mg,z_mg
  ```
- Firmware: each confirmed stroke = one crank revolution (event time = the
  stroke's peak, 1/1024 s); CSC Measurement notified every second, so the
  head unit shows strokes/min and drops to 0 when paddling stops. A stroke
  is confirmed ~0.6–0.9 s after its peak.
- Advertises as **tagvaa** (CSC service + appearance; Nordic UART in
  the scan response); two connections (head unit + phone). The UART carries
  the raw 100 Hz stream as in M4 plus `# stroke n=… seq=… t_ms=…` and
  `# battery` lines, so a phone can record for validation while the CS300
  shows cadence.
- GNSS rail off, blue LED off, green blinks 30 ms per stroke and every
  5 s (heartbeat); battery service reports a real percentage (Meshtastic's
  OCV table).
- **CS300 link fix (2026-11-19):** the first M5 build requested 2M PHY,
  data length and MTU 247 on every connection (as M4 does for phones); the
  CS300 then dropped the link after exactly 30 s (an unanswered GATT
  procedure times out), over and over. Without those requests (as in M3)
  it stays connected (`CS300-xxxxxxx` in the log). Phones still negotiate a
  large MTU themselves. Some connection attempts still fail at first
  (reason 0x3E) before one sticks.
- **Smoothing (2026-11-19):** the head unit shows 60 / (time between the
  last two strokes), so it jumped with every stroke (water session:
  41.9 ± 6.5/min, 24–90). The stroke count stays exact; the reported stroke
  times are spaced at the mean of the last 4 intervals without the
  shortest and longest, pulled 5 % per stroke toward real time, restarting
  after a pause (> 2.5 s). Replayed on the water session: 41.2 ± 3.6/min
  (29–58). A 40 → 55/min change shows within 4 strokes. (8 intervals gave
  ± 2.8 but took 7 strokes and felt too slow on the CS300.)

### 5b — Autocorrelation tracker (`m5_acf.uf2`)

Replaces the peak accept/reject logic of M5 (which `m5_stroke` keeps as the fallback)
with a continuous period estimate, after the Mac lab in `experiments/` showed it is far
steadier. `lib/stroke/acf_tracker.{h,cpp}` (plain float C++, ~2k multiply-adds/s) takes
the band-passed surge from `StrokeDetector`, keeps a recursive autocorrelation, picks the
period every 0.2 s (octave check, parabola, median + EMA) and blanks rhythms outside
30–110 strokes/min. Strokes sent to the head unit are the integer crossings of the
integrated phase of that rate, so they are evenly spaced; the stroke *count* is only
meaningful as a cadence.

- Real OC6 session (45 min, Mac lab): jitter 1.3 vs 3.5 strokes/min for the peak
  logic, 0.7 % vs 9.2 % of seconds off by more than 15 %. Settings tuned on separate
  train / validation / fresh synthetic sets and two halves of the real session
  (`experiments/tune.R`); out-of-range blanking 92–100 % for 115–150/min and 25–28/min,
  96–100 % correct for 32–108/min (`experiments/range_eval.R`, synthetic).
- Known limits: starts ~10 s after paddling begins, keeps a stale rhythm 4–5 s after a
  stop, slow to follow a doubling of the rate (7 s); cannot tell wave rhythm inside the
  range from paddling; rates around 15–20/min are not reliably caught.
- **Second water session (OC6, 2026-11-21, CS300 FIT vs watch; no raw Tag data).** 12 s
  windows while paddling steadily: bias −0.05, MAE 2.35 spm, 76 % within ±3. But after
  every stop the CS300 kept the old rate 15–25 s (hull motion after a stop stayed above
  `gate`, and the decaying correlation memory kept the rhythm), and slow paddling at
  31–34/min dropped out when estimates dipped under the 30/min floor.
- **Fix (2026-11-21):** stop relative to the paddler's own level: when the 1 s rms stays
  below 0.45 × the paddling rms (8 s level) for 1.6 s, the rhythm is dropped and the
  correlation memory cleared; a restart then needs 0.5 × that level (fading over 20 s).
  Floor lowered to 24/min. Checked with `experiments/gen_field.py` (stops in seas of
  10–55 mg rms, swell at 45/min, slow 20–34/min, sprint, easing off) scored by
  `experiments/field_eval.R` (replay of the firmware classes, old vs new settings):
  stop → blank 19 → 4–8 s where the sea after a stop is < ~0.45 × paddling, no change in
  rougher sea (17–19 s); 25/min shown 0 → 86 %, 28/min 4 → 98 %; glitches +1–3 points in
  rough sea; no blanks when the stroke amplitude halves. Real 45 min of 2026-11-18:
  identical to before (0 extra blank seconds; 1.6 s confirmation chosen because 0.6 s
  blanked a 6 s stretch of light strokes there). Rest shown in the simulated sea stays
  high: the simulated sea is more rhythmic than the water (the CS300 stayed at 0 during
  the real rests once blank).
- Bench after the fix (2026-11-21, hand sliding to a click track, USB serial;
  `experiments/bench/{protocol,capture}.pl`, compared with `experiments/bench/compare.R`;
  data `data/bench_m5acf_v2_*`): device == replay (0.3 spm). 45/min steady 44–45; clean
  stop blank in 2 s (old 3 s); 26/min shown 25–26 for the whole minute (old: blank);
  32/min 31–32. Stop followed by hand wobbling blanked in 3 s (old kept 45 for 6 s), but
  the wobble itself (~100/min) was then tracked by both: the bench cannot imitate sea
  motion.
- Replay on the Mac (same classes as the firmware, float):
  `c++ -std=c++17 -O2 -I lib/stroke lib/stroke/stroke_detector.cpp lib/stroke/acf_tracker.cpp test/host/acf_replay.cpp -o .pio/acf_replay`
  then `.pio/acf_replay [key=value ...] < data/session_window.csv` (args override `AcfParams`). Against the double-precision lab it
  agrees to 0.7 strokes/min on the real session (two seconds at a rate jump differ by
  more) and within one event in the count.
- Bench on the Tag (hand sliding, 3 min): device and Mac replay of the recorded raw
  stream agree (validity identical in 185 readouts, median difference 0.1 strokes/min).
  Moving at ~157/min (spectrum of the raw surge) was blanked after ~6 s of showing a wrong
  60. Hand sliding has strong harmonics, so its true cycle rate is ambiguous (at 145-160 s
  both tracker and peak logic said 48/min, the spectrum's strongest line was ~100/min):
  accuracy needs real paddling with counted strokes.
- UART log lines for checking a session: `# rate t_ms=… acf=… valid=… revs=…` once a
  second (what the tracker believes), `# acf n=… t_ms=…` per stroke sent to the head
  unit, `# stroke …` for the old peak logic (logged only), `# battery …`.

### 6 — Power management (`m6_power.uf2`)

- Built from `m5_acf`. Two modes, chosen on the Tag: **paddling** (GNSS on,
  LoRa status packet every 15 s, CSC cadence as in `m5_acf`) and **idle**
  (GNSS off between fixes, one LoRa packet per idle fix, slow advertising).
  A 32-byte record per 10 min (paddling) or 60 min (idle) window in raw
  flash; USB `dump` / `clear`. Logic in `lib/power` (host-tested).
- GNSS sleep: `$PCAS12` standby is ignored by this AT6558R, so idle fixes
  cut the rail (`t_gnss`, [hardware.md](hardware.md#gnss-standby-test-t_gnssuf2)).
- **First flash (2026-12-04), by a window:** boot fix in 13 s, `dump` OK; a
  1 Hz shake entered paddling by strokes (60.6/min) and the COOSPO CS300
  showed cadence; LoRa every 15 s (`ok=1`); back to idle after the shake;
  the BLE status line arrives; reflashing over the `dfu` command works.
- **False paddling by a window.** Lying still, idle fixes tripped the 50 m
  anchor circle: 22 % of an overnight run in paddling (GNSS on, a packet
  every 15 s), 35 % after a first fix that only gated on satellites. The
  anchor was also taken from 3 consecutive 1 Hz fixes, whose errors are
  the same. Logged per fix (`# idle_fix`): window fixes have 4–6
  satellites and land up to **81 m** from the anchor. Fix: only fixes with
  ≥ 6 satellites and HDOP ≤ 2 set or trip the anchor or count as moving,
  and the radius is **200 m**. 7.5 h by the window: no false paddling.
  Captures: `experiments/m6_*_2026-12-0[45].txt`.
- **Battery while still (estimate, no meter):** base ~0.1–0.3 mA (CPU
  asleep between 250 ms FIFO reads, slow advertising, LIS2DH at 100 Hz);
  idle GNSS fixes dominated at ~2 mA (~25 mA for ~25 s every 5 min); LoRa
  ~0.07 mA. Now one fix every 15 min, and a poor fix backs off like a
  failure (15, 30, 60 min): no good fix means not in open water. Expected
  ~0.4 mA under a roof, ~0.9 mA on a mooring with good sky. Run 1 measures it.
- **Bugs found on the device:**
  - BLE: a single notify is cut at the characteristic's 247 bytes, which
    truncated the status header and the idle raw samples (25 per 250 ms
    read). Text now goes out in pieces of ≤ 240 bytes; 0 gaps in 12 s.
  - USB: `Serial.write` loops while a host holds the port open without
    reading, which froze the Tag (no BLE, `dfu` ignored; recovered by a
    double reset). Periodic lines are now dropped when the buffer is full,
    and a software timer restarts the Tag if `loop()` stalls for 30 s.
    Holding the port unread for 60 s no longer stops it.
  - Open: an accelerometer FIFO overrun when an idle fix ends (rail off +
    LoRa send); harmless in idle. GNSS speed reads up to 1.65 m/s while
    still, even with 6 satellites, so the 0.5 m/s "still moving" rule can
    keep paddling going after a session.

### 7 — Team sessions track (`m7_track.uf2`)

- Built from `m6_power` for the [team sessions design](superpowers/specs/2026-12-06-team-sessions-design.md):
  the Tag records alone and any team iPhone syncs it later. Protocol, flash
  layout and keys: [tag_protocol.md](tag_protocol.md). Logic in `lib/track`
  and `lib/tagcrypto` (Monocypher 4.0.2: ChaCha20-Poly1305, HKDF-SHA512,
  X25519), host-tested; the firmware glue is `src/m7_track`.
- **Outings.** Paddling mode on a claimed Tag, on battery, at or above
  3.40 V. One record a second (position, speed, course, fix quality, rate,
  the time of each stroke), ~7–9 bytes as deltas, so a 512-byte block holds
  about a minute; 1000 blocks (~16 h of paddling) in a flash ring (oldest
  overwritten first; an unconfirmed outing lost that way is counted). Ends after 3 quiet minutes, on USB
  power, low battery, or a key change. A car or trailer trip (≥ 420 m a
  minute without strokes) keeps one point every 30 s.
- **Paddling now ends by displacement**: moving means ≥ 30 m over 60 s,
  not GPS speed, which read up to 1.65 m/s while still (M6).
- **Sync never blocks the loop** (`lib/track/sync_port`, host-tested):
  responses go to the SoftDevice without waiting for the phone's
  confirmation (Bluefruit's `indicate()` waits forever and hangs if the
  phone drops), a READ goes out in slices of 8 frames or 20 ms per
  `loop()` pass, and claim and release erases feed the loop guard. One
  phone syncs at a time (others get BUSY for 15 s), and a link idle for
  30 s is dropped unless it carries the cadence or the text stream, so
  phones cannot keep the CS300 out.
- **Safety on the water:** the 5 s button press enters the bootloader only
  with USB connected; positions never go out on the Nordic UART stream.
- **Verified 2026-12-06 (no Tag in hand):** `m7_track` builds (RAM 46.9 KB,
  image ends at 0x5BC98, below the key store at 0x6C000; the build now
  fails if it reaches it); 15 host tests pass; `scripts/tag_sync.py` passes
  the CryptoKit vectors and runs claim → pull → confirm → re-key → release
  against the firmware's sync port and engine in `test/host/tag_sim.cpp`, at MTU 247
  and 185.
- **Changed on the way:** iPhones often use ATT MTU 185, so Data frames
  are now `[chunk][offset][bytes]` as large as the link allows, and LIST
  pages shrink to fit (the plan had fixed 241-byte frames).
- **Bench pending (needs the Tag):** flash; nRF Connect shows the sync
  service in the advertising packet; CS300 cadence as in M6; button with
  and without USB; an unclaimed Tag records nothing; then the
  `tag_sync.py` round: claim (time it), a 5-minute 1 Hz shake by a window,
  list, pull (~300 rows, rate ~60, one stroke a row), confirm, re-key,
  release. Also: a sync while shaking (no `# FIFO overrun`), a phone
  walked out of range mid-sync, two phones at once, a page erase with
  the CS300 and a phone connected, and the loop task's stack high-water
  mark.

### 1 — Hello world (`m1_hello.uf2`)

Expect `tagvaa: hello from the WisMesh Tag`, then `tick N  uptime … ms`
once per second; green and blue LEDs alternate every second.
Confirms toolchain, UF2 layout, USB serial and LED pins.

### 2 — Accelerometer (`m2_accel.uf2`)

Expect an I2C scan listing `0x18` or `0x19` (maybe other devices), then
`LIS2DH at 0x1?, WHO_AM_I = 0x33`, then `x_mg,y_mg,z_mg` lines at 10 Hz.
Lying flat and still: one axis ≈ ±1000 mg, the others ≈ 0. Rotate the Tag:
the ~1000 mg moves to another axis. Green LED toggles per sample; fast
blinking + "NOT found" means the accelerometer wasn't detected — send me the
scan output.

Settings: ±4 g, high-resolution 12-bit (2 mg/digit), block data update.

### 3 — BLE cadence sensor, fixed 60 rpm (`m3_csc.uf2`)

- Advertises as **tagvaa honu_A** (name from the factory address since
  2026-11-23, see `lib/tag_name`), appearance 0x0483 (cadence sensor),
  service 0x1816.
- CSC Measurement 0x2A5B (notify): `02 RR RR TT TT` — flags 0x02, uint16
  crank revolutions, uint16 last event time (1/1024 s), little-endian.
  +1 rev and +1024 time units every second.
- CSC Feature 0x2A5C (read): `02 00`. Sensor Location 0x2A5D (read): `00`.
- Also Device Information and Battery (fixed 100 %) services.
- Blue LED blinks while advertising, solid when connected; green flashes
  once per "revolution". Serial prints `revs N  event_time T`.

Mac check (Python `bleak` in `.venv`): `.venv/bin/python scripts/csc_check.py`
scans, reads CSC Feature and decodes 5 notifications into rpm.

Test with nRF Connect (iPhone): scan → tagvaa shows the CSC service
in the advertisement → connect → Cycling Speed and Cadence → enable
notifications on CSC Measurement: a 5-byte value every second, revs and
time increasing (time by 0x0400). Read CSC Feature = `0x0002`. Disconnect,
then on the CS300 add a cadence sensor: it should find "tagvaa" and show
**60 rpm**.

### 4 — 100 Hz logger (`m4_logger.uf2`)

See [analysis.md](analysis.md#100-hz-logger-m4_loggeruf2).

## ANATEL: the LoRa uplink must hop

Checked 2026-12-05 against the current text of Ato nº 14448/2017 (Anatel
site, updated 14 Oct 2025):

- 902–907,5 MHz and 915–928 MHz are both allowed for restricted-radiation
  equipment, with the same rules; 907,5–915 MHz is not.
- Item 10.3 (digital modulation): 6 dB bandwidth ≥ 500 kHz (10.3.1), peak
  output ≤ 1 W, PSD ≤ 8 dBm in 3 kHz. The exemption from 10.3.1 for
  equipment measured by average power (10.3.4.4) was **revoked by Ato
  14158 of 1 Oct 2025**. A 125 kHz LoRa signal on one fixed channel, as
  `m6_power` sends today (905.0 MHz, 22 dBm), no longer fits 10.3.
- Item 10.2.5 (frequency hopping, these bands): ≤ 1 W with ≥ 35 channels
  (0.25 W with fewer); under 250 kHz, ≥ 35 frequencies and ≤ 0,4 s per
  frequency in 14 s.
- Item 10.4 (hybrid, hopping plus digital modulation): hopping with ≤ 0,4 s
  per frequency in (number of frequencies × 0,4 s), and the power and PSD
  limits of 10.3.2–10.3.4, without the 500 kHz minimum. This is how
  LoRaWAN-style channel hopping fits.
- Otherwise the general limit applies (4.1.4): 50 mV/m at 3 m, about
  0.75 mW EIRP.

Our reading, not legal advice: M7 must hop channels per packet (hybrid,
e.g. 8 or more 125 kHz channels) or meet 10.2.5; 22 dBm is within 1 W and
PSD ≈ 6 dBm per 3 kHz. The receiver must follow the hops (a GPS-timed hop
plan, or a multi-channel gateway). Confirm with Anatel or a certification
lab before the pilot. The deck's `regras` slide (915–928 MHz, homologação
por Declaração de Conformidade) still holds for the band.

### Paused 2026-12-05: no homologated tag

The own-use route ([Anatel, importação para uso próprio](https://www.gov.br/anatel/pt-br/regulado/certificacao-de-produtos/importacao-para-uso-proprio))
covers one imported unit, forbids changes that affect how it operates (our
firmware arguably is one) and rules out a commercial service. So the club
kit needs homologated tags, and the WisMesh Tag (RAK4630/4631) is not in
Anatel's list (open data, 5 Dec 2026). Alternatives checked and set aside:

- Abeeway Smart Badge U310 (nº 23116-23-16387, sold by Aldak, ex-Kofre):
  LoRaWAN, GPS, accelerometer, but IP65 and ID-card shaped.
- 4G trackers (TopFlyTech SolarX 110, Queclink GL320MG, Meitrack P88L):
  homologated and Traccar-compatible, but ~R$ 900 per boat plus a SIM;
  cheap Mercado Livre trackers often carry suspended homologations.
- Phones with Traccar Client: legal and nearly free, but charged per outing.
- Homologated gateways exist (RAK7268V2, RAK7289V2, RAK2287), so only the
  tag is missing.

M7 and `service/` wait until the Tag (or another tag we can program) is
homologated. The cadence work (`lib/stroke`, `m5_acf`, `m6_power`) goes on.

## Possible future: a Meshtastic module

Idea, not started (2026-11-23). Instead of replacing Meshtastic, add the
stroke detector and tracker (`lib/stroke`, plain C++) as a module in a
Meshtastic fork, plus a Cycling Speed & Cadence GATT service, so the Tag
stays a tracker and mesh node while the head unit shows cadence.

What it would add:
- Position over the mesh while paddling (safety offshore, escort boat).
- Stroke rate shared over the mesh to a coach or escort, not only to the
  CS300.
- One firmware for both jobs; no reflashing.

What it would cost:
- A fork of a large, fast-moving codebase, rebased on every Meshtastic
  release; a CSC service is unlikely to be accepted upstream.
- The CS300 shares the BLE radio with Meshtastic's phone connection; M5
  showed the CS300 is picky about connection parameters (the 30 s drops).
- GPS and LoRa stay on: no milestone-6 power savings.

To check first (unverified assumptions): Meshtastic's nRF52 build uses
Bluefruit, as we do, and already reads the accelerometer for motion
features; how hard it is to add a second BLE service next to Meshtastic's
own.

## Possible future: a private club tracking service

Idea, not started (2026-11-23). A club wants to see its boats live (safety,
coaching from shore) without publishing members' positions. Two separate
questions: the **transport** (how position and stroke data leave the water)
and the **service** (what the club does with them). The service is worth
building whichever transport is used.

**Service.** The club's own server: decode, store, then a live map, geofence
alerts ("boat outside the area", "boat stopped for 2 min"), and a feed into
yachtvaa. Private by design: it only talks to the club's own gateway.

**Meshtastic privacy.** Positions are exposed only with defaults: the default
primary channel uses a well-known key, and a node with MQTT uplink can publish
to public maps. A club setup: private primary channel with its own key, no
public MQTT, positions only on the private channel, relaying limited to the
club's nodes. Remaining weak spots: packet headers (node IDs, the fact of
transmitting) are not encrypted; one shared key, so a lost device or departed
member means re-keying every node; one misconfigured member device (default
channel, MQTT on) can leak positions.

**Transport options.**

| | Meshtastic module (fork) | Own simple LoRa broadcast |
|---|---|---|
| Relaying between boats and shore | yes, built in | no: point to point to a roof antenna (several km over open water) |
| Phone apps, map, messages (e.g. escort boat) | yes, free | no, build what is needed |
| Encryption | yes, with the caveats above | easy (nRF52 AES), but ours to get right |
| What is sent | Meshtastic packet types; custom data as a private app packet | exactly what we want: position, stroke rate, capsize flag |
| Battery | GPS, LoRa and mesh always on | one short packet every 15–30 s |
| Bluetooth to the CS300 | shares the radio with Meshtastic's phone link | unchanged |
| Maintenance | rebasing a large fork forever | small and ours |
| Receiving end | any Meshtastic node | a club gateway (a second Tag or similar) |
| Radio rules | handled by Meshtastic | ours (915 MHz in Brazil; ANATEL limits not checked) |

**Decided 2026-11-23: our own transmit-only LoRa uplink from the Tag, not a
Meshtastic module.** Meshtastic's draw was its apps, but its always-listening
radio (~5 mA, estimate) would roughly halve battery life; the club service
provides the map instead. Power work and battery test:
`docs/superpowers/specs/2026-11-23-m6-power-battery-test-design.md`.

**Getting Meshtastic data into the service.** One gateway node at the club
with a roof antenna; the service listens to it and never touches the public
mesh.

```
boats (Meshtastic trackers, private channel)
        │  LoRa
        ▼
club gateway node (roof antenna)
        │  USB / Wi-Fi / MQTT
        ▼
club service: decode → database → map, geofence, alerts, yachtvaa
```

1. USB to an always-on computer at the club (Raspberry Pi, Mac mini): the
   `meshtastic` Python library delivers each packet decrypted with the channel
   key; keep position (lat, lon, time, optional speed and heading), battery
   and custom packets; map node name → boat. No broker, nothing leaves the
   club except what the service publishes.
2. A Wi-Fi/Ethernet (ESP32) node over TCP: same library and code, computer
   anywhere on the network.
3. MQTT to the club's own broker (Mosquitto with password and TLS, not
   Meshtastic's public one; map reporting off; uplink "encryption enabled" so
   packets stay encrypted until the service decrypts them). For an nRF52 node
   without Wi-Fi, a phone running the Meshtastic app can relay ("MQTT client
   proxy"), but that phone must stay on.

Tracker settings: position interval 30–60 s (the default ~15 min is too slow
for a live map; shorter costs airtime and battery); full precision only on
the private channel; node name = boat name. Stroke rate or a capsize flag
need the forked module (private app packet); stock Meshtastic sends only
positions and battery.

