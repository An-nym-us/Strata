// Unit tests of typing in a list's rows (rowediting.js) and of what changes to a record have in common (editing.js).
import assert from 'node:assert/strict'
import { test } from 'node:test'

Object.defineProperty(globalThis, 'localStorage', { configurable: true, value: { getItem: () => null, setItem: () => {} } })

const { api } = await import('../src/api.js')
const { changedValues, missingFields, startingValues } = await import('../src/editing.js')
const { rowEditing } = await import('../src/rowediting.js')
const { state } = await import('../src/store.js')
const { listOf, trailOf } = await import('../src/trail.js')

const fields = {
  name: { name: 'name', label: 'Name', type: 'char', required: true },
  color: { name: 'color', label: 'Colour', type: 'integer' },
  code: { name: 'code', label: 'Code', type: 'char', readonly: true },
  tag_ids: { name: 'tag_ids', label: 'Tags', type: 'many2many', model: 't' },
  line_ids: { name: 'line_ids', label: 'Lines', type: 'one2many', model: 'l' },
}
const names = Object.keys(fields)

// A server of one table, and a list on it; `asked` holds what was asked to be written.
function list() {
  const table = new Map([[1, { id: 1, name: 'One', color: 1, code: 'a', tag_ids: [], line_ids: [] }], [2, { id: 2, name: 'Two', color: 2, code: 'b', tag_ids: [], line_ids: [] }]])
  const asked = []
  api.model = async (model, action, body) => {
    if (action === 'default_get') {
      return { values: { color: 7 } }
    }
    if (action === 'read') {
      return { records: body.ids.map((id) => structuredClone(table.get(id))) }
    }
    if (action === 'onchange') {
      return { value: body.field === 'name' && body.values.name === 'Red' ? { color: 5, unknown: 1 } : {} }
    }
    asked.push([action, body])
    if (body.values.name === 'refused') {
      throw new Error('no')
    }
    const id = action === 'create' ? table.size + 1 : body.ids[0]
    table.set(id, { ...(table.get(id) || { id, code: 'new', color: null, tag_ids: [], line_ids: [] }), ...body.values })
    return { id }
  }
  const records = [structuredClone(table.get(1)), structuredClone(table.get(2))]
  const saved = []
  const editing = rowEditing({ model: 'm', fields, names, defaults: { default_color: 3 }, records: () => records, added: (record) => records.push(record), saved: () => saved.push(1) })
  return { editing, records, asked, saved }
}

test('what changed is said for what can be changed, as the server takes it', () => {
  const before = { name: 'One', color: 1, code: 'a', tag_ids: [1], line_ids: [1] }
  assert.deepEqual(changedValues(before, before, fields, names), {})
  assert.deepEqual(changedValues({ name: 'Two', color: 1, code: 'b', tag_ids: [1, 2], line_ids: [] }, before, fields, names), { name: 'Two', tag_ids: [1, 2] })
  assert.deepEqual(missingFields({ name: '', code: null }, fields, names), ['name'])
  assert.deepEqual(missingFields({ name: 'x' }, fields, names), [])
})

test('a new record starts with the model values, then those of the action', async () => {
  list()
  const start = await startingValues('m', fields, names, { default_color: 3, default_nothing: 1 })
  assert.deepEqual(start.own, { name: null, color: 7, code: null, tag_ids: [], line_ids: [] })
  assert.deepEqual(start.values, { ...start.own, color: 3 })
})

test('a row is saved with only what changed when the next one is opened', async () => {
  const { editing, records, asked, saved } = list()
  await editing.edit(records[0], 1)
  assert.equal(editing.row.value.at, 1)
  editing.set('name', 'Uno')
  assert.equal(records[0].name, 'One') // the list shows the old name until it is saved
  await editing.next(1)
  assert.deepEqual(asked, [['write', { ids: [1], values: { name: 'Uno' } }]])
  assert.equal(records[0].name, 'Uno')
  assert.equal(editing.row.value.id, 2)
  await editing.next(0) // nothing typed: nothing asked; and the last row has none after it
  assert.equal(asked.length, 1)
  assert.equal(saved.length, 1)
  assert.equal(editing.row.value, null)
})

test('what cannot be saved stays open, and Escape drops it', async () => {
  const { editing, records, asked } = list()
  await editing.edit(records[0])
  editing.set('name', '')
  await editing.edit(records[1])
  assert.equal(editing.row.value.id, 1)
  assert.match(state.message.text, /Name/)
  editing.set('name', 'refused')
  assert.equal(await editing.leave(), false)
  assert.equal(editing.row.value.values.name, 'refused')
  editing.discard()
  assert.equal(await editing.leave(), true)
  assert.equal(records[0].name, 'One')
  assert.equal(asked.length, 1)
})

test('new rows follow one another, and one with nothing typed goes again', async () => {
  const { editing, records, asked } = list()
  await editing.add()
  assert.equal(editing.row.value.values.color, 3)
  editing.set('name', 'Red')
  editing.react('name') // the model sets the colour; the save waits for it
  const both = [editing.leave(), editing.leave()]
  assert.deepEqual(await Promise.all(both), [true, true])
  assert.deepEqual(asked, [['create', { values: { name: 'Red', color: 5 }, context: { default_color: 3 } }]])
  assert.deepEqual(records.map((record) => record.name), ['One', 'Two', 'Red'])
  await editing.add()
  editing.set('color', 7) // the model's own value again: nothing changed
  await editing.leave()
  assert.equal(records.length, 3)
  await editing.add()
  editing.set('name', 'Blue')
  await editing.next(0)
  assert.equal(editing.row.value.id, 0)
  assert.equal(editing.row.value.values.name, null)
})

test('the records of a list are told from those of another by where it stands', () => {
  const at = (action, trail) => listOf(trailOf({ name: 'action', params: { action, trail } }))
  assert.equal(at('6', ['12']), at('6', []))
  assert.notEqual(at('6', ['12']), at('7', ['12']))
  assert.notEqual(at('6', ['12', 't', '9', '44']), at('6', ['13', 't', '9', '44']))
})
