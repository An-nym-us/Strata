// The facts of one record for a debug table: every field the record holds, the audit ones first and the rest
// by name, with the type the screen's field descriptions give it and the value as readable JSON; links read model,id.
import { idsOf, referenceText } from '../shared/format.js'

// The fields that say which record it is and who made and changed it, told first in this order.
const FIRST = ['id', 'create_uid', 'create_date', 'write_uid', 'write_date']

// A value as JSON text; undefined is not JSON but still has to be told.
function jsonText(value) {
  return value === undefined ? 'undefined' : JSON.stringify(value)
}

// A link as "model,id": a reference names its own model, a many2one the model its description gives.
function linkText(value, field) {
  if (value === null || value === undefined || value === false) {
    return null
  }
  if (field.type === 'reference' && typeof value === 'string') {
    return value
  }
  const model = value && typeof value === 'object' ? value.model || field.model : field.model
  const id = value && typeof value === 'object' ? value.id : value
  return model && id !== null && id !== undefined ? referenceText({ model, id }) : null
}

// One value as the table tells it: a link by its model and id, a list by the ids it holds, the rest as JSON.
function factValue(value, field) {
  const type = field ? field.type : ''
  if (type === 'many2one' || type === 'reference') {
    const link = linkText(value, field)
    if (link !== null) {
      return link
    }
  }
  if (Array.isArray(value) && (type === 'one2many' || type === 'many2many')) {
    return JSON.stringify(idsOf(value))
  }
  return jsonText(value)
}

// The facts of a record: the fields it holds, the audit ones first and the rest by name; a field the screen's
// descriptions do not name is told without a type, and the others go on.
export function recordFacts(record, fields) {
  const held = record && typeof record === 'object' ? Object.keys(record) : []
  const known = fields && typeof fields === 'object' ? fields : {}
  const first = FIRST.filter((name) => held.includes(name))
  const rest = held.filter((name) => !FIRST.includes(name)).sort((left, right) => left.localeCompare(right))
  return [...first, ...rest].map((name) => {
    const field = Object.hasOwn(known, name) ? known[name] : null
    return { name, type: (field && field.type) || '', value: factValue(record[name], field) }
  })
}

// The facts whose name or value holds what was typed, in any case; nothing typed keeps them all.
export function matchingFacts(rows, typed) {
  const said = String(typed || '').trim().toLowerCase()
  if (!said) {
    return rows
  }
  return rows.filter((row) => String(row.name).toLowerCase().includes(said) || String(row.value).toLowerCase().includes(said))
}
