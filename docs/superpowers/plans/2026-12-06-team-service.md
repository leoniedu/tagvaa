# Team service Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The tagvaa Cloudflare Worker: Sign in with Apple, teams with admin-approved joins, Tags and re-keys, and encrypted outings and records the service can never read, tested locally and ready to deploy.

**Architecture:** One Worker in plain JavaScript under `service/`, a route table dispatching to one module per area (auth, teams, records, tags, outings, pages). D1 holds accounts, teams and small encrypted records; R2 holds each outing's sealed blocks as one object. Everything runs under `bun test` against an in-memory D1 over `bun:sqlite` (the same migration SQL), a Map-backed R2 and a test Apple key pair.

**Tech Stack:** Cloudflare Workers, D1, R2; JavaScript ES modules, no npm dependencies; WebCrypto; `bun test` (Bun 1.3); `bunx wrangler`.

**Spec:** `docs/superpowers/specs/2026-12-06-team-service-design.md` (parent: `docs/superpowers/specs/2026-12-06-team-sessions-design.md`; Tag side: `docs/tag_protocol.md`).

## Global Constraints

- Plain JavaScript ES modules, no framework, no npm dependencies, no `package.json`. Tests: `cd service && bun test`.
- Entry `service/src/worker.js`: `export default { fetch(request, env) { return handle(request, env, { fetch: globalThis.fetch, now: Date.now }) } }` and `export async function handle(request, env, deps)`; `deps.now()` is ms since epoch; nothing else reads the clock or calls `fetch` directly.
- Bindings: `DB` (D1), `OUTINGS` (R2). Vars: `APPLE_BUNDLE_ID = "com.eleon.tagvaa.recorder"`, `APPLE_TEAM_ID`.
- Every error answer is JSON `{"error": "<code>"}`: 400 `bad_request`, 401 `unauthorized` (no or bad session) or `bad_token` (Apple token), 403 `forbidden`, 404 `not_found`, 405 `method_not_allowed`, 409 `conflict` / `last_admin` / `too_many_teams` / `too_many_requests`, 413 `too_large`, 500 `internal`. Successes are 200 with JSON, except outing download (bytes) and the two pages.
- Ids: user and team ids are 16 random bytes in base64url (22 characters); session tokens 32 random bytes and invite codes 16, base64url, stored only as SHA-256 hex. `:outing` is the 16 lowercase hex digits of the u64 outingId (block bytes 12–19, little-endian), as `scripts/tag_sync.py` prints it; `:tag` is 12 lowercase hex digits, the Tag id as `tag_sync.py` prints it without the colons.
- Encrypted records travel in JSON as standard base64 and sit in D1 as base64 TEXT (D1 and `bun:sqlite` return BLOB columns differently). Size caps apply to the decoded bytes.
- Times are integer ms since epoch, in D1 and in JSON.
- "Member" means approved member: a pending requester gets 403 on every `/v1/teams/:team/...` route.
- Never log request bodies, tokens or codes.
- Limits (`service/src/limits.js`): `SESSION_IDLE_MS = 90 days`, `NAME_MAX = 512`, `SUMMARY_MAX = 8192`, `BOATS_MAX = 65536`, `KEYS_MAX = 16384`, `BLOCK = 512`, `OUTING_BLOCKS_MAX = 1000`, `TEAM_BYTES_MAX = 1_000_000_000`, `TEAMS_PER_USER = 20` (teams joined or asked to join), `PENDING_PER_TEAM = 50`, `LIST_PAGE = 500`, `APPLE_KEYS_TTL_MS = 1 hour`, `REKEY_SEALED = 96` (the REKEY payload: 12-byte nonce + 84).
- Conventional commits ending with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`. Never push. No deploy: deploying needs the author's Cloudflare login.

## Review Focus

1. A phone re-uploads an outing an admin already deleted (it had not confirmed to the Tag yet): the outing must stay deleted, and the answer must be 200 so the phone confirms and the Tag can let it go. Test: Task 8 `re-upload of a deleted outing stays deleted`.
2. R2 fails while storing an upload: no D1 row and a non-200 answer, so the phone does not confirm and the Tag keeps the outing. Test: Task 8 `failed R2 write records nothing`.
3. A removed member's session is still valid: every team route must check membership per request, so their next download is refused. Test: Task 5 `removed member is refused at once`.
4. An admin makes a new invite link: the old code must stop working even for someone who already had it. Test: Task 4 `new link cancels the old one`.
5. More changes than one page: the phone following `more` and `seq` must get every outing exactly once, including one changed while it was paging. Test: Task 8 `changes page without gaps`.

## Reference: API

`ctx` is `{ request, env, deps, url, params, user }`; `user` is `{ id }` on signed-in routes; `params` are the path's named groups. Blob fields (`name`, `memberName`, `body`, `summary`, `sealed`) are base64.

| Method, path | Who | Body → answer | Handler |
|---|---|---|---|
| `GET /v1/health` | anyone | → `{ok: true}` | `worker.js` |
| `POST /v1/session` | anyone | `{identityToken, policyVersion}` → `{token, user}` | `auth.signIn` |
| `DELETE /v1/session` | signed in | → `{ok: true}` | `auth.signOut` |
| `DELETE /v1/account` | signed in | → `{ok: true}` | `teams.deleteAccount` |
| `POST /v1/teams` | signed in | `{name, memberName}` → `{team}` | `teams.createTeam` |
| `GET /v1/teams` | signed in | → `{teams: [{team, role, name, pending}]}` | `teams.listTeams` |
| `POST /v1/join` | signed in | `{code, memberName}` → `{team, status: "pending" \| "member"}` | `teams.join` |
| `POST /v1/teams/:team/invites` | admin | `{role}` → `{code, url}` | `teams.makeInvite` |
| `GET /v1/teams/:team/members` | member | → `{members: [{user, role, name, joinedAt}], requests: [{user, role, name, at}]}` (`requests` only for admins) | `teams.listMembers` |
| `POST /v1/teams/:team/requests/:user` | admin | `{approve}` → `{status: "approved" \| "rejected"}` | `teams.decideRequest` |
| `DELETE /v1/teams/:team/members/:user` | admin, or the user | → `{ok: true}` | `teams.removeMember` |
| `PUT /v1/teams/:team/name` | admin | `{name}` → `{ok: true}` | `teams.renameTeam` |
| `PUT /v1/teams/:team/members/me/name` | member | `{name}` → `{ok: true}` | `teams.renameMe` |
| `DELETE /v1/teams/:team` | admin | → `{ok: true}` | `teams.removeTeam` |
| `GET /v1/teams/:team/records/:kind` | member | → `{version, body}` (`0`, `null` if none) | `records.getRecord` |
| `PUT /v1/teams/:team/records/:kind` | admin | `{version, body}` → `{version}` | `records.putRecord` |
| `GET /v1/teams/:team/tags` | member | → `{tags: [{tag, keyGen, rekey: {toKeyGen, sealed} \| null, lastSeen}]}` | `tags.listTags` |
| `PUT /v1/teams/:team/tags/:tag` | admin | `{keyGen}` → `{ok: true}` | `tags.registerTag` |
| `DELETE /v1/teams/:team/tags/:tag` | admin | → `{ok: true}` | `tags.releaseTag` |
| `PUT /v1/teams/:team/tags/:tag/rekey` | admin | `{toKeyGen, sealed}` → `{ok: true}` | `tags.putRekey` |
| `POST /v1/teams/:team/tags/:tag/seen` | member | `{keyGen}` → `{ok: true}` | `tags.seen` |
| `PUT /v1/teams/:team/outings/:outing?tag=<tag>` | member | raw blocks → `{blocks}` or `{blocks: 0, deleted: true}` | `outings.upload` |
| `GET /v1/teams/:team/outings/:outing` | member | → the bytes | `outings.download` |
| `DELETE /v1/teams/:team/outings/:outing` | admin | → `{ok: true}` | `outings.removeOuting` |
| `PUT /v1/teams/:team/outings/:outing/summary` | member | `{summary}` → `{ok: true}` | `outings.putSummary` |
| `GET /v1/teams/:team/outings?since=<n>` | member | → `{seq, more, outings: [{outing, tag, blocks, bytes, uploadedAt, uploadedBy, summary}], deleted: [outing]}` | `outings.listOutings` |
| `GET /j/:code` | anyone | → HTML | `pages.invitePage` |
| `GET /.well-known/apple-app-site-association` | anyone | → JSON | `pages.aasa` |

Path groups: `team` and `user` `[A-Za-z0-9_-]{22}`, `outing` `[0-9a-f]{16}`, `tag` `[0-9a-f]{12}`, `kind` `keys|boats`, `code` `[A-Za-z0-9_-]{22}`. A path that matches no pattern is 404; a pattern with another method is 405.

---

### Task 1: Scaffold, router and test fakes

**Files:**
- Create: `service/wrangler.toml`, `service/migrations/0001_init.sql`, `service/src/limits.js`, `service/src/http.js`, `service/src/worker.js`, `service/test/fakes.js`
- Modify: `.gitignore` (add `service/.wrangler/`)
- Test: `service/test/worker.test.js`

**Interfaces:**
- Produces (`http.js`): `class HttpError(status, code)`; `json(status, value) → Response`; `fail(status, code) → Response`; `async readJson(request) → object` (400 unless a JSON object); `checkBlob(value, max) → string` (400 unless non-empty valid base64, 413 if decoded longer than `max`; returns `value`); `toB64(bytes)`, `fromB64(string) → Uint8Array`; `randomToken(nBytes) → base64url string`; `async sha256Hex(text) → string`.
- Produces (`worker.js`): `ROUTES`, an array of `{ method, path: RegExp with named groups, handler: async ctx → Response, auth: boolean }`, that later tasks append to; `handle` turns a thrown `HttpError` into `fail(...)` and anything else into 500 `internal`.
- Produces (`fakes.js`): `fakeD1()` with `prepare(sql).bind(...values)` and `.first(column?)` (row, the column's value, or `null`), `.all()` (`{results}`), `.run()` (`{meta: {changes}}`), and `batch(statements)` (one transaction), over `bun:sqlite`, with every `service/migrations/*.sql` applied in name order; `fakeR2()` with `put(key, bytes)`, `get(key)` (`null` or `{ size, arrayBuffer() }`), `delete(key | keys)`, `list({prefix, cursor})` (`{objects: [{key}], truncated, cursor}`), `keys()` for tests, and `failPuts = true` making `put` throw.

- [ ] **Step 1: Write the failing test** (`service/test/worker.test.js`)

```js
test("unknown path is a JSON 404", async () => {
  const res = await handle(new Request("https://svc.test/nope"), env(), deps())
  expect(res.status).toBe(404)
  expect(await res.json()).toEqual({ error: "not_found" })
})
test("known path, wrong method is 405", async () => {
  const res = await handle(new Request("https://svc.test/v1/health", { method: "POST" }), env(), deps())
  expect(res.status).toBe(405)
})
test("health answers", async () => {
  expect(await (await handle(new Request("https://svc.test/v1/health"), env(), deps())).json()).toEqual({ ok: true })
})
test("a handler's unexpected error is a 500 without details", async () => { /* push a route whose handler throws new Error("secret"); body is {error:"internal"} */ })
test("fake D1 has the schema", () => {
  const names = env().DB.prepare("SELECT name FROM sqlite_master WHERE type = 'table' ORDER BY name").all().results.map(r => r.name)
  expect(names).toEqual(["invites", "members", "outings", "records", "requests", "sessions", "tags", "teams", "users"])
})
```

- [ ] **Step 2: Run** `cd service && bun test test/worker.test.js`. Expected: FAIL, modules not found.

- [ ] **Step 3: Write the schema** `service/migrations/0001_init.sql`, exactly:

```sql
CREATE TABLE users (id TEXT PRIMARY KEY, apple_sub TEXT NOT NULL UNIQUE, policy_version TEXT NOT NULL,
  policy_at INTEGER NOT NULL, created_at INTEGER NOT NULL);
CREATE TABLE sessions (token_hash TEXT PRIMARY KEY, user_id TEXT NOT NULL, last_used INTEGER NOT NULL);
CREATE INDEX sessions_user ON sessions(user_id);
CREATE TABLE teams (id TEXT PRIMARY KEY, name TEXT NOT NULL, change_seq INTEGER NOT NULL DEFAULT 0,
  created_at INTEGER NOT NULL);
CREATE TABLE members (team_id TEXT NOT NULL, user_id TEXT NOT NULL,
  role TEXT NOT NULL CHECK (role IN ('admin', 'member')), name TEXT NOT NULL, joined_at INTEGER NOT NULL,
  PRIMARY KEY (team_id, user_id));
CREATE INDEX members_user ON members(user_id);
CREATE TABLE requests (team_id TEXT NOT NULL, user_id TEXT NOT NULL,
  role TEXT NOT NULL CHECK (role IN ('admin', 'member')), name TEXT NOT NULL, at INTEGER NOT NULL,
  PRIMARY KEY (team_id, user_id));
CREATE INDEX requests_user ON requests(user_id);
CREATE TABLE invites (code_hash TEXT PRIMARY KEY, team_id TEXT NOT NULL,
  role TEXT NOT NULL CHECK (role IN ('admin', 'member')), made_by TEXT NOT NULL, made_at INTEGER NOT NULL,
  UNIQUE (team_id, role));
CREATE TABLE records (team_id TEXT NOT NULL, kind TEXT NOT NULL CHECK (kind IN ('keys', 'boats')),
  version INTEGER NOT NULL, body TEXT NOT NULL, PRIMARY KEY (team_id, kind));
CREATE TABLE tags (team_id TEXT NOT NULL, tag_id TEXT NOT NULL, key_gen INTEGER NOT NULL, rekey_to INTEGER,
  rekey_sealed TEXT, last_seen INTEGER, PRIMARY KEY (team_id, tag_id));
CREATE TABLE outings (team_id TEXT NOT NULL, outing_id TEXT NOT NULL, tag_id TEXT NOT NULL,
  blocks INTEGER NOT NULL, bytes INTEGER NOT NULL, uploaded_at INTEGER NOT NULL, uploaded_by TEXT NOT NULL,
  summary TEXT, deleted INTEGER NOT NULL DEFAULT 0, seq INTEGER NOT NULL, PRIMARY KEY (team_id, outing_id));
CREATE INDEX outings_seq ON outings(team_id, seq);
```

- [ ] **Step 4: Implement** `limits.js` (the Global Constraints values), `http.js`, `worker.js` with the `/v1/health` route, `fakes.js`, and `service/wrangler.toml`: `name = "tagvaa-service"`, `main = "src/worker.js"`, `compatibility_date = "2026-12-01"`, `[vars]` `APPLE_BUNDLE_ID`, `APPLE_TEAM_ID = ""`; `[[d1_databases]]` `binding = "DB"`, `database_name = "tagvaa"`, `database_id = "set-at-deploy"`, `migrations_dir = "migrations"`; `[[r2_buckets]]` `binding = "OUTINGS"`, `bucket_name = "tagvaa-outings"`.

- [ ] **Step 5: Run** `cd service && bun test`. Expected: 5 pass.

- [ ] **Step 6: Commit** `feat(service): Worker scaffold, router, schema and test fakes`.

### Task 2: Apple identity tokens

**Files:**
- Create: `service/src/apple.js`
- Modify: `service/test/fakes.js`
- Test: `service/test/apple.test.js`

**Interfaces:**
- Consumes: `HttpError`, `APPLE_KEYS_TTL_MS`.
- Produces: `async verifyAppleToken(token, { bundleId, now, fetch }) → sub` (throws `HttpError(401, "bad_token")` on any failure). Keys come from `https://appleid.apple.com/auth/keys`, cached in the module for `APPLE_KEYS_TTL_MS`, fetched again (once per call) when the token's `kid` is unknown.
- Produces (`fakes.js`): `makeApple(bundleId)` → `{ fetch, calls, token(claims = {}, { kid, key, alg } = {}) }`: its own RSA-2048 key under a fresh `kid`; `fetch` serves its JWKS and counts calls; `token` signs RS256 with defaults `iss: "https://appleid.apple.com"`, `aud: bundleId`, `sub: "apple-sub-1"`, `exp` 10 minutes ahead of the `now` it is given.

- [ ] **Step 1: Write the failing tests:** `valid token gives the sub`; `token for another app is refused` (`aud: "com.other"` → 401 `bad_token`); `expired token is refused`; `wrong issuer is refused`; `signature by another key under the same kid is refused`; `alg other than RS256 is refused` (`alg: "HS256"` and `"none"`); `malformed tokens are refused` (`"a.b"`, `"x.y.z"`, empty); `keys are fetched once for two tokens` (`calls === 1`); `a new kid fetches the keys again`.
- [ ] **Step 2: Run** `cd service && bun test test/apple.test.js`. Expected: FAIL.
- [ ] **Step 3: Implement** `verifyAppleToken`: three base64url parts; header `alg === "RS256"`; key by `kid`, imported as JWK for `RSASSA-PKCS1-v1_5` / `SHA-256`; verify over `header.payload`; then `iss`, `aud === bundleId`, `exp * 1000 > now()`, `sub` a non-empty string.
- [ ] **Step 4: Run** `cd service && bun test`. Expected: all pass.
- [ ] **Step 5: Commit** `feat(service): verify Sign in with Apple tokens`.

### Task 3: Sessions

**Files:**
- Create: `service/src/auth.js`
- Modify: `service/src/worker.js` (routes; call `authenticate` for `auth: true` routes), `service/test/fakes.js`
- Test: `service/test/auth.test.js`

**Interfaces:**
- Consumes: `verifyAppleToken`, http helpers, `SESSION_IDLE_MS`.
- Produces: `signIn(ctx)`, `signOut(ctx)`; `async authenticate(request, env, deps) → { id }` (401 `unauthorized`; a session unused for longer than `SESSION_IDLE_MS` is deleted and refused; a good one gets `last_used = now`).
- Produces (`fakes.js`): `makeService()` → `{ env, deps, clock, apple, call(method, path, { token, json, body } = {}) → { status, json, bytes, headers }, signIn(sub = "apple-sub-1") → { token, user } }`, with `env` `{ DB: fakeD1(), OUTINGS: fakeR2(), APPLE_BUNDLE_ID: "com.eleon.tagvaa.recorder", APPLE_TEAM_ID: "ABCDE12345" }`, `clock.ms` starting at `1_765_000_000_000` and `deps.now = () => clock.ms`.

- [ ] **Step 1: Write the failing tests:**
  - `sign-in creates one user per Apple sub` (two sign-ins, same `user`; another sub, another `user`).
  - `only the token's hash is stored` (`sessions.token_hash === sha256Hex(token)`, and no column holds the token).
  - `policy version is recorded at each sign-in` (`"1"`, then `"2"` with `policy_at` = the clock).
  - `sign-in needs a policy version` (missing, empty or over 32 characters → 400).
  - `bad Apple token is 401 bad_token`.
  - `authenticate refuses no, malformed and unknown bearers` (401 `unauthorized`).
  - `a session expires after 90 days unused` (`clock.ms += SESSION_IDLE_MS + 1` → 401, row gone) and `use keeps it alive` (use at day 80, then day 160 still works).
  - `sign-out ends the session`.
- [ ] **Step 2: Run** `cd service && bun test test/auth.test.js`. Expected: FAIL.
- [ ] **Step 3: Implement** `auth.js` and the routes `POST /v1/session` (`auth: false`) and `DELETE /v1/session`. New users get `randomToken(16)` ids.
- [ ] **Step 4: Run** `cd service && bun test`. Expected: all pass.
- [ ] **Step 5: Commit** `feat(service): sessions from Apple sign-in`.

### Task 4: Teams, invites and joins

**Files:**
- Create: `service/src/teams.js`
- Modify: `service/src/worker.js`, `service/test/fakes.js`
- Test: `service/test/teams.test.js`

**Interfaces:**
- Consumes: `authenticate` via the router, http helpers, limits.
- Produces: `createTeam`, `listTeams`, `makeInvite`, `join`, `listMembers`, `decideRequest`; `async requireMember(ctx) → role` and `async requireAdmin(ctx)` (403 `forbidden`) for `ctx.params.team`, used by Tasks 5–8.
- Produces (`fakes.js`): `enc(text) → base64` for test blobs; `async makeTeam(svc) → { team, admin: { token, user } }`; `async addMember(svc, t, sub, role = "member") → { token, user }` (invite, join, approve).
- An invite answers `url: "<request origin>/j/<code>"`. A join stores the request with the link's role. Approving inserts the member, or raises an existing member to admin; the request is deleted either way.

- [ ] **Step 1: Write the failing tests:**
  - `the creator is the team's admin` (`GET /v1/teams` → `[{team, role: "admin", name, pending: false}]`).
  - `names are capped` (`memberName` of 513 bytes → 413; not base64 → 400).
  - `twenty teams at most` (21st create or join → 409 `too_many_teams`).
  - `only admins make links` (member → 403).
  - `new link cancels the old one` (Review Focus 4: second `POST invites {role: "member"}`; joining with the first code → 404, with the second → pending).
  - `a join waits for an admin`: `{status: "pending"}`; the newcomer's `GET /v1/teams` shows `pending: true`; the newcomer's `GET members` → 403; the admin's `requests` lists them with the encrypted name.
  - `approving makes a member, rejecting forgets the request`.
  - `members do not see requests` (no `requests` key for a member).
  - `a member opening an admin link asks to become admin` (approve → role `admin`).
  - `joining again updates the same request` (one row, new name).
  - `a member opening a member link is already in` (`status: "member"`, no request).
  - `fifty pending requests at most` (51st → 409 `too_many_requests`).
- [ ] **Step 2: Run** `cd service && bun test test/teams.test.js`. Expected: FAIL.
- [ ] **Step 3: Implement** the handlers and routes.
- [ ] **Step 4: Run** `cd service && bun test`. Expected: all pass.
- [ ] **Step 5: Commit** `feat(service): teams, invite links and admin-approved joins`.

### Task 5: Leaving, removal, names and deletion

**Files:**
- Modify: `service/src/teams.js`, `service/src/worker.js`
- Test: `service/test/membership.test.js`

**Interfaces:**
- Consumes: `requireMember`, `requireAdmin`, `makeTeam`, `addMember`.
- Produces: `removeMember`, `renameTeam`, `renameMe`, `removeTeam`, `deleteAccount`; `async deleteTeamData(env, team)`: every R2 object under `outings/<team>/` (listing page by page), then every D1 row of the team, in one `batch`.
- Rules: the last admin cannot be removed or leave while other members remain (409 `last_admin`); a member leaving or removed so the team has no members deletes the team's data; `DELETE /v1/account` is refused with 409 `last_admin` if that rule bites in any of the user's teams, and otherwise deletes the user, their sessions, memberships and requests, and any team left empty. Outings they uploaded stay.

- [ ] **Step 1: Write the failing tests:**
  - `removed member is refused at once` (Review Focus 3: admin removes M; M's same token on `GET members` → 403).
  - `members cannot remove others` (403) and `anyone can leave`.
  - `the last admin cannot leave a team with others` (409 `last_admin`), `but can once there is another admin`.
  - `the last member leaving deletes the team` (seed `env.OUTINGS.put("outings/<team>/0000000000000001", ...)` and a `records` row; after leaving: R2 has no key with that prefix, no D1 row has that `team_id`).
  - `renames`: admin renames the team (member → 403); a member renames themself; caps 512 → 413.
  - `an admin deletes the team` (member → 403; afterwards every member's `GET /v1/teams` lacks it).
  - `account deletion`: refused as the last admin of a team with others; otherwise the token is 401 afterwards, the user row and memberships are gone, an empty team is deleted, and an `outings` row with `uploaded_by` = that user is still there.
- [ ] **Step 2: Run** `cd service && bun test test/membership.test.js`. Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `cd service && bun test`. Expected: all pass.
- [ ] **Step 5: Commit** `feat(service): leave, remove, rename and delete teams and accounts`.

### Task 6: Team records

**Files:**
- Create: `service/src/records.js`
- Modify: `service/src/worker.js`
- Test: `service/test/records.test.js`

**Interfaces:**
- Consumes: `requireMember`, `requireAdmin`, `checkBlob`, `KEYS_MAX`, `BOATS_MAX`.
- Produces: `getRecord`, `putRecord`. A write names the version it replaces (`0` for none) and succeeds only if that is still current, done as one conditional statement, never read-then-write: `INSERT … ON CONFLICT DO NOTHING` for version 0, `UPDATE … SET version = version + 1 … WHERE version = ?` otherwise; `meta.changes === 0` → 409 `conflict`.

- [ ] **Step 1: Write the failing tests:** `no record yet is version 0` (`{version: 0, body: null}`); `an admin writes, members read` (`PUT {version: 0}` → `{version: 1}`; member `GET` → same body); `members cannot write` (403); `a stale write is refused` (two admins both `PUT {version: 1}`: first → 2, second → 409 `conflict`, body is the first's); `caps` (keys 16385 → 413, boats 65537 → 413, boats 65536 OK); `unknown kind is 404`.
- [ ] **Step 2: Run** `cd service && bun test test/records.test.js`. Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `cd service && bun test`. Expected: all pass.
- [ ] **Step 5: Commit** `feat(service): versioned encrypted team records`.

### Task 7: Tags and re-keys

**Files:**
- Create: `service/src/tags.js`
- Modify: `service/src/worker.js`
- Test: `service/test/tags.test.js`

**Interfaces:**
- Consumes: `requireMember`, `requireAdmin`, `checkBlob`, `REKEY_SEALED`.
- Produces: `listTags`, `registerTag`, `releaseTag`, `putRekey`, `seen`. `keyGen` and `toKeyGen` are integers 1 to 2^32−1 (else 400). A re-key needs `sealed` of exactly 96 bytes (else 400) and `toKeyGen` above the Tag's `keyGen` (else 409 `conflict`). `seen` sets `key_gen` and `last_seen`, and clears a re-key whose `toKeyGen <= keyGen`. Registering an already registered Tag updates its `keyGen` and keeps its re-key.

- [ ] **Step 1: Write the failing tests:** `an admin registers a Tag, members list it` (`{tag, keyGen: 1, rekey: null, lastSeen: null}`); `members cannot register or release` (403); `a re-key waits for a phone` (listed with `toKeyGen` and `sealed`); `re-key checks` (95 bytes → 400; `toKeyGen` 1 when `keyGen` is 1 → 409); `seen at the new keyGen clears the re-key` and `seen at the old keyGen keeps it` (with `lastSeen` = the clock); `seen on an unregistered Tag is 404`; `release removes it`; `the same Tag id in two teams` (both register, both list).
- [ ] **Step 2: Run** `cd service && bun test test/tags.test.js`. Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `cd service && bun test`. Expected: all pass.
- [ ] **Step 5: Commit** `feat(service): Tags, claims and pending re-keys`.

### Task 8: Outings

**Files:**
- Create: `service/src/outings.js`
- Modify: `service/src/worker.js`, `service/test/fakes.js`
- Test: `service/test/outings.test.js`

**Interfaces:**
- Consumes: `requireMember`, `requireAdmin`, `checkBlob`, limits.
- Produces: `upload`, `download`, `removeOuting`, `putSummary`, `listOutings`. R2 key `outings/<team>/<outing>`.
- Produces (`fakes.js`): `makeBlocks(outing, n) → Uint8Array` (`n` × 512 bytes; byte 0 `0xA7`, byte 1 `1`, bytes 12–19 the outingId little-endian, bytes 20–23 the chunk index, the rest filler).
- Change feed, exactly: every write to an outing row (upload, summary, delete) runs in one `env.DB.batch` as `UPDATE teams SET change_seq = change_seq + 1 WHERE id = ?1` followed by the row write with `seq = (SELECT change_seq FROM teams WHERE id = ?1)`. `listOutings` takes `since` (default 0; anything but a non-negative integer → 400) and returns rows with `seq > since` ordered by `seq`, at most `LIST_PAGE`; deleted rows go to `deleted`; the answer's `seq` is the last returned row's `seq` (or `since` if none) and `more` is whether the page was full.
- Upload, in order: member check; `tag` query matches `[0-9a-f]{12}` (else 400); the body is a non-zero multiple of 512 bytes (else 400), at most 1000 blocks (else 413), every block's byte 0 is `0xA7` and its outingId is `:outing` (else 400); an existing deleted row → `{blocks: 0, deleted: true}` with nothing stored; an existing row with at least as many blocks → `{blocks: <existing>}` with nothing stored; the team's stored bytes (rows not deleted, without this outing's old size) plus this upload over `TEAM_BYTES_MAX` → 413; R2 `put`; then the D1 row (summary kept); `{blocks: n}`.
- Delete: R2 object removed; the row kept as `deleted = 1`, `blocks = 0`, `bytes = 0`, `summary = NULL`, new `seq`. Download and summary of a deleted or missing outing → 404.

- [ ] **Step 1: Write the failing tests:**
  - `an upload is stored as sent` (R2 bytes equal the body; listed with `tag`, `blocks`, `bytes`, `uploadedBy`).
  - `upload checks` (1000 bytes → 400; empty → 400; 1001 blocks → 413; byte 0 changed in block 2 → 400; a block of another outing → 400; no or bad `tag` → 400; outsider and pending requester → 403).
  - `a smaller or equal re-upload changes nothing` (`{blocks: 3}` back for a 2-block upload after a 3-block one; R2 unchanged) and `a larger one replaces it`.
  - `failed R2 write records nothing` (Review Focus 2: `env.OUTINGS.failPuts = true` → 500 `internal`; list is empty).
  - `re-upload of a deleted outing stays deleted` (Review Focus 1: admin deletes; the same upload → 200 `{blocks: 0, deleted: true}`; R2 has no object; the list's `deleted` holds it).
  - `only admins delete` (403) and `a deleted outing is gone` (download 404, R2 empty).
  - `download returns the bytes` (`content-type: application/octet-stream`).
  - `summaries` (member writes, list carries it; 8193 bytes → 413; missing outing → 404).
  - `the list returns only changes` (`since` from the first answer; nothing new → empty with the same `seq`; a new summary brings that outing back).
  - `changes page without gaps` (Review Focus 5: 501 uploads; page 1 has 500 and `more: true`; a summary written to outing 1 before page 2; page 2 has outing 501 and outing 1, `more: false`; every outing seen at least once and none missed).
  - `the team's storage is capped` (insert an `outings` row with `bytes = TEAM_BYTES_MAX - 100` directly, then a 1-block upload → 413).
- [ ] **Step 2: Run** `cd service && bun test test/outings.test.js`. Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `cd service && bun test`. Expected: all pass.
- [ ] **Step 5: Commit** `feat(service): upload, list, download and delete outings`.

### Task 9: Invite page, app links, privacy policy, docs

**Files:**
- Create: `service/src/pages.js`, `site/privacy.html`, `service/README.md`
- Modify: `service/src/worker.js`, `README.md` (a row for `service/`), `docs/superpowers/specs/2026-12-06-team-service-design.md` (Status: approved 2026-12-06)
- Test: `service/test/pages.test.js`

**Interfaces:**
- Produces: `invitePage(ctx)`: pt-BR HTML, `lang="pt-BR"`, title `Convite tagvaa`, text that the link is an invite to a tagvaa team and opens in the tagvaa app on the iPhone, and to install the app and tap the link again if it did not open. No script, no external resource; headers `content-type: text/html; charset=utf-8`, `cache-control: no-store`, `referrer-policy: no-referrer`. `aasa(ctx)`: `{"applinks": {"details": [{"appIDs": ["<APPLE_TEAM_ID>.<APPLE_BUNDLE_ID>"], "components": [{"/": "/j/*"}]}]}}`, `application/json`.

- [ ] **Step 1: Write the failing tests:** `the invite page has no script and leaks no referrer` (200; no `<script`, no `http` in `src=`/`href=` attributes; the three headers); `app links name the app` (`appIDs` equals `["ABCDE12345.com.eleon.tagvaa.recorder"]`).
- [ ] **Step 2: Run** `cd service && bun test test/pages.test.js`. Expected: FAIL.
- [ ] **Step 3: Implement** `pages.js` and the routes.
- [ ] **Step 4: Run** `cd service && bun test`. Expected: all pass.
- [ ] **Step 5: Write** `site/privacy.html` in pt-BR, in the style of `~/github/naagua/privacy.html`, covering the design's list: what is stored (Apple user id, memberships and roles, Tag ids, upload times and sizes, ciphertext); never stored (email, names in the clear, keys); the author cannot read tracks, names or summaries; the boat's owner decides on tracking and tells paddlers; deleting the account and an admin deleting outings and teams; outings kept until an admin deletes them; the malicious-update limit and that the code is open. Contact line: `[contato]` for the author to fill in.
- [ ] **Step 6: Write** `service/README.md`: test (`bun test`), run locally (`bunx wrangler d1 migrations apply tagvaa --local`, `bunx wrangler dev`), and deploy steps for the author, not run here: `bunx wrangler login`; `bunx wrangler d1 create tagvaa` and put its id in `wrangler.toml`; `bunx wrangler d1 migrations apply tagvaa --remote`; `bunx wrangler r2 bucket create tagvaa-outings`; set `APPLE_TEAM_ID`; `bunx wrangler deploy`; check `GET /v1/health`. Link the spec and this plan's API table.
- [ ] **Step 7: Run** `cd service && bun test` and `bunx wrangler deploy --dry-run` (from `service/`). Expected: all pass; the dry run bundles without errors.
- [ ] **Step 8: Commit** `feat(service): invite page, app links, privacy policy and docs`.
