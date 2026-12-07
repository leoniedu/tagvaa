# Na Esteira — pilot proposal for the YCB (deck source)

Portuguese slide deck proposing a tracking pilot to the Yacht Clube da Bahia:
"Cada barco no mapa. Cada saída registrada."

The deck is a Claude slides artifact; these files are a copy of its content so the
text lives in version control. The live, editable deck is the artifact
(Cada barco no mapa — proposta para o YCB, slug `9cdeb421-dca0-43d5-94a7-abd50f1a8c34`).
Edit there and copy the files back here, or edit here and republish them to the artifact.

## Files

- `deck.json` — slide order, sections, title.
- `deck.css` — shared styles.
- `slides/<id>.html` — one `<section>` per slide; the `<aside>` holds the speaker notes.
- `tag.webp` — the RAK WisMesh Tag photo used on the `nome` slide. In the artifact
  the slide points at an uploaded copy (`/_blob/...`), so the path in `nome.html`
  does not resolve from this folder.

## Slide order

cover, problema, tres, uma, nome (the reveal), rastreador, diario, carga (battery
panel and weekly charging by the club), umdia,
comofunciona, fornece, custos, modelo, sempre, caminho, notas (success criteria),
regras (Anatel and LGPD), apoio (the ask).

## Still open before presenting

- Success-criteria targets on `notas` are blanks (`___`) to agree with the club.
- Anatel: no Anatel homologation found for the WisMesh Tag (RAK lists CE and FCC);
  the planned route is homologation for own use by Declaração de Conformidade.
  Confirm with Anatel before the pilot.
- Strava: boat profiles live in Na Esteira, not as Strava accounts (Strava's
  terms allow one personal account per person); paddlers send an outing to their
  own Strava. Check Strava's current terms and API rules before building it.
