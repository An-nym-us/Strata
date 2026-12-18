// What changes to a record have in common, whether they are typed in its form or in its row of a
// list: which values changed, which are still missing, and what the model sets in answer.
import { api } from '../server/api.js'
import { idsOf, isMany, sameValue, toServer } from '../shared/format.js'
import { holds } from '../views/pyexpr.js'

// A field's value as the server takes it.
export const asSent = (value, field) => (isMany(field) ? idsOf(value) : toServer(value, field))

// The fields of `names` that were changed, as the server takes them. The lines of a one2many are saved by themselves.
export function changedValues(values, original, fields, names) {
  const changed = names.filter((name) => !fields[name].readonly && fields[name].type !== 'one2many' && !sameValue(values[name], original[name], fields[name]))
  return Object.fromEntries(changed.map((name) => [name, asSent(values[name], fields[name])]))
}

// The fields shown by a view's tree with these values: name -> the attributes of each <field> that is
// not hidden, without looking inside a field's own lines (they belong to another model).
function shownFields(arch, values) {
  const shown = new Map()
  const stack = [arch]
  while (stack.length) {
    const node = stack.pop()
    if (!node || !node.tag) {
      continue
    }
    const attrs = node.attrs || {}
    if (holds(attrs.invisible, values) || holds(attrs.column_invisible, values)) {
      continue
    }
    if (node.tag === 'field') {
      if (attrs.name) {
        shown.set(attrs.name, [...(shown.get(attrs.name) || []), attrs])
      }
      continue
    }
    for (let at = (node.children || []).length - 1; at >= 0; at -= 1) {
      stack.push(node.children[at])
    }
  }
  return shown
}

// The fields that must have a value and have none: those the model says are required and those the
// view marks required (`required="..."`), while they show and can be typed in. `arch`: its tree, or
// nothing to hold to the model's own required fields alone.
export function missingFields(values, fields, names, arch) {
  const shown = arch ? shownFields(arch, values) : null
  return names.filter((name) => {
    const field = fields[name]
    if (field.readonly || field.type === 'boolean' || isMany(field)) {
      return false
    }
    let required = field.required
    if (shown) {
      const occurrences = shown.get(name)
      if (!occurrences) {
        return false
      }
      const editable = occurrences.filter((attrs) => !holds(attrs.readonly, values))
      if (!editable.length) {
        return false
      }
      required = required || editable.some((attrs) => holds(attrs.required, values))
    }
    if (!required) {
      return false
    }
    const value = values[name]
    return value === null || value === undefined || value === ''
  })
}

// What an action gives its new records: {'default_kind': 'company'} in its context, as in Odoo.
export const defaultsOf = (action) => Object.fromEntries(Object.entries((action && action.context) || {}).filter(([key]) => key.startsWith('default_')))

// The values a new record starts with: the model's own, then `given` ({ default_kind: 'company' }); a field without one is empty.
export async function startingValues(model, fields, names, given) {
  const own = (await api.model(model, 'default_get', { context: given })).values || {}
  const values = {}
  for (const name of names) {
    values[name] = own[name] === undefined ? (isMany(fields[name]) ? [] : null) : own[name]
  }
  const chosen = Object.entries(given).map(([key, value]) => [key.slice(8), value])
  return { own: values, values: { ...values, ...Object.fromEntries(chosen.filter(([name]) => Object.hasOwn(fields, name))) } }
}

// The model's own reactions to a change of the field `name` (its onchange methods): the values it sets
// and the warning it gave, if any. `id` is 0 for a record not saved yet. What was typed (or set by a later reaction) while the
// answer was on its way stays: `values` is looked at again when it comes.
export async function reactions(model, id, values, fields, names, name) {
  if (!fields[name] || isMany(fields[name])) {
    return { values: {}, warning: null }
  }
  const before = { ...values }
  const sent = names.filter((key) => !fields[key].readonly && !isMany(fields[key])).map((key) => [key, toServer(values[key], fields[key])])
  try {
    const got = await api.model(model, 'onchange', { ...(id ? { id } : {}), values: Object.fromEntries(sent), field: name })
    const set = Object.entries(got.value || {}).filter(([key]) => names.includes(key) && !isMany(fields[key]) && sameValue(values[key], before[key], fields[key]))
    return { values: Object.fromEntries(set), warning: got.warning || null }
  } catch {
    return { values: {}, warning: null } // a model that cannot react yet (a value still missing) says so when saving
  }
}
