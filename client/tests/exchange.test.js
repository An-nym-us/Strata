// Unit tests of export and import as the screens do them: matching columns, reading how a file writes its days and numbers.
import assert from 'node:assert/strict'
import { test } from 'node:test'

Object.defineProperty(globalThis, 'localStorage', { configurable: true, value: { getItem: () => null, setItem: () => {} } })

const { api } = await import('../src/api.js')
const { badLines, exportable, fieldsOf, forgetFields, importable, matched, pivotRows, putBack, rootOf, samplesOf, usedOf, waysOf } = await import('../src/exchange.js')

const FIELDS = [
  { name: 'name', label: 'Name', type: 'char' },
  { name: 'price', label: 'Unit Price', type: 'float' },
  { name: 'day', label: 'Day', type: 'date' },
  { name: 'partner_id', label: 'Customer', type: 'many2one', model: 'res.partner' },
  { name: 'line_ids', label: 'Lines', type: 'one2many', model: 'line', inverse: 'order_id' },
  { name: 'total', label: 'Total', type: 'float', readonly: true },
  { name: 'photo', label: 'Photo', type: 'binary' },
]
const LINES = [
  { name: 'name', label: 'Name', type: 'char' },
  { name: 'order_id', label: 'Order', type: 'many2one', model: 'order' },
  { name: 'more_ids', label: 'More', type: 'one2many', model: 'more' },
]
const options = importable(FIELDS, (model) => (model === 'line' ? LINES : []))

test('what a file can hold of the records, and what its columns can be for', () => {
  assert.deepEqual(exportable(FIELDS).map((one) => one.name), ['partner_id', 'day', 'line_ids', 'name', 'total', 'price'])
  assert.equal(exportable(FIELDS)[0].model, 'res.partner')
  assert.deepEqual(options.map((one) => one.name), ['id', '.id', 'partner_id', 'partner_id/id', 'partner_id/.id', 'day', 'line_ids/name', 'name', 'price'])
  assert.deepEqual(importable([{ ...FIELDS[4], readonly: true }], () => LINES).length, 2)
})

test('columns find their fields by name or by label, each field once', () => {
  assert.deepEqual(matched(['name', 'UNIT  price *', 'Customer / External ID', 'Lines/Name', 'partner_id/.id', 'What', '', 'Name'], options), ['name', 'price', 'partner_id/id', 'line_ids/name', '', '', '', '']) // the customer has a column already
  assert.deepEqual(matched(['partner id', 'id', 'External ID'], options), ['partner_id', 'id', ''])
})

test('a link is said once: by its name, its external id or its number', () => {
  assert.deepEqual(['id', '.id', 'name', 'partner_id/id', 'line_ids/.id', 'line_ids/name'].map(rootOf), ['id', 'id', 'name', 'partner_id', 'line_ids', 'line_ids/name'])
  assert.deepEqual(matched(['Customer', 'partner_id/id', '.id', 'External ID'], options), ['partner_id', '', '.id', ''])
})

test('taking a change of many records back: only what is as it was left, and every one that can be', async () => {
  const held = new Map([[1, 'new'], [2, 'new'], [3, 'mine'], [4, 'new'], [5, 'new']])
  api.model = async (model, method, { each, domain }) => {
    if (method === 'search') {
      return { records: domain[0][2].filter((id) => held.has(id)).map((id) => ({ id, kind: held.get(id) })) }
    }
    if (each.some((one) => one.id === 4)) {
      throw new Error('no')
    }
    each.forEach((one) => held.set(one.id, one.values.kind))
    return {}
  }
  const before = new Map([1, 2, 3, 4, 5, 6].map((id) => [id, `old ${id}`]))
  assert.equal(await putBack('m', 'kind', before, 'new', (value) => value), 3) // 3 was changed since, 4 is refused, 6 is gone
  assert.deepEqual([...held], [[1, 'old 1'], [2, 'old 2'], [3, 'mine'], [4, 'new'], [5, 'old 5']])
})

test('samples are a few different things a column says', () => {
  assert.deepEqual(samplesOf([['a'], [' '], [], ['a '], ['b'], ['c'], ['d']], 0), ['a', 'b', 'c'])
  assert.deepEqual(samplesOf([[0], [' x']], 0), ['0', 'x'])
  assert.deepEqual(samplesOf([[0], [' x']], 0, 3, true), ['x'])
})

test('how a file writes days and numbers is seen from what it says', () => {
  const ways = (rows, usual = { dates: 'mdy', decimal: '.' }) => waysOf(rows, ['day', 'price', ''], options, usual)
  assert.deepEqual(ways([['2026-12-31', '1.5', '31/12/2026']]), { dates: 'iso', decimal: '.' })
  assert.deepEqual(ways([['1/2/26', '1'], ['31/12/2026', '1.234,50']]), { dates: 'dmy', decimal: ',' })
  assert.deepEqual(ways([['12/31/2026', '1,234']]), { dates: 'mdy', decimal: '.' })
  assert.deepEqual(ways([['1.2.2026', '2,5']]), { dates: 'mdy', decimal: ',' })
  assert.deepEqual(ways([['1.2.2026', '1,234.5']], { dates: 'dmy', decimal: ',' }), { dates: 'dmy', decimal: '.' })
  assert.deepEqual(ways([['', '']], { dates: 'dmy', decimal: ',' }), { dates: 'iso', decimal: ',' })
  assert.deepEqual(ways([['1/2/26', 1.5]], { dates: 'iso', decimal: ',' }), { dates: 'dmy', decimal: ',' }) // 1.5 is a number in the file itself: it says nothing of how texts are written
})

test('only the columns used are sent, and the bad lines come back whole with what was wrong', () => {
  const rows = [['a', 'x', '1'], ['b'], ['c', 'y', '3', 'z']]
  assert.deepEqual(usedOf(rows, ['name', '', 'price']), { columns: [0, 2], fields: ['name', 'price'], rows: [['a', '1'], ['b', ''], ['c', '3']] })
  assert.deepEqual(badLines(['N', 'X', 'P'], rows, [1, 2], [{ row: 2, message: 'no' }, { row: 2, message: 'never' }, { row: 1, message: 'well', warning: true }]), [
    ['N', 'X', 'P', '', 'Problem'],
    ['b', '', '', '', ''],
    ['c', 'y', '3', 'z', 'no; never'],
  ])
})

test('a file where very many lines failed still gives them back', () => {
  const rows = Array.from({ length: 200000 }, (_, at) => [at])
  const failed = rows.map((_, at) => at)
  assert.equal(badLines(['N'], rows, failed, []).length, 200001)
  assert.deepEqual(usedOf([[0, null]], ['a', 'b']).rows, [[0, '']])
})

test('a pivot table as rows: the groups across above, the rows set in', () => {
  const columns = [{ names: [], depth: 0 }, { names: ['2026'], depth: 1 }]
  const rows = [{ label: 'Total', depth: 0 }, { label: 'Ada', depth: 1 }]
  assert.deepEqual(pivotRows(rows, columns, [{ label: 'Count' }, { label: 'Price' }], (row, column, index) => row.depth * 100 + column.depth * 10 + index), [
    ['', 'Total', 'Total', '2026', '2026'],
    ['', 'Count', 'Price', 'Count', 'Price'],
    ['Total', 0, 1, 10, 11],
    ['  Ada', 100, 101, 110, 111],
  ])
})

test('the fields of a model are asked for once, until somebody else is at the screen', async () => {
  let asks = 0
  api.model = async () => ({ fields: [(asks += 1)] })
  await fieldsOf('a')
  assert.deepEqual(await fieldsOf('a'), [1])
  forgetFields()
  assert.deepEqual(await fieldsOf('a'), [2])
  api.model = async () => Promise.reject(new Error('no'))
  await assert.rejects(fieldsOf('b'))
  api.model = async () => ({ fields: [] })
  assert.deepEqual(await fieldsOf('b'), []) // a refusal is not kept
})
