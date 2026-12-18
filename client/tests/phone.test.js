// Unit tests of the phone and touch groundwork: what the screen is (device.js), the columns a phone list keeps, the
// form's one overflow holding every action, and that the answers live in device.js and the one phone style sheet.
import assert from 'node:assert/strict'
import { readdirSync, readFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import { test } from 'node:test'

import { nextTick, watch } from 'vue'

globalThis.localStorage = { getItem: () => null, setItem: () => {} }
const { device, followDevice } = await import('../src/shared/device.js')
const { phoneColumns } = await import('../src/lists/phone-columns.js')
const { formOverflow } = await import('../src/forms/overflow.js')

const read = (path) => readFileSync(new URL(path, import.meta.url), 'utf8')
const source = (path) => read(`../src/${path}`)

// ---- device.js ----------------------------------------------------------------------------

const screen = { width: 768, coarse: false, hoverNone: false }
const lists = []
const classes = new Map()
const touchOf = (query) => (query.includes('pointer: coarse') && screen.coarse) || (query.includes('hover: none') && screen.hoverNone)
const answers = (query) => {
  const width = /max-width:\s*(\d+)px/.exec(query)
  return width ? screen.width <= Number(width[1]) : touchOf(query)
}
// A phone at 760 pixels or less, and touch from a coarse pointer or no hover: a fake media query list can change.
globalThis.matchMedia = (query) => {
  const list = {
    media: query,
    matches: answers(query),
    listeners: [],
    addEventListener(type, run) {
      if (type === 'change') {
        this.listeners.push(run)
      }
    },
  }
  lists.push(list)
  return list
}
globalThis.document = { documentElement: { classList: { toggle: (name, on) => classes.set(name, Boolean(on)) } } }

// Moves the pretend screen and tells the lists that changed, as a browser does on a resize or a turned tablet.
const change = (next) => {
  Object.assign(screen, next)
  for (const list of lists) {
    const matches = answers(list.media)
    if (matches !== list.matches) {
      list.matches = matches
      list.listeners.forEach((run) => run({ matches }))
    }
  }
}

test('without matchMedia the screen is neither a phone nor touch, and followDevice does not throw', () => {
  globalThis.matchMedia = undefined
  followDevice()
  assert.equal(device.phone, false)
  assert.equal(device.touch, false)
  assert.equal(lists.length, 0)
  globalThis.matchMedia = (query) => {
    const list = {
      media: query,
      matches: answers(query),
      listeners: [],
      addEventListener(type, run) {
        if (type === 'change') {
          this.listeners.push(run)
        }
      },
    }
    lists.push(list)
    return list
  }
})

test('a phone is a window 760 pixels wide or less: 760 is one, 761 and 768 are not', async () => {
  followDevice()
  assert.deepEqual(lists.map((list) => list.media).sort(), ['(max-width: 760px)', '(pointer: coarse), (hover: none)'])
  change({ width: 768 })
  assert.equal(device.phone, false)
  assert.equal(classes.get('is-phone'), false)
  change({ width: 761 })
  assert.equal(device.phone, false)
  change({ width: 760 })
  assert.equal(device.phone, true)
  assert.equal(classes.get('is-phone'), true)
  change({ width: 375 })
  assert.equal(device.phone, true)
  const seen = []
  watch(() => device.phone, (now) => seen.push(now))
  change({ width: 500 })
  change({ width: 768 })
  await nextTick()
  assert.equal(device.phone, false)
  assert.equal(classes.get('is-phone'), false)
  assert.deepEqual(seen, [false], 'a screen that is drawn reacts to the change')
})

test('touch comes from a coarse pointer or from no hover, and follows either changing', () => {
  change({ width: 768, coarse: false, hoverNone: false })
  assert.equal(device.touch, false)
  assert.equal(classes.get('is-touch'), false)
  change({ coarse: true })
  assert.equal(device.touch, true)
  assert.equal(classes.get('is-touch'), true)
  change({ coarse: false, hoverNone: true })
  assert.equal(device.touch, true)
  change({ hoverNone: false })
  assert.equal(device.touch, false)
  assert.equal(classes.get('is-touch'), false)
  change({ coarse: true })
  change({ coarse: false, hoverNone: true })
  assert.equal(device.touch, true, 'either question alone makes the screen touch')
})

// ---- the columns a phone list keeps --------------------------------------------------------

const column = (name, required = false, attrs = {}) => ({ name, label: name, field: { name, required }, node: { attrs } })

test('a phone list keeps the name and at most three more columns, the required ones first', () => {
  assert.deepEqual(phoneColumns([]), [])
  assert.deepEqual(phoneColumns(undefined), [])
  const name = column('name')
  assert.deepEqual(phoneColumns([name]), [name])
  const four = [name, column('code'), column('city'), column('street')]
  assert.deepEqual(phoneColumns(four), four)
  // the name comes first wherever the view put it, and the view's order stays otherwise
  const code = column('code')
  const city = column('city')
  assert.deepEqual(phoneColumns([code, city, name]), [name, code, city])
  // required columns stand before the rest, each in the view's order
  const a = column('a', true)
  const b = column('b')
  const c = column('c', true)
  const d = column('d')
  const e = column('e')
  assert.deepEqual(phoneColumns([name, a, b, c, d, e]), [name, a, c, b])
  // a required="1" on the view's own field element counts as required too
  const flagged = column('flag', false, { required: '1' })
  assert.deepEqual(phoneColumns([name, b, flagged, d, e]), [name, flagged, b, d])
  // no name column: the first column is the name; display_name is a name column
  const x = column('x')
  const y = column('y')
  const z = column('z')
  const w = column('w')
  assert.deepEqual(phoneColumns([x, y, z, w, e]), [x, y, z, w])
  const shown = column('display_name')
  assert.deepEqual(phoneColumns([x, shown, y, z, w]), [shown, x, y, z])
  // the list given is not changed
  const given = [name, a, b, c, d]
  phoneColumns(given)
  assert.deepEqual(given, [name, a, b, c, d])
})

test('the list screen shows the phone columns by default and the All columns switch restores the full table', () => {
  const view = source('lists/ListView.vue')
  assert.match(view, /import \{ device \} from '\.\.\/shared\/device\.js'/)
  assert.match(view, /import \{ phoneColumns \} from '\.\/phone-columns\.js'/)
  assert.match(view, /const shownColumns = computed\(\(\) => \(device\.phone && !allColumns\.value \? phoneColumns\(columns\) : columns\)\)/)
  assert.match(view, /<button v-if="device\.phone" class="btn phone-columns" type="button" :aria-pressed="allColumns" @click="allColumns = !allColumns">\{\{ t\('All columns'\) \}\}<\/button>/)
  assert.ok((view.match(/v-for="(?:column|\(column, at\)) in shownColumns"/g) || []).length >= 5, 'every table part loops over the shown columns')
  assert.doesNotMatch(view, /v-for="(?:column|\(column, at\)) in columns"/, 'no table part ignores the phone choice')
  assert.ok((view.match(/:columns="shownColumns"/g) || []).length >= 3, 'a typed row shows the same columns')
})

// ---- the form's phone overflow -------------------------------------------------------------

test('the form overflow holds the pager, Delete, print and every part of the gear, all still there', () => {
  const stepped = []
  const previous = () => stepped.push(-1)
  const next = () => stepped.push(1)
  const remove = { label: 'Delete', run: () => {} }
  const print = { label: 'Print', run: () => {}, disabled: true }
  const invoice = { label: 'Invoice', run: () => {} }
  const duplicate = { label: 'Duplicate', run: () => {} }
  const archive = { label: 'Archive', run: () => {} }
  const send = { label: 'Send', run: () => {} }
  const gear = [{ title: 'Print', items: [invoice] }, { title: 'Empty', items: [] }, { title: '', items: [duplicate, archive] }, { title: '', items: [send] }]
  const overflow = formOverflow({ steps: { text: '2 / 5', previous, next }, remove, print, gear })
  const items = overflow.flatMap((part) => part.items)
  assert.deepEqual(items.map((item) => item.label), ['Previous record', 'Next record', 'Delete', 'Print', 'Invoice', 'Duplicate', 'Archive', 'Send'])
  for (const item of [remove, print, invoice, duplicate, archive, send]) {
    assert.ok(items.includes(item), `${item.label} is still there`)
  }
  assert.equal(overflow[0].title, '2 / 5')
  assert.equal(overflow[1].title, '')
  assert.equal(items.find((item) => item.label === 'Print' && item.disabled).disabled, true)
  assert.ok(overflow.every((part) => part.items.length > 0), 'parts with nothing in them are left out')
  items[0].run()
  items[1].run()
  assert.deepEqual(stepped, [-1, 1])
  // nothing to offer: no menu at all; only the gear: it is every part the gear has
  assert.deepEqual(formOverflow({}), [])
  assert.deepEqual(formOverflow({ gear: [{ title: 'Empty', items: [] }] }), [])
  assert.deepEqual(formOverflow({ gear: [gear[2]] }), [gear[2]])
  assert.deepEqual(
    formOverflow({ remove }).flatMap((part) => part.items),
    [remove],
  )
})

test('the form screen keeps Save first and puts the pager, Delete, print and the gear under one overflow on a phone', () => {
  const view = source('forms/FormView.vue')
  assert.match(view, /import \{ formOverflow \} from '\.\/overflow\.js'/)
  assert.match(view, /import \{ device \} from '\.\.\/shared\/device\.js'/)
  assert.match(view, /const overflow = computed\(\(\) =>\s*formOverflow\(\{[\s\S]*?steps:[\s\S]*?remove:[\s\S]*?print:[\s\S]*?gear: gear\.value/)
  assert.match(
    view,
    /<template v-if="!device\.phone">\s*<span v-if="place >= 0 && around\.length > 1" class="pager">[\s\S]*?class="btn danger quiet"[\s\S]*?print-record[\s\S]*?<gear-menu :parts="gear"><\/gear-menu>\s*<\/template>\s*<gear-menu v-else class="form-overflow" :parts="overflow" more><\/gear-menu>/,
  )
  assert.ok(view.indexOf("{{ t('Save') }}") >= 0 && view.indexOf("{{ t('Save') }}") < view.indexOf('form-overflow'), 'Save stands before the overflow')
  const gear = source('search/GearMenu.vue')
  assert.match(gear, /props: \{ parts: Array, more: Boolean \}/)
  assert.match(gear, /:disabled="item\.disabled"/)
  assert.match(gear, /more \? t\('More actions'\) : t\('Actions'\)/)
  assert.match(gear, /<span v-if="more" class="more-mark" aria-hidden="true">⋯<\/span>/)
  assert.match(source('styles/phone.css'), /:root\.is-phone \.form-overflow \.gear-list \{\s*right: auto;\s*left: 0;/, 'the overflow list opens in from the left edge of its button, inside the screen')
})

// ---- home, board and the one style sheet ----------------------------------------------------

test('home is two or three apps across at 375, and a phone board shows one column at a time with arrows and a swipe', () => {
  const css = source('styles/phone.css')
  const home = /:root\.is-phone \.home-grid\s*\{([^}]*)\}/.exec(css)
  assert.ok(home, 'the phone home grid rule is found')
  const smallest = Number(/minmax\((\d+)px, 1fr\)/.exec(home[1])[1])
  const gap = Number(/gap:\s*\d+px\s+(\d+)px/.exec(home[1])[1])
  const across = (width) => Math.floor((width - 24 + gap) / (smallest + gap))
  assert.ok(across(375) === 2 || across(375) === 3, `home at 375 is ${across(375)} across`)
  assert.ok(across(320) >= 2, 'home at the narrowest phone is still two across')
  assert.match(css, /:root\.is-phone \.column \{\s*flex-basis: 100%;\s*scroll-snap-align: start;/)
  assert.match(css, /:root\.is-phone \.board:not\(\.lifting\) \{\s*scroll-snap-type: x mandatory;/)
  assert.match(css, /:root\.is-phone \.board-nav \{/)
  const board = source('boards/KanbanView.vue')
  assert.match(board, /import \{ device \} from '\.\.\/shared\/device\.js'/)
  assert.match(board, /const canSlide = computed\(\(\) => device\.phone && Boolean\(group\.value\) && data\.columns\.length > 1\)/)
  assert.match(board, /<div v-if="canSlide" class="board-nav">[\s\S]*?@click="slide\(-1\)"[\s\S]*?@click="slide\(1\)"/)
  assert.match(board, /class="board"[^>]*@scroll\.passive="noteColumn"/)
  assert.match(board, /board\.scrollTo\(\{ left: column\.offsetLeft, behavior: reducedMotion\(\) \? 'auto' : 'smooth' \}\)/)
})

test('what a phone is and how big a thumb target is live in device.js and phone.css only', () => {
  const main = source('main.js')
  assert.match(main, /import \{ followDevice \} from '\.\/shared\/device\.js'/)
  assert.match(main, /followDevice\(\)/)
  const walk = (dir) => readdirSync(dir, { withFileTypes: true }).flatMap((entry) => (entry.isDirectory() ? walk(`${dir}/${entry.name}`) : [`${dir}/${entry.name}`]))
  for (const file of walk(fileURLToPath(new URL('../src', import.meta.url))).map((one) => one.replaceAll('\\', '/'))) {
    const short = file.slice(file.lastIndexOf('/client/src/') + '/client/src/'.length)
    if (short === 'shared/device.js' || short === 'styles/phone.css' || !/\.(js|vue|css)$/.test(short)) {
      continue
    }
    const text = readFileSync(file, 'utf8')
    assert.doesNotMatch(text, /@media[^{]*\b(760|761)px/, `${short} decides a phone's width by itself`)
    assert.doesNotMatch(text, /matchMedia\([^)]*\b(760|761)\b/, `${short} decides a phone's width by itself`)
    assert.doesNotMatch(text, /\binnerWidth\s*[<>]=?\s*760/, `${short} decides a phone's width by itself`)
    assert.doesNotMatch(text, /@media[^{]*(pointer:\s*coarse|hover:\s*none)/, `${short} decides what touch is by itself`)
  }
  const css = source('styles/phone.css')
  assert.match(css, /:root\.is-touch :is\(button, a\[class\], \.file-tools a\)/)
  assert.match(css, /width: max\(100%, 44px\);\s*height: max\(100%, 44px\);/)
  assert.match(css, /:root\.is-touch \.kind \{\s*min-width: 44px;\s*min-height: 44px;/)
  assert.match(css, /:root\.is-touch :is\(input\[type='checkbox'\], input\[type='radio'\]\) \{\s*width: 22px;\s*height: 22px;/, 'a tick box is drawn at its own size')
  assert.match(css, /:root\.is-touch \.grid:not\(\.picking\) \.check \{\s*display: none;/, 'no tick boxes on a phone list until a row is picked')
  assert.match(source('styles/tables-and-forms.css'), /\.grid:not\(\.picking\) :is\(\.record-row, thead tr\):not\(:hover\) \.check input:not\(:focus-visible\) \{\s*opacity: 0;/, 'with a mouse, tick boxes show on the row it is over')
  assert.match(css, /:root\.is-touch \.card-more[\s\S]*?opacity: 1;/)
  assert.match(css, /\.time-event, \.viewer-go\) \{\s*position: absolute;/, 'positioned buttons keep their place under touch')
  assert.match(source('style.css'), /@import '\.\/styles\/phone\.css';\s*$/, 'the phone style sheet is read last, where it can say more')
})

test('the calendar on a phone opens as an agenda list and the Calendar switch shows the grid', () => {
  const view = source('calendar/CalendarView.vue')
  assert.match(view, /import \{ device \} from '\.\.\/shared\/device\.js'/)
  assert.match(view, /const phoneAgenda = ref\(true\)/)
  assert.match(view, /const agenda = computed\(\(\) => device\.phone && phoneAgenda\.value\)/)
  assert.match(view, /<ul v-if="agenda" class="agenda">[\s\S]*?v-for="event in times\.shown"[\s\S]*?@click="times\.search\.open\(event\.id\)"/)
  assert.match(view, /<button[^>]*:aria-pressed="agenda"[^>]*@click="phoneAgenda = true">\{\{ t\('Agenda'\) \}\}<\/button>/)
  assert.match(view, /<button[^>]*:aria-pressed="!agenda"[^>]*@click="phoneAgenda = false">\{\{ t\('Calendar'\) \}\}<\/button>/)
  assert.match(view, /<transition v-else name="time" mode="out-in">/)
  assert.match(source('styles/phone.css'), /:root\.is-phone \.agenda-row \{/)
})

test('on a phone a form group puts its label on a full-width line above its field', () => {
  const css = source('styles/phone.css')
  assert.match(css, /:root\.is-phone \.g-leaf \{\s*grid-template-columns: minmax\(0, 1fr\);\s*\}/)
  const form = source('styles/tables-and-forms.css')
  assert.match(form, /\.g-leaf \{\s*display: grid;\s*grid-template-columns: minmax\(110px, 34%\) minmax\(0, 1fr\);/)
})

// ---- picking.js ---------------------------------------------------------------------------

test('a finger picks a row by a long press, and then picks or drops rows by a tap; a mouse never does', async (t) => {
  const { usePicking, HOLD_MS } = await import('../src/lists/picking.js')
  t.mock.timers.enable({ apis: ['setTimeout'] })
  const picked = new Set()
  const picking = { get value() { return picked.size > 0 } }
  const toggle = (id) => (picked.has(id) ? picked.delete(id) : picked.add(id))
  const { hold, letGo, tookTap } = usePicking(toggle, picking)
  device.touch = true
  assert.equal(tookTap(1), false, 'a tap with nothing picked opens the row')
  hold(1, { pointerType: 'touch' })
  t.mock.timers.tick(HOLD_MS - 1)
  letGo()
  t.mock.timers.tick(10)
  assert.equal(picked.size, 0, 'a press let go too soon picks nothing')
  hold(1, { pointerType: 'touch' })
  t.mock.timers.tick(HOLD_MS)
  assert.deepEqual([...picked], [1])
  assert.equal(tookTap(1), true, 'the end of the long press opens nothing')
  assert.equal(tookTap(2), true)
  assert.deepEqual([...picked], [1, 2])
  assert.equal(tookTap(1), true)
  assert.deepEqual([...picked], [2], 'a tap while picking drops a picked row')
  hold(3, { pointerType: 'mouse' })
  t.mock.timers.tick(HOLD_MS)
  assert.deepEqual([...picked], [2], 'a mouse held down picks nothing')
  device.touch = false
  assert.equal(tookTap(3), false, 'with a mouse a click opens the row, picked or not')
})
