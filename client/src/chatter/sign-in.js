// Signing in at a mail provider: the person leaves for the provider's page and comes back to this one, whose address then
// carries what the provider said. It is taken out of the address at once and handed to the server, which alone knows
// what it is good for (apps/mail/MailPermission.cpp).
import { api } from '../server/api.js'

// What an address says somebody came back with: { state, code, problem }, or null.
export function broughtBack(search) {
  const said = new URLSearchParams(search)
  const state = said.get('state')
  return state && (said.get('code') || said.get('error')) ? { state, code: said.get('code') || '', problem: said.get('error_description') || said.get('error') || '' } : null
}

// What this page was opened with, gone from its address and from the browser's history.
export function takeBroughtBack() {
  const brought = broughtBack(location.search)
  if (brought) {
    history.replaceState(history.state, '', location.pathname + location.hash)
  }
  return brought
}

// Gives { told, model, id }: what to say to the person, and where they go on.
export const finishSignIn = async ({ state, code }) => JSON.parse(await api.call('mail.mailbox', [], 'finish_sign_in', [state, code]))

// Where an answer of the server sends the person, when it does: only to a page that is encrypted.
export function pageIn(answer) {
  if (typeof answer !== 'string' || !answer.startsWith('{')) {
    return ''
  }
  const told = JSON.parse(answer)
  return told.type === 'ir.actions.act_url' && String(told.url).startsWith('https://') ? told.url : ''
}
