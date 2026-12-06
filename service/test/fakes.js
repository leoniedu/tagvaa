import { Database } from "bun:sqlite"
import { readdirSync, readFileSync } from "fs"

const MIGRATIONS = new URL("../migrations/", import.meta.url)
const WRITES = /^\s*(INSERT|UPDATE|DELETE|REPLACE)\b/i

// D1 over bun:sqlite, with every migration applied. Methods answer synchronously; the Worker awaits them.
export function fakeD1() {
  const db = new Database(":memory:")
  for (const f of readdirSync(MIGRATIONS).filter(f => f.endsWith(".sql")).sort())
    db.exec(readFileSync(new URL(f, MIGRATIONS), "utf8"))
  const exec = (sql, values) => {
    const results = db.query(sql).all(...values)
    const changes = WRITES.test(sql) ? db.query("SELECT changes() AS c").get().c : 0
    return { results, meta: { changes } }
  }
  const statement = (sql, values = []) => ({
    sql,
    values,
    bind: (...v) => statement(sql, v),
    first(column) {
      const row = exec(sql, values).results[0]
      if (row === undefined) return null
      return column === undefined ? row : (row[column] ?? null)
    },
    all: () => exec(sql, values),
    run: () => exec(sql, values),
  })
  return {
    prepare: sql => statement(sql),
    batch: statements => db.transaction(() => statements.map(s => exec(s.sql, s.values)))(),
  }
}

// R2 as a Map. failPuts = true makes put throw, as a failed write would.
export function fakeR2(pageSize = 1000) {
  const objects = new Map()
  return {
    failPuts: false,
    async put(key, value) {
      if (this.failPuts) throw new Error("R2 put failed")
      const bytes = new Uint8Array(await new Response(value).arrayBuffer())
      objects.set(key, bytes)
      return { key, size: bytes.length }
    },
    async get(key) {
      const bytes = objects.get(key)
      if (!bytes) return null
      return { key, size: bytes.length, arrayBuffer: async () => bytes.slice().buffer }
    },
    async delete(keys) {
      for (const k of Array.isArray(keys) ? keys : [keys]) objects.delete(k)
    },
    async list({ prefix = "", cursor } = {}) {
      const all = [...objects.keys()].filter(k => k.startsWith(prefix)).sort()
      const start = cursor ? Number(cursor) : 0
      const page = all.slice(start, start + pageSize)
      const truncated = start + pageSize < all.length
      return { objects: page.map(key => ({ key })), truncated, cursor: truncated ? String(start + pageSize) : undefined }
    },
    keys: () => [...objects.keys()].sort(),
  }
}
