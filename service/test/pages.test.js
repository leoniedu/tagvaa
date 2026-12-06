import { expect, test } from "bun:test"
import { makeService } from "./fakes.js"

test("the invite page has no script and leaks no referrer", async () => {
  const svc = makeService()
  const r = await svc.call("GET", `/j/${"A".repeat(22)}`)
  expect(r.status).toBe(200)
  const html = new TextDecoder().decode(r.bytes)
  expect(html).toContain('lang="pt-BR"')
  expect(html).toContain("<title>Convite tagvaa</title>")
  expect(html).not.toContain("<script")
  expect(html).not.toMatch(/(src|href)\s*=\s*["']?\s*https?:/i)
  expect(html).not.toContain("A".repeat(22))
  expect(r.headers.get("content-type")).toBe("text/html; charset=utf-8")
  expect(r.headers.get("cache-control")).toBe("no-store")
  expect(r.headers.get("referrer-policy")).toBe("no-referrer")
  expect((await svc.call("GET", "/j/short")).status).toBe(404)
})

test("app links name the app", async () => {
  const svc = makeService()
  const r = await svc.call("GET", "/.well-known/apple-app-site-association")
  expect(r.status).toBe(200)
  expect(r.headers.get("content-type")).toBe("application/json")
  expect(r.json).toEqual({
    applinks: { details: [{ appIDs: ["ABCDE12345.com.eleon.tagvaa.recorder"], components: [{ "/": "/j/*" }] }] },
  })
})
