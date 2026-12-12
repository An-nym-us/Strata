// What the Settings screen takes out of its view (<app>, <block>, <setting>), and how its search
// box narrows it. No screen and no server: the screen draws what these give.
import { findAll } from './xml.js'

// The pages of a settings view, one for each <app>:
//   [{ name, label, blocks: [{ title, settings: [{ key, label, help, invisible, fields, nodes }] }] }]
// A setting is named by its text, or else by the first of its fields; one with nothing the
// model has (kept from this person) is left out, and so is a block or a page left empty.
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
        if (!names.length && !widgets.length) {
          continue
        }
        const first = names.length ? fields[names[0]] : null
        settings.push({
          key: setting.attrs.id || setting.attrs.name || names[0] || widgets[0].attrs.name,
          label: setting.attrs.string || (first ? first.label : ''),
          help: setting.attrs.help || (first && first.help) || '',
          invisible: setting.attrs.invisible,
          fields: names,
          nodes: setting.children.filter((node) => node.tag),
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
