// What the screens about AI agents work out: which boxes go together, and the words.
import assert from 'node:assert/strict'
import { test } from 'node:test'

globalThis.localStorage = { getItem: () => null, setItem: () => {} }
const { deedWords, lastChange, tick, ticked, tickLines, tickWords } = await import('../src/agents/agents.js')

test('agents: what may be changed is looked at, and what is not looked at is neither changed nor deleted', () => {
  const [base, sale] = tickLines([{ app: 'base', holds: ['Contact'] }, { app: 'sale', holds: [] }], [{ app: 'sale', look: true, change: true, delete: false }])
  assert.deepEqual(base, { app: 'base', holds: ['Contact'], look: false, change: false, delete: false })
  assert.deepEqual(sale, { app: 'sale', holds: [], look: true, change: true, delete: false })
  tick(base, 'delete', true)
  assert.deepEqual(base, { app: 'base', holds: ['Contact'], look: true, change: false, delete: true })
  tick(sale, 'change', false)
  assert.equal(sale.look, true)
  tick(sale, 'change', true)
  tick(sale, 'look', false)
  assert.deepEqual(sale, { app: 'sale', holds: [], look: false, change: false, delete: false })
  assert.deepEqual(ticked([base, sale]), [{ app: 'base', look: true, change: false, delete: true }])
})

test('agents: what was ticked and done, in words', () => {
  assert.equal(tickWords({ app: 'project_demo', look: true, change: false, delete: true }), 'Project demo: look, delete')
  assert.equal(deedWords({ tool: 'change_records', model: 'sale.order', name: 'Sales order' }), 'Changed Sales order')
  assert.equal(deedWords({ tool: 'read_records', model: 'sale.order', name: null }), 'Read sale.order')
  assert.equal(deedWords({ tool: 'call_method', model: 'sale.order', name: 'Sales order', fields: 'confirm' }), 'Pressed "confirm" on Sales order')
  assert.equal(deedWords({ tool: 'made_up' }), 'made_up')
})

test('agents: older changes are asked for where a whole page of them came', () => {
  const deeds = [{ id: 9, ids: '' }, { id: 8, ids: '5' }, { id: 7, ids: '5', refused: true }, { id: 6, ids: '5' }, { id: 5, ids: '' }]
  assert.equal(lastChange(deeds, 2), 6)
  assert.equal(lastChange(deeds, 3), 0)
})
