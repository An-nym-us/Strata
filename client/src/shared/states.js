// How a record's state is drawn: a small round mark, by what the choice's value says of it. The
// values are each app's own; these words are the ones Odoo's apps use in them.
const MARKS = [
  [/cancel|refus|reject/, { tone: 'danger', mark: '✕' }],
  [/done|paid|posted|^sale$/, { tone: 'success', mark: '✓' }],
  [/approv|ready/, { tone: 'ready', mark: '●' }],
  [/chang|warn/, { tone: 'warning', mark: '!' }],
  [/wait|block/, { tone: 'info', mark: '◔' }],
]

export function markOf(value) {
  const found = MARKS.find(([words]) => words.test(String(value || '')))
  return found ? found[1] : { tone: 'plain', mark: '' }
}

// The colours a view may name for a part of a bar (Odoo's: success, warning, danger, info, muted).
export const toneOf = (name) => ({ success: 'success', 'success-light': 'ready', warning: 'warning', danger: 'danger', info: 'info' })[name] || 'plain'
