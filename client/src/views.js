// What the screens take out of a view's XML.
import { holds } from './pyexpr.js'
import { findAll } from './xml.js'

// The fields a view shows, by name, for asking the server for just those.
// The list inside a one2many field belongs to the other model and is left out.
export function fieldNames(arch) {
  const names = []
  for (const node of findAll(arch, 'field', ['field'])) {
    if (node.attrs.name && !names.includes(node.attrs.name)) {
      names.push(node.attrs.name)
    }
  }
  return names
}

// The columns of a list: [{ name, label, field, widget, sum, node }].
export function listColumns(arch, fields) {
  const columns = []
  for (const node of arch.children) {
    if (node.tag !== 'field' || !Object.hasOwn(fields, node.attrs.name)) {
      continue
    }
    if (holds(node.attrs.column_invisible, {}) || node.attrs.invisible === '1' || node.attrs.invisible === 'True') {
      continue
    }
    const field = fields[node.attrs.name]
    columns.push({ name: field.name, label: node.attrs.string || field.label, field, widget: node.attrs.widget, sum: node.attrs.sum, node })
  }
  return columns
}

// What a list or form offers of what the user may do: a view can leave out making, changing or
// deleting (`create="0"`, `edit="0"`, `delete="0"`, as Odoo's views do) and never adds to it.
export function offered(arch, may) {
  const off = (value) => value === '0' || value === 'false' || value === 'False'
  const attrs = (arch && arch.attrs) || {}
  return { create: may.create && !off(attrs.create), write: may.write && !off(attrs.edit), unlink: may.unlink && !off(attrs.delete) }
}

function jsonAttr(node, name) {
  const text = node.attrs[`${name}-json`]
  if (!text) {
    return null
  }
  try {
    return JSON.parse(text)
  } catch {
    return null
  }
}

// What a search view offers: the fields typed text is looked for in, the
// filters, and the ways to group. A filter whose condition is not plain values
// (it names the user, or today) is left out: this client cannot work it out.
// So is one whose condition is not a list. A field is one the model has: a name
// like "constructor" is not taken from what every object has.
export function searchParts(arch, fields) {
  const parts = { textFields: [], filters: [], groups: [] }
  for (const node of findAll(arch, 'field')) {
    const field = Object.hasOwn(fields, node.attrs.name) ? fields[node.attrs.name] : null
    if (field && field.searchable && ['char', 'text', 'html'].includes(field.type)) {
      parts.textFields.push(field.name)
    }
  }
  for (const node of findAll(arch, 'filter')) {
    const label = node.attrs.string || node.attrs.name
    const context = jsonAttr(node, 'context')
    const domain = jsonAttr(node, 'domain')
    if (context && context.group_by) {
      const name = String(context.group_by).split(':')[0]
      if (Object.hasOwn(fields, name)) {
        parts.groups.push({ name: node.attrs.name, label, field: name })
      }
    } else if (Array.isArray(domain)) {
      parts.filters.push({ name: node.attrs.name, label, domain })
    }
  }
  return parts
}
