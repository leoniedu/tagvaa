import { expect, test } from "bun:test"
import { addMember, enc, makeBlocks, makeService, makeTeam } from "./fakes.js"

const remove = (svc, t, who, user) => svc.call("DELETE", `/v1/teams/${t.team}/members/${user}`, { token: who.token })
const members = (svc, t, who) => svc.call("GET", `/v1/teams/${t.team}/members`, { token: who.token })
const teamsOf = async (svc, who) => (await svc.call("GET", "/v1/teams", { token: who.token })).json.teams.map(x => x.team)
const count = (svc, sql, ...v) => svc.env.DB.prepare(sql).bind(...v).first("n")

function seedOuting(svc, team, uploadedBy) {
  svc.env.DB.prepare(
    `INSERT INTO outings (team_id, outing_id, tag_id, blocks, bytes, uploaded_at, uploaded_by, seq, r2_key)
     VALUES (?, '0000000000000001', '665544332211', 1, 512, 0, ?, 1, 'x')`,
  )
    .bind(team, uploadedBy)
    .run()
}

async function teamRows(svc, team) {
  let n = await count(svc, "SELECT COUNT(*) AS n FROM teams WHERE id = ?", team)
  for (const table of ["members", "requests", "invites", "records", "tags", "outings"])
    n += await count(svc, `SELECT COUNT(*) AS n FROM ${table} WHERE team_id = ?`, team)
  return n
}

test("removed member is refused at once", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  const outing = `/v1/teams/${t.team}/outings/00000000b2000001`
  const body = makeBlocks("00000000b2000001", 1)
  expect((await svc.call("PUT", `${outing}?tag=665544332211`, { token: m.token, body })).status).toBe(200)
  expect((await svc.call("GET", outing, { token: m.token })).status).toBe(200)
  expect((await remove(svc, t, t.admin, m.user)).json).toEqual({ ok: true })
  const r = await members(svc, t, m)
  expect(r.status).toBe(403)
  expect(r.json).toEqual({ error: "forbidden" })
  expect((await svc.call("GET", outing, { token: m.token })).status).toBe(403)
  expect((await svc.call("PUT", `${outing}?tag=665544332211`, { token: m.token, body: makeBlocks("00000000b2000001", 2) })).status).toBe(403)
  expect(await teamsOf(svc, m)).toEqual([])
})

test("members cannot remove others", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const a = await addMember(svc, t, "a")
  const b = await addMember(svc, t, "b")
  expect((await remove(svc, t, a, b.user)).status).toBe(403)
  expect((await remove(svc, t, a, t.admin.user)).status).toBe(403)
  expect((await members(svc, t, b)).status).toBe(200)
})

test("anyone can leave", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  expect((await remove(svc, t, m, m.user)).json).toEqual({ ok: true })
  expect((await members(svc, t, m)).status).toBe(403)
  expect((await members(svc, t, t.admin)).json.members.length).toBe(1)
})

test("removing someone not in the team is 404", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const stranger = await svc.signIn("stranger")
  expect((await remove(svc, t, t.admin, stranger.user)).status).toBe(404)
})

test("the last admin cannot leave a team with others", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  await addMember(svc, t, "m")
  const r = await remove(svc, t, t.admin, t.admin.user)
  expect(r.status).toBe(409)
  expect(r.json).toEqual({ error: "last_admin" })
})

test("but can once there is another admin", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const other = await addMember(svc, t, "other", "admin")
  expect((await remove(svc, t, t.admin, t.admin.user)).json).toEqual({ ok: true })
  expect((await remove(svc, t, other, other.user)).status).toBe(200)
})

test("an admin can remove another admin", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const other = await addMember(svc, t, "other", "admin")
  expect((await remove(svc, t, t.admin, other.user)).json).toEqual({ ok: true })
  expect((await members(svc, t, other)).status).toBe(403)
})

test("the last member leaving deletes the team", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  await svc.env.OUTINGS.put(`outings/${t.team}/0000000000000001`, new Uint8Array(512))
  const keep = await makeTeam(svc)
  await svc.env.OUTINGS.put(`outings/${keep.team}/0000000000000001`, new Uint8Array(512))
  seedOuting(svc, t.team, t.admin.user)
  svc.env.DB.prepare("INSERT INTO records (team_id, kind, version, body) VALUES (?, 'boats', 1, ?)").bind(t.team, enc("b")).run()
  expect((await remove(svc, t, t.admin, t.admin.user)).json).toEqual({ ok: true })
  expect(svc.env.OUTINGS.keys()).toEqual([`outings/${keep.team}/0000000000000001`])
  expect(await teamRows(svc, t.team)).toBe(0)
  expect(await teamRows(svc, keep.team)).toBeGreaterThan(0)
})

test("deleting a team removes every R2 page of its outings", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  for (let i = 0; i < 2500; i++)
    await svc.env.OUTINGS.put(`outings/${t.team}/${i.toString(16).padStart(16, "0")}`, new Uint8Array(1))
  expect((await svc.call("DELETE", `/v1/teams/${t.team}`, { token: t.admin.token })).json).toEqual({ ok: true })
  expect(svc.env.OUTINGS.keys()).toEqual([])
})

test("renames", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  const renameTeam = (who, name) => svc.call("PUT", `/v1/teams/${t.team}/name`, { token: who.token, json: { name } })
  const renameMe = (who, name) => svc.call("PUT", `/v1/teams/${t.team}/members/me/name`, { token: who.token, json: { name } })
  expect((await renameTeam(m, enc("Mine"))).status).toBe(403)
  expect((await renameTeam(t.admin, enc("Crew 2"))).json).toEqual({ ok: true })
  expect((await renameTeam(t.admin, enc("x".repeat(513)))).status).toBe(413)
  expect((await svc.call("GET", "/v1/teams", { token: m.token })).json.teams[0].name).toBe(enc("Crew 2"))
  expect((await renameMe(m, enc("Maria"))).json).toEqual({ ok: true })
  expect((await renameMe(m, enc("x".repeat(513)))).status).toBe(413)
  const names = (await members(svc, t, t.admin)).json.members.map(x => x.name)
  expect(names).toEqual([enc("Admin"), enc("Maria")])
  const stranger = await svc.signIn("stranger")
  expect((await renameMe(stranger, enc("Me"))).status).toBe(403)
})

test("an admin deletes the team", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  expect((await svc.call("DELETE", `/v1/teams/${t.team}`, { token: m.token })).status).toBe(403)
  expect((await svc.call("DELETE", `/v1/teams/${t.team}`, { token: t.admin.token })).json).toEqual({ ok: true })
  expect(await teamsOf(svc, m)).toEqual([])
  expect(await teamsOf(svc, t.admin)).toEqual([])
  expect(await teamRows(svc, t.team)).toBe(0)
})

test("account deletion", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  const refused = await svc.call("DELETE", "/v1/account", { token: t.admin.token })
  expect(refused.status).toBe(409)
  expect(refused.json).toEqual({ error: "last_admin" })

  const own = (await svc.call("POST", "/v1/teams", { token: m.token, json: { name: enc("Solo"), memberName: enc("m") } })).json.team
  seedOuting(svc, t.team, m.user)
  const asked = await makeTeam(svc)
  const { code } = (await svc.call("POST", `/v1/teams/${asked.team}/invites`, { token: asked.admin.token, json: { role: "member" } })).json
  await svc.call("POST", "/v1/join", { token: m.token, json: { code, memberName: enc("m") } })
  expect(await count(svc, "SELECT COUNT(*) AS n FROM requests WHERE user_id = ?", m.user)).toBe(1)
  expect((await svc.call("DELETE", "/v1/account", { token: m.token })).json).toEqual({ ok: true })
  expect((await svc.call("GET", "/v1/teams", { token: m.token })).status).toBe(401)
  expect(await count(svc, "SELECT COUNT(*) AS n FROM users WHERE id = ?", m.user)).toBe(0)
  expect(await count(svc, "SELECT COUNT(*) AS n FROM members WHERE user_id = ?", m.user)).toBe(0)
  expect(await count(svc, "SELECT COUNT(*) AS n FROM sessions WHERE user_id = ?", m.user)).toBe(0)
  expect(await count(svc, "SELECT COUNT(*) AS n FROM requests WHERE user_id = ?", m.user)).toBe(0)
  expect(await teamRows(svc, own)).toBe(0)
  expect(await count(svc, "SELECT COUNT(*) AS n FROM outings WHERE uploaded_by = ?", m.user)).toBe(1)
  expect((await members(svc, t, t.admin)).json.members.length).toBe(1)
})

test("two admins removing each other at once delete the team", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const other = await addMember(svc, t, "other", "admin")
  svc.env.DB.beforeBatch = async () => {
    expect((await remove(svc, t, other, t.admin.user)).status).toBe(200)
  }
  expect((await remove(svc, t, t.admin, other.user)).status).toBe(200)
  expect(await teamRows(svc, t.team)).toBe(0)
})

test("an admin deleting their account as the other admin leaves keeps the team an admin", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const other = await addMember(svc, t, "other", "admin")
  await addMember(svc, t, "m")
  svc.env.DB.beforeBatch = async () => {
    expect((await remove(svc, t, other, other.user)).status).toBe(200)
  }
  const r = await svc.call("DELETE", "/v1/account", { token: t.admin.token })
  expect(r.status).toBe(409)
  expect(r.json).toEqual({ error: "last_admin" })
  expect(await count(svc, "SELECT COUNT(*) AS n FROM members WHERE team_id = ? AND role = 'admin'", t.team)).toBe(1)
  expect((await members(svc, t, t.admin)).status).toBe(200)
})
