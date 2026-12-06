import { expect, test } from "bun:test"
import { addMember, enc, makeService, makeTeam } from "./fakes.js"

const invite = async (svc, t, role = "member") =>
  (await svc.call("POST", `/v1/teams/${t.team}/invites`, { token: t.admin.token, json: { role } })).json
const join = (svc, who, code, name = "newcomer") =>
  svc.call("POST", "/v1/join", { token: who.token, json: { code, memberName: enc(name) } })
const members = (svc, t, who) => svc.call("GET", `/v1/teams/${t.team}/members`, { token: who.token })
const decide = (svc, t, user, approve) =>
  svc.call("POST", `/v1/teams/${t.team}/requests/${user}`, { token: t.admin.token, json: { approve } })

test("the creator is the team's admin", async () => {
  const svc = makeService()
  const admin = await svc.signIn()
  const r = await svc.call("POST", "/v1/teams", { token: admin.token, json: { name: enc("Crew"), memberName: enc("Ana") } })
  expect(r.status).toBe(200)
  expect(r.json.team).toMatch(/^[A-Za-z0-9_-]{22}$/)
  const list = await svc.call("GET", "/v1/teams", { token: admin.token })
  expect(list.json).toEqual({ teams: [{ team: r.json.team, role: "admin", name: enc("Crew"), pending: false }] })
})

test("names are capped", async () => {
  const svc = makeService()
  const admin = await svc.signIn()
  const create = memberName => svc.call("POST", "/v1/teams", { token: admin.token, json: { name: enc("Crew"), memberName } })
  expect((await create(enc("x".repeat(513)))).status).toBe(413)
  expect((await create("@@@")).status).toBe(400)
  expect((await create(enc("x".repeat(512)))).status).toBe(200)
})

test("twenty teams at most", async () => {
  const svc = makeService()
  const other = await makeTeam(svc)
  const { code } = await invite(svc, other)
  const user = await svc.signIn("busy")
  for (let i = 0; i < 20; i++)
    expect((await svc.call("POST", "/v1/teams", { token: user.token, json: { name: enc("t"), memberName: enc("me") } })).status).toBe(200)
  const r = await svc.call("POST", "/v1/teams", { token: user.token, json: { name: enc("t"), memberName: enc("me") } })
  expect(r.status).toBe(409)
  expect(r.json).toEqual({ error: "too_many_teams" })
  expect((await join(svc, user, code)).json).toEqual({ error: "too_many_teams" })
})

test("only admins make links", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  const r = await svc.call("POST", `/v1/teams/${t.team}/invites`, { token: m.token, json: { role: "member" } })
  expect(r.status).toBe(403)
  expect(r.json).toEqual({ error: "forbidden" })
})

test("an invite answers a link on this service", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const r = await invite(svc, t, "admin")
  expect(r.code).toMatch(/^[A-Za-z0-9_-]{22}$/)
  expect(r.url).toBe(`https://svc.test/j/${r.code}`)
  const bad = await svc.call("POST", `/v1/teams/${t.team}/invites`, { token: t.admin.token, json: { role: "owner" } })
  expect(bad.status).toBe(400)
})

test("new link cancels the old one", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const first = await invite(svc, t)
  const second = await invite(svc, t)
  const user = await svc.signIn("late")
  const old = await join(svc, user, first.code)
  expect(old.status).toBe(404)
  expect(old.json).toEqual({ error: "not_found" })
  expect((await join(svc, user, second.code)).json).toEqual({ team: t.team, status: "pending" })
})

test("a join waits for an admin", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const { code } = await invite(svc, t)
  const user = await svc.signIn("new")
  expect((await join(svc, user, code, "Bia")).json).toEqual({ team: t.team, status: "pending" })
  expect((await svc.call("GET", "/v1/teams", { token: user.token })).json).toEqual({
    teams: [{ team: t.team, role: "member", name: enc("Crew"), pending: true }],
  })
  expect((await members(svc, t, user)).status).toBe(403)
  const seen = (await members(svc, t, t.admin)).json
  expect(seen.requests).toEqual([{ user: user.user, role: "member", name: enc("Bia"), at: svc.clock.ms }])
})

test("approving makes a member, rejecting forgets the request", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const { code } = await invite(svc, t)
  const yes = await svc.signIn("yes")
  const no = await svc.signIn("no")
  await join(svc, yes, code, "Yes")
  await join(svc, no, code, "No")
  expect((await decide(svc, t, yes.user, true)).json).toEqual({ status: "approved" })
  expect((await decide(svc, t, no.user, false)).json).toEqual({ status: "rejected" })
  expect((await decide(svc, t, no.user, true)).status).toBe(404)
  const seen = (await members(svc, t, t.admin)).json
  expect(seen.requests).toEqual([])
  expect(seen.members.map(m => [m.user, m.role, m.name])).toEqual([
    [t.admin.user, "admin", enc("Admin")],
    [yes.user, "member", enc("Yes")],
  ])
  expect((await members(svc, t, yes)).status).toBe(200)
  expect((await svc.call("GET", "/v1/teams", { token: no.token })).json).toEqual({ teams: [] })
})

test("members do not see requests", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  const seen = (await members(svc, t, m)).json
  expect(seen.members.length).toBe(2)
  expect("requests" in seen).toBe(false)
})

test("a member opening an admin link asks to become admin", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  const { code } = await invite(svc, t, "admin")
  expect((await join(svc, m, code)).json).toEqual({ team: t.team, status: "pending" })
  expect((await svc.call("GET", "/v1/teams", { token: m.token })).json.teams).toEqual([
    { team: t.team, role: "member", name: enc("Crew"), pending: false },
  ])
  expect((await decide(svc, t, m.user, true)).json).toEqual({ status: "approved" })
  const mine = (await members(svc, t, t.admin)).json.members.find(x => x.user === m.user)
  expect(mine.role).toBe("admin")
  expect(mine.name).toBe(enc("m"))
})

test("joining again updates the same request", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const { code } = await invite(svc, t)
  const user = await svc.signIn("twice")
  await join(svc, user, code, "First")
  await join(svc, user, code, "Second")
  expect((await members(svc, t, t.admin)).json.requests.map(r => r.name)).toEqual([enc("Second")])
})

test("a member opening a member link is already in", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  const { code } = await invite(svc, t)
  expect((await join(svc, m, code)).json).toEqual({ team: t.team, status: "member" })
  expect((await join(svc, t.admin, code)).json).toEqual({ team: t.team, status: "member" })
  expect((await members(svc, t, t.admin)).json.requests).toEqual([])
})

test("fifty pending requests at most", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const { code } = await invite(svc, t)
  for (let i = 0; i < 50; i++) expect((await join(svc, await svc.signIn(`u${i}`), code)).status).toBe(200)
  const r = await join(svc, await svc.signIn("u50"), code)
  expect(r.status).toBe(409)
  expect(r.json).toEqual({ error: "too_many_requests" })
})

test("a join needs a valid code and name", async () => {
  const svc = makeService()
  const user = await svc.signIn()
  expect((await join(svc, user, "short")).status).toBe(400)
  expect((await svc.call("POST", "/v1/join", { token: user.token, json: { code: "A".repeat(22) } })).status).toBe(400)
  expect((await join(svc, user, "A".repeat(22))).status).toBe(404)
})
