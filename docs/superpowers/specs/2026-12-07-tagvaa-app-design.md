# tagvaa app, first version — design

Status: draft for the author's review, 2026-12-07. Step 3 (the app) of
[team sessions](2026-12-06-team-sessions-design.md), cut to the core loop.
Builds on the [team service](2026-12-06-team-service-design.md) (merged, not
deployed) and the [Tag protocol](../../tag_protocol.md) (`m7_track`).

## Why

The crew and its coach want to go over every outing afterwards, with data the
team owns. The Tag already records every outing by itself and the service can
store them; nothing yet brings an outing from the boat to the coach's screen.
This version is the shortest path to that: real outings in front of the coach,
so she can say what she actually needs before more is built. It is for the
author's own crew, through TestFlight.

## Goals

1. Sign in with Apple; create the team, or join it through a member link that an
   admin approves.
2. An admin claims a Tag for a boat (name, class).
3. While the app is open near a team Tag, it pulls the outings the Tag has not
   handed over yet, uploads them, and only then confirms them to the Tag.
4. Everyone in the team sees the outings by day, across boats; one outing as a
   map coloured by speed, speed and stroke-rate charts (15 s averages),
   distance and time.
5. Export an outing as a FIT file (to Strava, Garmin Connect, a watch app).

## Non-goals (this version)

- Background sync. The app syncs only while it is open (author, 2026-12-07).
- Admin links, re-keys, removing members, releasing Tags, leaving a team,
  renaming the team or people.
- More than one team per person in the app.
- The dated boat history (one boat per Tag), boat whereabouts and transport
  trips.
- A live view of the outing being recorded; deleting outings.
- Strava or Garmin integration beyond handing a FIT file to the share sheet.
- Changes to TagRecorder beyond its name on the home screen.

## Anti-goals

- An outing deleted from a Tag before the service has it.
- A position readable outside the team: in the clear on the phone's way to the
  service, in a log, in a crash report.
- A crew member having to understand keys, Tags or Bluetooth to see an outing.
- A broken track drawn as if it were whole: gaps stay gaps.

The parent spec's anti-goal "a sync that depends on someone remembering to do
it" is knowingly not met: someone has to open the app near the boat. The Tag
holds about two weeks of outings and any crew phone can sync, so a missed day
loses nothing; background sync comes later if this proves too fragile.

## Constraints

- iOS 17, Mac Catalyst (macOS 14) for testing from the desk, SwiftUI,
  CoreBluetooth, CryptoKit, MapKit, Swift Charts, XcodeGen. No third-party
  libraries.
- The protocol, crypto and test vectors are fixed in `docs/tag_protocol.md`;
  the API in the service plan's "Reference: API".
- The service checks Apple identity tokens against `APPLE_BUNDLE_ID` and
  serves the app-site association for `APPLE_TEAM_ID.APPLE_BUNDLE_ID`.
- Distribution through TestFlight: an App Store Connect record for the app;
  testers outside the author's developer team need Apple's beta review.
- UI in Brazilian Portuguese, like TagRecorder.
- A Tag serves one phone at a time (15 s session hold, 30 s idle disconnect).

## Approaches

Where the app lives:

- **A new app next to TagRecorder (chosen).** A second target in
  `ios/project.yml`; a new Swift package holds everything testable. TagRecorder
  stays as the author's tool for the m4 accelerometer stream. Costs: the
  service's bundle id changes (not deployed yet), and the author has two apps.
- **Grow TagRecorder.** Keeps the bundle id, but the crew's app would carry the
  recorder's background relaunch, phone GPS and m4 Bluetooth code, and changes
  to one would risk the other.
- **Inside YachtVAA, reusing `native/Core`.** Ruled out: Core is source shared
  between YachtVAA's targets, not a package, and is tied to Treinus and
  HealthKit. The map and charts are short to write with MapKit and Swift
  Charts, following how YachtVAA draws them.

When the phone syncs:

- **While the app is open (chosen).** Simple to build and to test.
- **In the background.** What the parent spec asks; iOS wakes the app near the
  Tag for a few seconds. The flakiest, hardest-to-test part, about a third more
  work.

## Decided by the author (2026-12-07)

- First version cut to the core loop (above).
- FIT export in this version.
- Sync while the app is open.
- A new app next to TagRecorder.
- No Apple token revocation on account deletion in this TestFlight version;
  added before any App Store release, or sooner if Apple's beta review asks.

## Design

### Targets

- `ios/project.yml` gets the target `Tagvaa`: sources `ios/Tagvaa/`, bundle id
  `com.eleon.tagvaa`, display name "tagvaa", iOS 17, Mac Catalyst with the
  same bundle id (not the derived `maccatalyst.` one, so Apple's tokens carry
  the audience the service checks), the same `DEVELOPMENT_TEAM`.
  TagRecorder's `CFBundleDisplayName` (in its Info.plist) becomes
  `TagRecorder`, so the two icons differ by name.
- Two tabs: Saídas (outings) and Equipe (team, boats, settings).
- Entitlements: Sign in with Apple; Associated Domains `applinks:<service
  host>`. Info.plist: Bluetooth usage text; no background modes, no location;
  no `ITSAppUsesNonExemptEncryption` key until the author has answered export
  compliance for this app (TagRecorder's `false` is not copied: this app
  encrypts user data itself).
- The service host is a build setting, `TAGVAA_SERVICE_HOST`, read through
  Info.plist; Debug allows `http://localhost:8787` (`bunx wrangler dev`).
- New package `ios/TagvaaCore` (iOS 17, macOS 14), tested with `swift test`:
  crypto, blocks and track decoding, the sync session, the service client,
  analysis, the FIT writer, the local store. The app target holds SwiftUI
  screens, the CoreBluetooth link, Keychain and Sign in with Apple.

### Formats the app defines

All integers little-endian, as in the protocol.

- **Tag id** (service paths, the boats record): HELLO's 6 bytes reversed, as
  12 lowercase hex digits; `tag_sync.py` prints the same order with colons.

- **Invite fragment.** A member link is the service's `url` plus
  `#` + base64url (no padding) of `version 1 (u8) ‖ role 1 = member (u8) ‖
  keyGen u32 ‖ dataKey 32` (38 bytes). Role 2 with the admin key appended is
  reserved for admin links.
- **Sealed blob** (team name, member names, the boats record):
  `version 1 (u8) ‖ keyGen u32 ‖ nonce 12 ‖ ciphertext ‖ tag 16`,
  ChaChaPoly with `K_rec = derive(dataKey of keyGen, "tagvaa record v1")`, a
  random nonce, AAD = the first 5 bytes ‖ the ASCII purpose (`team name`,
  `member name`, `boats`, `summary <outing id hex>`), so a blob cannot be
  moved to another field or another outing. Names
  are UTF-8, at most 60 characters.
- **Boats record** (`records/boats`), plaintext JSON:
  `{"tags":[{"tag":"<12 hex>","boat":"<name>","class":"OC6"}]}`. Classes: OC1,
  OC2, OC6, V1, V3. Later versions may add dated entries; readers ignore
  unknown keys.
- **Outing summary** (`PUT .../outings/:outing/summary`), plaintext JSON:
  `{"a":1,"start":<utc>,"end":<utc>,"paddling":<s>,"distance":<m>}`. `a` is
  the analysis version; `paddling` 0 means the outing is not listed; average
  speed is distance over paddling time.
- The `keys` record is not used in this version (no re-keys yet).

### Keys and sign-in

- Team keys (team id, keyGen, dataKey; adminKey for admins) live in the iCloud
  Keychain (synchronizable), so a person's devices share them. The session
  token lives in the Keychain on this device only. The admin's current member
  link lives with the team keys.
- First screen: what the app does, a link to the privacy policy, Sign in with
  Apple. Signing in sends `{identityToken, policyVersion: "1"}`.
- Settings: sign out; delete account (`DELETE /v1/account`, then the team keys
  and local outings go too); for admins, delete team (`DELETE
  /v1/teams/:team`, confirmed by typing the team's name). The service's 409 on
  account deletion (last admin with other members) offers deleting the team
  first. Apple token revocation on account deletion is not in this version;
  it is needed before any App Store release.
- Signed in on a device whose Keychain lacks the team's keys (iCloud Keychain
  off or not synced yet): the app says so and asks to open a team link again,
  current or old (see Team).
- An admin whose Keychain has the data key but not the admin key works as a
  member (sync, view, invite, approve) and is told to turn on iCloud Keychain;
  claiming is hidden.

### Team

- No team yet: "Criar equipe" (team name, your name) or "use the invite link
  you received". Creating generates dataKey and adminKey (32 random bytes
  each), keyGen 1, stores them, then `POST /v1/teams`.
- The app's team is the one the person creates or joins on this device. On
  another device it is the approved team whose keys are in the Keychain; with
  several, the person picks once.
- Opening a member link (universal link, or pasted): sign in if needed. If the
  account is already an approved member of a team whose name opens with the
  link's keys, the app stores the keys and does not call the service (so an
  old, cancelled link still restores keys). If the account is an approved
  member of another team, the link is refused: this version handles one team.
  Otherwise: ask "your name", store the keys from the fragment, `POST
  /v1/join`. Pending shows "waiting for an admin".
- "When the app opens" below means each time it comes to the foreground: the
  team list, the team's Tags and the outing list are refreshed then.
- Team screen: members; for admins, pending requests with approve/reject, and
  "Convidar" sharing the member link. The app makes the link once and keeps
  it; "new link" (which cancels the old one on the service) is a separate,
  confirmed action. With no stored link (lost with the Keychain), Convidar
  makes a new one.
- Boats: each claimed Tag with boat name, class, and as seen by this phone the
  last sync, store use (`blocksUsed/blocksTotal`), outings lost
  (`lostOutings`), and "keys do not match" if its keyGen is not one the app has.
  Admins can change a boat's name and class (a boats-record write).

### Claim (admins)

1. While the Team screen is open, unclaimed Tags in range are listed ("Tag
   novo por perto", with the last 4 hex digits of its id).
2. The admin enters the boat name and class, then confirms that everyone who
   paddles the boat will be told it records; the app shows the sticker text,
   which can be copied or shared.
3. The app registers the Tag (`PUT /v1/teams/:team/tags/:tag {keyGen}`) and
   writes the boats record (version-checked; on 409 it re-reads and retries;
   an entry for the same Tag id is replaced, never duplicated), then
   CLAIM_BEGIN and CLAIM_KEYS (waiting up to 40 s), then HELLO and AUTH (data)
   to prove the keys took. A failed AUTH says: reset the Tag by cable and claim
   again; claiming again repeats every step (registering is idempotent).
4. The claimed Tag joins the app's list of team Tags at once, so it syncs
   without reopening the app.

### Sync, while the app is open

- While the app is active, signed in, approved, with keys: scan for the sync
  service. Stop when the app goes to the background.
- Each Tag found: connect, subscribe, HELLO. If its id is not among the team's
  Tags (`GET /v1/teams/:team/tags`, refreshed when the app opens): an
  unclaimed Tag is listed for admins while it is in range; a Tag claimed by
  someone else is remembered as foreign until the app leaves the foreground.
  Either way, disconnect. BUSY: disconnect, try again in 20 s.
- One visit to a team Tag: AUTH (data); LIST all pages; CONFIRM every closed,
  unconfirmed outing already uploaded by this phone, or already in the
  service's list with at least as many blocks as the Tag lists; READ the others
  from chunk 0, oldest first, into the local store; disconnect.
- READ: reassemble each block from its frames, open it with `K_out` of its
  keyGen. Holes in the chunk numbers are normal: the Tag skips chunks it can no
  longer read and counts only what it sends. A READ is short when fewer whole,
  valid blocks arrived than its `chunksSent`, or a block arrived incomplete or
  with a bad tag; then READ again from the first such chunk (or the first
  hole), keeping the good blocks. After three short READs the rest is left
  out (the outing shows a gap).
- Upload each pulled outing (`PUT .../outings/:outing?tag=`). Stored blocks at
  least as many as pulled, or `deleted` (an admin deleted it on the service):
  mark it uploaded. If the stored count equals this phone's, it then writes
  the outing's summary. Two phones with the same count may both write; their
  summaries are almost always the same, and any phone that analyses the
  outing and gets a different summary at the same analysis version writes
  its own. Offline: it stays pending and is retried whenever the app is open
  and online.
- After uploads, the next visit (the scan finds the Tag again) confirms them.
  A Tag left before that keeps them unconfirmed: harmless, the next sync by
  any phone uploads again (the service ignores what it has) and confirms.
- The outing being recorded is skipped. Outings with a keyGen the app has no
  key for are skipped.
- The Outings tab shows a line while syncing: which boat, how many outings,
  and pending uploads.

### Outings

- When the app opens and on pull-to-refresh: `GET .../outings?since=` until
  `more` is false; drop deleted ones. The last `seq` is kept. The list is
  built from the summaries in that answer, so it shows without downloading
  any outing.
- An outing is downloaded when it is opened (or already here, if this phone
  pulled it), decoded and analysed on the phone; the result is cached next to
  its sealed blocks. A copy with fewer blocks than the list says is
  downloaded again.
- An outing without a summary, or with one from an older analysis version, is
  downloaded and analysed in the background while the app is open, and this
  phone writes its summary. This also covers a failed summary write and
  outings uploaded by `tag_sync.py`.
- List: by local day, newest first; each row shows boat (from the boats
  record; unknown Tag: "Tag " + last 4 hex), start time, duration, distance.
  Outings with no paddling second (all transport, or no fix at all) are not
  listed.

### Analysis

- Decode blocks in chunk order into seconds: utc, fix, lat, lon, speed (the
  Tag's GPS speed), course, rate (if valid), stroke offsets, transport,
  quality. Seconds with utc 0 are dropped. Missing chunks are gaps.
- Paddling second: fix and not transport.
- Start: first utc; end: the END's utc, else the last second. Duration: end −
  start.
- Distance: sum of great-circle distances between consecutive paddling
  seconds at most 10 s apart; longer gaps add nothing.
- 15 s bins from the start: mean speed over the bin's paddling seconds (at
  least 5, else no point); mean rate over its valid-rate seconds (at least 5).
- Units: km/h, km with two decimals, strokes per minute. Average speed:
  distance over paddling time.

### Outing screen

- Header: boat, date, start–end, duration, distance, average speed.
- Map: the track, each paddling segment coloured by its 15 s speed on a
  five-step scale from the outing's 5th to 95th percentile, with a km/h
  legend; transport seconds in grey; nothing drawn across gaps.
- Charts: speed and stroke rate against time of day, lines broken at gaps.
  Boats other than OC6 show the rate as "não validado" (the parent spec).
- "Exportar FIT" opens the share sheet.

### FIT export

- A FIT activity file written by the package: file_id (activity,
  manufacturer development 255), a timer start event, one record per paddling
  second (timestamp, position in semicircles, cumulative distance, speed,
  cadence = stroke rate rounded when valid), a timer stop event, one lap, one
  session (sport paddling), one activity; header and file CRCs.
- Name: `tagvaa-<boat>-<yyyy-MM-dd-HHmm>.fit`, written to a temporary file for
  the share sheet only.

### Local store

- `Application Support/tagvaa/<team>/`: each outing's sealed blocks, its
  state (pulled, uploaded, confirmed, downloaded), its cached analysis; the
  list's `seq`. File protection until first unlock. Sealed blocks stay sealed
  on disk; positions in the clear exist only in the cache, never in logs.

### Service changes

- `wrangler.toml`: `APPLE_BUNDLE_ID = "com.eleon.tagvaa"`, `APPLE_TEAM_ID =
  "994QVUGPX7"`; tests follow.
- `service/test/serve.js`: the Worker's `handle` over the test fakes on a local
  port, with an endpoint that mints fake Apple identity tokens, so the
  package's service-client tests run against the real handlers.

### Testing

- `swift test` in `ios/TagvaaCore` on the Mac:
  - crypto: every vector in the protocol doc; sealed blobs round-trip and
    refuse another purpose or keyGen;
  - track decoding: the chunk from the C++ encoder that
    `scripts/test_tag_sync.py` uses, plus synthetic tracks with gaps, utc 0,
    transport and no-fix seconds;
  - the sync session against the firmware's own engine,
    `test/host/tag_sim.cpp` (built by the command in its header, driven over
    stdin/stdout): claim, a sync of several outings, confirm only after
    upload, MTU 185 and 247; and, through a test transport between the two, a
    corrupted frame (re-READ) and a BUSY answer;
  - the service client against `service/test/serve.js` under Bun: sign-in,
    create, join, approve, register a Tag, records with a 409, upload,
    summary, list with `since`, download;
  - analysis: distance, bins, percentile scale, gap handling;
  - FIT: a written file read back by `fitdecode` (what
    `scripts/fit_to_csv.py` uses) with CRC checks, values matching.
  Tests that need `tag_sim`'s compiler, Bun or the Python venv are skipped
  with a message when it is missing.
- By hand: the Catalyst app against `bunx wrangler dev` with a bench Tag
  (claim, sync, view, export to Strava); then on the author's iPhone against
  the deployed service; then a second phone joining.

### Distribution

- The plan ends with the author's steps: deploy the service, App Store Connect
  record and TestFlight, publish the privacy policy and put its URL in the
  app. The invite page stays as it is (its test forbids outside links); the
  TestFlight link goes to the crew with the invite.

## Claude's calls (for the author to check)

- The invite fragment, sealed-blob and boats-record formats above.
- 15 s bins (the parent spec allows 15–30 s).
- km/h and km; speed colours relative to each outing, not fixed bands.
- The uploading phone writes the summary when the service stored its block
  count; missing, older or differing summaries are rewritten by whichever
  phone analyses the outing next. Outings download when opened.
- Outings with no paddling second are hidden; transport seconds drawn grey.
- Distance bridges gaps of up to 10 s.
- READ always from chunk 0; three short READs at most.
- A Tag claimed by someone else is ignored until the app leaves the
  foreground; lists refresh each time the app comes to the foreground.
- The Mac build shares the iPhone's bundle id.
- Tag ids in hex, most significant byte first.
- One team: a link to another team is refused while the person is in one;
  an old link restores keys without the service.
- Delete account and, for admins, delete team are in this version; leaving a
  team is not.
- An admin without the admin key on a device works as a member there.
- Admins can rename a boat and change its class; a re-claim replaces the
  Tag's entry.
- TagRecorder's display name changes to `TagRecorder`.

## Left to the builder

- File layout inside the package and the app, view styling, colours, the exact
  Portuguese copy (including the sticker text), icons.
- Retry timings within the limits above, scan parameters, the SwiftUI map
  technique for coloured segments.
- How `serve.js` mints tokens, and how Swift tests start the simulator and the
  server.

## Left to the author

- Deploy the service; App Store Connect and TestFlight; host the privacy
  policy; fill `[contato]` in it.
- Answer export compliance in App Store Connect for this app (it encrypts with
  CryptoKit); the Info.plist key follows the answer.
- A bench test of `m7_track` with `scripts/tag_sync.py` before the app's
  on-device tests.
