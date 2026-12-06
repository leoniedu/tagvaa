import { expect, test } from "bun:test"
import { toB64 } from "../src/http.js"
import { addMember, enc, makeService, makeTeam } from "./fakes.js"

const get = (svc, t, who, kind) => svc.call("GET", `/v1/teams/${t.team}/records/${kind}`, { token: who.token })
const put = (svc, t, who, kind, version, body) =>
  svc.call("PUT", `/v1/teams/${t.team}/records/${kind}`, { token: who.token, json: { version, body } })

test("no record yet is version 0", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  expect((await get(svc, t, t.admin, "keys")).json).toEqual({ version: 0, body: null })
})

test("an admin writes, members read", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  expect((await put(svc, t, t.admin, "boats", 0, enc("boats v1"))).json).toEqual({ version: 1 })
  expect((await get(svc, t, m, "boats")).json).toEqual({ version: 1, body: enc("boats v1") })
  expect((await get(svc, t, m, "keys")).json).toEqual({ version: 0, body: null })
  const stranger = await svc.signIn("stranger")
  expect((await get(svc, t, stranger, "boats")).status).toBe(403)
})

test("members cannot write", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const m = await addMember(svc, t, "m")
  const r = await put(svc, t, m, "boats", 0, enc("mine"))
  expect(r.status).toBe(403)
  expect((await get(svc, t, m, "boats")).json.version).toBe(0)
})

test("a stale write is refused", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const other = await addMember(svc, t, "other", "admin")
  await put(svc, t, t.admin, "keys", 0, enc("k1"))
  expect((await put(svc, t, t.admin, "keys", 1, enc("first"))).json).toEqual({ version: 2 })
  const late = await put(svc, t, other, "keys", 1, enc("second"))
  expect(late.status).toBe(409)
  expect(late.json).toEqual({ error: "conflict" })
  expect((await get(svc, t, other, "keys")).json).toEqual({ version: 2, body: enc("first") })
  expect((await put(svc, t, other, "keys", 0, enc("again"))).status).toBe(409)
})

test("a version is a non-negative integer", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  for (const version of [-1, 1.5, "0", undefined]) expect((await put(svc, t, t.admin, "keys", version, enc("x"))).status).toBe(400)
})

test("caps", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  const bytes = n => toB64(new Uint8Array(n))
  expect((await put(svc, t, t.admin, "keys", 0, bytes(16385))).status).toBe(413)
  expect((await put(svc, t, t.admin, "keys", 0, bytes(16384))).status).toBe(200)
  expect((await put(svc, t, t.admin, "boats", 0, bytes(65537))).status).toBe(413)
  expect((await put(svc, t, t.admin, "boats", 0, bytes(65536))).status).toBe(200)
})

test("unknown kind is 404", async () => {
  const svc = makeService()
  const t = await makeTeam(svc)
  expect((await get(svc, t, t.admin, "names")).status).toBe(404)
  expect((await put(svc, t, t.admin, "names", 0, enc("x"))).status).toBe(404)
})
