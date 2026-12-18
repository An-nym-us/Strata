// The kinds of action other than "open these records": a server action run on the chosen records, an address to go to, and
// a screen of the client named by its tag. The server decides who may run what (ServerBoundActions.cpp); this only follows.
import { api } from '../server/api.js'
import { attempt, notify } from './store.js'
import { t } from './texts.js'

// Whether an address may be gone to: the same test the server makes before it hands one out (ir_actions.h).
export function safeAddress(address) {
  if (typeof address !== 'string' || !address || address.length > 2048 || /[\s\u0000-\u001f\u007f\\]/.test(address)) {
    return false
  }
  return address.startsWith('/') ? address[1] !== '/' : /^https?:\/\/[^/]/.test(address)
}

function goTo(address, target) {
  if (!safeAddress(address)) {
    notify(t('This address is not gone to: {0}', String(address).slice(0, 80)))
  } else if (target === 'self' || target === 'download') {
    location.assign(address)
  } else {
    window.open(address, '_blank', 'noopener')
  }
}

const KINDS = { success: 'ok', info: 'ok', warning: 'error', danger: 'error' }

// What an action said to show next: nothing (the screen is read again), a text, an address, or a screen of the client.
// `reload` reads the screen again; `open` opens a window action by its id.
export function followAction(next, { reload = () => {}, open = (id) => (location.hash = `#/a/${id}`) } = {}) {
  if (next === null || next === undefined || next === false || next === true) {
    return reload()
  }
  if (typeof next === 'string') {
    reload()
    return notify(next, 'ok', null, null, 6)
  }
  if (next.type === 'ir.actions.act_url') {
    return goTo(next.url, next.target)
  }
  if (next.type === 'ir.actions.act_window' && Number.isInteger(next.id)) {
    return open(next.id)
  }
  if (next.type === 'ir.actions.client' && (next.tag === 'reload' || next.tag === 'soft_reload')) {
    return reload()
  }
  if (next.type === 'ir.actions.client' && next.tag === 'print_station') {
    location.hash = '#/print-station'
    return
  }
  if (next.type === 'ir.actions.client' && next.tag === 'display_notification') {
    const { title = '', message = '', type = 'info' } = next.params || {}
    reload()
    return notify([title, message].filter(Boolean).join(': '), KINDS[type] || 'ok', null, null, 6)
  }
  reload()
  return notify(t('This screen is not part of Strata: {0}', String(next.tag || next.type || '')))
}

// The server actions offered in the Actions menu of one kind of view ('list' or 'form').
export function boundTo(actions, kind) {
  return (actions || []).filter((one) => String(one.views || '').split(',').map((view) => view.trim()).includes(kind))
}

// Runs a server action on records of `model` (none: on the model), then follows what it said.
export async function runServerAction(model, action, ids, how) {
  const done = await attempt(() => api.model(model, 'run_action', { action, ids }))
  if (done) {
    followAction(done.result, how)
  }
}

// Follows a menu entry that does not open records: runs it, goes to its address, or shows its screen.
export function followMenu(action, how) {
  if (action.model === 'ir.actions.server') {
    return runServerAction(action.res_model, action.id, [], how)
  }
  if (action.model === 'ir.actions.act_url') {
    return goTo(action.url, action.target)
  }
  return followAction({ type: 'ir.actions.client', tag: action.tag, params: action.params }, how)
}
