# tagvaa team sessions — design (project 1)

Status: approved 2026-12-06. Project 1 of the coach-app pivot;
context, competition and the review are in
[2026-12-06-coach-app-summary.md](2026-12-06-coach-app-summary.md).

## Why

A crew and its coach want to go over every outing of every boat afterwards,
with data the team owns: no Strava 7-day cache, no Treinus. A Tag fixed to each
boat records every outing by itself; any teammate's iPhone collects it; the
whole team sees it.

This is the first of three projects (afterwards → live → parked tracking). It
proves the recording firmware the other two depend on. The first release is
for the author's own crew, on iPhone, through TestFlight.

## Goals

1. Each Tag records every outing by itself: a 1 Hz GPS track (position,
   speed over ground, heading), stroke rate and the time of each stroke, fix quality.
   No button, no phone.
2. Any team member's iPhone with the app collects unsynced outings from any
   team Tag it comes near, in the background, and uploads them to the team's
   service.
3. Anyone in the team sees every outing of every team boat: a list by day and
   boat; one outing as a map coloured by speed, speed and stroke rate over
   time (15–30 s averages), distance and duration.
4. Each boat's whereabouts: its last known position as of the last sync,
   and its transport trips (car, trailer).
5. The CS300 keeps showing cadence exactly as with `m5_acf`.
6. Alongside, a two-Tag LoRa range test whose result decides project 2.

## Non-goals

- Live (project 2) and parked tracking (project 3). The firmware does not
  transmit LoRa; only the range test does.
- Android, a web view, App Store release, billing, the individual-athlete
  plan.
- Flashing from the app: the author flashes the crew's Tags by cable.
- Storing raw accelerometer data or per-stroke features beyond stroke times.
- Strava, Treinus or YachtVAA integration; GPX/FIT export.
- Validating stroke rate on classes other than OC6. OC1, OC2, V1 and V3
  outings are recorded, with stroke rate marked unvalidated until a water
  session per class checks it.

## Anti-goals

- An outing lost: deleted from a Tag before the service confirmed it (except
  when the store fills up, below), or not recorded because nobody pressed
  anything.
- Positions readable by anyone outside the team, over Bluetooth or from the
  service.
- Breaking the CS300 cadence.
- A Tag that empties its battery after a session because GPS stayed on.
- A sync that depends on someone remembering to do it.

## Constraints and facts

- Hardware: WisMesh Tag (RAK4630: nRF52840 + SX1262, AT6558R GNSS behind a
  switched rail, LIS2DH accelerometer), 1000 mAh battery, no external flash.
  The firmware ends near 0x55000, leaving about 600 KiB of internal flash; a
  future Bluetooth firmware update would stage its image in part of it.
- Bluetooth: the CS300 holds one connection; a phone takes the second.
- Builds on `m6_power` (paddling/idle modes, GNSS management, raw-flash log,
  `lib/power`, host tests) and `m5_acf` (stroke rate, CSC cadence).
- Known `m6_power` problems this project must fix: GPS speed reads up to
  1.65 m/s while still, so paddling mode can stay on after an outing; holding
  the button 5 s enters the bootloader and stops everything.
- iPhone: TagRecorder's stack (SwiftUI, CoreBluetooth with the
  `bluetooth-central` background mode, XcodeGen, iOS 17). In the background
  iOS scans only for named service UUIDs, more slowly, and does not relaunch
  the app after a reboot until the phone is unlocked.
- YachtVAA's Swift `native/Core` (tracks, map, water analysis) is already
  reused by Na Água and can be reused here.
- Service on Cloudflare's free tier (Workers, R2, D1); the author already
  runs a Worker for Na Água.
- Under the LGPD the author is the controller of account data and metadata;
  the tracks are the boat owner's (see Service).

## Approaches: where team sessions live

| | |
|---|---|
| A. iCloud (CloudKit) | No server or sign-in, free, fits iPhone only. Apple-only for good (no web view), sharing with 20–30 people by iCloud invitations is clunky, awkward for live later. |
| **B. Own small service on Cloudflare — chosen** | Worker, R2 for tracks, D1 for teams. Sign in with Apple; teams and seats are ours; the same service later carries live data, a web view and YachtVAA. More to build first; the data-protection duties are the author's. |
| C. No shared store yet | Only the coach's iPhone collects; sessions shared as files. Least to build, but breaks "anyone in the team sees" and puts all collecting on one person. |

Chosen by the author, 2026-12-06: B. Live and seat billing need a service
anyway; starting on iCloud would mean moving off it later.

## Decided by the author

iPhone only; first release for the author's crew; Tags record every outing;
anyone in the team sees every boat's outings; service on Cloudflare; live (in
project 2) as 15–30 s averages; classes OC6, OC1, OC2, V1, V3; hardware,
flashing and waterproofing are the owner's.

**Who sees a boat (2026-12-06).** Whoever owns the boat has access: a team
is the boat's owner, a person or a club, with its members. If the owner lets
others paddle the boat, they must know it is tracked (a sticker on the boat,
the club's rules). Paddlers who are not members see nothing.

**Admins (2026-12-06).** A team has admins and members. Only admins claim
and release Tags, remove members, rotate keys and delete outings. A Tag
accepts a new key only from an admin, so a removed member cannot lock the
team out.

**End-to-end encryption (requirement, 2026-12-06).** Stored data must be
encrypted so that the author, as app developer and service operator, cannot
decrypt it. The team key exists only on the team's Tags and its members'
iPhones. A new member gets it in the invite link, after the `#` (never sent to
a server), shared by WhatsApp (approach A). Per-device key pairs, with a
member approving each newcomer (approach B), come later, for clubs.

## Design (proposals, for approval)

### Firmware

- A new environment built from `m6_power`. Paddling mode is an outing: GNSS
  on at 1 Hz, one track point per second.
- A point, once a second: GPS position as a small step from the previous
  point (a full position every minute, and whenever the step is too big),
  speed over ground, heading, stroke rate, the time of each stroke within that
  second (so stroke timing is kept, not only the count), and fix quality
  (satellites, HDOP). About 8 bytes a second on average, so the free flash
  holds roughly 15–20 hours of outings. No raw accelerometer data.
- Transport (car, trailer): the Tag recognises it (no strokes and a sustained
  speed far above paddling) and records a point about every 30 s instead of
  every second, tagged as transport.
- An outing header: Tag id, start time (UTC), firmware and format version.
  Which boat and class a Tag is on lives in the service, not on the Tag.
- Flash: the track store has its own region, outside the area a firmware
  update would use. When the store is full, the oldest outing is
  overwritten, synced or not (the author, 2026-12-06); an unsynced outing
  lost this way is counted and reported at the next sync.
- End of an outing: no strokes for some minutes and averaged speed below a
  threshold, never instantaneous GPS speed.
- Sync over Bluetooth, in its own GATT service: list outings, read one in
  chunks with a checksum, confirm. The Nordic UART stream stays for
  TagRecorder and debugging.
- Access: the Tag stores two keys, written when an admin claims it: the
  team's data key and its admin key. Listing, reading and confirming need
  proof of the data key (challenge–response); claiming, releasing and
  replacing either key need proof of the admin key. An unclaimed Tag gives
  out only its name. The CSC service stays open for the CS300.
- Encryption: the Tag encrypts each outing with the team key before it
  leaves the Tag: ChaCha20-Poly1305 (RFC 8439, what CryptoKit calls
  `ChaChaPoly`) in software, rather than the nRF52840's AES, because the
  iPhone side then needs nothing outside CryptoKit. Nonces are a random 64-bit
  outing id plus the chunk index. Phones and the service only ever move
  ciphertext. An unclaimed Tag records nothing.
- The outing's start time lives inside the encrypted track; the Tag id and
  firmware version come from the sync handshake. Details: the firmware plan,
  `docs/superpowers/plans/2026-12-06-m7-track-firmware.md`.
- Re-keying: an admin's phone replaces the Tag's keys, proving the admin
  key. A member's phone can carry out a re-key an admin prepared (the new
  data key sealed with the admin key) as it passes the Tag.
- LoRa off. The button enters the bootloader only with USB connected.
- No recording while the Tag is on USB power (charging at home, on the
  bench).
- Positions never go out on the open Nordic UART stream; the stream keeps
  only raw accelerometer data and status for TagRecorder and debugging.
- A Tag whose key is lost is reset by cable (USB command), which erases its
  outings and its key.

### iPhone app

- The tagvaa app grows out of TagRecorder.
- Sign in with Apple; create a team (the creator becomes its first admin and
  the phone generates the data key and the admin key) or join one with an
  invite link carrying the keys after the `#`. A member link carries the data
  key; an admin link carries both.
- An admin claims a nearby Tag (name the boat, pick its class), which writes
  both keys. Claiming asks the admin to confirm that everyone who paddles the
  boat is told it records; the app supplies text for a sticker.
- Keys are kept in the iCloud Keychain, so a person's own devices share
  them.
- In the background, scan for the sync service; for any team Tag with
  unsynced outings: pull, keep on disk, upload, and only then confirm to the
  Tag.
- All analysis happens on the phone, after decrypting. Boat names, classes
  and outing summaries are encrypted with the team key before upload.
- Screens: outings by day across all boats; one outing as a map coloured by
  speed, speed and stroke-rate charts (15–30 s averages), distance and time.
- Removing a member (admins only): a new data key, a new member link for the
  others, and each Tag re-keyed as the next team phone passes it. Removing an
  admin rotates both keys; a Tag an ex-admin re-keys first is reset by cable. Old keys are kept,
  encrypted with the current one, so new members can read past outings.
- Tags stay mounted on their boat between outings. Which boat an outing
  belongs to comes from a dated record of which boat each Tag was on, kept
  encrypted by the phones, not from the Tag's current boat.
- Transport trips (e.g. trailering to a regatta) are uploaded like outings
  but kept out of the outings list; they show in each boat's whereabouts:
  its last known position and the trips that got it there. The boat is the
  owner's, so its movements are the owner's to see.
- Reuse YachtVAA's `native/Core` for tracks and maps where it fits.

### Service (Cloudflare)

- A Worker API. D1 holds users, teams, memberships, Tag ids and outing
  records with only what routing needs (opaque ids, upload time, size); R2
  holds each outing as the Tag encrypted it, plus encrypted names and
  summaries from the phones.
- The service never receives the team key and cannot decrypt anything. It
  still sees metadata: who is in which team, Tag ids, when and how much is
  uploaded.
- Auth: the Worker verifies the Apple identity token and issues its own
  session token. Membership decides who may download ciphertext; the key
  decides who can read it.
- Rule: a member sees all of the team's outings; nothing is public.
- Roles in D1 (admin, member). Only admins may remove members, delete
  outings and replace the team's encrypted key history; the service enforces
  this for its own records, and the keys enforce it on the Tags.
- Data protection (our reading, not legal advice): the boat owner decides to
  track, so the owner is the controller of the tracks, and the legal basis is
  its legitimate interest in its own boat, made known to paddlers. The author
  stores ciphertext he cannot read and controls only account data and
  metadata. A short legal opinion before selling to clubs.
- If every member loses the key, the data is gone; nobody can recover it.
- LGPD basics: privacy policy and consent at sign-up; a member can delete
  their account; a team admin can delete outings.
- Limit, stated in the privacy policy: the author ships the app, so a
  malicious app update could leak keys; the app's code stays open so others
  can check.

### Range test

- A small receive-and-log firmware on a second Tag records RSSI, SNR and its
  own GPS position for every packet; the sender is `m6_power` as it is. One
  outing stepping the distance up, Tags on deck. The result goes in the devlog
  and into project 2's design.

## Order of work (proposal)

1. Firmware: the two fixes, track recording, the sync service; host tests for
   the format and the store; bench.
2. Service: auth, teams, Tags, upload, list.
3. App: sign in, claim, background sync, screens.
4. On the water: crew OC6 outings; GPS speed checked against phone GPS;
   capacity measured in hours.

The range test runs in parallel with 1–3.

## Left to the builder

- Point encoding, flash layout, chunk size and checksum, GATT UUIDs.
- The end-of-outing thresholds, from bench and water data.
- Worker framework, D1 schema, R2 keys.
- Chart and map components, and what is reused from YachtVAA `native/Core`.
- The firmware environment's name.
