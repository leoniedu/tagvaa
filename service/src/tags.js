import { HttpError, checkBlob, fromB64, json, readJson } from "./http.js"
import { REKEY_SEALED } from "./limits.js"
import { requireAdmin, requireMember } from "./teams.js"

const notFound = () => new HttpError(404, "not_found")

function keyGenOf(value) {
  if (!Number.isInteger(value) || value < 1 || value > 0xffffffff) throw new HttpError(400, "bad_request")
  return value
}

export async function listTags(ctx) {
  await requireMember(ctx)
  const { results } = await ctx.env.DB.prepare(
    "SELECT tag_id, key_gen, rekey_to, rekey_sealed, last_seen FROM tags WHERE team_id = ? ORDER BY tag_id",
  )
    .bind(ctx.params.team)
    .all()
  return json(200, {
    tags: results.map(r => ({
      tag: r.tag_id,
      keyGen: r.key_gen,
      rekey: r.rekey_to === null ? null : { toKeyGen: r.rekey_to, sealed: r.rekey_sealed },
      lastSeen: r.last_seen,
    })),
  })
}

// Registering a Tag already registered updates its keyGen and keeps its pending re-key.
export async function registerTag(ctx) {
  await requireAdmin(ctx)
  const keyGen = keyGenOf((await readJson(ctx.request)).keyGen)
  await ctx.env.DB.prepare(
    "INSERT INTO tags (team_id, tag_id, key_gen) VALUES (?, ?, ?) ON CONFLICT (team_id, tag_id) DO UPDATE SET key_gen = excluded.key_gen",
  )
    .bind(ctx.params.team, ctx.params.tag, keyGen)
    .run()
  return json(200, { ok: true })
}

export async function releaseTag(ctx) {
  await requireAdmin(ctx)
  await ctx.env.DB.prepare("DELETE FROM tags WHERE team_id = ? AND tag_id = ?").bind(ctx.params.team, ctx.params.tag).run()
  return json(200, { ok: true })
}

export async function putRekey(ctx) {
  await requireAdmin(ctx)
  const { toKeyGen, sealed } = await readJson(ctx.request)
  keyGenOf(toKeyGen)
  checkBlob(sealed, Infinity)
  if (fromB64(sealed).length !== REKEY_SEALED) throw new HttpError(400, "bad_request")
  const { team, tag } = ctx.params
  const db = ctx.env.DB
  const r = await db
    .prepare("UPDATE tags SET rekey_to = ?, rekey_sealed = ? WHERE team_id = ? AND tag_id = ? AND key_gen < ?")
    .bind(toKeyGen, sealed, team, tag, toKeyGen)
    .run()
  if (r.meta.changes === 0) {
    const known = await db.prepare("SELECT 1 AS x FROM tags WHERE team_id = ? AND tag_id = ?").bind(team, tag).first("x")
    throw known ? new HttpError(409, "conflict") : notFound()
  }
  return json(200, { ok: true })
}

// A phone saw the Tag at keyGen; a pending re-key it has reached is done.
export async function seen(ctx) {
  await requireMember(ctx)
  const keyGen = keyGenOf((await readJson(ctx.request)).keyGen)
  const r = await ctx.env.DB.prepare(
    `UPDATE tags SET key_gen = ?1, last_seen = ?2,
            rekey_to = CASE WHEN rekey_to <= ?1 THEN NULL ELSE rekey_to END,
            rekey_sealed = CASE WHEN rekey_to <= ?1 THEN NULL ELSE rekey_sealed END
      WHERE team_id = ?3 AND tag_id = ?4`,
  )
    .bind(keyGen, ctx.deps.now(), ctx.params.team, ctx.params.tag)
    .run()
  if (r.meta.changes === 0) throw notFound()
  return json(200, { ok: true })
}
