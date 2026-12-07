import { expect, test } from "bun:test"
import { toB64 } from "../src/http.js"
import { TEAM_BYTES_MAX } from "../src/limits.js"
import { addMember, enc, makeBlocks, makeService, makeTeam } from "./fakes.js"

const TAG = "665544332211"
const OUT = "00000000b2000001"
const hex = i => i.toString(16).padStart(16, "0")
const upload = (svc, t, who, body, outing = OUT, query = `?tag=${TAG}`) =>
  svc.call("PUT", `/v1/teams/${t.team}/outings/${outing}${query}`, { token: who.token, body })
const list = async (svc, t, who, since) =>
  (await svc.call("GET", `/v1/teams/${t.team}/outings${since === undefined ? "" : `?since=${since}`}`, { token: who.token })).json
// The one R2 object holding the outing (null if none).
const stored = async (svc, t, outing = OUT) => {
  const keys = svc.env.OUTINGS.keys().filter(k => k.startsWith(`outings/${t.team}/${outing}`))
  expect(keys.length).toBeLessThanOrEqual(1)
  if (!keys.length) return null
  return new Uint8Array(await (await svc.env.OUTINGS.get(keys[0])).arrayBuffer())
}
const download = async (svc, t, who, outing = OUT) =>
  (await svc.call("GET", `/v1/teams/${t.team}/outings/${outing}`, { token: who.token })).bytes
const summary = (svc, t, who, s, outing = OUT) =>
  svc.call("PUT", `/v1/teams/${t.team}/outings/${outing}/summary`, { token: who.token, json: { summary: s } })
const putCrew = (svc, t, who, version, c, outing = OUT) =>
  svc.call("PUT", `/v1/teams/${t.team}/outings/${outing}/crew`, { token: who.token, json: { version, crew: c } })
const remove = (svc, t, who, outing = OUT) => svc.call("DELETE", `/v1/teams/${t.team}/outings/${outing}`, { token: who.token })

async function crew() {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  return { svc, t, m }
}

test("an upload is stored as sent", async () => {
  const { svc, t, m } = await crew()
  const body = makeBlocks(OUT, 3)
  expect((await upload(svc, t, m, body)).json).toEqual({ blocks: 3 })
  expect(await stored(svc, t)).toEqual(body)
  const l = await list(svc, t, t.admin)
  expect(l.outings).toEqual([
    {
      outing: OUT,
      tag: TAG,
      blocks: 3,
      bytes: 1536,
      uploadedAt: svc.clock.ms,
      uploadedBy: m.user,
      summary: null,
      crew: null,
      crewVersion: 0,
    },
  ])
  expect(l.deleted).toEqual([])
  expect(l.more).toBe(false)
})

test("upload checks", async () => {
  const { svc, t, m } = await crew()
  const status = async (...args) => (await upload(svc, t, ...args)).status
  expect(await status(m, new Uint8Array(1000))).toBe(400)
  expect(await status(m, new Uint8Array(0))).toBe(400)
  expect(await status(m, makeBlocks(OUT, 1001))).toBe(413)
  const badType = makeBlocks(OUT, 3)
  badType[512] = 0xa8
  expect(await status(m, badType)).toBe(400)
  const mixed = makeBlocks(OUT, 3)
  mixed.set(makeBlocks("00000000b2000002", 1), 1024)
  expect(await status(m, mixed)).toBe(400)
  expect(await status(m, makeBlocks(OUT, 1), OUT, "")).toBe(400)
  expect(await status(m, makeBlocks(OUT, 1), OUT, "?tag=66:55:44:33:22:11")).toBe(400)
  expect(await status(m, makeBlocks(OUT, 1), OUT, "?tag=66554433221")).toBe(400)
  const outsider = await svc.signIn("outsider")
  expect(await status(outsider, makeBlocks(OUT, 1))).toBe(403)
  const { code } = (await svc.call("POST", `/v1/teams/${t.team}/invites`, { token: t.admin.token, json: { role: "member" } })).json
  const pending = await svc.signIn("pending")
  await svc.call("POST", "/v1/join", { token: pending.token, json: { code, memberName: enc("p") } })
  expect(await status(pending, makeBlocks(OUT, 1))).toBe(403)
  expect(svc.env.OUTINGS.keys()).toEqual([])
  expect((await list(svc, t, m)).outings).toEqual([])
})

test("a smaller or equal re-upload changes nothing", async () => {
  const { svc, t, m } = await crew()
  const three = makeBlocks(OUT, 3)
  await upload(svc, t, m, three)
  const { seq } = await list(svc, t, m)
  expect((await upload(svc, t, t.admin, makeBlocks(OUT, 2))).json).toEqual({ blocks: 3 })
  expect((await upload(svc, t, t.admin, makeBlocks(OUT, 3))).json).toEqual({ blocks: 3 })
  expect(await stored(svc, t)).toEqual(three)
  expect((await list(svc, t, m, seq)).outings).toEqual([])
})

test("a larger one replaces it", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, m, makeBlocks(OUT, 3))
  await summary(svc, t, m, enc("s"))
  const four = makeBlocks(OUT, 4)
  expect((await upload(svc, t, t.admin, four)).json).toEqual({ blocks: 4 })
  expect(await stored(svc, t)).toEqual(four)
  const [o] = (await list(svc, t, m)).outings
  expect([o.blocks, o.bytes, o.uploadedBy, o.summary]).toEqual([4, 2048, t.admin.user, enc("s")])
})

test("failed R2 write records nothing", async () => {
  const { svc, t, m } = await crew()
  svc.env.OUTINGS.failPuts = true
  const r = await upload(svc, t, m, makeBlocks(OUT, 3))
  expect(r.status).toBe(500)
  expect(r.json).toEqual({ error: "internal" })
  expect(await list(svc, t, m)).toEqual({ seq: 0, more: false, outings: [], deleted: [] })
})

test("re-upload of a deleted outing stays deleted", async () => {
  const { svc, t, m } = await crew()
  const body = makeBlocks(OUT, 3)
  await upload(svc, t, m, body)
  expect((await remove(svc, t, t.admin)).json).toEqual({ ok: true })
  const again = await upload(svc, t, m, makeBlocks(OUT, 5))
  expect(again.status).toBe(200)
  expect(again.json).toEqual({ blocks: 0, deleted: true })
  expect(svc.env.OUTINGS.keys()).toEqual([])
  const l = await list(svc, t, m)
  expect(l.outings).toEqual([])
  expect(l.deleted).toEqual([OUT])
})

test("an outing deleted while its upload is in flight stays deleted", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, m, makeBlocks(OUT, 2))
  svc.env.OUTINGS.beforePut = async () => {
    expect((await remove(svc, t, t.admin)).status).toBe(200)
  }
  expect((await upload(svc, t, m, makeBlocks(OUT, 3))).json).toEqual({ blocks: 0, deleted: true })
  expect(svc.env.OUTINGS.keys()).toEqual([])
  expect((await list(svc, t, m)).deleted).toEqual([OUT])
})

test("only admins delete", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, m, makeBlocks(OUT, 3))
  expect((await remove(svc, t, m)).status).toBe(403)
  expect((await stored(svc, t)).length).toBe(1536)
  expect((await remove(svc, t, t.admin, "00000000000000ff")).status).toBe(404)
})

test("a deleted outing is gone", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, m, makeBlocks(OUT, 3))
  await summary(svc, t, m, enc("s"))
  await putCrew(svc, t, m, 0, enc("c"))
  await remove(svc, t, t.admin)
  expect((await svc.call("GET", `/v1/teams/${t.team}/outings/${OUT}`, { token: m.token })).status).toBe(404)
  expect((await summary(svc, t, m, enc("s2"))).status).toBe(404)
  expect((await putCrew(svc, t, m, 1, enc("c2"))).status).toBe(404)
  expect(svc.env.OUTINGS.keys()).toEqual([])
  const row = svc.env.DB.prepare("SELECT blocks, bytes, summary, crew, deleted FROM outings").first()
  expect(row).toEqual({ blocks: 0, bytes: 0, summary: null, crew: null, deleted: 1 })
  expect((await remove(svc, t, t.admin)).status).toBe(200)
})

test("download returns the bytes", async () => {
  const { svc, t, m } = await crew()
  const body = makeBlocks(OUT, 2)
  await upload(svc, t, t.admin, body)
  const r = await svc.call("GET", `/v1/teams/${t.team}/outings/${OUT}`, { token: m.token })
  expect(r.status).toBe(200)
  expect(r.headers.get("content-type")).toBe("application/octet-stream")
  expect(r.bytes).toEqual(body)
  expect((await svc.call("GET", `/v1/teams/${t.team}/outings/00000000000000ff`, { token: m.token })).status).toBe(404)
  const outsider = await svc.signIn("outsider")
  expect((await svc.call("GET", `/v1/teams/${t.team}/outings/${OUT}`, { token: outsider.token })).status).toBe(403)
})

test("summaries", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, t.admin, makeBlocks(OUT, 2))
  expect((await summary(svc, t, m, enc("fast"))).json).toEqual({ ok: true })
  expect((await list(svc, t, t.admin)).outings[0].summary).toBe(enc("fast"))
  expect((await summary(svc, t, m, toB64(new Uint8Array(8193)))).status).toBe(413)
  expect((await summary(svc, t, m, toB64(new Uint8Array(8192)))).status).toBe(200)
  expect((await summary(svc, t, m, enc("x"), "00000000000000ff")).status).toBe(404)
})

test("the list returns only changes", async () => {
  const { svc, t, m } = await crew()
  const A = hex(1)
  const B = hex(2)
  await upload(svc, t, m, makeBlocks(A, 1), A)
  const first = await list(svc, t, m)
  expect(first.outings.map(o => o.outing)).toEqual([A])
  expect(await list(svc, t, m, first.seq)).toEqual({ seq: first.seq, more: false, outings: [], deleted: [] })
  await upload(svc, t, m, makeBlocks(B, 1), B)
  const second = await list(svc, t, m, first.seq)
  expect(second.outings.map(o => o.outing)).toEqual([B])
  await summary(svc, t, m, enc("A"), A)
  const third = await list(svc, t, m, second.seq)
  expect(third.outings.map(o => [o.outing, o.summary])).toEqual([[A, enc("A")]])
  for (const since of ["-1", "abc", "1.5", ""])
    expect((await svc.call("GET", `/v1/teams/${t.team}/outings?since=${since}`, { token: m.token })).status).toBe(400)
})

test("changes page without gaps", async () => {
  const { svc, t, m } = await crew()
  for (let i = 1; i <= 501; i++) await upload(svc, t, m, makeBlocks(hex(i), 1), hex(i))
  const page1 = await list(svc, t, m, 0)
  expect(page1.outings.length).toBe(500)
  expect(page1.more).toBe(true)
  await summary(svc, t, m, enc("first"), hex(1))
  const page2 = await list(svc, t, m, page1.seq)
  expect(page2.outings.map(o => o.outing)).toEqual([hex(501), hex(1)])
  expect(page2.more).toBe(false)
  const seen = new Set([...page1.outings, ...page2.outings].map(o => o.outing))
  expect(seen.size).toBe(501)
})

test("the team's storage is capped", async () => {
  const { svc, t, m } = await crew()
  svc.env.DB.prepare(
    `INSERT INTO outings (team_id, outing_id, tag_id, blocks, bytes, uploaded_at, uploaded_by, seq, r2_key)
     VALUES (?, '00000000000000aa', ?, 1, ?, 0, ?, 0, 'x')`,
  )
    .bind(t.team, TAG, TEAM_BYTES_MAX - 100, m.user)
    .run()
  const r = await upload(svc, t, m, makeBlocks(OUT, 1))
  expect(r.status).toBe(413)
  expect(r.json).toEqual({ error: "too_large" })
  expect(svc.env.OUTINGS.keys()).toEqual([])
})

test("a smaller upload racing a larger one leaves the larger stored", async () => {
  const { svc, t, m } = await crew()
  const three = makeBlocks(OUT, 3)
  svc.env.OUTINGS.beforePut = async () => {
    expect((await upload(svc, t, t.admin, three)).json).toEqual({ blocks: 3 })
  }
  expect((await upload(svc, t, m, makeBlocks(OUT, 2))).json).toEqual({ blocks: 3 })
  expect(await stored(svc, t)).toEqual(three)
  expect(await download(svc, t, m)).toEqual(three)
})

test("a replaced upload leaves one object", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, m, makeBlocks(OUT, 2))
  const three = makeBlocks(OUT, 3)
  await upload(svc, t, m, three)
  expect(svc.env.OUTINGS.keys().length).toBe(1)
  expect(await download(svc, t, m)).toEqual(three)
})

test("a delete racing a larger re-upload leaves nothing in R2", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, m, makeBlocks(OUT, 2))
  svc.env.DB.beforeBatch = async () => {
    expect((await upload(svc, t, m, makeBlocks(OUT, 3))).json).toEqual({ blocks: 3 })
  }
  expect((await remove(svc, t, t.admin)).json).toEqual({ ok: true })
  expect(svc.env.OUTINGS.keys()).toEqual([])
  expect((await list(svc, t, m)).deleted).toEqual([OUT])
})

test("deleting a deleted outing again removes any bytes left", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, m, makeBlocks(OUT, 2))
  await remove(svc, t, t.admin)
  const { r2_key } = svc.env.DB.prepare("SELECT r2_key FROM outings").first()
  await svc.env.OUTINGS.put(r2_key, new Uint8Array(512))
  expect((await remove(svc, t, t.admin)).json).toEqual({ ok: true })
  expect(svc.env.OUTINGS.keys()).toEqual([])
})

test("an upload racing team deletion leaves nothing", async () => {
  const { svc, t, m } = await crew()
  svc.env.OUTINGS.beforePut = async () => {
    expect((await svc.call("DELETE", `/v1/teams/${t.team}`, { token: t.admin.token })).status).toBe(200)
  }
  expect((await upload(svc, t, m, makeBlocks(OUT, 2))).status).not.toBe(200)
  expect(svc.env.OUTINGS.keys()).toEqual([])
})

test("an upload landing during team deletion is swept", async () => {
  const { svc, t, m } = await crew()
  svc.env.DB.beforeBatch = async () => {
    expect((await upload(svc, t, m, makeBlocks(OUT, 2))).status).toBe(200)
  }
  expect((await svc.call("DELETE", `/v1/teams/${t.team}`, { token: t.admin.token })).status).toBe(200)
  expect(svc.env.OUTINGS.keys()).toEqual([])
  expect(svc.env.DB.prepare("SELECT COUNT(*) AS n FROM outings").first("n")).toBe(0)
})

test("crew: put then list", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, t.admin, makeBlocks(OUT, 2))
  const before = (await list(svc, t, m)).seq
  expect((await putCrew(svc, t, m, 0, enc("ana"))).json).toEqual({ version: 1 })
  const l = await list(svc, t, t.admin, before)
  expect(l.outings.map(o => [o.outing, o.crew, o.crewVersion])).toEqual([[OUT, enc("ana"), 1]])
  expect((await putCrew(svc, t, m, 1, enc("ana bia"))).json).toEqual({ version: 2 })
  expect((await list(svc, t, m)).outings[0]).toMatchObject({ crew: enc("ana bia"), crewVersion: 2 })
})

test("crew: stale version is 409", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, t.admin, makeBlocks(OUT, 2))
  await putCrew(svc, t, m, 0, enc("a"))
  expect((await putCrew(svc, t, m, 0, enc("b"))).status).toBe(409)
  expect((await putCrew(svc, t, t.admin, 2, enc("b"))).status).toBe(409)
  expect((await list(svc, t, m)).outings[0]).toMatchObject({ crew: enc("a"), crewVersion: 1 })
})

test("crew: a member, not only admins, can write", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, t.admin, makeBlocks(OUT, 2))
  expect((await putCrew(svc, t, m, 0, enc("a"))).status).toBe(200)
  expect((await putCrew(svc, t, t.admin, 1, enc("b"))).status).toBe(200)
  const outsider = await svc.signIn("outsider")
  expect((await putCrew(svc, t, outsider, 2, enc("c"))).status).toBe(403)
})

test("crew: deleted outing is 404", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, t.admin, makeBlocks(OUT, 2))
  await remove(svc, t, t.admin)
  expect((await putCrew(svc, t, m, 0, enc("a"))).status).toBe(404)
  expect((await putCrew(svc, t, m, 0, enc("a"), "00000000000000ff")).status).toBe(404)
})

test("crew: over CREW_MAX is refused", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, t.admin, makeBlocks(OUT, 2))
  expect((await putCrew(svc, t, m, 0, toB64(new Uint8Array(8193)))).status).toBe(413)
  expect((await putCrew(svc, t, m, 0, "not base64!")).status).toBe(400)
  expect((await putCrew(svc, t, m, -1, enc("a"))).status).toBe(400)
  expect((await putCrew(svc, t, m, 0, toB64(new Uint8Array(8192)))).status).toBe(200)
})

test("crew: a new upload of the outing keeps its crew", async () => {
  const { svc, t, m } = await crew()
  await upload(svc, t, t.admin, makeBlocks(OUT, 2))
  await putCrew(svc, t, m, 0, enc("a"))
  await upload(svc, t, m, makeBlocks(OUT, 3))
  expect((await list(svc, t, m)).outings[0]).toMatchObject({ blocks: 3, crew: enc("a"), crewVersion: 1 })
})
