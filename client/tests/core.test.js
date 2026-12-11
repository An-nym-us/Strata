// Unit tests of what the client works out by itself, without a browser or a server:
// view XML, Python expressions, search conditions, how values read and are sent back.
import assert from 'node:assert/strict'
import { test } from 'node:test'

import { and, or, single, textSearch } from '../src/domain.js'
import { formatValue, sameValue, toServer } from '../src/format.js'
import { evaluate, holds } from '../src/pyexpr.js'
import { fieldNames, listColumns, searchParts } from '../src/views.js'
import { findAll, parseXml } from '../src/xml.js'

test('a view is read into a tree', () => {
  const form = parseXml(
    `<?xml version="1.0"?><!-- a comment --><form string="Sales &amp; more"><sheet><group name="main">` +
      `<field name="name" placeholder="e.g. &quot;S001&quot;"/><field name='partner_id'/></group>` +
      `<notebook><page string="Lines"><field name="line_ids"><list editable="bottom"><field name="price"/></list></field></page></notebook>` +
      `<p>Thanks &lt;all&gt;</p></sheet></form>`,
  )
  assert.equal(form.tag, 'form')
  assert.equal(form.attrs.string, 'Sales & more')
  const group = form.children[0].children[0]
  assert.deepEqual(group.attrs, { name: 'main' })
  assert.equal(group.children[0].attrs.placeholder, 'e.g. "S001"')
  assert.equal(group.children[1].attrs.name, 'partner_id')
  assert.deepEqual(form.children[0].children[2], { tag: 'p', attrs: {}, children: [{ text: 'Thanks <all>' }] })
  // The fields of the form itself, not those of the lines inside it.
  assert.deepEqual(
    findAll(form, 'field', ['field']).map((node) => node.attrs.name),
    ['name', 'partner_id', 'line_ids'],
  )
  assert.equal(findAll(form, 'field').length, 4)
})

test('XML that is not well-formed is refused with a reason', () => {
  assert.throws(() => parseXml('<form><group></form>'), /closes nothing/)
  assert.throws(() => parseXml('<form><group>'), /never closed/)
  assert.throws(() => parseXml('<a/><b/>'), /one outermost element/)
})

test('the expressions views use to show and hide things', () => {
  const order = { state: 'draft', amount: 120.5, active: true, partner_id: { id: 7, name: 'Ada' }, tag_ids: [], note: false, kind: 'company' }
  assert.equal(evaluate("state != 'draft'", order), false)
  assert.equal(evaluate("state == 'draft' and amount > 100", order), true)
  assert.equal(evaluate('not active or amount >= 200', order), false)
  assert.equal(evaluate("kind in ('company', 'reseller')", order), true)
  assert.equal(evaluate("state not in ['sale', 'done']", order), true)
  assert.equal(evaluate('partner_id == 7', order), true) // a many2one counts as its id
  assert.equal(evaluate('not partner_id', { partner_id: null }), true)
  assert.equal(evaluate('not tag_ids', order), true) // an empty list is false
  assert.equal(evaluate('note == False', order), true)
  assert.equal(evaluate("(state == 'sale' or amount < 200) and active", order), true)
  assert.equal(evaluate('1'), 1)
  assert.equal(evaluate('True'), true)
  assert.equal(evaluate('missing', order), null)
  assert.equal(evaluate('partner.id', { partner: { id: 3 } }), 3)
  assert.equal(holds("state != 'draft'", order), false)
  assert.equal(holds('1', order), true)
  assert.equal(holds('0', order), false)
  assert.equal(holds(undefined, order), false)
  assert.equal(holds('this is (not python', order), false) // what cannot be read hides nothing
})

test('conditions are joined the way the server reads them', () => {
  const draft = [['state', '=', 'draft']]
  const big = [
    ['amount', '>', 100],
    ['active', '=', true],
  ]
  assert.deepEqual(and(draft, [], big), [...draft, ...big])
  assert.deepEqual(single(big), ['&', ...big])
  assert.deepEqual(single(['|', ['a', '=', 1], ['b', '=', 2], ['c', '=', 3]]), ['&', '|', ['a', '=', 1], ['b', '=', 2], ['c', '=', 3]])
  assert.deepEqual(single(['!', ['a', '=', 1]]), ['!', ['a', '=', 1]])
  assert.deepEqual(or(draft, big), ['|', ...draft, '&', ...big])
  assert.deepEqual(or(draft), draft)
  assert.deepEqual(or(), [])
  assert.deepEqual(textSearch(' ada ', ['name', 'email']), ['|', ['name', 'ilike', 'ada'], ['email', 'ilike', 'ada']])
  assert.deepEqual(textSearch('  ', ['name']), [])
})

test('values read well and go back as the server takes them', () => {
  const state = { type: 'selection', selection: [{ value: 'draft', label: 'Draft' }] }
  assert.equal(formatValue('draft', state), 'Draft')
  assert.equal(formatValue({ id: 3, name: 'Ada' }, { type: 'many2one' }), 'Ada')
  assert.equal(formatValue(null, { type: 'char' }), '')
  assert.equal(formatValue(false, { type: 'boolean' }), 'No')
  assert.equal(formatValue([1, 2], { type: 'many2many' }), '2 records')
  assert.equal(formatValue('2026-03-01 20:00:00', { type: 'datetime' }), '2026-03-01 20:00')
  assert.equal(toServer({ id: 3, name: 'Ada' }, { type: 'many2one' }), 3)
  assert.equal(toServer('', { type: 'char' }), null)
  assert.equal(toServer('12.5', { type: 'float' }), 12.5)
  assert.equal(toServer('', { type: 'integer' }), null)
  assert.ok(sameValue({ id: 3, name: 'Ada' }, { id: 3, name: 'Ada L.' }, { type: 'many2one' }))
  assert.ok(sameValue('', null, { type: 'char' }))
  assert.ok(!sameValue([1, 2], [2, 1], { type: 'many2many' }))
})

test('what a list and a search panel take from their views', () => {
  const fields = {
    name: { name: 'name', type: 'char', label: 'Reference', searchable: true },
    partner_id: { name: 'partner_id', type: 'many2one', label: 'Customer', model: 'res.partner', searchable: true },
    total: { name: 'total', type: 'float', label: 'Total', searchable: true },
    secret: { name: 'secret', type: 'char', label: 'Secret', searchable: true },
  }
  const list = parseXml(
    `<list editable="bottom"><field name="name"/><field name="partner_id" string="Who"/><field name="secret" column_invisible="1"/><field name="total" sum="Sum"/></list>`,
  )
  const columns = listColumns(list, fields)
  assert.deepEqual(
    columns.map((column) => [column.name, column.label, column.sum]),
    [
      ['name', 'Reference', undefined],
      ['partner_id', 'Who', undefined],
      ['total', 'Total', 'Sum'],
    ],
  )
  assert.deepEqual(fieldNames(list), ['name', 'partner_id', 'secret', 'total'])
  const search = parseXml(
    `<search><field name="name"/><field name="partner_id"/><field name="total"/>` +
      `<filter name="draft" string="Draft" domain="[('state', '=', 'draft')]" domain-json="[[&quot;state&quot;,&quot;=&quot;,&quot;draft&quot;]]"/>` +
      `<filter name="mine" string="Mine" domain="[('user_id', '=', uid)]"/>` +
      `<filter name="by_who" string="Customer" context="{'group_by': 'partner_id'}" context-json="{&quot;group_by&quot;:&quot;partner_id&quot;}"/></search>`,
  )
  const parts = searchParts(search, fields)
  assert.deepEqual(parts.textFields, ['name']) // texts only: a number or a link is not searched by typing
  assert.deepEqual(parts.filters, [{ name: 'draft', label: 'Draft', domain: [['state', '=', 'draft']] }])
  assert.deepEqual(parts.groups, [{ name: 'by_who', label: 'Customer', field: 'partner_id' }])
})
