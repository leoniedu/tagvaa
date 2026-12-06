# tagvaa for va'a coaches — plan summary

Status: draft from the 2026-12-06 brainstorm. Not approved; the order of the
three projects is not confirmed yet.

## Why

Va'a coaches want to see their boats live during a session and go over the
sessions afterwards. NK makes an outrigger device (SpeedCoach OC 2), but no
coaching software found is built for va'a, and every live option needs a phone
(or a phone plus a ~US$470 device) in every boat. tagvaa puts a cheap Tag on
every boat and needs one phone for the whole fleet.

The reference user is the crew coach of the project's author: a steerer
(seat 6) who also coaches a national team.

## Decided

- A general product: tagvaa firmware for the Tag, a tagvaa app and an
  internet service. Not tied to the YCB / Na Esteira pilot (paused).
- People buy their own Tags and flash them. The author provides software and
  an internet service only; the devices are the owners'.
- Both live and afterwards.
- The Tag records the whole session by itself (GPS, speed, stroke rate) and
  syncs to the app afterwards. A phone in a dry bag is optional.
- A phone aboard sends live data to the internet.
- LoRa stays: a Tag without a phone sends to a boat that has one, so one phone
  can carry several boats.
- First target: one coach, up to six canoes.
- Between sessions the Tag stays on the boat as a tracker for weeks without
  recharging (the M6 battery runs are testing this). Live "where is my boat"
  needs a base at the club.

Added after the review (2026-12-06):

- iPhone only.
- First release: the author's crew only.
- A Tag records every outing, not only the coach's sessions.
- Anyone in the team may see every boat's positions and tracks.
- Live numbers as 15 s or 30 s averages are fine.
- Boat classes: OC6, OC1, OC2, V1 and V3; surfski later.
- No deadline.
- Who pays: the hardware is the user's, who is also responsible for flashing,
  updating and waterproofing it. The app is sold either to a club by seats
  (tiers such as 10, 20, 30) or to individual athletes, who see only
  themselves; around US$2 per user (period to decide).
- YachtVAA has nothing as good as the proposed "afterwards"; and Tag data
  is the team's own, so it gets around the Strava and Treinus limits (e.g.
  Strava's 7-day cache and no stored derived data, as in the Na Água design).
- The coach uses Treinus at most to check that people are training.

## Proposed, not yet confirmed

- Tags without a phone only transmit: one short packet every ~15 s while
  paddling, as `m6_power` does now. Only a Tag connected to a phone (on a boat
  or at the base) also listens, so only that one pays for the receiver.
- One hop, no mesh: a boat is live when it is within range of a boat with a
  phone, of the coach's own Tag and phone, or of the base.
- LoRa carries a summary (position, speed, stroke rate, battery); the full
  track comes off each Tag over Bluetooth after the session.
- The Tag stores a track point every second in its flash.
- Base: an old phone on a charger at the club running the tagvaa app,
  connected to a Tag mounted high.
- Screens (assumed, not discussed with a coach): live is a board of boats
  with stroke rate, speed, distance and position; afterwards, each boat's
  session as charts.
- Three projects, each building on the one before:
  1. **Afterwards, no internet.** Each Tag records its session alone; the
     coach's phone collects all six on shore and shows the sessions.
  2. **Live.** LoRa relay, upload from a phone or the base, the internet
     service and the coach's live board.
  3. **Parked tracking.** Idle fixes reach the base; the owner sees where the
     boat is.

  Proposed order 1 → 2 → 3: project 1 is useful alone, needs no server, and
  proves the recording firmware the other two depend on.

## Pitch

NK-style hardware on every boat at a tenth of the price, one phone for the
fleet, and the boat tracked between sessions. Not "a cheaper app": the phone
apps are already free or nearly free.

## Competition (2026-12-06)

Mostly from app-store listings and vendors' pages; feature claims unverified.

| App | Live, several boats | Price | Per boat |
|---|---|---|---|
| CrewNerd | yes (CrewNerd.com, "coaching multiple boats") | free app; US$1.99/month, 15.99/year, 49.99 lifetime (what is paid not stated) | a phone |
| Ludum Live | yes, all crews on one screen | free, no in-app purchases listed | a phone |
| Row Coach | live map of partners | free (Canada store) | a phone |
| NK Logbook + SpeedCoach OC 2 | Coach plan: up to 8 boats, private live; Team plan: compare boats live | Coach US$9.99/month or 99.99/year; Team 74.99/month or 749.99/year | ~US$470 device + paired phone |
| Paddlemate | live to coaches | free app, ~€10/month after a trial (reseller) | sensor kit (US$449 double pod, kayak) |
| Paddle Logger | PaddleLIVE shares location (safety) | Pro US$6.99/month, 29.99–39.99/year, 149.99 once | a phone |
| Vaaka | no team view | app price not checked | ~US$225 paddle sensor |

First year for six boats: NK ≈ US$2,920; CrewNerd ≈ US$0–96 but six phones
in six canoes; tagvaa ≈ US$234 (six Tags at ~US$39) plus one phone. Not like
for like: tagvaa leaves out the coach's own Tag (seven: US$273), cases and
mounts, shipping and import tax, and a base; NK includes a display on the
boat, which a bare Tag does not.

The status quo is missing from the table: paddlers' own watches, whose data
reaches YachtVAA (which already compares canoes in pairs) through Strava or
Treinus.

Sources: [CrewNerd](https://apps.apple.com/us/app/id307935199),
[Ludum Live](https://apps.apple.com/us/app/id6443596787),
[Row Coach](https://apps.apple.com/ca/app/row-coach/id6730123539),
[NK Logbook](https://apps.apple.com/us/app/nk-logbook/id1392561808),
[NK Team launch](https://nkhome.com/nielsen-kellerman-launches-link-logbook-team-head-of-the-charles-regatta),
[Paddlemate](https://apps.apple.com/py/app/paddlemate/id1537377505),
[Paddlemate subscription](https://orrlabda.hu/en/products/evezos-paddlemate-szett),
[Paddlemate kit](https://threeoceans.co/products/paddle-mate-double-pod-set-kayak),
[Paddle Logger](https://apps.apple.com/us/app/paddle-logger-sup-kayaking/id955311911),
[Vaaka](https://paddling.com/gear/manufacturers/vaaka).

## Radio range (paper estimates)

Two-ray model over sea; 22 dBm, about −3 dBi per Tag antenna (unmeasured),
receiver about −132 dBm (SF10, 125 kHz). Range grows with the square root of
the product of the two antenna heights. Rows 4–6 assume the boat's Tag at
0.5 m.

**Upper bounds.** `m6_power` sends at SF9 (about −129 dBm), a small internal
antenna may be −5 to −10 dBi, and paddlers' bodies between the Tag and the
receiver can cost 10–30 dB. With SF9 and −8 dBi per Tag, deck to deck falls
to about 0.7 km calm and 0.4 km with waves. The horizon row ignores
diffraction loss before the horizon.

| Link | Calm | 10 dB lost to waves |
|---|---|---|
| Tag ↔ Tag on deck (~0.3 m) | 1.5 km | 0.8 km |
| Tag ↔ Tag at ~0.5 m | 2.5 km | 1.4 km |
| Tag ↔ Tag on 1 m masts | 5 km | 2.8 km |
| Tag ↔ escort boat (2.5 m, +3 dBi) | ~8 km | ~4.5 km |
| Tag ↔ base, Tag's own antenna at ~10 m | ~11 km | ~6 km |
| Tag ↔ roof antenna (15 m, +5 dBi) | ~19 km (horizon) | ~12 km |

Swell taller than the antennas blocks the path while a boat is in a trough:
lost packets rather than a clean cut-off. A two-Tag range test replaces these.

## What it builds on

- `m5_acf`: stroke rate on the Tag (autocorrelation tracker), Bluetooth CSC
  cadence to a head unit, raw stream over Nordic UART.
- `m6_power`: paddling and idle modes, GNSS rail cut between idle fixes (one
  every 15 min, poor fixes back off), a 32-byte record per 10/60-min window in
  raw flash (0xD0000–0xED000), a 16-byte LoRa packet every 15 s while paddling
  (one fixed channel, SF9, 22 dBm, no jitter) and one per idle fix, logic in
  `lib/power` (host-tested). Battery runs pending. Tag battery: 1000 mAh.
  The firmware ends near 0x55000, so about 600 KiB of internal flash is free
  (no external flash).
- The M6 spec's earlier LoRa plan: a shared channel with GPS-timed slots
  (15 s cycle, 250 ms slots).
- TagRecorder, the iPhone app (SwiftUI, CoreBluetooth, background Bluetooth)
  that records one Tag's stream to disk; TestFlight only.
- YachtVAA, which already compares canoes in pairs from watch data.
- R analysis (`analysis/`), which reads recorder files.

## Review (2026-12-06)

Two independent reviews: a builder check and a critical review against the
repo. Arithmetic (range table, costs) reproduces; the issues are in the
assumptions.

### Critical

1. **Set before talking to the coach.** The first target, the screens and the
   project order are assumptions. A coach steering seat 6 cannot read a phone
   live; live serves a coach in an escort boat or on shore. One interview and
   one shadowed session come before confirming any of it.
2. **The live pitch rests on untested LoRa.** Nothing has been received on
   the water yet. Run a two-Tag range test now, in parallel with project 1:
   `m6_power` already transmits; a receive-and-log firmware records RSSI and
   SNR. Make the live pitch go/no-go on the result.

### Important

3. **Collisions.** Six Tags sending every 15 s on a fixed schedule with no
   jitter: a 16-byte packet takes ~165 ms at SF9, so the chance that at least
   one of the 15 pairs overlaps is ~28% (~49% at SF10), and an overlapping
   pair keeps overlapping for a long time; the weaker boat vanishes from the
   board. Needs GPS-timed slots with guard times (no PPS pin, so timing
   comes from NMEA arrival) or at least random jitter, plus a sequence
   number so duplicates heard by several receivers can be dropped.
4. **Flash holds days, not weeks.** At 16 B per 1 Hz point (57.6 KB/h), ~600
   KiB free holds ~10 h of paddling; ~7 h if room is left for firmware updates
   over Bluetooth, which stage the new image in flash. At 2 h a day, 3–5 days.
   Needs a compact point format (~6–8 B), a track area out of the update
   area, and a ring buffer that keeps sessions until a phone confirms it has
   them. State capacity in hours of paddling.
5. **"Weeks without recharging" only for a lightly used boat.** Estimates
   (~30 mA paddling, ~0.9 mA idle on a mooring, ~950 mAh usable): ~18 days at
   1 h/day, ~12 at 2 h, ~7 at 4 h. The open GPS-speed bug (up to 1.65 m/s
   while still) can keep paddling mode on after a session and empty the
   battery in ~30 h; chop in the 24–110/min band can start false sessions.
   Fix the end-of-session rule and wait for the battery runs before claiming
   a figure.
6. **Live on the coach's own phone needs no server.** Her Tag and phone can
   hear the boats directly. Split project 2: 2a, a local live board (right
   after the range test); 2b, the internet relay and service.
7. **Parked tracking has a cheap substitute and a fragile base.** An AirTag
   or SmartTag (~US$30, no base) answers "where is my boat" near a busy
   waterfront. An old phone as a 24/7 base is fragile: iOS doesn't relaunch an
   app after a reboot until unlocked; Android battery savers kill background
   services. Check demand first; if it goes ahead, a Raspberry Pi with a Tag
   over USB or a multi-channel LoRa gateway.
8. **Project 1 overlaps YachtVAA.** YachtVAA already compares canoes in pairs
   from watch data. Feeding Tag sessions into YachtVAA (or exporting FIT) may
   beat a separate "afterwards" app. Pitch what watches can't do: stroke rate
   from the boat, unaffected by side switches; no watch needed.
9. **GPS speed accuracy is unchecked**, yet speed is the headline number.
   Compare on the water with phone GPS (TagRecorder logs it) or an NK unit;
   take distance from Doppler speed; show 10–30 s averages.
10. **Adoption friction.** Flashing needs a laptop; each Tag needs a case and
    a mount in strong sun (Li-ion shouldn't charge above ~45 °C); seven Tags
    to charge weekly; sessions sync only when someone with the app stands by
    the boats; TagRecorder is single-Tag and TestFlight-only; ~80% of phones
    in Brazil are Android. Decide the platform from the coach's own phone;
    flash from the app over Bluetooth; ship a parts list for the mount;
    sync in the background when an app phone comes near.
11. **Where the author could be liable.** Running the service makes the
    author a data controller under the LGPD (positions of identifiable
    athletes, possibly minors; parked-boat positions are useful to thieves):
    consent, deletion and access control. If the author flashes, lends or
    sells Tags, or runs the base himself, he is the one supplying or operating
    the radio, and the firmware's current default is the fixed-channel
    transmission the devlog judged non-compliant: make hopping (or LoRa off)
    the default.

### Minor

12. Live updates are snapshots every 15 s (instantaneous speed and rate);
    send 15 s averages plus distance.
13. Receiving costs ~5 mA against ~30 mA while paddling, so listening on all
    Tags during sessions is cheap; that could allow relaying, acknowledgements
    or slot sync. The "halves battery life" argument was about listening all
    day.
14. The Tag's Bluetooth is open: anyone nearby can connect, read data, and
    take one of the two connection slots from the CS300 or the coach. Bond
    the Tag to its owner's app; add a key and a message check to the packet.
15. Holding the button 5 s enters the bootloader and stops recording; in field
    firmware, allow it only with USB connected.
16. Missing: crew line-ups, splitting a session into pieces, time-aligned
    comparison of boats on the same piece, a Tag moving to another boat,
    app/firmware version compatibility in the field, and the support load of
    strangers flashing their own Tags.

### Questions for the author

Answered 2026-12-06 (see "Added after the review" under Decided). Still
open:

- Where the coach is during sessions (steering, escort boat, shore), and so
  who the live board is for. Needed before project 2, not project 1.
- The pricing period (US$2 per user per month or per year). Not needed for
  the crew-only first release.

### What the answers change

- **Every outing, crew-only, team-wide visibility:** sessions must leave the
  phone that synced them, so project 1 already needs a shared store; it is
  not "no internet".
- **Every outing plus ~7–10 h of flash:** each Tag must be synced every few
  days. Proposal: any team member's iPhone with the app syncs any team Tag it
  comes near, in the background.
- **Five boat classes:** the stroke detector needs a water session per class
  (only OC6 is checked); hulls without a rudder or with one paddler may
  differ.
- **15–30 s averages:** a 30 s LoRa cycle halves airtime and leaves room for
  GPS-timed slots for many boats.
