import { HttpError, fromB64 } from "./http.js"
import { APPLE_KEYS_TTL_MS } from "./limits.js"

const KEYS_URL = "https://appleid.apple.com/auth/keys"
const ISSUER = "https://appleid.apple.com"
const RSA = { name: "RSASSA-PKCS1-v1_5", hash: "SHA-256" }

let cache = { at: -Infinity, keys: new Map() }

const badToken = () => new HttpError(401, "bad_token")

function part(s) {
  if (!/^[A-Za-z0-9_-]+$/.test(s)) throw badToken()
  return fromB64(s.replace(/-/g, "+").replace(/_/g, "/") + "===".slice((s.length + 3) % 4))
}

const jsonPart = s => JSON.parse(new TextDecoder().decode(part(s)))

async function keyFor(kid, now, fetch) {
  if (now - cache.at < APPLE_KEYS_TTL_MS && cache.keys.has(kid)) return cache.keys.get(kid)
  const res = await fetch(KEYS_URL)
  if (!res.ok) throw badToken()
  const keys = new Map()
  for (const jwk of (await res.json()).keys || []) {
    if (jwk.kty !== "RSA" || typeof jwk.kid !== "string") continue
    try {
      keys.set(jwk.kid, await crypto.subtle.importKey("jwk", { kty: "RSA", n: jwk.n, e: jwk.e }, RSA, false, ["verify"]))
    } catch {}
  }
  cache = { at: now, keys }
  return keys.get(kid)
}

// The Apple user id (sub) of a valid Sign in with Apple identity token for this app.
export async function verifyAppleToken(token, { bundleId, now, fetch }) {
  try {
    if (typeof token !== "string") throw badToken()
    const parts = token.split(".")
    if (parts.length !== 3) throw badToken()
    const header = jsonPart(parts[0])
    if (header.alg !== "RS256" || typeof header.kid !== "string") throw badToken()
    const key = await keyFor(header.kid, now(), fetch)
    if (!key) throw badToken()
    const signed = new TextEncoder().encode(`${parts[0]}.${parts[1]}`)
    if (!(await crypto.subtle.verify(RSA, key, part(parts[2]), signed))) throw badToken()
    const claims = jsonPart(parts[1])
    if (claims.iss !== ISSUER || claims.aud !== bundleId) throw badToken()
    if (typeof claims.exp !== "number" || claims.exp * 1000 <= now()) throw badToken()
    if (typeof claims.sub !== "string" || claims.sub === "") throw badToken()
    return claims.sub
  } catch (e) {
    if (e instanceof HttpError) throw e
    throw badToken()
  }
}
