// Tests of the form screen's own wiring that behaviour cannot see: the sources of its parts say
// what the brief asks of them.
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { test } from 'node:test'

const sourceOf = (file) => readFileSync(new URL(file, import.meta.url), 'utf8')

test('a form button does not keep the unreachable check for a record that was just made', () => {
  const source = sourceOf('../src/forms/FormView.vue')
  const press = source.slice(source.indexOf('async function press(node)'), source.indexOf('// The model\'s own reactions'))
  assert.ok(press.includes('async function press(node)') && press.includes('await load()'), 'the press handler is found whole')
  assert.doesNotMatch(press, /if \(!form\.id\)/, 'the check after save() can never take the branch')
  assert.match(press, /if \(\(dirty\.value \|\| !form\.id\) && !\(await save\(\)\)\)/, 'saving a new record before its button still happens')
})

test('forms and inline lists hand their view to the missing-fields check before saving', () => {
  const form = sourceOf('../src/forms/FormView.vue')
  assert.match(form, /missingFields\(form\.values, fields, names, arch\)/)
  const list = sourceOf('../src/lists/ListView.vue')
  assert.match(list, /useRowEditing\(\{[\s\S]*?arch: props\.screens\.list/)
  const rows = sourceOf('../src/lists/rowediting.js')
  assert.match(rows, /rowEditing\(\{[^}]*\barch\b/)
  assert.match(rows, /missingFields\(now\.values, fields, names, arch\)/)
})
