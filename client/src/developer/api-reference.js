// The JSON requests a programmer makes against one described model, and the curl and JavaScript text to copy.
// Nothing here asks the server anything: every request is worked out from the description it is given.

// The placeholder every copied request carries instead of a key or cookie.
const ACCESS_KEY = 'Bearer <your access key>'

// The fields a description gave, ignoring entries that hold no usable name.
function describedFields(described) {
  const fields = Array.isArray(described?.fields) ? described.fields : []
  return fields.filter((field) => field && typeof field.name === 'string' && field.name !== '')
}

// The described fields a caller may write: readonly and computed fields are never given example values or names.
function writableFieldsOf(described) {
  return describedFields(described).filter((field) => !field.readonly && !field.computed)
}

// The methods a description gave that may be reached from outside: public and not marked remote false.
function callableMethodsOf(described) {
  const methods = Array.isArray(described?.methods) ? described.methods : []
  return methods.filter(
    (method) => method && typeof method.name === 'string' && method.name !== '' && !method.name.startsWith('_') && method.remote !== false,
  )
}

// One example value of the right JSON kind for a described field; selection and reference use the first choice given.
function exampleValueOf(field) {
  switch (field.type) {
    case 'boolean':
      return true
    case 'integer':
    case 'many2one':
      return 1
    case 'float':
    case 'monetary':
      return 1.5
    case 'char':
      return 'Example'
    case 'text':
      return 'Example text'
    case 'html':
      return '<p>Example text</p>'
    case 'date':
      return '2026-01-01'
    case 'datetime':
      return '2026-01-01 09:00:00'
    case 'binary':
      return 'SGVsbG8='
    case 'json':
      return {}
    case 'one2many':
    case 'many2many':
      return [1]
    case 'selection':
      return Array.isArray(field.selection) && field.selection.length ? field.selection[0].value : 'Example'
    case 'reference':
      return `${Array.isArray(field.selection) && field.selection.length ? field.selection[0].value : 'res.partner'},1`
    default:
      return null
  }
}

// The fields a create or write example fills: every required writable field, then described order up to three.
// More than three are filled only when more than three fields are required. Readonly and computed fields are never
// written, and no field is invented that the description did not give.
function exampleFieldsOf(described) {
  const fields = writableFieldsOf(described)
  const required = fields.filter((field) => field.required)
  const limit = Math.max(3, required.length)
  const chosen = new Set(required)
  for (const field of fields) {
    if (chosen.size >= limit) {
      break
    }
    chosen.add(field)
  }
  return fields.filter((field) => chosen.has(field))
}

// The example values of a create or write body, by described field name.
function exampleValuesOf(described) {
  return Object.fromEntries(exampleFieldsOf(described).map((field) => [field.name, exampleValueOf(field)]))
}

// The first three writable described field names a search or read asks for.
function fieldNamesOf(described) {
  return writableFieldsOf(described)
    .slice(0, 3)
    .map((field) => field.name)
}

// The first described field a search may filter on, skipping binary and JSON values a condition cannot compare.
function searchableFieldOf(described) {
  return writableFieldsOf(described).find((field) => field.searchable !== false && field.type !== 'binary' && field.type !== 'json') || null
}

// A domain that matches the example value of the first searchable field, or an empty domain when none was described.
function domainOf(described) {
  const field = searchableFieldOf(described)
  if (!field) {
    return []
  }
  const inList = field.type === 'one2many' || field.type === 'many2many'
  return [[field.name, inList ? 'in' : '=', exampleValueOf(field)]]
}

// The order text a search may use: the first sortable written field, highest first.
function orderOf(described) {
  const field = writableFieldsOf(described).find((one) => one.sortable !== false)
  return field ? `${field.name} desc` : ''
}

// One example value for a method argument of the kind names ServerDescribe.cpp can return.
function argumentValueOf(type) {
  switch (type) {
    case 'boolean':
      return true
    case 'integer':
      return 1
    case 'float':
      return 1.5
    case 'text':
      return 'Example text'
    case 'value':
      return 'Example value'
    case 'values':
      return {}
    case 'records':
      return [1]
    case 'conditions':
      return []
    case 'nothing':
    default:
      return null
  }
}

// One request card, with the HTTP method every model route takes and the explanation shown with it.
function requestOf(title, path, body, says) {
  return { title, method: 'POST', path, body, says }
}

// The six requests every described model has: search, count, read, create, write and unlink.
function baseRequestsOf(prefix, described) {
  const fields = fieldNamesOf(described)
  const values = exampleValuesOf(described)
  const domain = domainOf(described)
  return [
    requestOf('Search records', `${prefix}/search`, { domain, order: orderOf(described), offset: 0, limit: 100, fields }, 'Search records that meet a domain; the answer holds ids, more and records.'),
    requestOf('Count records', `${prefix}/count`, { domain }, 'Count the records that meet a domain; the answer holds count.'),
    requestOf('Read records', `${prefix}/read`, { ids: [1], fields }, 'Read records by id; the answer holds records.'),
    requestOf('Create a record', `${prefix}/create`, { values }, 'Create one record from values; the answer holds its id.'),
    requestOf('Write records', `${prefix}/write`, { ids: [1], values }, 'Change records by id with values; the answer holds ok.'),
    requestOf('Unlink records', `${prefix}/unlink`, { ids: [1] }, 'Delete records by id; the answer holds ok.'),
  ]
}

// A call request for one method the description marks as callable from outside.
function callRequestOf(prefix, method) {
  const args = (Array.isArray(method.args) ? method.args : []).map(argumentValueOf)
  return requestOf(
    `Call ${method.name}`,
    `${prefix}/call/${method.name}`,
    { ids: [1], args },
    `Call ${method.name} with the arguments in args on the records in ids; the answer holds result.`,
  )
}

// Every ready request for a model, in order: search, count, read, create, write, unlink, then callable methods.
export function requestsOf(model, described) {
  const prefix = `/api/models/${model || described?.model || ''}`
  const calls = callableMethodsOf(described).map((method) => callRequestOf(prefix, method))
  return [...baseRequestsOf(prefix, described), ...calls]
}

// The full address of a request: `site` may be empty, an origin, a folder, or already end in /api.
function requestAddress(site, request) {
  const base = String(site ?? '').replace(/\/+$/, '')
  const path = `/${String(request.path ?? '').replace(/^\/+/, '')}`
  if (!base) {
    return path
  }
  if (base.endsWith('/api') && path.startsWith('/api/')) {
    return `${base}${path.slice(4)}`
  }
  return `${base}${path}`
}

// One single-quoted shell word: an apostrophe is closed, written as \' and quoted again.
function shellQuoted(text) {
  return `'${String(text).replaceAll("'", "'\\''")}'`
}

// One single-quoted JavaScript string, with backslashes, apostrophes and line breaks escaped.
function scriptQuoted(text) {
  return `'${String(text)
    .replaceAll('\\', '\\\\')
    .replaceAll("'", "\\'")
    .replaceAll('\n', '\\n')
    .replaceAll('\r', '\\r')}'`
}

// A curl command for one request, with the URL, headers and JSON quoted for a shell and only the placeholder key.
export function asCurl(site, request) {
  const parts = [
    'curl',
    '-X',
    String(request.method),
    shellQuoted(requestAddress(site, request)),
    '-H',
    shellQuoted(`Authorization: ${ACCESS_KEY}`),
    '-H',
    shellQuoted('Content-Type: application/json'),
  ]
  if (request.body !== undefined) {
    parts.push('-d', shellQuoted(JSON.stringify(request.body)))
  }
  return parts.join(' ')
}

// A JSON value as source text indented two spaces for the line it follows.
function indentedJson(value) {
  return JSON.stringify(value, null, 2)
    .split('\n')
    .map((line, at) => (at === 0 ? line : `  ${line}`))
    .join('\n')
}

// A JavaScript fetch snippet for one request, with the JSON value written out and only the placeholder key.
export function asFetch(site, request) {
  const lines = [
    `const response = await fetch(${scriptQuoted(requestAddress(site, request))}, {`,
    `  method: ${scriptQuoted(String(request.method))},`,
    '  headers: {',
    `    Authorization: ${scriptQuoted(ACCESS_KEY)},`,
    "    'Content-Type': 'application/json',",
    '  },',
  ]
  if (request.body !== undefined) {
    lines.push(`  body: JSON.stringify(${indentedJson(request.body)}),`)
  }
  lines.push('})', 'const answer = await response.json()')
  return lines.join('\n')
}
