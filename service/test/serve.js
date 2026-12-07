// The Worker over the test fakes on a local port, for the iOS package's tests:
//   bun service/test/serve.js [port]   (0 = any free port; prints "listening <port>")
// Bound to 127.0.0.1, not all interfaces: a wildcard bind can be given a port another process holds on 127.0.0.1.
// POST /test/apple-token {sub} answers {identityToken}, a token the fake Apple keys sign.
import { handle } from "../src/worker.js"
import { fakeD1, fakeR2, makeApple } from "./fakes.js"

const BUNDLE = "com.eleon.tagvaa"
const env = { DB: fakeD1(), OUTINGS: fakeR2(), APPLE_BUNDLE_ID: BUNDLE, APPLE_TEAM_ID: "994QVUGPX7" }
const apple = makeApple(BUNDLE, Date.now)
const deps = { fetch: apple.fetch, now: Date.now }

const server = Bun.serve({
  hostname: "127.0.0.1",
  port: Number(process.argv[2] ?? 0),
  async fetch(request) {
    const url = new URL(request.url)
    if (request.method === "POST" && url.pathname === "/test/apple-token") {
      const { sub } = await request.json()
      return Response.json({ identityToken: await apple.token({ sub }) })
    }
    return handle(request, env, deps)
  },
})

console.log(`listening ${server.port}`)
