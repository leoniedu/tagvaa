import { expect, test } from "bun:test"

async function firstLine(stream) {
  const reader = stream.getReader()
  const decoder = new TextDecoder()
  let text = ""
  while (!text.includes("\n")) {
    const { value, done } = await reader.read()
    if (done) break
    text += decoder.decode(value)
  }
  reader.releaseLock()
  return text.split("\n")[0]
}

test("serve.js answers sign-in with a minted Apple token", async () => {
  const proc = Bun.spawn(["bun", new URL("./serve.js", import.meta.url).pathname, "0"], { stdout: "pipe" })
  try {
    const line = await firstLine(proc.stdout)
    const port = Number(line.match(/^listening (\d+)$/)[1])
    const base = `http://localhost:${port}`
    const minted = await fetch(`${base}/test/apple-token`, { method: "POST", body: JSON.stringify({ sub: "s1" }) })
    const { identityToken } = await minted.json()
    const r = await fetch(`${base}/v1/session`, {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ identityToken, policyVersion: "1" }),
    })
    expect(r.status).toBe(200)
    expect((await r.json()).token).toMatch(/^[A-Za-z0-9_-]{43}$/)
    const aasa = await (await fetch(`${base}/.well-known/apple-app-site-association`)).json()
    expect(aasa.applinks.details[0].appIDs).toEqual(["994QVUGPX7.com.eleon.tagvaa"])
  } finally {
    proc.kill()
  }
})
