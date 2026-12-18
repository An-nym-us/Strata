// Unit tests of custom filters: the conditions a tree of rules stands for, its words, and which fields can be grouped by.
import assert from 'node:assert/strict'
import { test } from 'node:test'

Object.defineProperty(globalThis, 'localStorage', { configurable: true, value: { getItem: () => null, setItem: () => {} } })

const { customGrouping, domainOf, groupIsWhole, groupable, newRule, operatorsFor, searchableFields, wordsOf } = await import('../src/search/conditions.js')
const { setFormats } = await import('../src/server/moments.js')

const name = { name: 'name', label: 'Name', type: 'char', searchable: true, sortable: true }
const amount = { name: 'amount', label: 'Amount', type: 'float', searchable: true, sortable: true }
const state = { name: 'state', label: 'State', type: 'selection', searchable: true, sortable: true, selection: [['draft', 'Draft'], ['done', 'Done']] }
const lines = { name: 'line_ids', label: 'Lines', type: 'one2many', model: 't.line', searchable: true, sortable: false }
const active = { name: 'active', label: 'Active', type: 'boolean', searchable: true, sortable: true }
const when = { name: 'when', label: 'When', type: 'datetime', searchable: true, sortable: true }
const fields = [name, amount, state, lines, active, when]
const at = (field, op) => operatorsFor(field).findIndex((one) => one.op === op)
const rule = (field, op, value) => ({ field: field.name, at: at(field, op), value, group: null })

test('all, any and none of the rules', () => {
  const rules = [rule(name, 'ilike', 'Acme'), rule(amount, '>', '10')]
  assert.deepEqual(domainOf({ mode: 'all', rules }, fields), ['&', ['name', 'ilike', 'Acme'], ['amount', '>', 10]])
  assert.deepEqual(domainOf({ mode: 'any', rules }, fields), ['|', ['name', 'ilike', 'Acme'], ['amount', '>', 10]])
  assert.deepEqual(domainOf({ mode: 'none', rules }, fields), ['!', '|', ['name', 'ilike', 'Acme'], ['amount', '>', 10]])
  assert.deepEqual(domainOf({ mode: 'all', rules: [rules[0]] }, fields), [['name', 'ilike', 'Acme']])
})

test('rules that need no value, choices, and moments on the person\'s clock', () => {
  assert.deepEqual(domainOf({ mode: 'all', rules: [{ field: 'name', at: operatorsFor(name).findIndex((one) => one.label() === 'is set'), value: '' }] }, fields), [['name', '!=', false]])
  assert.deepEqual(domainOf({ mode: 'all', rules: [{ field: 'active', at: 1, value: '' }] }, fields), [['active', '=', false]])
  assert.deepEqual(domainOf({ mode: 'all', rules: [rule(state, 'in', ['done'])] }, fields), [['state', 'in', ['done']]])
  const typed = '2026-12-16T09:30'
  setFormats({ tz: 'Pacific/Honolulu' })
  assert.deepEqual(domainOf({ mode: 'all', rules: [rule(when, '>', typed)] }, fields), [['when', '>', '2026-12-16 19:30:00']])
  setFormats({ tz: 'America/New_York' })
  assert.deepEqual(domainOf({ mode: 'all', rules: [rule(when, '>', '2026-07-01T12:00')] }, fields), [['when', '>', '2026-07-01 16:00:00']])
  assert.deepEqual(domainOf({ mode: 'all', rules: [rule(when, '>', '2026-01-15T12:00')] }, fields), [['when', '>', '2026-01-15 17:00:00']])
  setFormats({})
})

test('the rules of the records a field leads to, and a group within a group', () => {
  const below = [{ name: 'price', label: 'Price', type: 'float', searchable: true }]
  const branch = { field: 'line_ids', at: at(lines, 'not any'), value: '', group: { mode: 'all', rules: [{ field: 'price', at: 2, value: '5' }] }, fieldsBelow: below }
  const inner = { kind: 'group', group: { mode: 'any', rules: [rule(name, '=', 'A'), rule(name, '=', 'B')] } }
  const group = { mode: 'all', rules: [branch, inner] }
  assert.deepEqual(domainOf(group, fields), ['&', ['line_ids', 'not any', [['price', '>', 5]]], '|', ['name', '=', 'A'], ['name', '=', 'B']])
  assert.equal(wordsOf(group, fields), 'Lines matches none of (Price is greater than 5) and (Name is equal to "A" or Name is equal to "B")')
  assert.equal(groupIsWhole(group, fields), true)
})

test('a filter is asked only when every rule says enough', () => {
  assert.equal(groupIsWhole({ mode: 'all', rules: [] }, fields), false)
  assert.equal(groupIsWhole({ mode: 'all', rules: [rule(name, 'ilike', '  ')] }, fields), false)
  assert.equal(groupIsWhole({ mode: 'all', rules: [rule(state, 'in', [])] }, fields), false)
  assert.equal(groupIsWhole({ mode: 'all', rules: [{ field: 'line_ids', at: at(lines, 'any'), value: '', group: { mode: 'all', rules: [] }, fieldsBelow: [] }] }, fields), false)
  assert.equal(groupIsWhole({ mode: 'all', rules: [{ field: 'gone', at: 0, value: 'x' }] }, fields), false)
  assert.equal(groupIsWhole({ mode: 'all', rules: [rule(state, 'in', ['draft']), rule(active, '=', '')] }, fields), true)
  assert.deepEqual(newRule(lines), { field: 'line_ids', at: 0, value: '', group: null })
})

test('the fields offered: those that can be searched, and grouped by', () => {
  assert.deepEqual(searchableFields([...fields, { name: 'secret', label: 'Secret', type: 'char', searchable: false }, { name: 'file', label: 'File', type: 'binary', searchable: true }]).map((one) => one.name), ['active', 'amount', 'line_ids', 'name', 'state', 'when'])
  assert.equal(groupable(lines), false)
  assert.equal(groupable({ ...name, sortable: false }), false)
  const byName = Object.fromEntries(fields.map((one) => [one.name, one]))
  assert.deepEqual(customGrouping('field:when', byName), { name: 'field:when', label: 'When', field: 'when', by: 'month' })
  assert.deepEqual(customGrouping('field:state', byName), { name: 'field:state', label: 'State', field: 'state', by: '' })
  assert.equal(customGrouping('field:line_ids', byName), null)
  assert.equal(customGrouping('field:toString', byName), null)
  assert.equal(customGrouping('state', byName), null)
})
