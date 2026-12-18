// Unit tests of the closed rich-text adapter: Tiptap's names and marks become the server's
// document (and back), unknown nodes, marks and attributes are refused, unsafe addresses are
// refused, the structural limits hold, and validation is pure (no DOM is needed).
import assert from 'node:assert/strict'
import { test } from 'node:test'

const { RichTextError, countRichNodes, emptyRichDoc, fromRichDoc, isSafeHttpUrl, richDocProblems, richDocSummary, toRichDoc } = await import('../src/studio/richtext.js')
const { getSchema } = await import('@tiptap/core')
const { richTextExtensions } = await import('../src/studio/editorSchema.js')

const href = 'https://example.com/a?b=1#c'
const text = (words, marks) => (marks ? { type: 'text', text: words, marks } : { type: 'text', text: words })
const paragraph = (...inline) => (inline.length ? { type: 'paragraph', content: inline } : { type: 'paragraph' })
const heading = (level, ...inline) => ({ type: 'heading', attrs: { level }, content: inline })
const listItem = (...paragraphs) => ({ type: 'list_item', content: paragraphs })
const doc = (...content) => ({ type: 'doc', content })

// A stored document that uses every allowed node, mark and attribute, already in canonical order.
const stored = doc(
  heading(3, text('Hello')),
  paragraph(
    text('A '),
    text('bold', [{ type: 'strong' }]),
    text(' and ', [{ type: 'strong' }, { type: 'em' }]),
    text('link', [{ type: 'link', attrs: { href } }]),
    { type: 'hard_break' },
    text('next\tline\nnext'),
  ),
  {
    type: 'bullet_list',
    content: [listItem(paragraph(text('one'))), listItem(paragraph(), paragraph(text('two')))],
  },
  { type: 'ordered_list', attrs: { start: 3 }, content: [listItem(paragraph(text('three')))] },
  { type: 'blockquote', content: [paragraph(text('quoted')), heading(4, text('inside'))] },
)

test('rich text: a stored document becomes Tiptap JSON and round-trips canonically', () => {
  assert.deepEqual(richDocProblems(stored), [])
  const editor = fromRichDoc(stored)
  assert.equal(editor.content[2].type, 'bulletList')
  assert.equal(editor.content[2].content[0].type, 'listItem')
  assert.equal(editor.content[3].type, 'orderedList')
  assert.deepEqual(editor.content[3].attrs, { start: 3 })
  assert.equal(editor.content[1].content[4].type, 'hardBreak')
  assert.deepEqual(editor.content[1].content[1].marks, [{ type: 'bold' }])
  assert.deepEqual(editor.content[1].content[2].marks, [{ type: 'bold' }, { type: 'italic' }])
  assert.deepEqual(editor.content[1].content[3].marks, [{ type: 'link', attrs: { href } }])
  assert.deepEqual(toRichDoc(editor), stored)
  assert.deepEqual(toRichDoc(fromRichDoc(stored)), stored)
})

test('rich text: editor-only spellings are canonicalised, never kept', () => {
  const editor = doc(
    paragraph(),
    { type: 'heading', attrs: { level: 2 } },
    { type: 'orderedList', attrs: { start: 1 }, content: [{ type: 'listItem', content: [{ type: 'paragraph' }] }] },
    paragraph(text('x', [{ type: 'italic' }, { type: 'bold' }])),
  )
  const storedAgain = toRichDoc(editor)
  assert.deepEqual(storedAgain, doc({ type: 'paragraph' }, { type: 'heading', attrs: { level: 2 } }, { type: 'ordered_list', content: [listItem({ type: 'paragraph' })] }, paragraph(text('x', [{ type: 'strong' }, { type: 'em' }]))))
  assert.equal('attrs' in storedAgain.content[2], false)
  assert.deepEqual(toRichDoc({ type: 'doc', content: [{ type: 'bulletList', content: [{ type: 'listItem', content: [{ type: 'paragraph' }] }] }] }).content[0].type, 'bullet_list')
})

test('rich text: an empty document and an empty paragraph are valid and leave out empty content', () => {
  assert.deepEqual(emptyRichDoc(), { type: 'doc' })
  assert.ok(emptyRichDoc() !== emptyRichDoc())
  assert.deepEqual(richDocProblems({ type: 'doc' }), [])
  assert.deepEqual(toRichDoc({ type: 'doc', content: [] }), { type: 'doc' })
  assert.deepEqual(toRichDoc({ type: 'doc', content: [{ type: 'paragraph', content: [] }] }), { type: 'doc', content: [{ type: 'paragraph' }] })
})

test('rich text: unknown node types are refused in either vocabulary', () => {
  assert.throws(() => toRichDoc(doc({ type: 'table', content: [] })), RichTextError)
  assert.throws(() => toRichDoc(doc({ type: 'codeBlock', content: [{ type: 'text', text: 'x' }] })), RichTextError)
  assert.throws(() => toRichDoc({ type: 'paragraph' }), RichTextError)
  assert.throws(() => toRichDoc(doc(text('loose'))), RichTextError)
  assert.notDeepEqual(richDocProblems(doc({ type: 'bulletList', content: [] })), [])
  assert.notDeepEqual(richDocProblems(doc(paragraph(text('x', [{ type: 'strike' }])))), [])
  assert.notDeepEqual(richDocProblems(doc(listItem(paragraph()))), [])
  assert.notDeepEqual(richDocProblems(doc(paragraph({ type: 'unordered_list', content: [] }))), [])
  assert.throws(() => fromRichDoc(doc({ type: 'table' })), RichTextError)
})

test('rich text: unknown marks, duplicate marks and unknown attributes are refused', () => {
  const marked = (marks) => doc(paragraph(text('x', marks)))
  for (const mark of [{ type: 'strike' }, { type: 'underline' }, { type: 'code' }, { type: 'bold', attrs: { color: 'red' } }, { type: 'italic', attrs: {} }]) {
    assert.throws(() => toRichDoc(marked([mark])), RichTextError, JSON.stringify(mark))
  }
  assert.throws(() => toRichDoc(marked([{ type: 'bold' }, { type: 'bold' }])), RichTextError)
  assert.throws(() => toRichDoc(marked([{ type: 'link', attrs: { href, target: '_blank' } }])), RichTextError)
  assert.throws(() => toRichDoc(marked([{ type: 'link', attrs: { target: '_blank' } }])), RichTextError)
  assert.throws(() => toRichDoc(marked([{ type: 'link' }])), RichTextError)
  assert.notDeepEqual(richDocProblems(doc(heading(2, text('x', [{ type: 'strong' }, { type: 'strong' }])))), [])
  assert.notDeepEqual(richDocProblems(doc({ type: 'heading', attrs: { level: 2, textAlign: 'center' } })), [])
  assert.notDeepEqual(richDocProblems(doc({ type: 'paragraph', attrs: { textAlign: 'center' } })), [])
  assert.notDeepEqual(richDocProblems(doc({ type: 'paragraph', extra: true })), [])
  assert.notDeepEqual(richDocProblems(doc({ type: 'ordered_list', attrs: { start: 2, type: 'a' }, content: [listItem(paragraph())] })), [])
  assert.notDeepEqual(richDocProblems(doc(paragraph({ type: 'text', text: 'x', attrs: {} }))), [])
  assert.throws(() => toRichDoc(doc(paragraph(text('x', [{ type: 'bold', attrs: { level: 1 } }])))), RichTextError)
})

test('rich text: only http and https addresses without hidden characters are safe', () => {
  for (const good of ['https://example.com', 'http://example.com/path?q=1#frag', 'https://example.com:8443/a%20b', 'http://[::1]:8080/x', 'HTTPS://example.com/x']) {
    assert.equal(isSafeHttpUrl(good), true, good)
  }
  const bad = [
    'javascript:alert(1)',
    'data:text/html,hi',
    'ftp://example.com/file',
    'file:///etc/passwd',
    'https://example.com/a b',
    ' https://example.com',
    'https://example.com/\n',
    'https://example.com/\t',
    'https://example.com\\evil',
    'https://example.com/<x>',
    'https://example.com/"x"',
    "https://example.com/a'b",
    'https://example.com/`x`',
    'https://example.com/%zz',
    'https://example.com/%',
    'https://',
    '//example.com',
    'https://exa mple.com',
    'https://example.com/é',
    'https://example.com./x',
    'https://user@example.com/x',
    'https://example.com:0/x',
    'https://example.com:70000/x',
    'https://example.com:abc/x',
    'https://example.com/{x}',
    'https://-bad.example/x',
    'https://bad-.example/x',
    'https://example..com/x',
    '',
    null,
    42,
    `https://example.com/${'a'.repeat(2050)}`,
  ]
  for (const address of bad) {
    assert.equal(isSafeHttpUrl(address), false, String(address))
  }
  const linked = (url) => doc(paragraph(text('x', [{ type: 'link', attrs: { href: url } }])))
  assert.deepEqual(richDocProblems(linked(href)), [])
  for (const address of ['javascript:alert(1)', 'data:text/html,hi', 'ftp://example.com', 'https://example.com/a b', 'https://example.com/\n', 'https://example.com/%zz']) {
    assert.throws(() => toRichDoc(linked(address)), RichTextError, address)
  }
})

test('rich text: node structure and counts follow the closed schema', () => {
  const rich = { type: 'doc', content: [paragraph(text('x'))] }
  // heading levels
  for (const level of [1, 5, 0, '2', 2.5]) {
    assert.notDeepEqual(richDocProblems(doc({ type: 'heading', attrs: { level } })), [], `heading ${level}`)
  }
  assert.throws(() => toRichDoc(doc({ type: 'heading', content: [] })), RichTextError)
  // lists: at least one item, list items hold 1..10 paragraphs only
  assert.notDeepEqual(richDocProblems(doc({ type: 'bullet_list', content: [] })), [])
  assert.notDeepEqual(richDocProblems(doc({ type: 'ordered_list', content: [listItem()] })), [])
  assert.notDeepEqual(richDocProblems(doc({ type: 'bullet_list', content: [listItem(heading(2))] })), [])
  const eleven = Array.from({ length: 11 }, () => paragraph())
  const ten = eleven.slice(0, 10)
  assert.deepEqual(richDocProblems(doc({ type: 'bullet_list', content: [listItem(...ten)] })), [])
  assert.notDeepEqual(richDocProblems(doc({ type: 'bullet_list', content: [listItem(...eleven)] })), [])
  // a list holds at most 100 items
  const items = (count) => Array.from({ length: count }, () => listItem(paragraph()))
  assert.deepEqual(richDocProblems(doc({ type: 'bullet_list', content: items(100) })), [])
  assert.notDeepEqual(richDocProblems(doc({ type: 'bullet_list', content: items(101) })), [])
  assert.deepEqual(richDocProblems(doc({ type: 'ordered_list', content: items(100) })), [])
  assert.notDeepEqual(richDocProblems(doc({ type: 'ordered_list', content: items(101) })), [])
  // ordered list start 1..1000
  for (const start of [0, 1001, -1, 2.5, '1']) {
    assert.notDeepEqual(richDocProblems(doc({ type: 'ordered_list', attrs: { start }, content: [listItem(paragraph())] })), [], `start ${start}`)
  }
  assert.deepEqual(richDocProblems(doc({ type: 'ordered_list', attrs: { start: 1000 }, content: [listItem(paragraph())] })), [])
  // blockquotes: 1..50 paragraphs or headings, nothing else
  assert.notDeepEqual(richDocProblems(doc({ type: 'blockquote', content: [] })), [])
  assert.notDeepEqual(richDocProblems(doc({ type: 'blockquote', content: [paragraph({ type: 'bullet_list', content: [listItem(paragraph())] })] })), [])
  const fiftyOne = Array.from({ length: 51 }, () => paragraph())
  assert.deepEqual(richDocProblems(doc({ type: 'blockquote', content: fiftyOne.slice(0, 50) })), [])
  assert.notDeepEqual(richDocProblems(doc({ type: 'blockquote', content: fiftyOne })), [])
  // inline nodes only in paragraphs and headings
  assert.notDeepEqual(richDocProblems(doc(paragraph(paragraph()))), [])
  assert.deepEqual(richDocProblems(doc(paragraph(), paragraph(text('ok')))), [])
  // a paragraph or heading holds at most 1000 inline nodes
  const inline = (count) => Array.from({ length: count }, () => ({ type: 'hard_break' }))
  assert.deepEqual(richDocProblems(doc({ type: 'paragraph', content: inline(1000) })), [])
  assert.notDeepEqual(richDocProblems(doc({ type: 'paragraph', content: inline(1001) })), [])
  // text lengths and control characters, with newlines and tabs allowed
  assert.notDeepEqual(richDocProblems(doc(paragraph({ type: 'text', text: '' }))), [])
  assert.deepEqual(richDocProblems(doc(paragraph({ type: 'text', text: 'a\tb\nc' }))), [])
  assert.notDeepEqual(richDocProblems(doc(paragraph({ type: 'text', text: 'a\u0007b' }))), [])
  assert.notDeepEqual(richDocProblems(doc(paragraph({ type: 'text', text: 'a\rb' }))), [])
  assert.notDeepEqual(richDocProblems(doc(paragraph({ type: 'text', text: 'a\u007fb' }))), [])
  assert.deepEqual(richDocProblems(doc(paragraph({ type: 'text', text: 'a'.repeat(16384) }))), [])
  assert.notDeepEqual(richDocProblems(doc(paragraph({ type: 'text', text: 'a'.repeat(16385) }))), [])
  // a hard break carries no marks or other fields
  assert.notDeepEqual(richDocProblems(doc(paragraph({ type: 'hard_break', marks: [{ type: 'strong' }] }))), [])
  assert.notDeepEqual(richDocProblems(doc(paragraph({ type: 'hard_break', text: 'x' }))), [])
  assert.throws(() => toRichDoc(doc(paragraph({ type: 'hardBreak', marks: [{ type: 'bold' }] }))), RichTextError)
  // node count: 2000 nodes pass, 2001 are refused; each paragraph holds at most 1000 inline nodes
  const many = (total) => {
    let left = total - 1
    const content = []
    while (left > 0) {
      const size = Math.min(left, 1001)
      content.push({ type: 'paragraph', content: Array.from({ length: size - 1 }, () => ({ type: 'hard_break' })) })
      left -= size
    }
    return { type: 'doc', content }
  }
  const allowed = many(2000)
  assert.equal(countRichNodes(allowed), 2000)
  assert.deepEqual(richDocProblems(allowed), [])
  assert.equal(countRichNodes(many(2001)), 2001)
  assert.notDeepEqual(richDocProblems(many(2001)), [])
  // countRichNodes walks every node
  assert.equal(countRichNodes(stored), 27)
  assert.equal(countRichNodes({ type: 'doc' }), 1)
  assert.equal(countRichNodes(null), 0)
})

test('rich text: the summary is plain words and is shortened to the given length', () => {
  assert.equal(richDocSummary(stored), 'Hello\nA bold and link\nnext line\nnext\none\ntwo\nthree\nquoted\ninside')
  assert.equal(richDocSummary({ type: 'doc' }, 20), '')
  const long = doc(paragraph(text('word '.repeat(100))))
  assert.ok(richDocSummary(long, 30).length <= 30)
  assert.ok(richDocSummary(long, 30).endsWith('…'))
  assert.equal(richDocSummary(null), '')
})

test('rich text: a stored document with a camelCase node is refused as stored input', () => {
  const wrong = { type: 'doc', content: [{ type: 'bulletList', content: [{ type: 'listItem', content: [{ type: 'paragraph' }] }] }] }
  assert.notDeepEqual(richDocProblems(wrong), [])
  assert.throws(() => fromRichDoc(wrong), RichTextError)
})

test('rich text: the Tiptap schema holds only the closed nodes, marks and attributes the server accepts', () => {
  const schema = getSchema(richTextExtensions)
  assert.deepEqual(Object.keys(schema.nodes).sort(), ['blockquote', 'bulletList', 'doc', 'hardBreak', 'heading', 'listItem', 'orderedList', 'paragraph', 'text'])
  assert.deepEqual(Object.keys(schema.marks).sort(), ['bold', 'italic', 'link'])
  // nodes the server does not allow are gone: no code, code block, rule, strike or underline
  for (const absent of ['code', 'codeBlock', 'horizontalRule', 'image', 'table', 'taskList']) {
    assert.equal(schema.nodes[absent], undefined, absent)
  }
  // and the nodes it does allow are narrowed to exactly its content and attributes
  assert.equal(schema.nodes.heading.spec.attrs && Object.keys(schema.nodes.heading.spec.attrs).join(','), 'level')
  assert.equal(schema.nodes.orderedList.spec.attrs && Object.keys(schema.nodes.orderedList.spec.attrs).join(','), 'start')
  assert.equal(schema.nodes.listItem.spec.content, 'paragraph+')
  assert.equal(schema.nodes.blockquote.spec.content, 'paragraph heading+')
  assert.equal(schema.nodes.hardBreak.spec.marks, '')
  assert.equal(schema.marks.link.spec.attrs && Object.keys(schema.marks.link.spec.attrs).join(','), 'href')
  assert.equal(schema.marks.bold.spec.attrs, undefined)
  assert.equal(schema.marks.italic.spec.attrs, undefined)
})
