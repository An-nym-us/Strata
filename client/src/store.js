// What the screens share: the menu, the language, what was already asked of
// the server, and the message bar.
import { reactive } from 'vue'

import { api, session } from './api.js'
import { parseXml } from './xml.js'

export const state = reactive({
  ready: false,
  languages: [], // besides the one the apps are written in
  menus: [],
  message: null, // { kind: 'error' | 'ok', text }
  names: {}, // model -> { id: display name }
  pages: {}, // a form's address -> which page of each of its notebooks is open, to come back to
  slide: 'same', // the way the next screen comes in: 'forward', 'back' or 'same' (motion.js)
  saved: false, // a record was saved a moment ago: the form shows its tick
  epoch: 0, // goes up when what the screens show may all have changed (other companies): they are drawn anew
})

const actions = new Map()
const screens = new Map()
let messageTimer = null

// Shows the "Saved" tick for a moment. It is kept here, not in the form, because the form of
// a record just made is drawn anew under its own address.
let savedTimer = null
export function flashSaved() {
  state.saved = true
  clearTimeout(savedTimer)
  savedTimer = setTimeout(() => (state.saved = false), 1600)
}

// A save or a delete on these can change who the person is to the server (the companies they
// work in): the session is read again after one, so the bar shows it at once.
const aboutSelf = new Set(['res.users', 'res.company'])
export async function selfMayHaveChanged(model) {
  if (aboutSelf.has(model)) {
    session.user = await api.whoami()
  }
}

export function notify(text, kind = 'error') {
  state.message = { kind, text }
  clearTimeout(messageTimer)
  messageTimer = setTimeout(() => (state.message = null), kind === 'error' ? 9000 : 2500)
}

// Runs something that asks the server; a refusal shows in the message bar.
export async function attempt(work) {
  try {
    return await work()
  } catch (problem) {
    notify(problem.message || String(problem))
    return undefined
  }
}

// Everything asked of the server so far belonged to whoever was logged in then.
function forget() {
  actions.clear()
  screens.clear()
  state.names = {}
  state.pages = {}
  state.menus = []
  state.ready = false
}

// Someone is logged in: the server says who, and unless it wants a new password first, the menu is read.
async function entered() {
  forget()
  session.user = await api.whoami()
  session.changing = false
  if (!session.user.must_change_password) {
    await start()
  }
}

// The first thing the client does: ask who is logged in. No one is not a failure; the login screen shows.
export async function begin() {
  try {
    await entered()
  } catch (problem) {
    if (problem.status !== 401) {
      throw problem
    }
  } finally {
    session.asked = true
  }
}

export async function logIn(login, password) {
  await api.login(login, password)
  await entered()
}

export async function changePassword(old, fresh) {
  await api.changePassword(old, fresh)
  await entered()
}

// Works in other companies from now on: the server keeps the choice, and every screen is
// drawn anew, since which records there are depends on it.
export async function workIn(companies) {
  session.user = await api.companies(companies)
  state.names = {}
  state.epoch += 1
}

export async function logOut() {
  await api.logout()
  session.user = null
  forget()
}

export async function start() {
  const info = await api.info()
  state.languages = info.languages || []
  if (session.lang && !state.languages.includes(session.lang)) {
    session.lang = ''
  }
  state.menus = await api.menus()
  state.ready = true
}

// Dark unless light was chosen; kept for the next visit.
export function setTheme(theme) {
  session.theme = theme === 'light' ? 'light' : 'dark'
  localStorage.setItem('strata.theme', session.theme)
  document.documentElement.dataset.theme = session.theme
}

export async function setLanguage(lang) {
  session.lang = lang
  localStorage.setItem('strata.lang', lang)
  actions.clear()
  screens.clear()
  state.menus = await api.menus()
}

export function loadAction(id) {
  if (!actions.has(id)) {
    actions.set(id, api.action(id))
    actions.get(id).catch(() => actions.delete(id))
  }
  return actions.get(id)
}

// A model's views, read into trees, its fields by name, and what the user may do
// with its records (`may`: create, write, unlink) as the server said it. What the
// server did not say is not offered: the screens show no button for it.
// `views` is what get_views takes: [[view id or false, 'list'], ...].
export function loadViews(model, views) {
  const key = `${model}|${JSON.stringify(views)}`
  if (!screens.has(key)) {
    const asked = api.model(model, 'get_views', { views }).then((got) => {
      const said = got.may || {}
      const out = { model, fields: {}, ids: {}, may: { create: said.create === true, write: said.write === true, unlink: said.unlink === true } }
      for (const field of got.fields) {
        out.fields[field.name] = field
      }
      for (const [type, view] of Object.entries(got.views)) {
        out[type] = parseXml(view.arch)
        out.ids[type] = view.id
      }
      return out
    })
    screens.set(key, asked)
    asked.catch(() => screens.delete(key))
  }
  return screens.get(key)
}

// The views an action's screens need: its list and form, and the search panel.
export function loadActionViews(action) {
  const idOf = (type) => {
    const pair = action.views.find((view) => view[1] === type)
    return pair && pair[0] ? pair[0] : false
  }
  return loadViews(action.res_model, [
    [idOf('list'), 'list'],
    [idOf('form'), 'form'],
    [action.search_view_id || false, 'search'],
  ])
}

// ---- the names of records shown as tags: asked for together, kept ----------------------

const wanted = new Map()

async function fetchNames(model) {
  const ids = [...wanted.get(model)]
  wanted.delete(model)
  let pairs = []
  try {
    pairs = (await api.model(model, 'name_search', { name: '', domain: [['id', 'in', ids]], limit: 0 })).result
  } catch {
    // shown by id below
  }
  const known = { ...(state.names[model] || {}) }
  for (const [id, name] of pairs) {
    known[id] = name
  }
  for (const id of ids) {
    if (!(id in known)) {
      known[id] = `#${id}`
    }
  }
  state.names[model] = known
}

export function nameOf(model, id) {
  const known = state.names[model]
  if (known && id in known) {
    return known[id]
  }
  if (!wanted.has(model)) {
    wanted.set(model, new Set())
    setTimeout(() => fetchNames(model), 0)
  }
  wanted.get(model).add(id)
  return '...'
}

export function rememberName(model, id, name) {
  state.names[model] = { ...(state.names[model] || {}), [id]: name }
}

// ---- the menu ---------------------------------------------------------------------------

// The first entry at or below this one that opens something.
export function firstAction(menu) {
  if (menu.action && menu.action.model === 'ir.actions.act_window') {
    return menu
  }
  for (const child of menu.children || []) {
    const found = firstAction(child)
    if (found) {
      return found
    }
  }
  return null
}

export function menuRoute(menu, rootId) {
  const target = firstAction(menu)
  return target ? { name: 'action', params: { action: target.action.id }, query: { m: rootId } } : null
}
