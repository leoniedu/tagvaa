import { expect, test } from "bun:test"
import { handle, ROUTES } from "../src/worker.js"
import { fakeD1, fakeR2 } from "./fakes.js"

const env = () => ({ DB: fakeD1(), OUTINGS: fakeR2() })
const deps = () => ({ fetch: () => { throw new Error("no network in tests") }, now: () => 1_765_000_000_000 })

test("unknown path is a JSON 404", async () => {
  const res = await handle(new Request("https://svc.test/nope"), env(), deps())
  expect(res.status).toBe(404)
  expect(await res.json()).toEqual({ error: "not_found" })
})

test("known path, wrong method is 405", async () => {
  const res = await handle(new Request("https://svc.test/v1/health", { method: "POST" }), env(), deps())
  expect(res.status).toBe(405)
  expect(await res.json()).toEqual({ error: "method_not_allowed" })
})

test("health answers", async () => {
  expect(await (await handle(new Request("https://svc.test/v1/health"), env(), deps())).json()).toEqual({ ok: true })
})

test("a handler's unexpected error is a 500 without details", async () => {
  ROUTES.push({ method: "GET", path: /^\/v1\/boom$/, auth: false, handler: async () => { throw new Error("secret") } })
  try {
    const res = await handle(new Request("https://svc.test/v1/boom"), env(), deps())
    expect(res.status).toBe(500)
    expect(await res.json()).toEqual({ error: "internal" })
  } finally {
    ROUTES.pop()
  }
})

test("fake D1 has the schema", () => {
  const names = env().DB.prepare("SELECT name FROM sqlite_master WHERE type = 'table' ORDER BY name").all().results.map(r => r.name)
  expect(names).toEqual(["invites", "members", "outings", "records", "requests", "sessions", "tags", "teams", "users"])
})
