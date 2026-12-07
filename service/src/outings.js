import { HttpError, checkBlob, json, randomToken, readJson } from "./http.js"
import { BLOCK, CREW_MAX, LIST_PAGE, OUTING_BLOCKS_MAX, SUMMARY_MAX, TEAM_BYTES_MAX } from "./limits.js"
import { requireAdmin, requireMember } from "./teams.js"

const badRequest = () => new HttpError(400, "bad_request")
const notFound = () => new HttpError(404, "not_found")
const tooLarge = () => new HttpError(413, "too_large")
const BLOCK_TYPE = 0xa7

// Every write to an outing row runs after this, in the same batch, and takes the new number as its seq.
const bump = (db, team) => db.prepare("UPDATE teams SET change_seq = change_seq + 1 WHERE id = ?1").bind(team)
const SEQ = "(SELECT change_seq FROM teams WHERE id = ?1)"

const rowOf = (db, team, outing) =>
  db.prepare("SELECT blocks, deleted, r2_key FROM outings WHERE team_id = ? AND outing_id = ?").bind(team, outing).first()

// The outingId of a block as tag_sync.py prints it: the u64 at bytes 12-19 (little-endian), 16 hex digits.
function outingIdOf(block) {
  let s = ""
  for (let i = 19; i >= 12; i--) s += block[i].toString(16).padStart(2, "0")
  return s
}

async function readBlocks(request, outing) {
  const max = BLOCK * OUTING_BLOCKS_MAX
  if (Number(request.headers.get("content-length")) > max) throw tooLarge()
  const body = new Uint8Array(await request.arrayBuffer())
  if (body.length === 0 || body.length % BLOCK !== 0) throw badRequest()
  if (body.length > max) throw tooLarge()
  for (let at = 0; at < body.length; at += BLOCK) {
    const block = body.subarray(at, at + BLOCK)
    if (block[0] !== BLOCK_TYPE || outingIdOf(block) !== outing) throw badRequest()
  }
  return body
}

// Stored only if new or larger than what is stored; a deleted outing stays deleted. Answered only once
// R2 and D1 both have it, so the phone may then confirm to the Tag.
export async function upload(ctx) {
  await requireMember(ctx)
  const { team, outing } = ctx.params
  const tag = ctx.url.searchParams.get("tag")
  if (!tag || !/^[0-9a-f]{12}$/.test(tag)) throw badRequest()
  const body = await readBlocks(ctx.request, outing)
  const blocks = body.length / BLOCK
  const db = ctx.env.DB
  const existing = await rowOf(db, team, outing)
  if (existing && existing.deleted) return json(200, { blocks: 0, deleted: true })
  if (existing && existing.blocks >= blocks) return json(200, { blocks: existing.blocks })
  const used = await db
    .prepare("SELECT COALESCE(SUM(bytes), 0) AS n FROM outings WHERE team_id = ? AND deleted = 0 AND outing_id != ?")
    .bind(team, outing)
    .first("n")
  if (used + body.length > TEAM_BYTES_MAX) throw tooLarge()

  // Each upload has its own object, so a slower upload can never overwrite the one the row names.
  const key = `outings/${team}/${outing}/${randomToken(9)}`
  await ctx.env.OUTINGS.put(key, body)
  let replaced, write
  try {
    ;[replaced, , write] = await db.batch([
      db.prepare("SELECT r2_key FROM outings WHERE team_id = ?1 AND outing_id = ?2").bind(team, outing),
      bump(db, team),
      db
        .prepare(
          `INSERT INTO outings (team_id, outing_id, tag_id, blocks, bytes, uploaded_at, uploaded_by, seq, r2_key)
           VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ${SEQ}, ?8)
           ON CONFLICT (team_id, outing_id) DO UPDATE SET tag_id = excluded.tag_id, blocks = excluded.blocks,
             bytes = excluded.bytes, uploaded_at = excluded.uploaded_at, uploaded_by = excluded.uploaded_by,
             seq = excluded.seq, r2_key = excluded.r2_key
           WHERE outings.deleted = 0 AND outings.blocks < excluded.blocks`,
        )
        .bind(team, outing, tag, blocks, body.length, ctx.deps.now(), ctx.user.id, key),
    ])
  } catch (e) {
    // D1 failed, or the team was deleted meanwhile (no change_seq for the row): keep nothing.
    await ctx.env.OUTINGS.delete(key)
    throw e
  }
  if (write.meta.changes === 1) {
    if (replaced.results.length) await ctx.env.OUTINGS.delete(replaced.results[0].r2_key)
    return json(200, { blocks })
  }

  // Another request changed the row since it was read: a delete or a larger upload.
  await ctx.env.OUTINGS.delete(key)
  const now = await rowOf(db, team, outing)
  if (!now) throw notFound()
  if (now.deleted) return json(200, { blocks: 0, deleted: true })
  return json(200, { blocks: now.blocks })
}

export async function download(ctx) {
  await requireMember(ctx)
  const { team, outing } = ctx.params
  const row = await rowOf(ctx.env.DB, team, outing)
  if (!row || row.deleted) throw notFound()
  const obj = await ctx.env.OUTINGS.get(row.r2_key)
  if (!obj) throw notFound()
  return new Response(await obj.arrayBuffer(), { headers: { "content-type": "application/octet-stream" } })
}

// The row stays, marked deleted, so phones learn of it from the changes.
export async function removeOuting(ctx) {
  await requireAdmin(ctx)
  const { team, outing } = ctx.params
  const db = ctx.env.DB
  const row = await rowOf(db, team, outing)
  if (!row) throw notFound()
  if (!row.deleted)
    await db.batch([
      bump(db, team),
      db
        .prepare(
          `UPDATE outings SET deleted = 1, blocks = 0, bytes = 0, summary = NULL, crew = NULL, seq = ${SEQ}
            WHERE team_id = ?1 AND outing_id = ?2 AND deleted = 0`,
        )
        .bind(team, outing),
    ])
  // Marked first: no upload can change r2_key now, so this removes the bytes even if one raced the mark.
  // Done again on a repeated delete, in case it failed before.
  const marked = await rowOf(db, team, outing)
  if (marked) await ctx.env.OUTINGS.delete(marked.r2_key)
  return json(200, { ok: true })
}

export async function putSummary(ctx) {
  await requireMember(ctx)
  const { team, outing } = ctx.params
  const { summary } = await readJson(ctx.request)
  checkBlob(summary, SUMMARY_MAX)
  const db = ctx.env.DB
  const row = await rowOf(db, team, outing)
  if (!row || row.deleted) throw notFound()
  const [, write] = await db.batch([
    bump(db, team),
    db
      .prepare(`UPDATE outings SET summary = ?3, seq = ${SEQ} WHERE team_id = ?1 AND outing_id = ?2 AND deleted = 0`)
      .bind(team, outing, summary),
  ])
  if (write.meta.changes === 0) throw notFound()
  return json(200, { ok: true })
}

// Who was aboard, sealed by the team. Any member may write; a write names the version it replaces (0 for
// none) and succeeds only if that is still current.
export async function putCrew(ctx) {
  await requireMember(ctx)
  const { team, outing } = ctx.params
  const { version, crew } = await readJson(ctx.request)
  if (!Number.isInteger(version) || version < 0) throw badRequest()
  checkBlob(crew, CREW_MAX)
  const db = ctx.env.DB
  const row = await rowOf(db, team, outing)
  if (!row || row.deleted) throw notFound()
  const [, write] = await db.batch([
    bump(db, team),
    db
      .prepare(
        `UPDATE outings SET crew = ?3, crew_version = crew_version + 1, seq = ${SEQ}
           WHERE team_id = ?1 AND outing_id = ?2 AND deleted = 0 AND crew_version = ?4`,
      )
      .bind(team, outing, crew, version),
  ])
  if (write.meta.changes === 0) throw new HttpError(409, "conflict")
  return json(200, { version: version + 1 })
}

// Outings added, changed or deleted after `since`, in change order, a page at a time.
export async function listOutings(ctx) {
  await requireMember(ctx)
  const param = ctx.url.searchParams.get("since")
  const since = param === null ? 0 : /^\d+$/.test(param) ? Number(param) : NaN
  if (!Number.isSafeInteger(since)) throw badRequest()
  const { results } = await ctx.env.DB.prepare(
    `SELECT outing_id, tag_id, blocks, bytes, uploaded_at, uploaded_by, summary, crew, crew_version, deleted, seq
       FROM outings WHERE team_id = ? AND seq > ? ORDER BY seq LIMIT ?`,
  )
    .bind(ctx.params.team, since, LIST_PAGE)
    .all()
  const outings = []
  const deleted = []
  for (const r of results) {
    if (r.deleted) deleted.push(r.outing_id)
    else
      outings.push({
        outing: r.outing_id,
        tag: r.tag_id,
        blocks: r.blocks,
        bytes: r.bytes,
        uploadedAt: r.uploaded_at,
        uploadedBy: r.uploaded_by,
        summary: r.summary,
        crew: r.crew,
        crewVersion: r.crew_version,
      })
  }
  const seq = results.length ? results[results.length - 1].seq : since
  return json(200, { seq, more: results.length === LIST_PAGE, outings, deleted })
}
