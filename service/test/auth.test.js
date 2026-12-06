import { expect, test } from "bun:test"
import { authenticate } from "../src/auth.js"
import { sha256Hex } from "../src/http.js"
import { SESSION_IDLE_MS } from "../src/limits.js"
import { makeService } from "./fakes.js"

const DAY = 24 * 3600 * 1000
const rows = (svc, sql) => svc.env.DB.prepare(sql).all().results
const bearer = (svc, token) =>
  authenticate(new Request("https://svc.test/x", { headers: { authorization: `Bearer ${token}` } }), svc.env, svc.deps)

async function refusedWith(promise, status, code) {
  let error
  try {
    await promise
  } catch (e) {
    error = e
  }
  expect(error && error.status).toBe(status)
  expect(error.code).toBe(code)
}

test("sign-in creates one user per Apple sub", async () => {
  const svc = makeService()
  const a = await svc.signIn("sub-a")
  const again = await svc.signIn("sub-a")
  const b = await svc.signIn("sub-b")
  expect(again.user).toBe(a.user)
  expect(b.user).not.toBe(a.user)
  expect(a.user).toMatch(/^[A-Za-z0-9_-]{22}$/)
  expect(a.token).not.toBe(again.token)
  expect(rows(svc, "SELECT * FROM users").length).toBe(2)
})

test("only the token's hash is stored", async () => {
  const svc = makeService()
  const { token } = await svc.signIn()
  const sessions = rows(svc, "SELECT * FROM sessions")
  expect(sessions.length).toBe(1)
  expect(sessions[0].token_hash).toBe(await sha256Hex(token))
  for (const table of ["users", "sessions"])
    for (const row of rows(svc, `SELECT * FROM ${table}`)) expect(Object.values(row)).not.toContain(token)
})

test("policy version is recorded at each sign-in", async () => {
  const svc = makeService()
  const signIn = async policyVersion =>
    svc.call("POST", "/v1/session", { json: { identityToken: await svc.apple.token(), policyVersion } })
  expect((await signIn("1")).status).toBe(200)
  expect(rows(svc, "SELECT policy_version, policy_at FROM users")).toEqual([{ policy_version: "1", policy_at: svc.clock.ms }])
  svc.clock.ms += DAY
  expect((await signIn("2")).status).toBe(200)
  expect(rows(svc, "SELECT policy_version, policy_at FROM users")).toEqual([{ policy_version: "2", policy_at: svc.clock.ms }])
})

test("sign-in needs a policy version", async () => {
  const svc = makeService()
  for (const policyVersion of [undefined, "", "x".repeat(33), 2]) {
    const r = await svc.call("POST", "/v1/session", { json: { identityToken: await svc.apple.token(), policyVersion } })
    expect(r.status).toBe(400)
    expect(r.json).toEqual({ error: "bad_request" })
  }
  expect(rows(svc, "SELECT * FROM users").length).toBe(0)
})

test("bad Apple token is 401 bad_token", async () => {
  const svc = makeService()
  const r = await svc.call("POST", "/v1/session", {
    json: { identityToken: await svc.apple.token({ aud: "com.other" }), policyVersion: "1" },
  })
  expect(r.status).toBe(401)
  expect(r.json).toEqual({ error: "bad_token" })
})

test("authenticate refuses no, malformed and unknown bearers", async () => {
  const svc = makeService()
  await svc.signIn()
  for (const authorization of [undefined, "Bearer", "Bearer abc", "Basic " + "a".repeat(43), "Bearer " + "a".repeat(43)]) {
    const headers = authorization === undefined ? {} : { authorization }
    const r = await svc.call("DELETE", "/v1/session", { headers })
    expect(r.status).toBe(401)
    expect(r.json).toEqual({ error: "unauthorized" })
  }
})

test("a session expires after 90 days unused", async () => {
  const svc = makeService()
  const { token } = await svc.signIn()
  svc.clock.ms += SESSION_IDLE_MS + 1
  await refusedWith(bearer(svc, token), 401, "unauthorized")
  expect(rows(svc, "SELECT * FROM sessions").length).toBe(0)
})

test("use keeps it alive", async () => {
  const svc = makeService()
  const { token, user } = await svc.signIn()
  svc.clock.ms += 80 * DAY
  expect(await bearer(svc, token)).toEqual({ id: user })
  svc.clock.ms += 80 * DAY
  expect(await bearer(svc, token)).toEqual({ id: user })
})

test("sign-out ends the session", async () => {
  const svc = makeService()
  const { token } = await svc.signIn()
  const other = await svc.signIn()
  expect((await svc.call("DELETE", "/v1/session", { token })).json).toEqual({ ok: true })
  await refusedWith(bearer(svc, token), 401, "unauthorized")
  expect((await bearer(svc, other.token)).id).toBe(other.user)
})
