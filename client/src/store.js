// What the screens share: the menu, the language, what was already asked of
// the server, and the message bar.
import { reactive } from 'vue'

import { api, session } from './api.js'
import { forgetFields } from './exchange.js'
import { setFormats } from './moments.js'
import { written } from './pyexpr.js'
import { parseXml } from './xml.js'

export const state = reactive({
  ready: false,
  languages: [], // besides the one the apps are written in
  menus: [],
  message: null, // { kind: 'error' | 'ok' | 'warning', text, undo: null | what takes it back, also: null | { label, run } }
  question: null, // asked before something is done: { title, text, go, hard, reply } (sure())
  names: {}, // model -> { id: display name }
  tints: {}, // model -> { id: number of its colour }
  pages: {}, // a form's address -> which page of each of its notebooks is open, to come back to
  around: { list: '', ids: [] }, // the records the last list showed, in its order: a form opened from it goes to the next one
  drafts: {}, // what was typed in a record's chatter and not sent yet, by "model,id"
  inbox: false, // whether an app installed has messages and activities: the bar's bell and clock show then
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
    know(await api.whoami())
  }
}

export function notify(text, kind = 'error', undo = null, also = null) {
  state.message = { kind, text, undo, also }
  clearTimeout(messageTimer)
  messageTimer = setTimeout(() => (state.message = null), also ? 12000 : kind === 'error' ? 9000 : undo ? 7000 : 2500)
}

// Asks before something is done, in the app's own dialog: true when the person goes on. `go` is what
// the button says, `hard` is for what cannot be taken back. "Delete it? It is gone." asks the first
// sentence large, and says the rest under it.
export function sure(question, go, hard = false) {
  const [title, ...rest] = question.split(/(?<=\?)\s+/)
  return new Promise((done) => {
    const reply = (said) => {
      state.question = null
      done(said)
    }
    state.question = { title, text: rest.join(' '), go, hard, reply }
  })
}

// Says what was just done, with a button that takes it back while the message shows. `also`: what
// else could be done about it, { label, run }; the message is then a warning.
export const offerUndo = (text, undo, also = null) => notify(text, also ? 'warning' : 'ok', undo, also)
export function answer(what) {
  const run = state.message && (what === 'also' ? state.message.also.run : state.message.undo)
  state.message = null
  return run ? attempt(run) : undefined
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
  forgetFields()
  state.names = {}
  state.tints = {}
  state.pages = {}
  state.drafts = {}
  state.around = { list: '', ids: [] }
  state.menus = []
  state.ready = false
}

// What the server says of the person, taken over: who they are, how they read dates and numbers, their colours.
function know(user) {
  session.user = user
  setFormats(user.settings)
  if (user.settings && user.settings.theme) {
    setTheme(user.settings.theme)
  }
}

// Someone is logged in: the server says who, and unless it wants a new password or two-factor login first, the menu is read.
async function entered() {
  forget()
  know(await api.whoami())
  session.changing = false
  if (!session.user.must_change_password && !session.user.must_set_up_two_factor) {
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

export async function logIn(login, password, more) {
  await api.login(login, password, more)
  await entered()
}

export async function logInByPasskey(answer) {
  await api.passkeyLogin(answer)
  await entered()
}

// What the server wanted before anything else is done: on to the screens.
export const carryOn = () => attempt(entered)

export async function changePassword(old, fresh) {
  await api.changePassword(old, fresh)
  await entered()
}

// Works in other companies from now on: the server keeps the choice, and every screen is
// drawn anew, since which records there are depends on it.
export async function workIn(companies) {
  know(await api.companies(companies))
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
  state.inbox = info.inbox === true
  if (session.lang && !state.languages.includes(session.lang)) {
    session.lang = ''
  }
  state.menus = await api.menus()
  state.ready = true
}

// Dark unless light was chosen. The browser remembers it only for the screen before anyone is logged in.
export function setTheme(theme) {
  session.theme = theme === 'light' ? 'light' : 'dark'
  localStorage.setItem('strata.theme', session.theme)
  document.documentElement.dataset.theme = session.theme
}

// The person chooses their colours: shown at once, and kept by the server as their own setting,
// so it is theirs wherever they log in.
export async function chooseTheme(theme) {
  setTheme(theme)
  if (session.user) {
    await attempt(() => api.model('res.users.settings', 'call/set_values', { args: [{ theme: session.theme }] }))
  }
}

// Settings were saved: what the server says of the person, the menus and every view may all
// read differently now (a switch shows or hides fields), so all of it is asked for again.
export async function settingsChanged() {
  know(await api.whoami())
  actions.clear()
  screens.clear()
  forgetFields()
  state.menus = await api.menus()
}

// Apps came or went: the languages there are and whether there is an inbox may differ too.
export async function appsChanged() {
  await settingsChanged()
  await start()
}

export async function setLanguage(lang) {
  session.lang = lang
  localStorage.setItem('strata.lang', lang)
  actions.clear()
  screens.clear()
  forgetFields()
  state.menus = await api.menus()
}

// `id`: an action's number, or a model's name for its records with no action of their own.
export function loadAction(id) {
  if (!actions.has(id)) {
    actions.set(id, typeof id === 'string' ? Promise.resolve({ id, name: id, res_model: id, view_mode: ['list'], views: [], search_view_id: null, domain: [], context: {}, help: '', limit: 80 }) : api.action(id))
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

// The kinds of view this client draws for an action, besides the form each opens a record in.
export const DRAWN = ['list', 'kanban', 'calendar', 'gantt', 'graph', 'pivot', 'activity']

// An action with its conditions and context worked out for the person, and for the record it was
// opened for (`active`, 0 for none): what Odoo writes as uid, active_id and context in them.
export function bindAction(action, active) {
  const names = { uid: session.user ? session.user.uid : 0, active_id: active || null, active_ids: active ? [active] : [], context: {} }
  const context = action.context || written(action.context_text, names, {})
  names.context = { ...context, active_id: active || null }
  const kinds = action.view_mode.filter((kind) => DRAWN.includes(kind))
  return { ...action, context, domain: action.domain || written(action.domain_text, names, []), names, kinds: kinds.length ? kinds : ['list'], active }
}

// The views an action's screens need: each kind it offers, its form, and the search panel.
export function loadActionViews(action) {
  const idOf = (type) => {
    const pair = action.views.find((view) => view[1] === type)
    return pair && pair[0] ? pair[0] : false
  }
  const offered = action.view_mode.filter((kind) => DRAWN.includes(kind))
  if (!offered.includes('list') && offered.length) {
    offered.push('list') // the records behind a bar of a chart are listed, also where the action has no list
  }
  return loadViews(action.res_model, [...(offered.length ? offered : ['list']).map((kind) => [idOf(kind), kind]), [idOf('form'), 'form'], [action.search_view_id || false, 'search']])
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

// The number of the colour a record has (its `color` field), for tags: asked for together and kept.
// 0, no colour, until the answer comes and for records that have none. `colored` is said of the field
// that links to them (fields_get).
const tinted = new Map()

async function fetchTints(model) {
  const ids = [...tinted.get(model)]
  tinted.delete(model)
  const known = { ...(state.tints[model] || {}) }
  ids.forEach((id) => (known[id] = 0))
  try {
    for (const record of (await api.model(model, 'search', { domain: [['id', 'in', ids]], fields: ['color'] })).records) {
      known[record.id] = record.color || 0
    }
  } catch {
    // records without a colour are drawn plain
  }
  state.tints[model] = known
}

export function tintOf({ model, colored }, id) {
  if (!colored) {
    return 0 // its records have no colour to ask for
  }
  const known = state.tints[model]
  if (known && id in known) {
    return known[id]
  }
  if (!tinted.has(model)) {
    tinted.set(model, new Set())
    setTimeout(() => fetchTints(model), 0)
  }
  tinted.get(model).add(id)
  return 0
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

// Where a model's records are found from the menu: { action, root } of the first entry that lists them, or null.
export function firstMenuOf(menus, model, root = null) {
  for (const menu of menus) {
    const under = root || menu.id
    const found = menu.action && menu.action.res_model === model ? { action: menu.action.id, root: under } : firstMenuOf(menu.children || [], model, under)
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
