// What changes to a record have in common, whether they are typed in its form or in its row of a
// list: which values changed, which are still missing, and what the model sets in answer.
import { api } from './api.js'
import { isMany, sameValue, toServer } from './format.js'

// A field's value as the server takes it.
export const asSent = (value, field) => (isMany(field) ? value || [] : toServer(value, field))

// The fields of `names` that were changed, as the server takes them. The lines of a one2many are saved by themselves.
export function changedValues(values, original, fields, names) {
  const changed = names.filter((name) => !fields[name].readonly && fields[name].type !== 'one2many' && !sameValue(values[name], original[name], fields[name]))
  return Object.fromEntries(changed.map((name) => [name, asSent(values[name], fields[name])]))
}

// The fields that must have a value and have none.
export function missingFields(values, fields, names) {
  return names.filter((name) => {
    const field = fields[name]
    const value = values[name]
    return field.required && !field.readonly && field.type !== 'boolean' && !isMany(field) && (value === null || value === undefined || value === '')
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

// The model's own reactions to a change of the field `name` (its onchange methods): the values it sets.
// `id` is 0 for a record not saved yet.
export async function reactions(model, id, values, fields, names, name) {
  if (!fields[name] || isMany(fields[name])) {
    return {}
  }
  const sent = names.filter((key) => !fields[key].readonly && !isMany(fields[key])).map((key) => [key, toServer(values[key], fields[key])])
  try {
    const got = await api.model(model, 'onchange', { ...(id ? { id } : {}), values: Object.fromEntries(sent), field: name })
    return Object.fromEntries(Object.entries(got.value || {}).filter(([key]) => names.includes(key) && !isMany(fields[key])))
  } catch {
    return {} // a model that cannot react yet (a value still missing) says so when saving
  }
}
