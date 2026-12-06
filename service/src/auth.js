import { verifyAppleToken } from "./apple.js"
import { HttpError, json, randomToken, readJson, sha256Hex } from "./http.js"
import { SESSION_IDLE_MS } from "./limits.js"

const unauthorized = () => new HttpError(401, "unauthorized")

function bearer(request) {
  const m = /^Bearer ([A-Za-z0-9_-]{43})$/.exec(request.headers.get("authorization") || "")
  if (!m) throw unauthorized()
  return m[1]
}

export async function signIn(ctx) {
  const { identityToken, policyVersion } = await readJson(ctx.request)
  if (typeof policyVersion !== "string" || policyVersion === "" || policyVersion.length > 32)
    throw new HttpError(400, "bad_request")
  const { env, deps } = ctx
  const sub = await verifyAppleToken(identityToken, { bundleId: env.APPLE_BUNDLE_ID, now: deps.now, fetch: deps.fetch })
  const now = deps.now()
  const user = await env.DB.prepare(
    `INSERT INTO users (id, apple_sub, policy_version, policy_at, created_at) VALUES (?, ?, ?, ?, ?)
     ON CONFLICT (apple_sub) DO UPDATE SET policy_version = excluded.policy_version, policy_at = excluded.policy_at
     RETURNING id`,
  )
    .bind(randomToken(16), sub, policyVersion, now, now)
    .first("id")
  const token = randomToken(32)
  await env.DB.prepare("INSERT INTO sessions (token_hash, user_id, last_used) VALUES (?, ?, ?)")
    .bind(await sha256Hex(token), user, now)
    .run()
  return json(200, { token, user })
}

export async function signOut(ctx) {
  await ctx.env.DB.prepare("DELETE FROM sessions WHERE token_hash = ?").bind(await sha256Hex(bearer(ctx.request))).run()
  return json(200, { ok: true })
}

// The signed-in user; a session unused for longer than SESSION_IDLE_MS is deleted and refused.
export async function authenticate(request, env, deps) {
  const hash = await sha256Hex(bearer(request))
  const now = deps.now()
  const row = await env.DB.prepare("SELECT user_id, last_used FROM sessions WHERE token_hash = ?").bind(hash).first()
  if (!row) throw unauthorized()
  if (now - row.last_used > SESSION_IDLE_MS) {
    await env.DB.prepare("DELETE FROM sessions WHERE token_hash = ?").bind(hash).run()
    throw unauthorized()
  }
  await env.DB.prepare("UPDATE sessions SET last_used = ? WHERE token_hash = ?").bind(now, hash).run()
  return { id: row.user_id }
}
