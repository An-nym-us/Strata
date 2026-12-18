// Unit tests of saved searches: what is taken of one the server kept, and what is not.
import assert from 'node:assert/strict'
import { test } from 'node:test'

Object.defineProperty(globalThis, 'localStorage', { configurable: true, value: { getItem: () => null, setItem: () => {} } })

const { readSaved } = await import('../src/search/saved.js')

test('saved searches: conditions, grouping and whose it is', () => {
  const mine = readSaved({ id: 4, name: 'Big', domain: '[["amount", ">", 100]]', context: '{"group_by": "field:state"}', own: true })
  assert.deepEqual(mine, { id: 4, name: 'Big', domain: [['amount', '>', 100]], group: 'field:state', own: true })
  const shared = readSaved({ id: 5, name: 'All', domain: '[]', context: '{}', own: false })
  assert.equal(shared.own, false)
  assert.equal(shared.group, '')
  assert.equal(readSaved({ id: 6, name: 'Theirs', domain: '[]', context: '{}', own: 'yes' }).own, false)
})

test('saved searches: what is not a list of conditions is left out', () => {
  for (const domain of ['{"a": 1}', 'nonsense', 'null', '"text"', '']) {
    assert.equal(readSaved({ id: 1, name: 'x', domain, context: '{}', own: false }), null, domain)
  }
  assert.equal(readSaved({ id: 1, name: 'x', domain: '[]', context: 'nonsense', own: false }).group, '')
  assert.equal(readSaved({ id: 1, name: 'x', domain: '[]', context: '{"group_by": 3}', own: false }).group, '')
})
