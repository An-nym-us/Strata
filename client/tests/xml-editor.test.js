// Unit tests of the view XML editor: what its setup() works out from the props it is given,
// what the person's typing, keys and buttons emit, and that its markup and styles follow the rules.
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { test } from 'node:test'
import { nextTick, reactive } from 'vue'

import { piecesOf, placeOf } from '../src/debug/xml-text.js'

Object.defineProperty(globalThis, 'localStorage', { configurable: true, value: { getItem: () => null, setItem: () => {} } })

const componentFile = new URL('../src/debug/XmlEditor.vue', import.meta.url)

// Loads the component's own script block with its imports pointed at the real files, so the
// test calls the setup() the browser uses rather than a copy of it. No template is compiled.
async function loadComponent() {
  const found = /<script>([\s\S]*?)<\/script>/.exec(readFileSync(componentFile, 'utf8'))
  assert.ok(found)
  const code = found[1].replace(
    /from '([^']+)'/g,
    (whole, spec) => `from '${spec === 'vue' ? import.meta.resolve('vue') : new URL(spec, componentFile).href}'`,
  )
  return (await import(`data:text/javascript;base64,${Buffer.from(code).toString('base64')}`)).default
}

const XmlEditor = await loadComponent()
const source = readFileSync(componentFile, 'utf8')

// The props and the emitted events of one editor, as setup() gives them.
function editorWith(overrides = {}) {
  const props = reactive({ text: '<form>\n  <field name="a"/>\n</form>', problem: null, locked: false, busy: false, ...overrides })
  const events = []
  const given = XmlEditor.setup(props, { emit: (name, ...args) => events.push([name, ...args]) })
  return { props, events, given }
}

// What a key handler reads of a textarea: its text, its selection, and where the caret is put after an edit.
function boxOf(value, start = value.length, end = start) {
  return {
    value,
    selectionStart: start,
    selectionEnd: end,
    caret: null,
    setSelectionRange(from, to) {
      this.caret = [from, to]
    },
  }
}

// A key press on a textarea that records whether the browser's own action was stopped.
function keyEvent(key, target, overrides = {}) {
  return {
    key,
    target,
    ctrlKey: false,
    metaKey: false,
    shiftKey: false,
    altKey: false,
    prevented: false,
    stopped: false,
    preventDefault() {
      this.prevented = true
    },
    stopPropagation() {
      this.stopped = true
    },
    ...overrides,
  }
}

test('XmlEditor declares its props and the events it emits', () => {
  assert.deepEqual(Object.keys(XmlEditor.props), ['text', 'problem', 'locked', 'busy'])
  assert.equal(XmlEditor.props.text.type, String)
  assert.equal(XmlEditor.props.text.default, '')
  assert.equal(XmlEditor.props.problem.type, Object)
  assert.equal(XmlEditor.props.problem.default, null)
  assert.equal(XmlEditor.props.locked, Boolean)
  assert.equal(XmlEditor.props.busy, Boolean)
  assert.deepEqual(XmlEditor.emits, ['change', 'save', 'close'])
})

test('setup draws the text it is given as coloured pieces and numbered lines, with line one for none', () => {
  const text = '<form>\n  <field name="a"/>\n</form>'
  const { given } = editorWith({ text })
  assert.equal(given.draft.value, text)
  assert.deepEqual(given.pieces.value, piecesOf(text))
  assert.ok(given.pieces.value.some((piece) => piece.kind === 'tag' && piece.text === 'form'))
  assert.deepEqual(given.lineNumbers.value, [1, 2, 3])

  const empty = editorWith({ text: '' })
  assert.deepEqual(empty.given.pieces.value, [])
  assert.deepEqual(empty.given.lineNumbers.value, [1])
  const missing = editorWith({ text: null })
  assert.equal(missing.given.draft.value, '')
})

test('the gutter numbers one, nine, ten and a thousand lines', () => {
  for (const count of [1, 9, 10, 1000]) {
    const text = Array.from({ length: count }, (_, at) => `<field name="f${at}"/>`).join('\n')
    const { given } = editorWith({ text })
    assert.deepEqual(given.lineNumbers.value, Array.from({ length: count }, (_, at) => at + 1), `${count} lines`)
  }
  // A last line break opens one more, empty line, and its number is there at once.
  assert.deepEqual(editorWith({ text: 'a\n' }).given.lineNumbers.value, [1, 2])
  assert.deepEqual(editorWith({ text: '\n\n' }).given.lineNumbers.value, [1, 2, 3])
})

test('the gutter and the colour layer scroll where the textarea scrolls', () => {
  const { given } = editorWith({ text: 'a\nb\nc' })
  given.numbers.value = { scrollTop: 0 }
  given.colours.value = { scrollTop: 0, scrollLeft: 0 }
  given.input.value = { scrollTop: 47, scrollLeft: 3 }
  given.scrolled()
  assert.equal(given.numbers.value.scrollTop, 47)
  assert.equal(given.colours.value.scrollTop, 47)
  assert.equal(given.colours.value.scrollLeft, 3)
  // Without a mounted textarea there is nothing to move and nothing fails.
  given.input.value = null
  given.scrolled()
  assert.equal(given.numbers.value.scrollTop, 47)
})

test('typing emits change with the new text, keeps it for saving and later takes the text given', async () => {
  const { props, events, given } = editorWith({ text: '<form></form>' })
  given.typed({ target: boxOf('<form><field/></form>') })
  assert.deepEqual(events, [['change', '<form><field/></form>']])
  assert.equal(given.draft.value, '<form><field/></form>')
  given.save()
  assert.deepEqual(events.at(-1), ['save', '<form><field/></form>'])

  props.text = '<form><field name="x"/></form>'
  await nextTick()
  assert.equal(given.draft.value, '<form><field name="x"/></form>')
  assert.equal(events.length, 2)
  assert.deepEqual(given.lineNumbers.value, [1])
})

test('a locked or busy editor emits nothing, from typing, the save button or any key', () => {
  for (const state of [{ locked: true }, { busy: true }]) {
    const { events, given } = editorWith({ text: '<form/>', ...state })
    given.typed({ target: boxOf('<form></form>') })
    assert.equal(given.draft.value, '<form/>')
    given.save()
    const saveKey = keyEvent('s', boxOf('<form/>'), { ctrlKey: true })
    given.keyed(saveKey)
    assert.equal(saveKey.prevented, true)
    for (const key of ['Enter', 'Tab']) {
      const event = keyEvent(key, boxOf('<form/>', 0, 0))
      given.keyed(event)
      assert.equal(event.prevented, false)
    }
    assert.deepEqual(events, [])
  }
})

test('Ctrl+S and the save button emit save with the text; close always emits close', () => {
  const { events, given } = editorWith({ text: '<form/>' })
  const ctrlSave = keyEvent('s', boxOf('<form/>'), { ctrlKey: true })
  given.keyed(ctrlSave)
  assert.equal(ctrlSave.prevented, true)
  assert.deepEqual(events, [['save', '<form/>']])

  const metaSave = keyEvent('S', boxOf('<form/>'), { metaKey: true })
  given.keyed(metaSave)
  assert.equal(metaSave.prevented, true)
  assert.deepEqual(events.at(-1), ['save', '<form/>'])

  given.typed({ target: boxOf('<form><field/></form>') })
  given.save()
  assert.deepEqual(events.at(-1), ['save', '<form><field/></form>'])
  given.close()
  assert.deepEqual(events.at(-1), ['close'])

  const locked = editorWith({ text: '<form/>', locked: true })
  locked.given.close()
  assert.deepEqual(locked.events, [['close']])
})

test('Enter puts a new line with the indentation the line before it has, four more after an open tag', async () => {
  const { events, given } = editorWith({ text: '' })
  const open = boxOf('<form>', 6, 6)
  const openKey = keyEvent('Enter', open)
  given.keyed(openKey)
  assert.equal(openKey.prevented, true)
  assert.equal(given.draft.value, '<form>\n    ')
  assert.deepEqual(events, [['change', '<form>\n    ']])
  await nextTick()
  assert.deepEqual(open.caret, [11, 11])

  const indented = editorWith({ text: '  <field name="x"/>' })
  indented.given.keyed(keyEvent('Enter', boxOf('  <field name="x"/>')))
  assert.equal(indented.given.draft.value, '  <field name="x"/>\n  ')

  const closed = editorWith({ text: '<form></form>' })
  closed.given.keyed(keyEvent('Enter', boxOf('<form></form>', 6, 6)))
  assert.equal(closed.given.draft.value, '<form>\n</form>')

  const shifted = editorWith({ text: '<form>' })
  const shiftEnter = keyEvent('Enter', boxOf('<form>', 6, 6), { shiftKey: true })
  shifted.given.keyed(shiftEnter)
  assert.equal(shiftEnter.prevented, false)
  assert.equal(shifted.given.draft.value, '<form>')
  assert.deepEqual(shifted.events, [])
})

test('Tab puts four spaces in place of the selection; after Escape, Tab leaves the editor', async () => {
  const { events, given } = editorWith({ text: 'ab' })
  const selected = boxOf('ab', 1, 2)
  const tab = keyEvent('Tab', selected)
  given.keyed(tab)
  assert.equal(tab.prevented, true)
  assert.equal(given.draft.value, 'a    ')
  assert.deepEqual(events, [['change', 'a    ']])
  await nextTick()
  assert.deepEqual(selected.caret, [5, 5])

  const leaving = editorWith({ text: '<form/>' })
  const escape = keyEvent('Escape', boxOf('<form/>'))
  leaving.given.keyed(escape)
  assert.equal(escape.prevented, false)
  assert.equal(escape.stopped, true) // the dialog does not take Escape as its own while the editor uses it
  assert.deepEqual(leaving.events, [])
  const exit = keyEvent('Tab', boxOf('<form/>'))
  leaving.given.keyed(exit)
  assert.equal(exit.prevented, false)
  assert.equal(exit.stopped, false)
  assert.equal(leaving.given.draft.value, '<form/>')
  assert.deepEqual(leaving.events, [])

  const again = keyEvent('Tab', boxOf('<form/>', 0, 0))
  leaving.given.keyed(again)
  assert.equal(again.prevented, true)
  assert.equal(leaving.given.draft.value, '    <form/>')
  assert.deepEqual(leaving.events, [['change', '    <form/>']])

  const shifted = editorWith({ text: 'ab' })
  const backward = keyEvent('Tab', boxOf('ab', 1, 1), { shiftKey: true })
  shifted.given.keyed(backward)
  assert.equal(backward.prevented, false)
  assert.deepEqual(shifted.events, [])
})

test('a problem gives its marked line and place, and going to it outside a browser emits nothing', () => {
  const text = '<form>\n  <field name="a"/>\n</form>'
  const { events, given } = editorWith({ text, problem: { line: 2, column: 3, message: 'Bad attribute' } })
  assert.equal(given.problemLine.value, 2)
  assert.equal(given.problemPlace.value, placeOf(text, 2, 3))
  given.goToProblem()
  assert.deepEqual(events, [])

  const none = editorWith({ text, problem: null })
  assert.equal(none.given.problemLine.value, 0)
  assert.equal(none.given.problemPlace.value, 0)
  none.given.goToProblem()
  assert.deepEqual(none.events, [])

  const odd = editorWith({ text, problem: { line: 'x', column: 2, message: 'Bad' } })
  assert.equal(odd.given.problemLine.value, 0)
  assert.equal(odd.given.problemPlace.value, placeOf(text, 'x', 2))
})

test('a new problem that names a line marks it and puts the caret at that line', async () => {
  const text = 'one\ntwo\n\nthree'
  const { props, given } = editorWith({ text })
  const target = { ...boxOf(text, 0, 0), focused: false, focus() { this.focused = true } }
  given.input.value = target

  props.problem = { message: 'Bad attribute', line: 3 }
  await nextTick()
  await nextTick()
  assert.equal(given.problemLine.value, 3)
  assert.equal(target.focused, true)
  assert.deepEqual(target.caret, [placeOf(text, 3, 1), placeOf(text, 3, 1)])

  // Another answer for another line moves the caret again.
  props.problem = { message: 'Bad field', line: 2 }
  await nextTick()
  await nextTick()
  assert.equal(given.problemLine.value, 2)
  assert.deepEqual(target.caret, [placeOf(text, 2, 1), placeOf(text, 2, 1)])

  // A problem with no line names nothing to mark or go to; the caret stays where it was.
  target.focused = false
  target.caret = null
  props.problem = { message: 'The server answered 422' }
  await nextTick()
  await nextTick()
  assert.equal(given.problemLine.value, 0)
  assert.equal(target.focused, false)
  assert.equal(target.caret, null)
})

test('the editor draws through interpolation only, asks nothing and writes no HTML', () => {
  assert.match(source, /<textarea\b/)
  assert.match(source, /<pre\b[^>]*class="xml-editor-colours"/)
  assert.match(source, /\{\{\s*piece\.text\s*\}\}/)
  assert.match(source, /\{\{\s*problem\.message\s*\}\}/)
  assert.match(source, /@input="typed"/)
  assert.match(source, /@keydown="keyed"/)
  assert.match(source, /@scroll="scrolled"/)
  assert.match(source, /:value="draft"/)
  assert.match(source, /:readonly="locked \|\| busy"/)
  assert.match(source, /v-for="number in lineNumbers"/)
  assert.match(source, /'xml-editor-problem-line': number === problemLine/)
  assert.match(source, /@click="goToProblem"/)
  assert.match(source, /@click="save"/)
  assert.match(source, /:disabled="locked \|\| busy"[^>]*@click="save"|@click="save"[^>]*:disabled="locked \|\| busy"/)
  assert.match(source, /@click="close"/)
  assert.match(source, /\{\{ t\('Discard'\) \}\}/)
  assert.doesNotMatch(source, /\bv-html\b|\binnerHTML\b|\bouterHTML\b/)
  assert.doesNotMatch(source, /\bfetch\s*\(|\blocalStorage\b|\bsessionStorage\b|\bapi\.js\b|\bstore\.js\b/)
  const importsOf = [...source.matchAll(/^import .* from '([^']+)'$/gm)].map((found) => found[1])
  assert.deepEqual(importsOf, ['vue', '../shared/texts.js', './xml-text.js'])
  for (const kind of ['tag', 'name', 'value', 'comment', 'text', 'other']) {
    assert.ok(source.includes(`.xml-editor-${kind}`), `a colour for ${kind}`)
  }
})

test('the editor uses only existing colour variables, and its description tells how the keyboard can leave', () => {
  const colours = readFileSync(new URL('../src/styles/colours.css', import.meta.url), 'utf8')
  const tokens = new Set([...colours.matchAll(/--[\w-]+(?=\s*:)/g)].map((found) => found[0]))
  const style = source.slice(source.indexOf('<style>'))
  const used = [...style.matchAll(/var\((--[\w-]+)\)/g)].map((found) => found[1])
  assert.ok(used.length > 0)
  assert.deepEqual(used.filter((token) => !tokens.has(token)), [])
  assert.doesNotMatch(style, /#[0-9a-fA-F]{3,8}\b|\b(?:rgb|rgba|hsl|hsla)\(/)
  assert.match(source, /aria-describedby=/)
  assert.match(source, /id="xml-editor-help"/)
  assert.match(source, /Escape and then Tab to leave the editor/)
  assert.match(source, /aria-label="t\('View XML'\)"/)
  assert.match(source, /role="alert"/)
})
