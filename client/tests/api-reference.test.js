// Unit tests of the developer API reference: ready requests worked out from a described model, the curl and
// JavaScript text to copy, and that the screen uses text interpolation, colours.css tokens and no server calls.
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { join } from 'node:path'
import { test } from 'node:test'

const { asCurl, asFetch, requestsOf } = await import('../src/developer/api-reference.js')

// A description with just the parts a test gives; the server adds more in real answers.
function describedWith(fields = [], methods = []) {
  return { model: 'sale.order', description: 'Sales order', order: 'id', abstract: false, transient: false, fields, methods }
}

// The one request whose path ends with the given action.
function requestEnding(requests, ending) {
  const found = requests.find((request) => request.path.endsWith(ending))
  assert.ok(found, `a request for ${ending} is there`)
  return found
}

// What a single-quoted shell word means, as a shell reads it: '...' segments and \' escapes concatenated.
function shellWordValue(text) {
  let value = ''
  let at = 0
  while (at < text.length) {
    if (text[at] === "'") {
      const close = text.indexOf("'", at + 1)
      assert.notEqual(close, -1, 'every shell quote is closed')
      value += text.slice(at + 1, close)
      at = close + 1
    } else if (text[at] === '\\') {
      value += text[at + 1]
      at += 2
    } else {
      value += text[at]
      at += 1
    }
  }
  return value
}

test('requests come in order for search, count, read, create, write, unlink and each described method', () => {
  const fields = [
    { name: 'name', type: 'char', label: 'Name', required: true, readonly: false, sortable: true, searchable: true },
    { name: 'note', type: 'text', label: 'Note', required: false, readonly: false, sortable: false, searchable: true },
  ]
  const methods = [
    { name: 'action_confirm', args: [], returns: 'nothing', remote: true },
    { name: 'add_note', args: ['text'], returns: 'nothing', remote: true },
  ]
  const requests = requestsOf('sale.order', describedWith(fields, methods))
  assert.deepEqual(
    requests.map((request) => request.path),
    [
      '/api/models/sale.order/search',
      '/api/models/sale.order/count',
      '/api/models/sale.order/read',
      '/api/models/sale.order/create',
      '/api/models/sale.order/write',
      '/api/models/sale.order/unlink',
      '/api/models/sale.order/call/action_confirm',
      '/api/models/sale.order/call/add_note',
    ],
  )
  assert.deepEqual(requests.map((request) => request.title), [
    'Search records',
    'Count records',
    'Read records',
    'Create a record',
    'Write records',
    'Unlink records',
    'Call action_confirm',
    'Call add_note',
  ])
  assert.deepEqual(requests.map((request) => request.method), Array(8).fill('POST'))
  for (const request of requests) {
    assert.deepEqual(Object.keys(request), ['title', 'method', 'path', 'body', 'says'])
    assert.equal(typeof request.says, 'string')
    assert.ok(request.says.length > 0)
    assert.equal(typeof request.body, 'object')
    assert.notEqual(request.body, null)
  }
  assert.deepEqual(requestEnding(requests, '/call/add_note').body, { ids: [1], args: ['Example text'] })
})

test('only methods the description lets callers reach get call requests', () => {
  const methods = [
    { name: 'action_public', args: [], returns: 'nothing', remote: true },
    { name: 'action_default', args: [], returns: 'nothing' },
    { name: '_action_private', args: [], returns: 'nothing', remote: true },
    { name: 'action_internal', args: ['records'], returns: 'nothing', remote: false },
  ]
  const requests = requestsOf('t.record', describedWith([], methods))
  assert.deepEqual(
    requests.map((request) => request.path).filter((path) => path.includes('/call/')),
    ['/api/models/t.record/call/action_public', '/api/models/t.record/call/action_default'],
  )
})

test('a required field is in create, readonly and computed fields never appear in a body, and examples stop at three', () => {
  const fields = [
    { name: 'total', type: 'float', readonly: true, computed: true, required: false },
    { name: 'created_on', type: 'datetime', readonly: true, required: false },
    { name: 'first', type: 'char', required: false, searchable: true, sortable: true },
    { name: 'second', type: 'text', required: false },
    { name: 'third', type: 'integer', required: false },
    { name: 'name', type: 'char', required: true, readonly: false },
    { name: 'fourth', type: 'char', required: false },
    { name: 'subtotal', type: 'monetary', computed: true, required: false },
  ]
  const requests = requestsOf('sale.order', describedWith(fields))
  const create = requestEnding(requests, '/create')
  const write = requestEnding(requests, '/write')
  assert.deepEqual(create.body, { values: { first: 'Example', second: 'Example text', name: 'Example' } })
  assert.deepEqual(write.body, { ids: [1], values: create.body.values })
  assert.equal(Object.hasOwn(create.body.values, 'name'), true)
  assert.equal(Object.hasOwn(create.body.values, 'third'), false)
  assert.equal(Object.hasOwn(create.body.values, 'fourth'), false)
  assert.deepEqual(requestEnding(requests, '/read').body.fields, ['first', 'second', 'third'])
  assert.equal(requestEnding(requests, '/search').body.order, 'first desc')
  assert.deepEqual(requestEnding(requests, '/search').body.domain, [['first', '=', 'Example']])
  for (const absent of ['total', 'created_on', 'subtotal']) {
    for (const request of requests) {
      assert.equal(JSON.stringify(request.body).includes(`"${absent}"`), false, `${absent} is never written or named`)
    }
  }
  const many = describedWith([
    { name: 'one', type: 'integer', required: true },
    { name: 'two', type: 'integer', required: true },
    { name: 'three', type: 'integer', required: true },
    { name: 'four', type: 'integer', required: true },
    { name: 'later', type: 'integer', required: false },
  ])
  assert.deepEqual(requestEnding(requestsOf('t.four', many), '/create').body.values, { one: 1, two: 1, three: 1, four: 1 })
})

test('every field type ServerDescribe can name gets one example value of the right JSON kind', () => {
  const examples = {
    boolean: true,
    integer: 1,
    float: 1.5,
    char: 'Example',
    text: 'Example text',
    selection: 'draft',
    many2one: 1,
    one2many: [1],
    many2many: [1],
    date: '2026-01-01',
    datetime: '2026-01-01 09:00:00',
    monetary: 1.5,
    html: '<p>Example text</p>',
    binary: 'SGVsbG8=',
    json: {},
    reference: 'res.partner,1',
  }
  const described = (field) => describedWith([field])
  for (const [type, expected] of Object.entries(examples)) {
    const field = { name: 'sample', type, required: true }
    if (type === 'selection') {
      field.selection = [
        { value: 'draft', label: 'Draft' },
        { value: 'done', label: 'Done' },
      ]
    }
    if (type === 'reference') {
      field.selection = [{ value: 'res.partner', label: 'Partner' }]
    }
    const created = requestEnding(requestsOf('t.sample', described(field)), '/create')
    assert.deepEqual(created.body.values, { sample: expected }, `${type} has an example of the right kind`)
  }
  const serverTypes = readFileSync(join(import.meta.dirname, '..', '..', 'src', 'models', 'FieldValues.cpp'), 'utf8')
  const named = [...serverTypes.matchAll(/case ST_F_\w+:\s*return "([^"]+)";/g)].map((found) => found[1])
  assert.deepEqual([...new Set(named)].sort(), Object.keys(examples).sort(), 'the test covers every name TypeName returns')
  const choices = (selection) => requestEnding(requestsOf('t.sample', described({ name: 'sample', type: 'selection', selection })), '/create')
  assert.deepEqual(choices(undefined).body.values, { sample: 'Example' })
  assert.deepEqual(choices([{ value: 'only', label: 'Only' }]).body.values, { sample: 'only' })
  const links = (selection) => requestEnding(requestsOf('t.sample', described({ name: 'sample', type: 'reference', selection })), '/create')
  assert.deepEqual(links([{ value: 'res.partner', label: 'Partner' }]).body.values, { sample: 'res.partner,1' })
  assert.deepEqual(links([]).body.values, { sample: 'res.partner,1' })
  const unknown = requestEnding(requestsOf('t.sample', described({ name: 'sample', type: 'future_type' })), '/create')
  assert.deepEqual(unknown.body.values, { sample: null })
})

test('a model with no fields and no methods still has the six plain requests', () => {
  const requests = requestsOf('empty.model', { model: 'empty.model', fields: [], methods: [] })
  assert.equal(requests.length, 6)
  assert.deepEqual(requestEnding(requests, '/search').body, { domain: [], order: '', offset: 0, limit: 100, fields: [] })
  assert.deepEqual(requestEnding(requests, '/count').body, { domain: [] })
  assert.deepEqual(requestEnding(requests, '/read').body, { ids: [1], fields: [] })
  assert.deepEqual(requestEnding(requests, '/create').body, { values: {} })
  assert.deepEqual(requestEnding(requests, '/write').body, { ids: [1], values: {} })
  assert.deepEqual(requestEnding(requests, '/unlink').body, { ids: [1] })
  assert.deepEqual(requestsOf('empty.model', { model: 'empty.model' }), requests)
  assert.equal(requestsOf('empty.model', null).length, 6)
})

test('no field is invented that the description did not give', () => {
  const requests = requestsOf('t.thing', describedWith([{ name: 'code', type: 'char', searchable: true, sortable: true }]))
  assert.deepEqual(requestEnding(requests, '/search').body, {
    domain: [['code', '=', 'Example']],
    order: 'code desc',
    offset: 0,
    limit: 100,
    fields: ['code'],
  })
  assert.deepEqual(requestEnding(requests, '/count').body, { domain: [['code', '=', 'Example']] })
  assert.deepEqual(requestEnding(requests, '/read').body, { ids: [1], fields: ['code'] })
  assert.deepEqual(requestEnding(requests, '/create').body, { values: { code: 'Example' } })
  assert.deepEqual(requestEnding(requests, '/write').body, { ids: [1], values: { code: 'Example' } })
  assert.deepEqual(requestEnding(requests, '/unlink').body, { ids: [1] })
  const onlyWritable = requestsOf('t.thing', describedWith([{ name: 'total', type: 'float', readonly: true, computed: true }]))
  assert.deepEqual(requestEnding(onlyWritable, '/create').body, { values: {} })
  assert.deepEqual(requestEnding(onlyWritable, '/read').body.fields, [])
})

test('method arguments take one example value of every kind ServerDescribe can name', () => {
  const kinds = ['nothing', 'boolean', 'integer', 'float', 'text', 'value', 'values', 'records', 'conditions', 'unknown']
  const methods = [{ name: 'action_many', args: kinds, returns: 'value', remote: true }]
  const call = requestEnding(requestsOf('t.record', describedWith([], methods)), '/call/action_many')
  assert.deepEqual(call.body, {
    ids: [1],
    args: [null, true, 1, 1.5, 'Example text', 'Example value', {}, [1], [], null],
  })
  const noArgs = requestEnding(requestsOf('t.record', describedWith([], [{ name: 'action_one', returns: 'nothing', remote: true }])), '/call/action_one')
  assert.deepEqual(noArgs.body, { ids: [1], args: [] })
})

test('a curl command keeps an apostrophe and a newline in a value safe and names only the placeholder key', () => {
  const value = "it's on two lines\nsecond line"
  const fields = [{ name: 'note', type: 'selection', required: true, selection: [{ value, label: 'Two lines' }] }]
  const create = requestEnding(requestsOf('t.note', describedWith(fields)), '/create')
  assert.deepEqual(create.body.values, { note: value })
  const command = asCurl('http://127.0.0.1:8700/', create)
  assert.match(command, /^curl -X POST '/)
  assert.ok(command.includes("'http://127.0.0.1:8700/api/models/t.note/create'"))
  assert.ok(command.includes("-H 'Authorization: Bearer <your access key>'"))
  assert.ok(command.includes("-H 'Content-Type: application/json'"))
  assert.equal(command.includes('\n'), false, 'the JSON escapes the newline, so the command stays one line')
  assert.ok(command.includes("'\\''"), 'the apostrophe is closed and escaped for the shell')
  assert.equal(command.match(/<your access key>/g).length, 1)
  assert.doesNotMatch(command, /cookie|session_id/i)
  const json = shellWordValue(command.slice(command.lastIndexOf(' -d ') + 4))
  assert.deepEqual(JSON.parse(json), create.body)
  assert.equal(JSON.parse(json).values.note, value)
  assert.equal(asCurl('http://127.0.0.1:8700/api', create), command, 'a site already ending in /api is joined once')
  const direct = { title: 'Test', method: 'POST', path: '/api/models/x/create', body: { values: { text: "a'b\nc" } }, says: '' }
  const directCommand = asCurl('', direct)
  assert.ok(directCommand.startsWith("curl -X POST '/api/models/x/create' "))
  assert.deepEqual(JSON.parse(shellWordValue(directCommand.slice(directCommand.lastIndexOf(' -d ') + 4))), direct.body)
})

test('a JavaScript fetch snippet carries the same quoted JSON and only the placeholder key', async () => {
  const value = "it's on two lines\nsecond line"
  const fields = [{ name: 'note', type: 'selection', required: true, selection: [{ value, label: 'Two lines' }] }]
  const create = requestEnding(requestsOf('t.note', describedWith(fields)), '/create')
  const script = asFetch('http://127.0.0.1:8700/', create)
  assert.ok(script.includes("fetch('http://127.0.0.1:8700/api/models/t.note/create', {"))
  assert.ok(script.includes("method: 'POST',"))
  assert.ok(script.includes("Authorization: 'Bearer <your access key>',"))
  assert.ok(script.includes("'Content-Type': 'application/json',"))
  assert.ok(script.includes('body: JSON.stringify({'))
  assert.equal(script.match(/<your access key>/g).length, 1)
  assert.doesNotMatch(script, /cookie|session_id/i)
  let seen = null
  const pretendFetch = async (url, options) => {
    seen = { url, options }
    return { json: async () => ({ id: 7 }) }
  }
  const run = new Function('fetch', `return (async () => {\n${script}\nreturn answer\n})()`)
  const answer = await run(pretendFetch)
  assert.deepEqual(answer, { id: 7 })
  assert.deepEqual(seen, {
    url: 'http://127.0.0.1:8700/api/models/t.note/create',
    options: {
      method: 'POST',
      headers: { Authorization: 'Bearer <your access key>', 'Content-Type': 'application/json' },
      body: JSON.stringify(create.body),
    },
  })
  assert.equal(JSON.parse(seen.options.body).values.note, value)
  const plain = { title: 'Test', method: 'POST', path: '/api/models/x/read', body: { ids: [1], fields: ['name'] }, says: '' }
  const plainScript = asFetch('', plain)
  assert.ok(plainScript.includes("fetch('/api/models/x/read', {"))
  assert.ok(plainScript.includes("method: 'POST',"))
})

test('the screen draws with interpolation, folds requests, copies both forms and uses only colours.css tokens', () => {
  const folder = join(import.meta.dirname, '..', 'src', 'developer')
  const source = readFileSync(join(folder, 'ApiReference.vue'), 'utf8')
  const colours = readFileSync(join(import.meta.dirname, '..', 'src', 'styles', 'colours.css'), 'utf8')
  const tokens = new Set([...colours.matchAll(/--[\w-]+(?=\s*:)/g)].map((found) => found[0]))
  assert.doesNotMatch(source, /\bv-html\b|\binnerHTML\b/, 'values are drawn as text')
  assert.doesNotMatch(source, /\bfetch\s*\(|\bapi\.|\bstore\.|server\/api\.js/, 'the screen asks the server nothing itself')
  assert.match(source, /\{\{\s*card\.curl\s*\}\}/)
  assert.match(source, /\{\{\s*card\.script\s*\}\}/)
  assert.match(source, /\{\{\s*field\.name\s*\}\}/)
  assert.match(source, /\{\{\s*method\.name\s*\}\}/)
  assert.match(source, /<details\b/)
  assert.match(source, /<summary\b/)
  assert.match(source, /:aria-label="t\('Copy curl for \{0\}', card\.title\)"/)
  assert.match(source, /:aria-label="t\('Copy JavaScript for \{0\}', card\.title\)"/)
  assert.match(source, /navigator\.clipboard\.writeText\(text\)/)
  assert.match(source, /emits: \['choose'\]/)
  assert.match(source, /emit\('choose', model\.model\)/)
  assert.match(source, /@media \(prefers-reduced-motion: reduce\)/)
  assert.doesNotMatch(source, /not shown|hidden from|not visible/i, 'nothing is said of what was not given')
  const style = source.slice(source.indexOf('<style>'))
  const used = [...style.matchAll(/var\((--[\w-]+)\)/g)].map((found) => found[1])
  assert.ok(used.length > 0)
  assert.deepEqual(used.filter((token) => !tokens.has(token)), [], 'every CSS variable is from colours.css')
  assert.doesNotMatch(style, /#[0-9a-fA-F]{3,8}\b|\b(?:rgb|rgba|hsl|hsla)\(/, 'no colour is invented')
  const importsOf = (text) => [...text.matchAll(/^import .* from '([^']+)'$/gm)].map((found) => found[1])
  assert.deepEqual(importsOf(source), ['vue', './api-reference.js', '../shared/texts.js'])
  assert.match(source, /\bt\('/)
})
