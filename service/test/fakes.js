import { Database } from "bun:sqlite"
import { readdirSync, readFileSync } from "fs"
import { randomToken, toB64, toB64url } from "../src/http.js"
import { handle } from "../src/worker.js"

const MIGRATIONS = new URL("../migrations/", import.meta.url)
const WRITES = /^\s*(INSERT|UPDATE|DELETE|REPLACE)\b/i

// D1 over bun:sqlite, with every migration applied. Statements answer synchronously; the Worker awaits them.
export function fakeD1() {
  const db = new Database(":memory:")
  for (const f of readdirSync(MIGRATIONS).filter(f => f.endsWith(".sql")).sort())
    db.exec(readFileSync(new URL(f, MIGRATIONS), "utf8"))
  const exec = (sql, values) => {
    const results = db.query(sql).all(...values)
    const changes = WRITES.test(sql) ? db.query("SELECT changes() AS c").get().c : 0
    return { results, meta: { changes } }
  }
  const statement = (sql, values = []) => ({
    sql,
    values,
    bind: (...v) => statement(sql, v),
    first(column) {
      const row = exec(sql, values).results[0]
      if (row === undefined) return null
      return column === undefined ? row : (row[column] ?? null)
    },
    all: () => exec(sql, values),
    run: () => exec(sql, values),
  })
  // beforeBatch runs once, just before the next batch, to let a test land another request there.
  const d1 = {
    beforeBatch: null,
    prepare: sql => statement(sql),
    async batch(statements) {
      if (d1.beforeBatch) {
        const hook = d1.beforeBatch
        d1.beforeBatch = null
        await hook()
      }
      return db.transaction(() => statements.map(s => exec(s.sql, s.values)))()
    },
  }
  return d1
}

const RSA = { name: "RSASSA-PKCS1-v1_5", modulusLength: 2048, publicExponent: new Uint8Array([1, 0, 1]), hash: "SHA-256" }
const b64url = bytes => toB64url(bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes))
const jsonPart = value => b64url(new TextEncoder().encode(JSON.stringify(value)))

// Apple's key server and tokens signed with its keys. rotate() adds a key under a new kid and signs with it.
export function makeApple(bundleId, now = () => 1_765_000_000_000) {
  const keys = []
  const newKey = () => {
    const key = { kid: randomToken(8), pair: crypto.subtle.generateKey(RSA, true, ["sign", "verify"]) }
    keys.push(key)
    return key
  }
  let current = newKey()
  const apple = {
    calls: 0,
    async fetch(url) {
      if (String(url) !== "https://appleid.apple.com/auth/keys") throw new Error(`unexpected fetch ${url}`)
      apple.calls++
      const jwks = []
      for (const k of keys) {
        const jwk = await crypto.subtle.exportKey("jwk", (await k.pair).publicKey)
        jwks.push({ kty: "RSA", kid: k.kid, use: "sig", alg: "RS256", n: jwk.n, e: jwk.e })
      }
      return new Response(JSON.stringify({ keys: jwks }), { headers: { "content-type": "application/json" } })
    },
    rotate() {
      current = newKey()
    },
    async token(claims = {}, { kid = current.kid, key, alg = "RS256" } = {}) {
      const payload = {
        iss: "https://appleid.apple.com",
        aud: bundleId,
        sub: "apple-sub-1",
        iat: Math.floor(now() / 1000),
        exp: Math.floor(now() / 1000) + 600,
        ...claims,
      }
      const signed = `${jsonPart({ alg, kid })}.${jsonPart(payload)}`
      const signer = key || (await current.pair).privateKey
      const sig = await crypto.subtle.sign(RSA.name, signer, new TextEncoder().encode(signed))
      return `${signed}.${b64url(sig)}`
    },
  }
  return apple
}

// R2 as a Map. failPuts = true makes put throw, as a failed write would; beforePut runs just before a put stores.
export function fakeR2(pageSize = 1000) {
  const objects = new Map()
  return {
    failPuts: false,
    beforePut: null,
    async put(key, value) {
      if (this.failPuts) throw new Error("R2 put failed")
      if (this.beforePut) {
        const hook = this.beforePut
        this.beforePut = null
        await hook(key)
      }
      const bytes = new Uint8Array(await new Response(value).arrayBuffer())
      objects.set(key, bytes)
      return { key, size: bytes.length }
    },
    async get(key) {
      const bytes = objects.get(key)
      if (!bytes) return null
      return { key, size: bytes.length, arrayBuffer: async () => bytes.slice().buffer }
    },
    async delete(keys) {
      for (const k of Array.isArray(keys) ? keys : [keys]) objects.delete(k)
    },
    async list({ prefix = "", cursor } = {}) {
      // The cursor is the last key returned, so deleting listed keys does not shift the next page.
      const all = [...objects.keys()].filter(k => k.startsWith(prefix) && (!cursor || k > cursor)).sort()
      const page = all.slice(0, pageSize)
      const truncated = all.length > pageSize
      return { objects: page.map(key => ({ key })), truncated, cursor: truncated ? page[page.length - 1] : undefined }
    },
    keys: () => [...objects.keys()].sort(),
  }
}

// The Worker with fake bindings, a settable clock and a fake Apple.
export function makeService() {
  const clock = { ms: 1_765_000_000_000 }
  const env = { DB: fakeD1(), OUTINGS: fakeR2(), APPLE_BUNDLE_ID: "com.eleon.tagvaa.recorder", APPLE_TEAM_ID: "ABCDE12345" }
  const apple = makeApple(env.APPLE_BUNDLE_ID, () => clock.ms)
  const deps = { fetch: apple.fetch, now: () => clock.ms }
  async function call(method, path, { token, json, body, headers = {} } = {}) {
    headers = { ...headers }
    if (token) headers.authorization = `Bearer ${token}`
    if (json !== undefined) {
      headers["content-type"] = "application/json"
      body = JSON.stringify(json)
    }
    const res = await handle(new Request(`https://svc.test${path}`, { method, headers, body }), env, deps)
    const bytes = new Uint8Array(await res.arrayBuffer())
    let parsed = null
    try {
      parsed = JSON.parse(new TextDecoder().decode(bytes))
    } catch {}
    return { status: res.status, json: parsed, bytes, headers: res.headers }
  }
  async function signIn(sub = "apple-sub-1") {
    const r = await call("POST", "/v1/session", { json: { identityToken: await apple.token({ sub }), policyVersion: "1" } })
    if (r.status !== 200) throw new Error(`sign-in failed: ${r.status} ${JSON.stringify(r.json)}`)
    return r.json
  }
  return { env, deps, clock, apple, call, signIn }
}

export const enc = text => toB64(new TextEncoder().encode(text))

// A team named "Crew" whose admin ("admin", named "Admin") is signed in.
export async function makeTeam(svc) {
  const admin = await svc.signIn("admin")
  const r = await svc.call("POST", "/v1/teams", { token: admin.token, json: { name: enc("Crew"), memberName: enc("Admin") } })
  if (r.status !== 200) throw new Error(`create team failed: ${r.status}`)
  return { team: r.json.team, admin }
}

// Signs in `sub` and brings them into the team through an invite link the admin approves; named `sub`.
export async function addMember(svc, t, sub, role = "member") {
  const who = await svc.signIn(sub)
  const { code } = (await svc.call("POST", `/v1/teams/${t.team}/invites`, { token: t.admin.token, json: { role } })).json
  await svc.call("POST", "/v1/join", { token: who.token, json: { code, memberName: enc(sub) } })
  const r = await svc.call("POST", `/v1/teams/${t.team}/requests/${who.user}`, { token: t.admin.token, json: { approve: true } })
  if (r.status !== 200) throw new Error(`approve failed: ${r.status}`)
  return who
}

// n sealed-looking blocks of one outing: type 0xA7, version 1, the outingId (16 hex digits) little-endian
// at bytes 12-19, the chunk index at 20-23, filler after.
export function makeBlocks(outing, n) {
  const out = new Uint8Array(n * 512)
  const id = BigInt(`0x${outing}`)
  for (let c = 0; c < n; c++) {
    const b = out.subarray(c * 512, (c + 1) * 512)
    b.fill((c * 7 + 3) & 0xff)
    b[0] = 0xa7
    b[1] = 1
    for (let i = 0; i < 8; i++) b[12 + i] = Number((id >> BigInt(8 * i)) & 0xffn)
    for (let i = 0; i < 4; i++) b[20 + i] = (c >> (8 * i)) & 0xff
  }
  return out
}
