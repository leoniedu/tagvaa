import { authenticate, signIn, signOut } from "./auth.js"
import { HttpError, fail, json } from "./http.js"
import { download, listOutings, putCrew, putSummary, removeOuting, upload } from "./outings.js"
import { aasa, invitePage } from "./pages.js"
import { getRecord, putRecord } from "./records.js"
import { listTags, putRekey, registerTag, releaseTag, seen } from "./tags.js"
import {
  createTeam,
  decideRequest,
  deleteAccount,
  join,
  listMembers,
  listTeams,
  makeInvite,
  removeMember,
  removeTeam,
  renameMe,
  renameTeam,
} from "./teams.js"

const GROUPS = {
  team: "[A-Za-z0-9_-]{22}",
  user: "[A-Za-z0-9_-]{22}",
  outing: "[0-9a-f]{16}",
  tag: "[0-9a-f]{12}",
  kind: "keys|boats",
  code: "[A-Za-z0-9_-]{22}",
}

// "/v1/teams/:team" → /^\/v1\/teams\/(?<team>[A-Za-z0-9_-]{22})$/
const path = p =>
  new RegExp(`^${p.replace(/[./]/g, "\\$&").replace(/:(\w+)/g, (_, g) => `(?<${g}>${GROUPS[g]})`)}$`)
const route = (method, p, handler, auth = true) => ({ method, path: path(p), handler, auth })

export const ROUTES = [
  route("GET", "/v1/health", async () => json(200, { ok: true }), false),
  route("POST", "/v1/session", signIn, false),
  route("DELETE", "/v1/session", signOut),
  route("DELETE", "/v1/account", deleteAccount),
  route("POST", "/v1/teams", createTeam),
  route("GET", "/v1/teams", listTeams),
  route("POST", "/v1/join", join),
  route("POST", "/v1/teams/:team/invites", makeInvite),
  route("GET", "/v1/teams/:team/members", listMembers),
  route("POST", "/v1/teams/:team/requests/:user", decideRequest),
  route("DELETE", "/v1/teams/:team/members/:user", removeMember),
  route("PUT", "/v1/teams/:team/name", renameTeam),
  route("PUT", "/v1/teams/:team/members/me/name", renameMe),
  route("DELETE", "/v1/teams/:team", removeTeam),
  route("GET", "/v1/teams/:team/records/:kind", getRecord),
  route("PUT", "/v1/teams/:team/records/:kind", putRecord),
  route("GET", "/v1/teams/:team/tags", listTags),
  route("PUT", "/v1/teams/:team/tags/:tag", registerTag),
  route("DELETE", "/v1/teams/:team/tags/:tag", releaseTag),
  route("PUT", "/v1/teams/:team/tags/:tag/rekey", putRekey),
  route("POST", "/v1/teams/:team/tags/:tag/seen", seen),
  route("GET", "/v1/teams/:team/outings", listOutings),
  route("PUT", "/v1/teams/:team/outings/:outing", upload),
  route("GET", "/v1/teams/:team/outings/:outing", download),
  route("DELETE", "/v1/teams/:team/outings/:outing", removeOuting),
  route("PUT", "/v1/teams/:team/outings/:outing/summary", putSummary),
  route("PUT", "/v1/teams/:team/outings/:outing/crew", putCrew),
  route("GET", "/j/:code", invitePage, false),
  route("GET", "/.well-known/apple-app-site-association", aasa, false),
]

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
      const user = route.auth ? await authenticate(request, env, deps) : null
      return await route.handler({ request, env, deps, url, params: m.groups || {}, user })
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
