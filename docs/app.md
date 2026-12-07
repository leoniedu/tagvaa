# The tagvaa app

An iPhone app (also built for Mac with Mac Catalyst) for a crew whose boats
carry Tags running `m7_track`. Design: [the app spec](superpowers/specs/2026-12-07-tagvaa-app-design.md).

## What this version does

- Sign in with Apple; one team per device.
- An admin creates the team, shares the member link and approves who asks to
  join. Team and member names are sealed with the team key; the service never
  sees them.
- An admin claims a blank Tag in range: names its boat and class, gets the
  sticker text, and the Tag receives the team's keys.
- While the app is open, it finds the team's Tags in range, copies closed
  outings, uploads them, and tells the Tag to forget each one only after the
  service has it. With no internet, outings are still copied; uploads wait.
- Outings: a list by day; each outing with its map coloured by speed, speed
  and stroke-rate charts, and a FIT file to share (Strava, Garmin Connect…).
- Who was in the boat: anyone in the team ticks anyone on an outing; the list
  shows the crew's first names. Someone in the crew can save the outing to
  Apple Health (time, distance, route) with a tap; nothing goes there
  otherwise. Design: [crew tags](superpowers/specs/2026-12-07-crew-tags-design.md).

It is not in this version: background sync, more than one team per device,
re-keying or releasing Tags from the app, Apple token revocation on account
deletion (needed before any App Store release).

## Layout

- `ios/TagvaaCore`: a Swift package with everything that can be tested on a
  Mac: the Tag crypto and formats, the Bluetooth session, the service client,
  sync, analysis and FIT.
- `ios/Tagvaa`: the app (SwiftUI, CoreBluetooth, Keychain), in the same
  generated Xcode project as TagRecorder (`ios/project.yml`).

## Build and test

```sh
make -C ios test      # RecorderCore and TagvaaCore tests
make -C ios build     # both apps, unsigned Mac Catalyst, in /tmp/tagvaa-derived
make -C ios project   # after adding or moving a source file; commit the project
```

TagvaaCore's tests run the firmware's own sync engine (`test/host/tag_sim.cpp`,
built with the system compiler), the service under Bun (`service/test/serve.js`)
and `fitdecode` from `.venv`. A test whose tool is missing is skipped with a
message.

`make -C ios build` refuses to build when the committed `TagRecorder.xcodeproj`
does not match `project.yml`: run `make -C ios project` and commit (or stage)
the project first.

## Running it

The Debug build talks to the service at `http://localhost:8787`:

```sh
cd service && bunx wrangler dev
```

then run the `Tagvaa` scheme from Xcode (My Mac, Designed for iPad / Mac
Catalyst, or an iPhone on the same network with the host changed). Sign in
with Apple needs a signed build with the capability on the App ID; an
unsigned build gets as far as the sign-in screen.

## Checks by hand

1. Mac app against `wrangler dev`, bench Tag with `m7_track`: create a team;
   claim the Tag (boat, class); record an outing; with the app open near the
   Tag, it is copied, uploaded and confirmed (the Tag's LIST shows it
   confirmed after the next visit); open it, check map, charts, distance;
   export the FIT file and import it in Strava.
2. The author's iPhone against the deployed service: the same, on the water.
3. A second phone: open the member link, ask to join, get approved; it lists
   the first phone's outings, opens one, and syncs the Tag too.
4. Offline: copy outings with no internet; they upload when it returns.
5. A cold launch of a signed-in phone opens on the outings, not the sign-in
   screen; on a club Wi-Fi with a login page, it still syncs Tags.
6. Set the phone down near a Tag with outings to copy: the screen stays on,
   the line says what is being copied, and the sync finishes.
7. Two phones near one Tag: after both have synced, neither keeps
   reconnecting to it (the Tag's head unit keeps its link).
8. Bluetooth off, then not allowed in Settings: the Saídas tab says so.
9. Crew: on one phone tick yourself and a teammate on an outing; the other
   phone's list shows both first names; untick the teammate there and it
   goes on both.
10. Health: tick yourself, tap "Salvar no Saúde", allow; the workout shows in
    Saúde and Fitness as paddling with distance and the map; the button now
    reads "Salvo no Saúde". A teammate ticks you on another outing: nothing
    appears in Saúde. Delete the app, reinstall, sign in, open the same
    outing and tap again: Saúde still has one workout for it, with its map,
    and the day's paddle distance is not doubled.

## Author's steps before the crew gets it

1. Deploy the service (`service/README.md`) and set `TAGVAA_SERVICE_HOST` in
   the Release config of `ios/project.yml` to its host; `make -C ios project`.
2. On the App ID `com.eleon.tagvaa`: enable Sign in with Apple, Associated
   Domains and HealthKit. The service serves `/.well-known/apple-app-site-association` for
   team `994QVUGPX7`.
3. Publish `site/privacy.html` (GitHub Pages, from `main`) and set
   `TAGVAA_PRIVACY_URL` to its address.
4. App Store Connect: create the app record, answer the export-compliance
   question (the app uses encryption: ChaCha20-Poly1305 and X25519 for the
   team's data), upload a build, open TestFlight.
5. Send the crew the TestFlight link together with the member link (the
   invite page itself carries no outside links).
6. Before any App Store release: revoke the Apple token on account deletion.
