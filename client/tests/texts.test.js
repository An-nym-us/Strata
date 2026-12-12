// Every text the client says by itself has its French one: the sources are read for t('...').
import assert from 'node:assert/strict'
import { readdirSync, readFileSync } from 'node:fs'
import { test } from 'node:test'

globalThis.localStorage = { getItem: () => null, setItem: () => {} }
const { session } = await import('../src/api.js')
const { t } = await import('../src/texts.js')

const SAME = ['Gantt', 'Pages', 'Image', 'Minute', 'Date', 'Options', 'Actions', 'Code', 'Source', 'Notes', 'Total'] // the same word in both

test('texts: none of the client is without its French', () => {
  const root = new URL('../src/', import.meta.url)
  const said = new Map()
  for (const file of readdirSync(root, { recursive: true }).filter((name) => /\.(js|vue)$/.test(name))) {
    const source = readFileSync(new URL(file.replaceAll('\\', '/'), root), 'utf8')
    for (const [, , text] of source.matchAll(/\bt\(\s*(['"])((?:\\.|(?!\1).)*)\1/g)) {
      said.set(text.replaceAll("\\'", "'"), file)
    }
  }
  assert.ok(said.size > 100)
  session.lang = 'fr_FR'
  const missing = [...said].filter(([text]) => /\p{L}/u.test(text.replace(/\{\d\}/g, '')) && t(text) === text && !SAME.includes(text))
  session.lang = 'en_US'
  assert.deepEqual(missing, [])
})
