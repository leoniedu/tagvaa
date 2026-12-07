# Who was in the boat — design

Short design, approved in conversation on 2026-12-07. Extends
[the app design](2026-12-07-tagvaa-app-design.md).

## Why

The Tag records the boat, not the people in it. Knowing who paddled turns the
boat history into each paddler's history, lets the coach compare crews, and
lets a paddler keep their own outings (Apple Health).

## Decided by the author

- Anyone in the team can tag anyone in the team on an outing, themselves
  included, and anyone can untag. No admin or coach is needed.
- Optional: a paddler saves an outing they were in to Apple Health, by a tap.
  Being tagged by a teammate never puts anything in Health by itself.
- A Health workout that duplicates a watch workout of the same session is left
  as it is.

## Approaches

1. **A sealed crew record per outing on the service** (chosen): every phone in
   the team sees the same crew, it survives reinstalls, and Apple Health on a
   paddler's phone picks up outings someone else tagged them in.
2. Crew kept on each phone only: no service change, but nobody else sees it and
   being tagged by a teammate does nothing for you. Rejected.
3. Crew inside the outing's summary blob: one blob fewer, but the summary is
   rewritten by whichever phone analyses the outing, so edits would race with
   analysis. Rejected.

## Design

**Service.** Two columns on `outings`: `crew` (sealed blob, at most 8 KiB) and
`crew_version` (integer, 0 = none). `PUT /v1/teams/:team/outings/:outing/crew`
with `{version, crew}`: any member; succeeds only if `version` is still current,
else 409; bumps the team's change sequence so the outing list delivers it. The
list returns `crew` and `crewVersion` with each outing. The service is not
deployed yet, so the columns go into `0001_init.sql`.

**Record.** Sealed with purpose `crew <outing>`; JSON `{"members": [user ids]}`,
sorted, no duplicates. The service sees that a crew exists and its size, not who.

**Writes.** Toggle one person: read the outing's crew from the list, add or remove
the id, write with the version read; on 409, refresh and retry, three tries (as
the boats record does).

**Who am I.** The user id from sign-in is kept in defaults (`userId`) and cleared
on sign-out and account deletion.

**App.**
- Outing screen: "Quem estava no barco" lists only who was aboard, each with
  a button to take them off. "Eu estava" adds me in one tap; "Adicionar" opens
  a search of the team's members (any word of the name, case and accents
  ignored), who paddles most often first. Ids no longer in the team show as
  "Ex-membro" and stay until someone takes them off. (Changed 2026-12-07 at
  the author's request: a checklist of a large club is unwieldy.)
- Outing list: the crew's first names under the boat.

**Apple Health.**
- Outing screen, when I am in its crew: a "Salvar no Saúde" button. Tapping it
  saves the outing as a workout (paddle sports, outdoor; start, end, distance,
  route from the fixes; metadata external id `tagvaa-<outing>`); the button
  then reads "Salvo no Saúde".
- This phone keeps the outings it saved, per team, in defaults. Unticking
  later leaves the workout; the paddler removes it in Saúde.
- Saving an outing again (after a reinstall, when the button is back)
  replaces the earlier workout rather than adding a second one: the workout,
  its distance and its route carry Health sync identifiers `tagvaa-<outing>`,
  `-distance` and `-route`, versioned by the save time. No read permission is
  needed. (Changed 2026-12-07 at the author's request.)
- Distance goes in as paddle-sports distance, a Health type that needs iOS 18,
  so the app's minimum moves from iOS 17 to iOS 18. Every iPhone that runs
  iOS 17 also runs iOS 18, so no one is left out.
- What goes into the workout (start, end, metres, route points) is a pure
  function in the core, tested there; the HealthKit calls are in the app.
- Write-only permission (workouts, distance, route), asked on the first tap.

**Privacy page.** One paragraph: crew lists are sealed like everything else;
Apple Health gets an outing only when you tap "Salvar no Saúde", and only on
your phone.

## Non-goals

Seat positions, Strava upload, notifications when tagged, saving to Health
automatically.

Stroke rate stays out of the Health workout. Fitness shows "Avg. Cadence" on
paddling workouts, but it is the Apple Watch's step rate over the workout's
time, about two steps per stroke (checked 2026-12-07 against a WorkOutDoors
paddle: 97 steps/min in Health, 48/min cadence in its FIT file, ratio 2.0
minute by minute). Nothing an app writes sets it.

Later (agreed, postponed): read the paddler's heart rate from Health for the
outing's time window and show it with speed and stroke rate, and put it in the
FIT file. This replaces merging stroke rate into a watch workout, which
HealthKit does not allow in a useful way.

## Left to the builder

Layout of the crew editor; how the list row truncates many names.
