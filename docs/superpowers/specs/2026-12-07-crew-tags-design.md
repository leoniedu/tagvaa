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
- Optional: save one's own tagged outings to Apple Health.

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
- Outing screen: "Quem estava no barco", the team's members with a check each;
  tapping toggles. Ids no longer in the team show as "Ex-membro" and stay until
  someone unticks them.
- Outing list: the crew's first names under the boat.

**Apple Health.**
- Settings toggle, off by default: "Salvar no Saúde as saídas em que eu estou".
- On, after each outing-list refresh: an outing whose crew includes me and that
  this phone has not saved is saved as a workout (paddle sports, outdoor; start,
  end, distance, route from the track; metadata external id
  `tagvaa-<outing>`). One saved earlier that no longer includes me is deleted.
- The saved set is kept per team in defaults. Turning the toggle off saves no
  more and deletes nothing.
- Which to save and delete is a pure function in the core, tested there; the
  HealthKit calls are in the app.
- Write-only permission: workouts, distance, route.

**Privacy page.** One paragraph: crew lists are sealed like everything else;
Apple Health gets your outings only if you turn it on, and only on your phone.

## Non-goals

Seat positions, heart rate, reading from Health, Strava upload, notifications
when tagged.

## Left to the builder

Layout of the crew editor; how the list row truncates many names.
