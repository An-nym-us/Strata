// What the Settings screen takes out of its view (<app>, <block>, <setting>), and how its search
// box narrows it. No screen and no server: the screen draws what these give.
import { findAll } from '../views/xml.js'

// The pages of a settings view, one for each <app>:
//   [{ name, label, blocks: [{ title, settings: [{ key, label, help, invisible, fields, actions, nodes }] }] }]
// A setting is named by its text, or else by the first of its fields, or else by the first
// button that opens a screen; one with nothing the model has and no such button (kept from
// this person) is left out, and so is a block or a page left empty. A button that opens a
// screen (`type="action"`) is one of the setting's `actions`: [{ id, label }].
export function settingsPages(arch, fields) {
  const pages = []
  for (const app of (arch.children || []).filter((node) => node.tag === 'app')) {
    const blocks = []
    for (const block of app.children.filter((node) => node.tag === 'block')) {
      const settings = []
      for (const setting of block.children.filter((node) => node.tag === 'setting')) {
        const names = findAll(setting, 'field')
          .map((node) => node.attrs.name)
          .filter((name) => Object.hasOwn(fields, name))
        const widgets = findAll(setting, 'widget')
        const nodes = setting.children.filter((node) => node.tag)
        const actionNodes = nodes.filter((node) => node.tag === 'button' && node.attrs.type === 'action')
        const actions = actionNodes.filter((node) => node.attrs.name).map((node) => ({ id: node.attrs.name, label: node.attrs.string || '' }))
        if (!names.length && !widgets.length && !actions.length) {
          continue
        }
        const first = names.length ? fields[names[0]] : null
        settings.push({
          key: setting.attrs.id || setting.attrs.name || names[0] || (widgets[0] ? widgets[0].attrs.name : '') || (actions[0] ? actions[0].id : ''),
          label: setting.attrs.string || (first ? first.label : '') || (actions[0] ? actions[0].label : ''),
          help: setting.attrs.help || (first && first.help) || '',
          invisible: setting.attrs.invisible,
          fields: names,
          actions,
          nodes: nodes.filter((node) => !actionNodes.includes(node)),
        })
      }
      if (settings.length) {
        blocks.push({ title: block.attrs.title || block.attrs.string || '', settings })
      }
    }
    if (blocks.length) {
      pages.push({ name: app.attrs.name || app.attrs.string, label: app.attrs.string || app.attrs.name, blocks })
    }
  }
  return pages
}

// Where a setting's link button leads: the action's own screen, keeping the menu whose bar
// the Settings screen shows. The action opens without a menu entry of its own.
export function actionAddress(id, query = {}) {
  return { name: 'action', params: { action: String(id) }, query: query.m ? { m: query.m } : {} }
}

// The pictures apps ship, by the name of the app: { mail: 'data:image/svg+xml;base64,...' }.
export function appIconsByName(apps) {
  return Object.fromEntries((Array.isArray(apps) ? apps : []).filter((app) => app && app.name && app.icon).map((app) => [app.name, app.icon]))
}

const lower = (text) => String(text || '').toLowerCase()

// The pages with only the settings whose name, explanation or block title holds the text
// typed, whatever its case. Nothing typed: every page as it is.
export function matchingSettings(pages, typed) {
  const wanted = lower(typed).trim()
  if (!wanted) {
    return pages
  }
  const out = []
  for (const page of pages) {
    const blocks = []
    for (const block of page.blocks) {
      const whole = lower(block.title).includes(wanted)
      const settings = block.settings.filter((setting) => whole || lower(setting.label).includes(wanted) || lower(setting.help).includes(wanted))
      if (settings.length) {
        blocks.push({ ...block, settings })
      }
    }
    if (blocks.length) {
      out.push({ ...page, blocks })
    }
  }
  return out
}

// A text cut where it holds what was typed, for showing the finds marked:
//   marked('Default credit', 'cre') -> [{ text: 'Default ' }, { text: 'cre', hit: true }, { text: 'dit' }]
export function marked(text, typed) {
  const whole = String(text || '')
  const wanted = lower(typed).trim()
  if (!wanted) {
    return whole ? [{ text: whole }] : []
  }
  const parts = []
  const low = whole.toLowerCase()
  let from = 0
  for (let at = low.indexOf(wanted); at !== -1; at = low.indexOf(wanted, from)) {
    if (at > from) {
      parts.push({ text: whole.slice(from, at) })
    }
    parts.push({ text: whole.slice(at, at + wanted.length), hit: true })
    from = at + wanted.length
  }
  if (from < whole.length) {
    parts.push({ text: whole.slice(from) })
  }
  return parts
}
