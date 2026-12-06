import { expect, test } from "bun:test"
import { toB64 } from "../src/http.js"
import { addMember, makeService, makeTeam } from "./fakes.js"

const TAG = "665544332211"
const SEALED = toB64(new Uint8Array(96).fill(7))
const base = (t, tag = TAG) => `/v1/teams/${t.team}/tags/${tag}`
const register = (svc, t, who, keyGen, tag = TAG) => svc.call("PUT", base(t, tag), { token: who.token, json: { keyGen } })
const rekey = (svc, t, who, toKeyGen, sealed = SEALED) =>
  svc.call("PUT", `${base(t)}/rekey`, { token: who.token, json: { toKeyGen, sealed } })
const seen = (svc, t, who, keyGen, tag = TAG) => svc.call("POST", `${base(t, tag)}/seen`, { token: who.token, json: { keyGen } })
const list = async (svc, t, who) => (await svc.call("GET", `/v1/teams/${t.team}/tags`, { token: who.token })).json

test("an admin registers a Tag, members list it", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  expect((await register(svc, t, t.admin, 1)).json).toEqual({ ok: true })
  expect(await list(svc, t, m)).toEqual({ tags: [{ tag: TAG, keyGen: 1, rekey: null, lastSeen: null }] })
})

test("keyGen is an integer from 1 to 2^32-1", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  for (const keyGen of [0, -1, 1.5, 2 ** 32, "1", undefined]) expect((await register(svc, t, t.admin, keyGen)).status).toBe(400)
  expect((await register(svc, t, t.admin, 2 ** 32 - 1)).status).toBe(200)
  expect((await svc.call("PUT", base(t, "66:55:44:33:22:11"), { token: t.admin.token, json: { keyGen: 1 } })).status).toBe(404)
})

test("members cannot register or release", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  expect((await register(svc, t, m, 1)).status).toBe(403)
  await register(svc, t, t.admin, 1)
  expect((await svc.call("DELETE", base(t), { token: m.token })).status).toBe(403)
  expect((await rekey(svc, t, m, 2)).status).toBe(403)
  expect((await list(svc, t, m)).tags.length).toBe(1)
})

test("a re-key waits for a phone", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  await register(svc, t, t.admin, 1)
  expect((await rekey(svc, t, t.admin, 2)).json).toEqual({ ok: true })
  expect((await list(svc, t, m)).tags[0].rekey).toEqual({ toKeyGen: 2, sealed: SEALED })
  await register(svc, t, t.admin, 1)
  expect((await list(svc, t, m)).tags[0].rekey).toEqual({ toKeyGen: 2, sealed: SEALED })
})

test("re-key checks", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  await register(svc, t, t.admin, 1)
  expect((await rekey(svc, t, t.admin, 2, toB64(new Uint8Array(95)))).status).toBe(400)
  expect((await rekey(svc, t, t.admin, 2, toB64(new Uint8Array(97)))).status).toBe(400)
  const same = await rekey(svc, t, t.admin, 1)
  expect(same.status).toBe(409)
  expect(same.json).toEqual({ error: "conflict" })
  expect((await rekey(svc, t, t.admin, 0)).status).toBe(400)
  expect((await svc.call("PUT", `/v1/teams/${t.team}/tags/aabbccddeeff/rekey`, { token: t.admin.token, json: { toKeyGen: 2, sealed: SEALED } })).status).toBe(404)
  expect((await list(svc, t, t.admin)).tags[0].rekey).toBe(null)
})

test("seen at the new keyGen clears the re-key", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  await register(svc, t, t.admin, 1)
  await rekey(svc, t, t.admin, 2)
  svc.clock.ms += 5000
  expect((await seen(svc, t, m, 2)).json).toEqual({ ok: true })
  expect((await list(svc, t, m)).tags).toEqual([{ tag: TAG, keyGen: 2, rekey: null, lastSeen: svc.clock.ms }])
})

test("seen at the old keyGen keeps it", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  await register(svc, t, t.admin, 1)
  await rekey(svc, t, t.admin, 2)
  svc.clock.ms += 5000
  await seen(svc, t, m, 1)
  expect((await list(svc, t, m)).tags).toEqual([
    { tag: TAG, keyGen: 1, rekey: { toKeyGen: 2, sealed: SEALED }, lastSeen: svc.clock.ms },
  ])
})

test("seen on an unregistered Tag is 404", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const r = await seen(svc, t, t.admin, 1)
  expect(r.status).toBe(404)
  expect(r.json).toEqual({ error: "not_found" })
})

test("release removes it", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  await register(svc, t, t.admin, 1)
  await rekey(svc, t, t.admin, 2)
  expect((await svc.call("DELETE", base(t), { token: t.admin.token })).json).toEqual({ ok: true })
  expect(await list(svc, t, t.admin)).toEqual({ tags: [] })
  expect((await seen(svc, t, t.admin, 1)).status).toBe(404)
})

test("the same Tag id in two teams", async () => {
  const svc = makeService()
  const a = await makeTeam(svc)
  const b = await makeTeam(svc)
  await register(svc, a, a.admin, 1)
  await register(svc, b, b.admin, 3)
  expect((await list(svc, a, a.admin)).tags.map(x => [x.tag, x.keyGen])).toEqual([[TAG, 1]])
  expect((await list(svc, b, b.admin)).tags.map(x => [x.tag, x.keyGen])).toEqual([[TAG, 3]])
})
