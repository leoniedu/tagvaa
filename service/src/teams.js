import { HttpError, checkBlob, json, randomToken, readJson, sha256Hex } from "./http.js"
import { NAME_MAX, PENDING_PER_TEAM, TEAMS_PER_USER } from "./limits.js"

const forbidden = () => new HttpError(403, "forbidden")
const badRequest = () => new HttpError(400, "bad_request")
const ROLES = ["member", "admin"]

// The caller's role in ctx.params.team; a pending requester or a stranger gets 403.
export async function requireMember(ctx) {
  const role = await ctx.env.DB.prepare("SELECT role FROM members WHERE team_id = ? AND user_id = ?")
    .bind(ctx.params.team, ctx.user.id)
    .first("role")
  if (!role) throw forbidden()
  return role
}

export async function requireAdmin(ctx) {
  if ((await requireMember(ctx)) !== "admin") throw forbidden()
}

// Teams the user is in or has asked to join.
const teamCount = (db, user) =>
  db
    .prepare("SELECT COUNT(*) AS n FROM (SELECT team_id FROM members WHERE user_id = ?1 UNION SELECT team_id FROM requests WHERE user_id = ?1)")
    .bind(user)
    .first("n")

export async function createTeam(ctx) {
  const { name, memberName } = await readJson(ctx.request)
  checkBlob(name, NAME_MAX)
  checkBlob(memberName, NAME_MAX)
  const db = ctx.env.DB
  if ((await teamCount(db, ctx.user.id)) >= TEAMS_PER_USER) throw new HttpError(409, "too_many_teams")
  const team = randomToken(16)
  const now = ctx.deps.now()
  await db.batch([
    db.prepare("INSERT INTO teams (id, name, created_at) VALUES (?, ?, ?)").bind(team, name, now),
    db
      .prepare("INSERT INTO members (team_id, user_id, role, name, joined_at) VALUES (?, ?, 'admin', ?, ?)")
      .bind(team, ctx.user.id, memberName, now),
  ])
  return json(200, { team })
}

export async function listTeams(ctx) {
  const { results } = await ctx.env.DB.prepare(
    `SELECT m.team_id AS team, m.role, t.name, 0 AS pending, m.joined_at AS at
       FROM members m JOIN teams t ON t.id = m.team_id WHERE m.user_id = ?1
     UNION ALL
     SELECT r.team_id, r.role, t.name, 1, r.at
       FROM requests r JOIN teams t ON t.id = r.team_id
      WHERE r.user_id = ?1 AND NOT EXISTS (SELECT 1 FROM members WHERE team_id = r.team_id AND user_id = ?1)
     ORDER BY at`,
  )
    .bind(ctx.user.id)
    .all()
  return json(200, { teams: results.map(r => ({ team: r.team, role: r.role, name: r.name, pending: r.pending === 1 })) })
}

// The team's link for this role; the previous link for the role stops working.
export async function makeInvite(ctx) {
  await requireAdmin(ctx)
  const { role } = await readJson(ctx.request)
  if (!ROLES.includes(role)) throw badRequest()
  const code = randomToken(16)
  const db = ctx.env.DB
  await db.batch([
    db.prepare("DELETE FROM invites WHERE team_id = ? AND role = ?").bind(ctx.params.team, role),
    db
      .prepare("INSERT INTO invites (code_hash, team_id, role, made_by, made_at) VALUES (?, ?, ?, ?, ?)")
      .bind(await sha256Hex(code), ctx.params.team, role, ctx.user.id, ctx.deps.now()),
  ])
  return json(200, { code, url: `${ctx.url.origin}/j/${code}` })
}

export async function join(ctx) {
  const { code, memberName } = await readJson(ctx.request)
  if (typeof code !== "string" || !/^[A-Za-z0-9_-]{22}$/.test(code)) throw badRequest()
  checkBlob(memberName, NAME_MAX)
  const db = ctx.env.DB
  const user = ctx.user.id
  const invite = await db.prepare("SELECT team_id, role FROM invites WHERE code_hash = ?").bind(await sha256Hex(code)).first()
  if (!invite) throw new HttpError(404, "not_found")
  const team = invite.team_id
  const role = await db.prepare("SELECT role FROM members WHERE team_id = ? AND user_id = ?").bind(team, user).first("role")
  if (role === "admin" || (role === "member" && invite.role === "member")) return json(200, { team, status: "member" })
  const asked = await db.prepare("SELECT 1 AS x FROM requests WHERE team_id = ? AND user_id = ?").bind(team, user).first("x")
  if (!role && !asked && (await teamCount(db, user)) >= TEAMS_PER_USER) throw new HttpError(409, "too_many_teams")
  if (!asked) {
    const pending = await db.prepare("SELECT COUNT(*) AS n FROM requests WHERE team_id = ?").bind(team).first("n")
    if (pending >= PENDING_PER_TEAM) throw new HttpError(409, "too_many_requests")
  }
  await db
    .prepare(
      `INSERT INTO requests (team_id, user_id, role, name, at) VALUES (?, ?, ?, ?, ?)
       ON CONFLICT (team_id, user_id) DO UPDATE SET role = excluded.role, name = excluded.name, at = excluded.at`,
    )
    .bind(team, user, invite.role, memberName, ctx.deps.now())
    .run()
  return json(200, { team, status: "pending" })
}

export async function listMembers(ctx) {
  const role = await requireMember(ctx)
  const db = ctx.env.DB
  const team = ctx.params.team
  const members = (
    await db
      .prepare("SELECT user_id AS user, role, name, joined_at AS joinedAt FROM members WHERE team_id = ? ORDER BY joined_at, rowid")
      .bind(team)
      .all()
  ).results
  if (role !== "admin") return json(200, { members })
  const requests = (
    await db.prepare("SELECT user_id AS user, role, name, at FROM requests WHERE team_id = ? ORDER BY at, rowid").bind(team).all()
  ).results
  return json(200, { members, requests })
}

// Approving adds the requester, or makes an existing member admin; the request goes either way.
export async function decideRequest(ctx) {
  await requireAdmin(ctx)
  const { approve } = await readJson(ctx.request)
  if (typeof approve !== "boolean") throw badRequest()
  const db = ctx.env.DB
  const { team, user } = ctx.params
  const request = await db.prepare("SELECT role, name FROM requests WHERE team_id = ? AND user_id = ?").bind(team, user).first()
  if (!request) throw new HttpError(404, "not_found")
  const forget = db.prepare("DELETE FROM requests WHERE team_id = ? AND user_id = ?").bind(team, user)
  if (!approve) {
    await forget.run()
    return json(200, { status: "rejected" })
  }
  await db.batch([
    db
      .prepare(
        `INSERT INTO members (team_id, user_id, role, name, joined_at) VALUES (?, ?, ?, ?, ?)
         ON CONFLICT (team_id, user_id) DO UPDATE SET role = CASE WHEN excluded.role = 'admin' THEN 'admin' ELSE members.role END`,
      )
      .bind(team, user, request.role, request.name, ctx.deps.now()),
    forget,
  ])
  return json(200, { status: "approved" })
}

async function deleteOutingObjects(env, team) {
  const prefix = `outings/${team}/`
  let cursor
  do {
    const page = await env.OUTINGS.list({ prefix, cursor })
    if (page.objects.length) await env.OUTINGS.delete(page.objects.map(o => o.key))
    cursor = page.truncated ? page.cursor : undefined
  } while (cursor)
}

// Every R2 object of the team's outings and every D1 row of the team. The objects go before the rows, so
// a failure leaves the team whole to delete again, and after them, for an upload that landed in between
// (one landing later finds no team row and removes its own object).
export async function deleteTeamData(env, team) {
  await deleteOutingObjects(env, team)
  const db = env.DB
  await db.batch([
    ...["outings", "tags", "records", "invites", "requests", "members"].map(t =>
      db.prepare(`DELETE FROM ${t} WHERE team_id = ?`).bind(team),
    ),
    db.prepare("DELETE FROM teams WHERE id = ?").bind(team),
  ])
  await deleteOutingObjects(env, team)
}

// Whether removing this user would leave the team's other members without an admin.
const LAST_ADMIN = `(SELECT role FROM members WHERE team_id = ?1 AND user_id = ?2) = 'admin'
  AND (SELECT COUNT(*) FROM members WHERE team_id = ?1 AND role = 'admin') = 1
  AND (SELECT COUNT(*) FROM members WHERE team_id = ?1) > 1`

export async function removeMember(ctx) {
  const role = await requireMember(ctx)
  const { team, user } = ctx.params
  if (user !== ctx.user.id && role !== "admin") throw forbidden()
  const db = ctx.env.DB
  const target = await db.prepare("SELECT 1 AS x FROM members WHERE team_id = ? AND user_id = ?").bind(team, user).first("x")
  if (!target) throw new HttpError(404, "not_found")
  const others = await db
    .prepare("SELECT COUNT(*) AS n FROM members WHERE team_id = ? AND user_id != ?")
    .bind(team, user)
    .first("n")
  if (others === 0) {
    await deleteTeamData(ctx.env, team)
    return json(200, { ok: true })
  }
  const [removed] = await db.batch([
    db.prepare(`DELETE FROM members WHERE team_id = ?1 AND user_id = ?2 AND NOT (${LAST_ADMIN})`).bind(team, user),
    db
      .prepare("DELETE FROM requests WHERE team_id = ?1 AND user_id = ?2 AND NOT EXISTS (SELECT 1 FROM members WHERE team_id = ?1 AND user_id = ?2)")
      .bind(team, user),
  ])
  if (removed.meta.changes === 0) throw new HttpError(409, "last_admin")
  // The others may have left at the same moment.
  if ((await db.prepare("SELECT COUNT(*) AS n FROM members WHERE team_id = ?").bind(team).first("n")) === 0)
    await deleteTeamData(ctx.env, team)
  return json(200, { ok: true })
}

export async function renameTeam(ctx) {
  await requireAdmin(ctx)
  const { name } = await readJson(ctx.request)
  checkBlob(name, NAME_MAX)
  await ctx.env.DB.prepare("UPDATE teams SET name = ? WHERE id = ?").bind(name, ctx.params.team).run()
  return json(200, { ok: true })
}

export async function renameMe(ctx) {
  await requireMember(ctx)
  const { name } = await readJson(ctx.request)
  checkBlob(name, NAME_MAX)
  await ctx.env.DB.prepare("UPDATE members SET name = ? WHERE team_id = ? AND user_id = ?")
    .bind(name, ctx.params.team, ctx.user.id)
    .run()
  return json(200, { ok: true })
}

export async function removeTeam(ctx) {
  await requireAdmin(ctx)
  await deleteTeamData(ctx.env, ctx.params.team)
  return json(200, { ok: true })
}

// Refused while the user is the last admin of a team with other members. Outings they uploaded stay.
export async function deleteAccount(ctx) {
  const db = ctx.env.DB
  const user = ctx.user.id
  const teams = (await db.prepare("SELECT team_id FROM members WHERE user_id = ?").bind(user).all()).results
  // One statement: every membership goes, or none if the user is the last admin of a team with others.
  await db.batch([
    db
      .prepare(
        `DELETE FROM members WHERE user_id = ?1 AND NOT EXISTS (
           SELECT 1 FROM members m WHERE m.user_id = ?1 AND m.role = 'admin'
              AND (SELECT COUNT(*) FROM members WHERE team_id = m.team_id AND role = 'admin') = 1
              AND (SELECT COUNT(*) FROM members WHERE team_id = m.team_id) > 1)`,
      )
      .bind(user),
  ])
  if ((await db.prepare("SELECT COUNT(*) AS n FROM members WHERE user_id = ?").bind(user).first("n")) > 0)
    throw new HttpError(409, "last_admin")
  for (const { team_id } of teams)
    if ((await db.prepare("SELECT COUNT(*) AS n FROM members WHERE team_id = ?").bind(team_id).first("n")) === 0)
      await deleteTeamData(ctx.env, team_id)
  await db.batch(
    ["sessions", "requests"]
      .map(t => db.prepare(`DELETE FROM ${t} WHERE user_id = ?`).bind(user))
      .concat(db.prepare("DELETE FROM users WHERE id = ?").bind(user)),
  )
  return json(200, { ok: true })
}
