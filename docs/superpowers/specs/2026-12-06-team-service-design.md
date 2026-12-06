# tagvaa team service — design (project 1, step 2)

Status: approved, 2026-12-06. Builds the "Service (Cloudflare)" part of
[team sessions](2026-12-06-team-sessions-design.md) (step 2 of its order of
work), which stays the authority. Tag side: [Tag protocol](../../tag_protocol.md).

## Why

A crew and its coach want every outing of every boat, kept by the team and
readable only by it. The Tags encrypt; the phones pull and decrypt; the
service is where the team's phones meet. It keeps who is in which team and
the ciphertext, and never anything that would let it read a track, a name
or a boat.

## Goals

1. Sign in with Apple; the service's own session token.
2. Teams: create, invite links, joins an admin approves, members, removal,
   roles (admin, member). A person may be in several teams.
3. Tags: register a claim before the phone writes the keys, release, and
   hold an admin's re-key until a team phone carries it to the Tag.
4. Outings: upload what a phone pulled from a Tag, list, download, delete.
5. Hold the team's encrypted records: team name, member names, outing
   summaries, boat records (boats, classes, which Tag was on which boat
   when), key history.
6. Data protection basics: privacy policy, consent recorded at sign-in,
   account deletion, admins delete outings and teams.

## Non-goals (this step)

- Web view, live data, YachtVAA, billing (later projects).
- Push notifications. A newcomer tells an admin (WhatsApp); the app shows
  pending joins when opened.
- Any analysis on the service.
- Uploads from the Python bench client (`scripts/tag_sync.py`).
- Rate limiting beyond the size and count caps below.

## Anti-goals

- The service, or the author running it, able to read a track, a summary,
  a name or a boat.
- A forwarded invite link getting a stranger the team's outings.
- A removed member downloading anything after removal.
- An outing lost because the service said "stored" too early: an upload is
  acknowledged only after R2 and D1 both have it. The phone confirms to the
  Tag only after that.

## Constraints

- Cloudflare free tier: Workers, D1, R2. One crew is far below its limits
  (an hour of paddling is about 62 blocks, 32 KB).
- Same toolchain as Na Água's Worker (`yachtvaa/native/strava-worker`):
  plain JavaScript ES modules, no framework, `export async function handle(request, env, deps)`
  so tests inject fakes, tests with `bun test`, deploys with `bunx wrangler`.
  Bun is installed here; Node is not.
- Sign in with Apple, native: the app gets an identity token (JWT, RS256)
  signed with Apple's keys (`https://appleid.apple.com/auth/keys`); `iss`
  `https://appleid.apple.com`, `aud` the app's bundle id, `sub` the stable
  user id, `exp`. Name and email reach only the app, on first sign-in.
- The app does not exist yet (it grows out of TagRecorder, bundle id
  `com.eleon.tagvaa.recorder` today), so the bundle id and Apple team id are
  configuration, and nothing signs in for real until the app reaches
  sign-in.
- A Tag's store holds 1000 blocks, so no outing is larger than 512,000 bytes.

## Approaches: how outings are stored

| | |
|---|---|
| **A. One R2 object per outing — chosen** | The phone uploads a whole outing once it has pulled all it can. Re-uploads are identical bytes. Simplest; another phone cannot finish a pull someone else half-did, which a ~60 KB, few-second pull makes rare (and each phone resumes its own from disk). |
| B. One R2 object per block | Any phone resumes any partial pull. Thousands of tiny objects and requests for no real gain at this size. |
| C. Blocks as rows in D1 | One store, easy de-duplication. Works at this size, but departs from the approved R2 for tracks and gains nothing. |

## Decided by the author (2026-12-06)

- A newcomer opening an invite link joins only once an admin approves.
- Approach A.
- Proposed by Claude and accepted: Na Água's toolchain; member names
  encrypted with the team key; several teams per person; an invite link
  valid until an admin makes a new one; a deleted account's uploads stay
  with the team (the tracks are the boat owner's); the `workers.dev` address
  for now.

## Design

Everything the phones store here is opaque bytes to the service: encrypted
by the app with team keys, in formats the app plan defines. The service
checks only sizes and, for outings, the block headers it can read.
"Members" below means approved members; a pending request gives access to
nothing.

### Identity and sessions

- `POST /v1/session` `{identityToken, policyVersion}`: verify the Apple
  token (signature against Apple's published keys, `iss`, `aud`, `exp`),
  find or create the user by `sub`, record the accepted policy version and
  time, return a session token: 32 random bytes, base64url. D1 keeps only
  its SHA-256, the user, and when it was last used; unused for 90 days, it
  expires. Every other `/v1` call takes it as `Authorization: Bearer`.
- `DELETE /v1/session`: sign out.
- `DELETE /v1/account`: deletes the user, sessions, memberships and join
  requests. Refused while the user is the last admin of a team that has
  other members (make another admin or delete the team first). Their
  uploads stay with the team. A team left with no members is deleted with
  its data: nobody could read it any more.
- D1 stores no email and no name in the clear: the Apple `sub`, the policy
  acceptance, timestamps.

### Teams, invites and joins

- `POST /v1/teams` `{name, memberName}` (both encrypted): creates a team;
  the creator is its admin.
- `GET /v1/teams`: the caller's teams: id, role, encrypted name, and
  pending if not approved yet.
- Invite links: `https://<service>/j/<code>#<keys>`. The code (16 random
  bytes, base64url) reaches the service; the keys after `#` never do (their
  format belongs to the app plan). `POST /v1/teams/:team/invites` `{role}`
  (admin) makes the team's link for that role and cancels the previous one
  for that role, so a team has at most one member link and one admin link.
  D1 keeps the code's hash, team, role, maker, time.
- `GET /j/<code>` serves a short page (open in the app / get the app), and
  `/.well-known/apple-app-site-association` makes iOS open `/j/*` in the app.
- `POST /v1/join` `{code, memberName}`: a join request for the link's team
  and role, pending. Repeating it updates the same request. A member who
  opens an admin link makes a request to become admin. A cancelled code is
  refused.
- `GET /v1/teams/:team/members` (members): approved members with role,
  encrypted name, joined time; for admins also pending requests.
- `POST /v1/teams/:team/requests/:user` `{approve: true|false}` (admin).
- `DELETE /v1/teams/:team/members/:user` (admin, or the user to leave):
  effective at once for downloads; rotating keys is the app's job (parent
  spec). The last admin cannot be removed or leave while others remain.
- `PUT /v1/teams/:team/name` (admin), `PUT /v1/teams/:team/members/me/name`
  (the member): replace the encrypted name.
- `DELETE /v1/teams/:team` (admin): the team, its outings (R2 and D1), Tags,
  records and invites.

### Team records

- Key history and boat records: one encrypted record each per team, written
  by admins, read by members. Each carries a version; a write names the
  version it replaces and gets 409 if someone wrote in between, so two
  admins cannot silently overwrite each other.
  `GET/PUT /v1/teams/:team/records/keys`, `.../records/boats`.
- Outing summaries: one per outing, written by any member (whoever uploaded
  or re-analysed it), returned with the outing list.
- Small encrypted records live in D1, not R2, so the outing list is one
  request. Caps: name 512 bytes, summary 8 KB, boat records 64 KB, key
  history 16 KB.

### Tags

- `PUT /v1/teams/:team/tags/:tag` `{keyGen}` (admin): register a claim (tag =
  the 6-byte Tag id, hex). The app does this before CLAIM_KEYS (protocol
  doc). `DELETE` (admin): released.
- `PUT /v1/teams/:team/tags/:tag/rekey` `{toKeyGen, sealed}` (admin): the
  sealed REKEY request (96 bytes) for a team phone to carry.
- `GET /v1/teams/:team/tags` (members): each Tag's id, keyGen, pending
  re-key if any, last seen time.
- `POST /v1/teams/:team/tags/:tag/seen` `{keyGen}` (members): a phone saw the
  Tag at this keyGen; a pending re-key with `toKeyGen <= keyGen` is cleared.
- The service cannot tell who really holds a Tag, so the same Tag id may be
  registered in more than one team (a Tag reset by cable and claimed again),
  and an upload is not checked against the team's registered Tags.

### Outings

- `PUT /v1/teams/:team/outings/:outing?tag=<tag>` (members): the body is the
  outing's sealed blocks, 512 bytes each, in chunk order, missing chunks left
  out. The service checks: length a multiple of 512, at most 1000 blocks,
  every block's type `0xA7`, and its outingId equals `:outing`. It stores the
  body at R2 `outings/<team>/<outing>`, then records the outing in D1
  (team, outing, tag, blocks, bytes, uploaded time, uploader). If the outing
  exists, the upload replaces it only if it has more blocks; either way the
  answer is 200 with the blocks stored, and the phone may confirm to the Tag.
- `PUT /v1/teams/:team/outings/:outing/summary` (members).
- `GET /v1/teams/:team/outings?since=<n>` (members): changes since a
  number the previous answer gave: outings added or changed (with summary)
  and outings deleted. The phone keeps its list and asks only for changes.
- `GET /v1/teams/:team/outings/:outing` (members): the R2 bytes.
- `DELETE /v1/teams/:team/outings/:outing` (admin): R2 and D1; it shows as
  deleted in the changes.
- Outings are kept until an admin deletes them or the team is deleted.
- Per team: at most 1 GB in R2 (413 beyond). Per user: at most 20 teams.
  Per team: at most 50 pending join requests.

### Privacy policy

- `site/privacy.html`, pt-BR, like Na Água's: what is stored (Apple user id,
  memberships and roles, Tag ids, upload times and sizes, ciphertext), what
  is never stored (email, names in the clear, keys), that the author cannot
  read tracks, who decides on tracking (the boat's owner), account and
  outing deletion, the malicious-update limit of the parent spec. The
  contact line is left for the author to fill in.

### Testing and deployment

- `service/` at the repo root: `wrangler.toml`, the Worker, `migrations/`
  for the D1 schema, tests.
- Tests run on `bun test` with fakes: D1 over `bun:sqlite` (the same SQL
  migrations), R2 as a map, Apple's keys from an RSA key pair the test makes
  and signs tokens with.
- `bunx wrangler dev` runs it locally with local D1 and R2.
- Deploying (creating the D1 database and R2 bucket, `wrangler deploy`)
  needs the author's Cloudflare login and waits until the app reaches
  sign-in; the plan ends with the steps, not with a deploy.

## Claude's calls while writing (for the author to check)

- Summaries, names, boat records and key history in D1, not R2 as the
  parent spec says, so the outing list is one request; still ciphertext.
- Session tokens: random, hashed in D1, expire after 90 days unused.
- The last admin cannot leave, be removed or delete their account while
  others remain; a team left with no members is deleted.
- An admin can delete the whole team.
- A Tag id may be registered in several teams; uploads are not checked
  against registered Tags.
- A re-upload replaces an outing only if it has more blocks.
- The list is a feed of changes since the phone's last ask, deletions
  included.
- Consent: the policy version is recorded at each sign-in.
- Outings are kept until an admin deletes them.
- The caps: 1 GB per team, 20 teams per person, 50 pending joins per team,
  and the record sizes above.
- The privacy policy in pt-BR only.

## Left to the builder

- Module layout, routing, error body shape, page sizes, how Apple's keys
  are cached.
- The exact D1 schema and indexes, the change counter behind `since`.
- The R2 key layout beyond `outings/<team>/<outing>`.
- The `/j/` page's wording and look.
