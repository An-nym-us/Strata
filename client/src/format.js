// How a field's value reads in a list or a read-only form, and what a form
// sends back when it saves.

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

export function formatValue(value, field) {
  if (value === null || value === undefined || value === false) {
    return field && field.type === 'boolean' ? 'No' : ''
  }
  switch (field ? field.type : '') {
    case 'boolean':
      return value ? 'Yes' : 'No'
    case 'float':
    case 'monetary': {
      const digits = digitsOf(field)
      return Number(value).toLocaleString(undefined, { minimumFractionDigits: digits, maximumFractionDigits: digits })
    }
    case 'integer':
      return Number(value).toLocaleString()
    case 'selection': {
      const choice = (field.selection || []).find((item) => item.value === value)
      return choice ? choice.label : String(value)
    }
    case 'many2one':
      return typeof value === 'object' ? value.name || `#${value.id}` : `#${value}`
    case 'one2many':
    case 'many2many':
      return Array.isArray(value) ? `${value.length} record${value.length === 1 ? '' : 's'}` : ''
    case 'datetime':
      return String(value).slice(0, 16)
    default:
      return String(value)
  }
}

// A value as the server takes it when writing.
export function toServer(value, field) {
  if (field.type === 'many2one') {
    return value && typeof value === 'object' ? value.id : value || null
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
  if (isMany(field)) {
    const ids = (value) => (Array.isArray(value) ? value : [])
    return ids(left).length === ids(right).length && ids(left).every((id, index) => id === ids(right)[index])
  }
  if (field.type === 'json') {
    return JSON.stringify(left ?? null) === JSON.stringify(right ?? null) // a document, compared by what it says
  }
  const empty = (value) => (value === undefined || value === '' || value === false ? null : value)
  return empty(left) === empty(right)
}
