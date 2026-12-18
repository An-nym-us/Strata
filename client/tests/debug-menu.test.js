// The bug menu and the fact tables of debug mode, without their screens: grouping, arrow order, searching, sorting and the
// cut at 200 rows. The screens are walked in a browser once they can be opened.
import assert from 'node:assert/strict'
import { test } from 'node:test'

import { groupEntries, nextMenuItem } from '../src/debug/debug-menu.js'
import { rowsToDraw, shownRows } from '../src/debug/debug-tables.js'

test('the bug menu groups entries by part in the order the parts first come', () => {
  assert.deepEqual(groupEntries([]), [])
  const first = { key: 'fields', label: 'Fields', part: 'Screen', hint: 'What it holds' }
  const second = { key: 'rules', label: 'Rules', part: 'Screen', hint: 'What it refuses' }
  assert.deepEqual(groupEntries([first, second]), [{ part: 'Screen', entries: [first, second] }])
  const rights = { key: 'rights', label: 'Rights', part: 'Access', hint: 'Who may do what' }
  const other = { key: 'view', label: 'View', part: 'Screen', hint: 'What it draws' }
  assert.deepEqual(
    groupEntries([first, rights, other]).map((group) => [group.part, group.entries.map((entry) => entry.key)]),
    [
      ['Screen', ['fields', 'view']],
      ['Access', ['rights']],
    ],
  )
  assert.deepEqual(groupEntries([{ key: 'plain', label: 'Plain', hint: '' }]).map((group) => group.part), [''])
  assert.deepEqual(
    groupEntries([first, { key: 'plain', label: 'Plain', hint: '' }, second]).map((group) => group.entries.map((entry) => entry.key)),
    [
      ['fields', 'rules'],
      ['plain'],
    ],
  )
})

test('arrow keys step through menu items and wrap, and find the ends when none has focus', () => {
  assert.equal(nextMenuItem(0, 1, 3), 1)
  assert.equal(nextMenuItem(2, 1, 3), 0)
  assert.equal(nextMenuItem(0, -1, 3), 2)
  assert.equal(nextMenuItem(1, -1, 3), 0)
  assert.equal(nextMenuItem(-1, 1, 3), 0)
  assert.equal(nextMenuItem(-1, -1, 3), 2)
  assert.equal(nextMenuItem(0, 1, 1), 0)
  assert.equal(nextMenuItem(0, -1, 1), 0)
  assert.equal(nextMenuItem(-1, 1, 0), -1)
  assert.equal(nextMenuItem(-1, -1, 0), -1)
})

const columns = [
  { name: 'title', label: 'Title', kind: 'text' },
  { name: 'code', label: 'Code', kind: 'code' },
  { name: 'live', label: 'Live', kind: 'yes' },
  { name: 'size', label: 'Size', kind: 'number' },
]
const rows = [
  { title: 'Alpha', code: 'aa-1', live: true, size: 2 },
  { title: 'beta', code: 'BB-2', live: false, size: 10 },
  { title: 'Gamma', code: 'gg-3', live: true, size: 1 },
]

test('the fact table searches every column, small and capital letters alike', () => {
  assert.deepEqual(shownRows(columns, rows, '', null), rows)
  assert.deepEqual(shownRows(columns, rows, 'beta', null), [rows[1]])
  assert.deepEqual(shownRows(columns, rows, 'ALPHA', null), [rows[0]])
  assert.deepEqual(shownRows(columns, rows, 'gAmMa', null), [rows[2]])
  assert.deepEqual(shownRows(columns, rows, 'bb-2', null), [rows[1]])
  assert.deepEqual(shownRows(columns, rows, '10', null), [rows[1]])
  assert.deepEqual(shownRows(columns, rows, 'true', null), [rows[0], rows[2]])
  assert.deepEqual(shownRows(columns, rows, 'YES', null), [rows[0], rows[2]])
  assert.deepEqual(shownRows(columns, rows, 'no', null), [rows[1]])
  assert.deepEqual(shownRows(columns, rows, '  beta  ', null), [rows[1]])
  assert.deepEqual(shownRows(columns, rows, 'nothing', null), [])
  assert.deepEqual(shownRows(columns, rows, 'true', { name: 'size', direction: 'down' }), [rows[0], rows[2]])
})

test('the fact table sorts text and code up, down and back to the given order, with empty values last', () => {
  const textColumns = [
    { name: 'name', label: 'Name', kind: 'text' },
    { name: 'code', label: 'Code', kind: 'code' },
  ]
  const textRows = [
    { id: 'first', name: 'beta', code: 'Z-3' },
    { id: 'second', name: 'Alpha', code: 'a-1' },
    { id: 'third', name: 'gamma', code: 'B-2' },
  ]
  const ids = (list) => list.map((row) => row.id)
  assert.deepEqual(ids(shownRows(textColumns, textRows, '', { name: 'name', direction: 'up' })), ['second', 'first', 'third'])
  assert.deepEqual(ids(shownRows(textColumns, textRows, '', { name: 'name', direction: 'down' })), ['third', 'first', 'second'])
  assert.deepEqual(ids(shownRows(textColumns, textRows, '', { name: 'name', direction: '' })), ['first', 'second', 'third'])
  assert.deepEqual(ids(shownRows(textColumns, textRows, '', { name: '', direction: '' })), ['first', 'second', 'third'])
  assert.deepEqual(ids(shownRows(textColumns, textRows, '', null)), ['first', 'second', 'third'])
  assert.deepEqual(ids(shownRows(textColumns, textRows, '', { name: 'nope', direction: 'up' })), ['first', 'second', 'third'])
  assert.deepEqual(ids(shownRows(textColumns, textRows, '', { name: 'name', direction: 'sideways' })), ['first', 'second', 'third'])
  assert.deepEqual(ids(shownRows(textColumns, textRows, '', { name: 'code', direction: 'up' })), ['second', 'third', 'first'])
  assert.deepEqual(ids(shownRows(textColumns, textRows, '', { name: 'code', direction: 'down' })), ['first', 'third', 'second'])
  assert.deepEqual(ids(shownRows(textColumns, textRows, '', { name: 'code', direction: '' })), ['first', 'second', 'third'])
  assert.deepEqual(ids(textRows), ['first', 'second', 'third'])

  const withEmpty = [
    { id: 'b', name: 'Beta' },
    { id: 'none', name: null },
    { id: 'a', name: 'alpha' },
    { id: 'blank', name: '' },
  ]
  const nameColumn = [{ name: 'name', label: 'Name', kind: 'text' }]
  assert.deepEqual(ids(shownRows(nameColumn, withEmpty, '', { name: 'name', direction: 'up' })), ['a', 'b', 'none', 'blank'])
  assert.deepEqual(ids(shownRows(nameColumn, withEmpty, '', { name: 'name', direction: 'down' })), ['b', 'a', 'none', 'blank'])
})

test('the fact table sorts numbers by value, keeps equal rows in order and empty values last both ways', () => {
  const numberColumn = [{ name: 'size', label: 'Size', kind: 'number' }]
  const numberRows = [
    { id: 'two', size: 2 },
    { id: 'ten', size: 10 },
    { id: 'none', size: null },
    { id: 'one', size: 1 },
    { id: 'blank', size: '' },
    { id: 'zero', size: 0 },
    { id: 'missing' },
    { id: 'string-three', size: '3' },
    { id: 'another-two', size: 2 },
  ]
  const ids = (list) => list.map((row) => row.id)
  assert.deepEqual(ids(shownRows(numberColumn, numberRows, '', { name: 'size', direction: 'up' })), ['zero', 'one', 'two', 'another-two', 'string-three', 'ten', 'none', 'blank', 'missing'])
  assert.deepEqual(ids(shownRows(numberColumn, numberRows, '', { name: 'size', direction: 'down' })), ['ten', 'string-three', 'two', 'another-two', 'one', 'zero', 'none', 'blank', 'missing'])
  assert.deepEqual(ids(shownRows(numberColumn, numberRows, '', { name: 'size', direction: '' })), ['two', 'ten', 'none', 'one', 'blank', 'zero', 'missing', 'string-three', 'another-two'])
})

test('the fact table sorts yes before no up, no before yes down, and empty values last both ways', () => {
  const yesColumn = [{ name: 'ok', label: 'OK', kind: 'yes' }]
  const yesRows = [
    { id: 'first', ok: false },
    { id: 'second', ok: true },
    { id: 'third', ok: null },
    { id: 'fourth', ok: true },
    { id: 'fifth', ok: '' },
    { id: 'sixth', ok: false },
  ]
  const ids = (list) => list.map((row) => row.id)
  assert.deepEqual(ids(shownRows(yesColumn, yesRows, '', { name: 'ok', direction: 'up' })), ['second', 'fourth', 'first', 'sixth', 'third', 'fifth'])
  assert.deepEqual(ids(shownRows(yesColumn, yesRows, '', { name: 'ok', direction: 'down' })), ['first', 'sixth', 'second', 'fourth', 'third', 'fifth'])
  assert.deepEqual(ids(shownRows(yesColumn, yesRows, '', { name: 'ok', direction: '' })), ['first', 'second', 'third', 'fourth', 'fifth', 'sixth'])
})

test('a fact table draws 200 rows, and 201 rows wait behind Show all', () => {
  const twoHundred = Array.from({ length: 200 }, (_, at) => ({ at }))
  const oneMore = [...twoHundred, { at: 200 }]
  assert.equal(rowsToDraw(twoHundred, false).length, 200)
  assert.equal(rowsToDraw(oneMore, false).length, 200)
  assert.deepEqual(rowsToDraw(oneMore, false).at(-1), { at: 199 })
  assert.equal(rowsToDraw(oneMore, true).length, 201)
})
