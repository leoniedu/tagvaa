# tagvaa team service

The Cloudflare Worker where a team's phones meet: Sign in with Apple, teams
with admin-approved joins, Tags and pending re-keys, and the team's outings
and records, all encrypted by the app with team keys the service never sees.
Design: [team service spec](../docs/superpowers/specs/2026-12-06-team-service-design.md).
Every route: the API table in the
[implementation plan](../docs/superpowers/plans/2026-12-06-team-service.md#reference-api).

Plain JavaScript modules, no dependencies. D1 holds accounts, teams and the
small encrypted records (schema in `migrations/`); R2 holds each outing's
sealed blocks at `outings/<team>/<outing>/<upload id>`, one object per stored
upload, and the outing's D1 row names the current one (so a slower, smaller
upload can never overwrite a larger one).

## Test

```sh
bun test
```

The tests run the Worker against D1 over `bun:sqlite` (the same migrations),
R2 as a map, and a fake Apple key server.

## Run locally

```sh
bunx wrangler d1 migrations apply tagvaa --local
bunx wrangler dev
```

## Deploy (the author, with the Cloudflare login)

Not done yet: it waits until the app reaches sign-in.

1. `bunx wrangler login`
2. `bunx wrangler d1 create tagvaa`, and put the database id it prints in
   `wrangler.toml` (`database_id`).
3. `bunx wrangler d1 migrations apply tagvaa --remote`
4. `bunx wrangler r2 bucket create tagvaa-outings`
5. Set `APPLE_TEAM_ID` in `wrangler.toml` to the Apple developer team id
   (the app links file names `<team id>.com.eleon.tagvaa.recorder`).
6. `bunx wrangler deploy`
7. Check `GET https://<worker>.workers.dev/v1/health` answers `{"ok":true}`.
