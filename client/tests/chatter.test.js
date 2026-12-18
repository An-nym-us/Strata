// Unit tests of what a chatter works out with no screen: names in a text, days, changes, how near a
// thing to do is, and where a record told of in the top bar is opened.
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { test } from 'node:test'

Object.defineProperty(globalThis, 'localStorage', { configurable: true, value: { getItem: () => null, setItem: () => {} } })

const { addressIn, changesOf, clockOf, cutNames, daysOf, dueOf, emailsOf, gathered, letterFor, mentionAt, newLetter, sameReceiver, namedIn, today, withMention } = await import('../src/chatter/chatter.js')

test('the changes of one save, written one for each field, are shown as one, in the order they were written', () => {
  const at = '2026-12-12 04:10:09'
  const eva = { id: 3, name: 'Eva' }
  const one = (id, kind, field, author = eva, when = at) => ({ id, kind, author_id: author, create_date: when, tracking: field ? [{ field }] : null })
  const shown = gathered([one(9, 'change', 'c'), one(8, 'change', 'b'), one(7, 'change', 'a'), one(6, 'comment'), one(5, 'change', 'z'), one(4, 'change', 'y', { id: 4, name: 'Odo' }), one(3, 'change', 'x', eva, '2026-12-11 04:10:09'), one(2, 'change', 'w', null, at), one(1, 'change', 'v', null, at)])
  assert.deepEqual(shown.map((each) => [each.id, (each.tracking || []).map((line) => line.field).join('')]), [[9, 'abc'], [6, ''], [5, 'z'], [4, 'y'], [3, 'x'], [2, 'vw']])
})
const { initialsOf } = await import('../src/shared/appicon.js')
const { setFormats } = await import('../src/server/moments.js')
const { firstMenuOf, loadAction, state } = await import('../src/shared/store.js')
const { inbox, keepLooking, look, recordRoute } = await import('../src/chatter/inbox.js')
const { api, session } = await import('../src/server/api.js')
const { routeOf, trailOf } = await import('../src/shared/trail.js')

setFormats({ tz: 'America/Chicago', time_format: '24', date_format: 'iso' })
const NOW = Date.UTC(2026, 11, 12, 4, 30) // 22:30 on the 11th in Chicago

test('names: the one being typed at the caret, and the person chosen in its place', () => {
  assert.deepEqual(mentionAt('Hi @ev', 6), { from: 3, typed: 'ev' })
  assert.deepEqual(mentionAt('@', 1), { from: 0, typed: '' })
  assert.deepEqual(mentionAt('Hi @Eva Li and', 10), { from: 3, typed: 'Eva Li' })
  assert.equal(mentionAt('Hi @Eva Li and', 14), null)
  assert.equal(mentionAt('write to a@b.org', 16), null)
  assert.equal(mentionAt('Hi', 2), null)
  assert.deepEqual(withMention('Hi @ev, look', { from: 3, typed: 'ev' }, 'Eva Lind'), { text: 'Hi @Eva Lind , look', caret: 13 })
  assert.deepEqual(withMention('Hi @ev there', { from: 3, typed: 'ev' }, 'Eva'), { text: 'Hi @Eva there', caret: 8 })
})

test('names: a text is cut at the names in it, the longest first, and nothing of it is lost', () => {
  const people = [{ id: 1, name: 'Ann' }, { id: 2, name: 'Ann Lee' }]
  const parts = cutNames('@Ann Lee and @Ann, not @Bob <b>', people)
  assert.deepEqual(parts, [{ name: '@Ann Lee', id: 2 }, { text: ' and ' }, { name: '@Ann', id: 1 }, { text: ', not @Bob <b>' }])
  assert.equal(parts.map((part) => part.name || part.text).join(''), '@Ann Lee and @Ann, not @Bob <b>')
  assert.deepEqual(cutNames('', people), [])
  assert.deepEqual(cutNames('plain', null), [{ text: 'plain' }])
  assert.deepEqual(namedIn('for @Ann only', people), [1])
})

test('a writer names people chosen after a send, when the parent has handed it a fresh list', () => {
  const writer = readFileSync(new URL('../src/chatter/ChatterWriter.vue', import.meta.url), 'utf8')
  assert.doesNotMatch(writer, /const picked = props\.people/, 'the people chosen are not kept from the first draft')
  assert.match(writer, /props\.people\.push\(one\)/, 'a chosen person goes into the list the parent has then')
  assert.match(writer, /namedIn\(props\.modelValue, props\.people\)/, 'a send names the people the parent has then')
})

test('messages are grouped by the day they were written on the person\'s clock', () => {
  const days = daysOf([{ create_date: '2026-12-12 04:10:09' }, { create_date: '2026-12-11 06:00:00' }, { create_date: '2026-12-11 05:59:59' }, { create_date: '2026-12-01 12:00:00' }], NOW)
  assert.deepEqual(days.map((day) => [day.day, day.title, day.messages.length]), [['2026-12-11', 'Today', 2], ['2026-12-10', 'Yesterday', 1], ['2026-12-01', '2026-12-01', 1]])
  assert.equal(clockOf('2026-12-12 04:10:09'), '22:10:09')
})

test('a change reads as the form does, and a field the form does not know is left out', () => {
  const fields = {
    state: { type: 'selection', label: 'State', selection: [{ value: 'a', label: 'Draft' }, { value: 'b', label: 'Sent' }] },
    user_ids: { type: 'many2many', label: 'Assignees', model: 'res.users' },
    active: { type: 'boolean', label: 'Active' },
    user_id: { type: 'many2one', label: 'Manager', model: 'res.users' },
  }
  const said = changesOf([{ field: 'state', old: 'a', new: 'b' }, { field: 'user_ids', old: [], new: [{ id: 3, name: 'Eva' }, { id: 4, name: '' }] }, { field: 'active', old: true, new: false }, { field: 'user_id', old: { id: 1, name: 'Ann' }, new: null }, { field: 'constructor', old: 1, new: 2 }], fields)
  assert.deepEqual(said.map((one) => [one.label, one.old, one.now]), [['State', 'Draft', 'Sent'], ['Assignees', '', 'Eva, #4'], ['Active', 'Yes', 'No'], ['Manager', 'Ann', '']])
  assert.deepEqual(changesOf(null, fields), [])
})

test('how near a thing to do is, by the day on the person\'s clock', () => {
  assert.equal(today(0, NOW), '2026-12-11')
  assert.equal(today(5, NOW), '2026-12-16')
  assert.deepEqual(dueOf('2026-12-10', NOW), { text: 'Yesterday', tone: 'late' })
  assert.equal(dueOf('2026-12-11', NOW).tone, 'today')
  assert.deepEqual(dueOf('2026-12-12', NOW), { text: 'Tomorrow', tone: 'planned' })
  assert.equal(initialsOf('Ann Lee Third'), 'AL')
  assert.equal(initialsOf(''), '')
})

test('a record told of opens under the menu entry that lists its model, or by itself', async () => {
  state.menus = [
    { id: 1, action: null, children: [{ id: 2, action: { id: 7, res_model: 'a.b' }, children: [] }] },
    { id: 3, action: { id: 9, res_model: 'c.d' }, children: [{ id: 4, action: { id: 5, res_model: 'a.b' }, children: [] }] },
  ]
  assert.deepEqual(firstMenuOf(state.menus, 'a.b'), { action: 7, root: 1 })
  assert.deepEqual(recordRoute('c.d', 12), { name: 'action', params: { action: '9', trail: ['12'] }, query: { m: 3 } })
  const alone = recordRoute('x.y', 12)
  assert.deepEqual(alone, { name: 'action', params: { action: 'x.y', trail: ['12'] }, query: {} })
  const trail = trailOf(alone)
  assert.deepEqual([trail.action, trail.record], ['x.y', 12])
  assert.deepEqual(routeOf(trail), alone)
  assert.equal((await loadAction('x.y')).res_model, 'x.y')
})

test('the top bar: an answer for someone who has logged out since is dropped, and nothing of theirs stays', async () => {
  globalThis.document = { addEventListener() {}, removeEventListener() {}, visibilityState: 'visible' }
  const before = api.call
  const answers = []
  api.call = () => new Promise((resolve) => answers.push(resolve))
  const said = JSON.stringify({ unread: 3, late: 1, today: 0, planned: 2, activities: [{ model: 'x' }] })
  state.inbox = true
  session.user = { uid: 5 }
  try {
    const first = look()
    answers.shift()(said)
    await first
    assert.deepEqual([inbox.unread, inbox.round], [3, 1])
    const { stop } = keepLooking()
    const late = look()
    stop()
    session.user = null
    answers.shift()(said)
    await late
    assert.deepEqual([inbox.unread, inbox.late, inbox.planned, inbox.activities.length], [0, 0, 0, 0])
  } finally {
    api.call = before
    session.user = null
    state.inbox = false
    delete globalThis.document
  }
})

test('email: an address is one when it is whole, and a receiver is the same by contact or by address', () => {
  assert.deepEqual(['bob@x.org', ' bob@x.org ', 'bob@x', 'bob@x.o', 'bob', 'a b@x.org', 'a@b@x.org', 'bob@x.org, eve@x.org'].map(addressIn), ['bob@x.org', 'bob@x.org', '', '', '', '', '', ''])
  assert.equal(sameReceiver({ id: 3, email: 'a@x.org' }, { id: 3, email: '' }), true)
  assert.equal(sameReceiver({ id: 0, email: 'A@x.org' }, { id: 0, email: 'a@x.org' }), true)
  assert.equal(sameReceiver({ id: 0, email: 'a@x.org' }, { id: 3, email: 'a@x.org' }), false)
})

test('email: a comment names its receivers, and a note goes to nobody outside', () => {
  const letter = { ...newLetter(), text: 'Hi @Eva', people: [{ id: 5, name: 'Eva' }, { id: 6, name: 'Odo' }], subject: 'Offer', files: [{ id: 8 }], to: [{ id: 3, name: 'Bob', email: 'b@x.org' }, { id: 0, name: 'e@x.org', email: 'e@x.org' }] }
  assert.deepEqual(letterFor(letter, 'comment'), { body: 'Hi @Eva', kind: 'comment', mentions: [5], files: [8], partners: [3], addresses: ['e@x.org'], subject: 'Offer' })
  assert.deepEqual([letterFor(letter, 'note').partners, letterFor(letter, 'note').addresses, letterFor(letter, 'note').files], [[], [], [8]])
})

test('email: how far each one is, and why one waits longer or was not sent', () => {
  const tones = emailsOf({ emails: [{ name: 'a', state: 'outgoing', problem: '' }, { name: 'b', state: 'outgoing', problem: 'busy' }, { name: 'c', state: 'sent', problem: '' }, { name: 'd', state: 'exception', problem: 'no such box' }] })
  assert.deepEqual(tones.map((one) => [one.tone, one.words]), [['waiting', 'waiting'], ['waiting', 'waiting, tried before: busy'], ['sent', 'sent'], ['failed', 'not sent: no such box']])
  assert.deepEqual(emailsOf({}), [])
})
