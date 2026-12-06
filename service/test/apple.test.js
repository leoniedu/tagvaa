import { expect, test } from "bun:test"
import { verifyAppleToken } from "../src/apple.js"
import { makeApple } from "./fakes.js"

const BUNDLE = "com.eleon.tagvaa.recorder"
const NOW = 1_765_000_000_000
const opts = apple => ({ bundleId: BUNDLE, now: () => NOW, fetch: apple.fetch })

async function refused(promise) {
  let error
  try {
    await promise
  } catch (e) {
    error = e
  }
  expect(error && error.status).toBe(401)
  expect(error.code).toBe("bad_token")
}

test("valid token gives the sub", async () => {
  const apple = makeApple(BUNDLE)
  expect(await verifyAppleToken(await apple.token({ sub: "abc.123" }), opts(apple))).toBe("abc.123")
})

test("token for another app is refused", async () => {
  const apple = makeApple(BUNDLE)
  await refused(verifyAppleToken(await apple.token({ aud: "com.other" }), opts(apple)))
})

test("expired token is refused", async () => {
  const apple = makeApple(BUNDLE)
  await refused(verifyAppleToken(await apple.token({ exp: NOW / 1000 }), opts(apple)))
})

test("wrong issuer is refused", async () => {
  const apple = makeApple(BUNDLE)
  await refused(verifyAppleToken(await apple.token({ iss: "https://evil.example" }), opts(apple)))
})

test("signature by another key under the same kid is refused", async () => {
  const apple = makeApple(BUNDLE)
  const other = await crypto.subtle.generateKey(
    { name: "RSASSA-PKCS1-v1_5", modulusLength: 2048, publicExponent: new Uint8Array([1, 0, 1]), hash: "SHA-256" },
    true,
    ["sign", "verify"],
  )
  await refused(verifyAppleToken(await apple.token({}, { key: other.privateKey }), opts(apple)))
})

test("alg other than RS256 is refused", async () => {
  const apple = makeApple(BUNDLE)
  await refused(verifyAppleToken(await apple.token({}, { alg: "HS256" }), opts(apple)))
  await refused(verifyAppleToken(await apple.token({}, { alg: "none" }), opts(apple)))
})

test("malformed tokens are refused", async () => {
  const apple = makeApple(BUNDLE)
  for (const t of ["a.b", "x.y.z", "", undefined, 42]) await refused(verifyAppleToken(t, opts(apple)))
})

test("keys are fetched once for two tokens", async () => {
  const apple = makeApple(BUNDLE)
  await verifyAppleToken(await apple.token(), opts(apple))
  await verifyAppleToken(await apple.token({ sub: "other" }), opts(apple))
  expect(apple.calls).toBe(1)
})

test("a new kid fetches the keys again", async () => {
  const apple = makeApple(BUNDLE)
  await verifyAppleToken(await apple.token(), opts(apple))
  apple.rotate()
  expect(await verifyAppleToken(await apple.token({ sub: "after" }), opts(apple))).toBe("after")
  expect(apple.calls).toBe(2)
})

test("stale keys are fetched again", async () => {
  const apple = makeApple(BUNDLE)
  await verifyAppleToken(await apple.token(), opts(apple))
  const later = NOW + 3600 * 1000 + 1
  const token = await apple.token({ exp: later / 1000 + 600 })
  await verifyAppleToken(token, { ...opts(apple), now: () => later })
  expect(apple.calls).toBe(2)
})
