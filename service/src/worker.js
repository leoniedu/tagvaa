import { HttpError, fail, json } from "./http.js"

export const ROUTES = [{ method: "GET", path: /^\/v1\/health$/, auth: false, handler: async () => json(200, { ok: true }) }]

export async function handle(request, env, deps) {
  const url = new URL(request.url)
  let otherMethod = false
  for (const route of ROUTES) {
    const m = route.path.exec(url.pathname)
    if (!m) continue
    if (route.method !== request.method) {
      otherMethod = true
      continue
    }
    try {
      return await route.handler({ request, env, deps, url, params: m.groups || {}, user: null })
    } catch (e) {
      if (e instanceof HttpError) return fail(e.status, e.code)
      console.error("internal error", e && e.stack)
      return fail(500, "internal")
    }
  }
  return otherMethod ? fail(405, "method_not_allowed") : fail(404, "not_found")
}

export default {
  fetch(request, env) {
    // Workers' fetch throws "Illegal invocation" when called as a method of another object.
    return handle(request, env, { fetch: (input, init) => fetch(input, init), now: Date.now })
  },
}
