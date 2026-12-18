// Unit tests of the Home screen's search: the Search button that only touch shows opens the same
// focused box that typing a letter starts, and typing still opens it without the button.
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { test } from 'node:test'
import { createRenderer, nextTick } from 'vue'

const componentFile = new URL('../src/app/Home.vue', import.meta.url)
const moduleOf = (code) => `data:text/javascript;base64,${Buffer.from(code).toString('base64')}`

globalThis.__home = {
  router: { push() {} },
  session: { user: { is_admin: false, settings: null } },
  menus: [{ id: 1, name: 'Sales' }],
}

// Loads Home.vue's own script block with its imports pointed at the real files or small stubs, as
// the board's tests do. No template is compiled.
async function loadComponent(stubs) {
  const found = /<script>([\s\S]*?)<\/script>/.exec(readFileSync(componentFile, 'utf8'))
  assert.ok(found)
  const code = found[1].replace(/from '([^']+)'/g, (whole, spec) => {
    if (spec === 'vue') {
      return `from '${import.meta.resolve('vue')}'`
    }
    return `from '${stubs[spec] || new URL(spec, componentFile).href}'`
  })
  return (await import(moduleOf(code))).default
}

const Home = await loadComponent({
  'vue-router': moduleOf('export function useRouter() { return globalThis.__home.router }'),
  '../server/api.js': moduleOf('export const session = globalThis.__home.session'),
  '../shared/motion.js': moduleOf('export function staggerOf(at) { return at }'),
  '../shared/store.js': moduleOf(`
    export const state = { get menus() { return globalThis.__home.menus }, get installed() { return globalThis.__home.installed || [] } }
    export function menuRoute(menu) { return { name: 'app-' + menu.id } }
  `),
  '../shared/texts.js': moduleOf('export function t(text) { return text }'),
  './apps.svg': moduleOf('export default "apps.svg"'),
  './HomeBackground.vue': moduleOf('export default {}'),
  './HomeLook.vue': moduleOf('export default {}'),
})

const nodeOps = {
  insert() {}, remove() {}, createElement(tag) { return { tag } }, createText(text) { return { text } },
  createComment(text) { return { comment: text } }, setText() {}, setElementText() {}, parentNode() { return null },
  nextSibling() { return null }, querySelector() { return null }, setScopeId() {}, cloneNode() { return {} },
  insertStaticContent() { return [{}, {}] }, patchProp() {},
}
const { createApp } = createRenderer(nodeOps)

async function openHome() {
  const listeners = new Map()
  globalThis.window = {
    addEventListener(type, run) {
      listeners.set(type, run)
    },
    removeEventListener(type, run) {
      if (listeners.get(type) === run) {
        listeners.delete(type)
      }
    },
  }
  globalThis.__home.menus = [{ id: 1, name: 'Sales' }]
  globalThis.__home.session.user = { is_admin: false, settings: null }
  const app = createApp({ ...Home, render: () => null })
  app.mount({})
  return { app, state: app._instance.setupState, listeners }
}

const textBox = () => ({
  focused: false,
  selection: null,
  focus() {
    this.focused = true
  },
  setSelectionRange(at) {
    this.selection = at
  },
})

test('the Search button opens an empty focused search and keeps what is typed if it is already open', async () => {
  const { app, state } = await openHome()
  try {
    const box = textBox()
    state.searchBox = box
    assert.equal(state.searching, false)
    state.openSearch()
    assert.equal(state.searching, true)
    assert.equal(state.typed, '')
    await nextTick()
    assert.equal(box.focused, true)
    assert.equal(box.selection, 0)
    state.typed = 'sal'
    box.focused = false
    state.openSearch()
    await nextTick()
    assert.equal(state.typed, 'sal')
    assert.equal(box.focused, true)
    state.stopSearch()
    assert.equal(state.searching, false)
    assert.equal(state.typed, '')
  } finally {
    app.unmount()
  }
})

test('typing a letter on a computer still opens the focused search without the button', async () => {
  const { app, state, listeners } = await openHome()
  try {
    const box = textBox()
    state.searchBox = box
    const keydown = listeners.get('keydown')
    assert.equal(typeof keydown, 'function')
    let prevented = false
    keydown({
      key: 's',
      target: { closest: () => null },
      ctrlKey: false,
      metaKey: false,
      altKey: false,
      preventDefault: () => {
        prevented = true
      },
    })
    assert.equal(prevented, true)
    assert.equal(state.searching, true)
    assert.equal(state.typed, 's')
    await nextTick()
    assert.equal(box.focused, true)
    assert.equal(box.selection, 1)
  } finally {
    app.unmount()
  }
})

test('the Search button calls openSearch and touch is the only thing that shows it', () => {
  const view = readFileSync(componentFile, 'utf8')
  assert.match(view, /<button class="home-search-button" type="button" :aria-label="t\('Search\.\.\.'\)" @click="openSearch">/)
  assert.match(view, /\{\{ t\('Search'\) \}\}/)
  assert.ok(view.indexOf('class="home-search-button"') < view.indexOf('class="home-grid"'), 'the button sits beside the app tiles')
  const bar = readFileSync(new URL('../src/app/bar.css', import.meta.url), 'utf8')
  assert.match(bar, /\.home-search-button \{\s*display: none;\s*\}/)
  const phone = readFileSync(new URL('../src/styles/phone.css', import.meta.url), 'utf8')
  assert.match(phone, /:root\.is-touch \.home-search-button \{\s*display: flex;[\s\S]*?min-height: 44px;/)
})

test('an administrator sees the Studio tile only while the website app is installed', async () => {
  const tiles = async (installed) => {
    globalThis.__home.installed = installed
    const { app, state } = await openHome()
    globalThis.__home.session.user = { is_admin: true, settings: null }
    await nextTick()
    const names = state.all.map((one) => one.menu.name)
    app.unmount()
    return names
  }
  assert.deepEqual(await tiles([]), ['Sales', 'Apps'])
  assert.deepEqual(await tiles(['studio']), ['Sales', 'Apps'])
  assert.deepEqual(await tiles(['studio', 'website']), ['Sales', 'Studio', 'Apps'])
  globalThis.__home.installed = []
})
