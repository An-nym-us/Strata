// How a field's value reads in a list or a read-only form, and what a form
// sends back when it saves.
import { formatDate, formatMoment, formatNumber } from '../server/moments.js'

export function isMany(field) {
  return field.type === 'one2many' || field.type === 'many2many'
}

export function isNumber(field) {
  return field.type === 'integer' || field.type === 'float' || field.type === 'monetary'
}

// How many decimals a number field is shown with.
export function digitsOf(field) {
  return field.type === 'integer' ? 0 : Number.isInteger(field.digits) ? field.digits : 2
}

// How exact a view wants a moment shown: precision="minute" on the field (second, minute, hour,
// day), or Odoo's options (show_seconds, show_time). To the second where the view says nothing.
export function precisionOf(attrs) {
  const said = attrs || {}
  if (['second', 'minute', 'hour', 'day'].includes(said.precision)) {
    return said.precision
  }
  const options = String(said.options || '')
  if (/['"]show_time['"]\s*:\s*(false|False|0)/.test(options)) {
    return 'day'
  }
  return /['"]show_seconds['"]\s*:\s*(false|False|0)/.test(options) ? 'minute' : 'second'
}

// `precision` is for moments alone: how exact the time is shown.
export function formatValue(value, field, precision = 'second') {
  if (value === null || value === undefined || value === false) {
    return field && field.type === 'boolean' ? 'No' : ''
  }
  switch (field ? field.type : '') {
    case 'boolean':
      return value ? 'Yes' : 'No'
    case 'float':
    case 'monetary': {
      return formatNumber(value, digitsOf(field))
    }
    case 'integer':
      return formatNumber(value, 0)
    case 'selection': {
      const choice = (field.selection || []).find((item) => item.value === value)
      return choice ? choice.label : String(value)
    }
    case 'reference':
      return value.name || `#${value.id}`
    case 'many2one':
      return typeof value === 'object' ? value.name || `#${value.id}` : `#${value}`
    case 'one2many':
    case 'many2many':
      if (field.file) {
        return (value || []).map((file) => file.name).join(', ')
      }
      return Array.isArray(value) ? `${value.length} record${value.length === 1 ? '' : 's'}` : ''
    case 'datetime':
      return formatMoment(value, precision)
    case 'date':
      return formatDate(value)
    default:
      return String(value)
  }
}

// Hours and minutes of a number of hours, and back: 8.5 is "8:30" (the widget "float_time"). What is typed may also be
// "8.5" or "8h30"; what is no time gives null.
export function hoursText(value) {
  if (typeof value !== 'number') {
    return ''
  }
  const minutes = Math.round(Math.abs(value) * 60)
  return `${value < 0 && minutes ? '-' : ''}${Math.floor(minutes / 60)}:${String(minutes % 60).padStart(2, '0')}`
}
export function hoursFrom(text) {
  const parts = /^\s*(-?)(\d+)(?:[:h]([0-5]?\d)?|[.,](\d+))?\s*$/.exec(text)
  if (!parts) {
    return null
  }
  const hours = Number(parts[4] ? `${parts[2]}.${parts[4]}` : parts[2]) + Number(parts[3] || 0) / 60
  return parts[1] ? -hours : hours
}

// The ids in a list of records, or of files, which come with their names and kinds.
export const idsOf = (value) => (Array.isArray(value) ? value.map((one) => (one && one.id) || one) : [])

// A link to a record of any kind, as the server keeps it: "res.partner,5".
export function referenceText(value) {
  return value && typeof value === 'object' ? `${value.model},${value.id}` : value || null
}

// A value as the server takes it when writing.
export function toServer(value, field) {
  if (field.type === 'many2one') {
    return value && typeof value === 'object' ? value.id : value || null
  }
  if (field.type === 'reference') {
    return referenceText(value)
  }
  if (isNumber(field)) {
    return value === '' || value === null || value === undefined ? (field.required ? 0 : null) : Number(value)
  }
  if (field.type === 'boolean') {
    return Boolean(value)
  }
  if (value === '' || value === undefined) {
    return null
  }
  return value
}

// Whether two values of a field are the same, for "has the form changed?".
export function sameValue(left, right, field) {
  if (field.type === 'many2one') {
    const id = (value) => (value && typeof value === 'object' ? value.id : value || null)
    return id(left) === id(right)
  }
  if (field.type === 'reference') {
    return referenceText(left) === referenceText(right)
  }
  if (isMany(field)) {
    const ids = idsOf
    return ids(left).length === ids(right).length && ids(left).every((id, index) => id === ids(right)[index])
  }
  if (field.type === 'json') {
    return JSON.stringify(left ?? null) === JSON.stringify(right ?? null) // a document, compared by what it says
  }
  const empty = (value) => (value === undefined || value === '' || value === false ? null : value)
  return empty(left) === empty(right)
}
