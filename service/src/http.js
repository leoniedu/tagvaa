export class HttpError extends Error {
  constructor(status, code) {
    super(code)
    this.status = status
    this.code = code
  }
}

export function json(status, value) {
  return new Response(JSON.stringify(value), { status, headers: { "content-type": "application/json" } })
}

export function fail(status, code) {
  return json(status, { error: code })
}

export async function readJson(request) {
  let value
  try {
    value = await request.json()
  } catch {
    throw new HttpError(400, "bad_request")
  }
  if (value === null || typeof value !== "object" || Array.isArray(value)) throw new HttpError(400, "bad_request")
  return value
}

const BASE64 = /^(?:[A-Za-z0-9+/]{4})*(?:[A-Za-z0-9+/]{2}==|[A-Za-z0-9+/]{3}=)?$/

export function checkBlob(value, max) {
  if (typeof value !== "string" || value === "" || !BASE64.test(value)) throw new HttpError(400, "bad_request")
  const size = (value.length / 4) * 3 - (value.endsWith("==") ? 2 : value.endsWith("=") ? 1 : 0)
  if (size > max) throw new HttpError(413, "too_large")
  return value
}

export function toB64(bytes) {
  let s = ""
  for (let i = 0; i < bytes.length; i += 0x8000) s += String.fromCharCode(...bytes.subarray(i, i + 0x8000))
  return btoa(s)
}

export function fromB64(s) {
  const bin = atob(s)
  const out = new Uint8Array(bin.length)
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i)
  return out
}

export function toB64url(bytes) {
  return toB64(bytes).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "")
}

export function randomToken(nBytes) {
  return toB64url(crypto.getRandomValues(new Uint8Array(nBytes)))
}

export async function sha256Hex(text) {
  const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(text)))
  return [...digest].map(b => b.toString(16).padStart(2, "0")).join("")
}
