import { json } from "./http.js"

const INVITE = `<!DOCTYPE html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Convite tagvaa</title>
<style>
  body { font: 16px/1.5 -apple-system, system-ui, sans-serif; max-width: 32rem; margin: 2rem auto; padding: 0 1rem; color: #222; }
  h1 { line-height: 1.2; }
</style>
</head>
<body>
<h1>Convite para uma equipe tagvaa</h1>
<p>Este link é um convite para entrar numa equipe do tagvaa. No iPhone, ele abre no app tagvaa.</p>
<p>Se o app não abriu, instale o tagvaa e toque no link de novo.</p>
<p>Depois, um administrador da equipe aprova a sua entrada.</p>
</body>
</html>
`

// The code stays in the link: the page neither shows nor sends it anywhere.
export async function invitePage() {
  return new Response(INVITE, {
    headers: {
      "content-type": "text/html; charset=utf-8",
      "cache-control": "no-store",
      "referrer-policy": "no-referrer",
    },
  })
}

// Makes iOS open /j/* links in the app.
export async function aasa(ctx) {
  const appID = `${ctx.env.APPLE_TEAM_ID}.${ctx.env.APPLE_BUNDLE_ID}`
  return json(200, { applinks: { details: [{ appIDs: [appID], components: [{ "/": "/j/*" }] }] } })
}
