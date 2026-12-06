import { HttpError, checkBlob, json, readJson } from "./http.js"
import { BOATS_MAX, KEYS_MAX } from "./limits.js"
import { requireAdmin, requireMember } from "./teams.js"

const MAX = { keys: KEYS_MAX, boats: BOATS_MAX }

export async function getRecord(ctx) {
  await requireMember(ctx)
  const row = await ctx.env.DB.prepare("SELECT version, body FROM records WHERE team_id = ? AND kind = ?")
    .bind(ctx.params.team, ctx.params.kind)
    .first()
  return json(200, row || { version: 0, body: null })
}

// A write names the version it replaces (0 for none) and succeeds only if that is still current.
export async function putRecord(ctx) {
  await requireAdmin(ctx)
  const { team, kind } = ctx.params
  const { version, body } = await readJson(ctx.request)
  if (!Number.isInteger(version) || version < 0) throw new HttpError(400, "bad_request")
  checkBlob(body, MAX[kind])
  const db = ctx.env.DB
  const write =
    version === 0
      ? db
          .prepare("INSERT INTO records (team_id, kind, version, body) VALUES (?, ?, 1, ?) ON CONFLICT DO NOTHING")
          .bind(team, kind, body)
      : db
          .prepare("UPDATE records SET version = version + 1, body = ? WHERE team_id = ? AND kind = ? AND version = ?")
          .bind(body, team, kind, version)
  if ((await write.run()).meta.changes === 0) throw new HttpError(409, "conflict")
  return json(200, { version: version + 1 })
}
