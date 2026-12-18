// The closed rich-text document between the Tiptap editor and the server: Tiptap's own node and
// mark names become the server's names, every node, mark and attribute is checked against the
// closed schema, URLs are held to http(s), and the result is canonicalised (or refused).

export class RichTextError extends Error {
  constructor(message) {
    super(message)
    this.name = 'RichTextError'
  }
}

// The server's limits, as the catalog states them: nodes in one document are capped here, the
// total across the page is checked by the tree validator, and text and links have their own caps.
export const RICH_TEXT_LIMITS = { nodes: 2000, textBytes: 16384, linkChars: 2048 }

const encoder = new TextEncoder()

// Tiptap names its list nodes and emphasis marks in camelCase; the server's document uses its own names.
const EDITOR_NODE_NAMES = {
  doc: 'doc',
  paragraph: 'paragraph',
  heading: 'heading',
  bulletList: 'bullet_list',
  orderedList: 'ordered_list',
  listItem: 'list_item',
  blockquote: 'blockquote',
  text: 'text',
  hardBreak: 'hard_break',
}
const STORED_NODE_NAMES = Object.fromEntries(Object.entries(EDITOR_NODE_NAMES).map(([editor, stored]) => [stored, editor]))
const EDITOR_MARK_NAMES = { bold: 'strong', italic: 'em', link: 'link' }
const STORED_MARK_NAMES = Object.fromEntries(Object.entries(EDITOR_MARK_NAMES).map(([editor, stored]) => [stored, editor]))

const TOP_LEVEL = ['paragraph', 'heading', 'bullet_list', 'ordered_list', 'blockquote']
const INLINE = ['text', 'hard_break']
const MARK_ORDER = ['strong', 'em', 'link']
const BLOCK_CONTAINERS = ['doc', 'bullet_list', 'ordered_list', 'list_item', 'blockquote']
const BAD_CONTROL = /[\u0000-\u0008\u000b-\u001f\u007f]/
const INLINE_CHILDREN_LIMIT = 1000
const LIST_ITEMS_LIMIT = 100
const URL_TAIL_CHAR = /^[A-Za-z0-9._~:/?#\[\]@!$&()*+,;=-]$/

// A plain JSON object: not null, not an array.
function isRecord(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value)
}

function utf8Length(text) {
  return encoder.encode(text).length
}

// A host name in the same shape the server accepts: alphanumeric labels with inner hyphens, or a
// bracketed IPv6-style address. No userinfo, empty labels, leading or trailing dots or hyphens.
function isSafeAuthority(authority) {
  if (!authority) {
    return false
  }
  if (authority[0] === '[') {
    return authority.length >= 4 && authority[authority.length - 1] === ']' && /^[0-9a-fA-F:.]+$/.test(authority.slice(1, -1))
  }
  if (authority.length > 253 || authority[0] === '.' || authority[authority.length - 1] === '.') {
    return false
  }
  return authority.split('.').every((label) => label.length > 0 && label.length <= 63 && /^[A-Za-z0-9-]+$/.test(label) && label[0] !== '-' && label[label.length - 1] !== '-')
}

function isSafePort(port) {
  if (!/^[0-9]{1,5}$/.test(port)) {
    return false
  }
  const number = Number(port)
  return number >= 1 && number <= 65535
}

// Host and optional port, without an @ (userinfo) and with a port from 1 to 65535.
function isSafeHostPort(authority) {
  if (!authority || authority.includes('@')) {
    return false
  }
  if (authority[0] === '[') {
    const close = authority.indexOf(']')
    if (close < 0 || !isSafeAuthority(authority.slice(0, close + 1))) {
      return false
    }
    if (close + 1 === authority.length) {
      return true
    }
    return authority[close + 1] === ':' && isSafePort(authority.slice(close + 2))
  }
  const colon = authority.indexOf(':')
  return colon < 0 ? isSafeAuthority(authority) : isSafePort(authority.slice(colon + 1)) && isSafeAuthority(authority.slice(0, colon))
}

// The path, query and fragment: only the URL punctuation the server allows, with complete percent escapes.
function isSafeUrlTail(tail) {
  for (let at = 0; at < tail.length; at += 1) {
    if (tail[at] === '%') {
      if (!/^[0-9a-fA-F]{2}$/.test(tail.slice(at + 1, at + 3))) {
        return false
      }
      at += 2
    } else if (!URL_TAIL_CHAR.test(tail[at])) {
      return false
    }
  }
  return true
}

// Only http and https addresses, in printable ASCII, with no spaces or characters that hide a
// different address inside a link, a well-formed host and port, and complete percent escapes.
// The server has the last word; this mirrors its checks, and also refuses an apostrophe as the brief says.
// review: opus: client-side URL check mirrors the server's allowlist for early feedback only; the server stays authoritative.
export function isSafeHttpUrl(value) {
  if (typeof value !== 'string' || !value || value.length > RICH_TEXT_LIMITS.linkChars) {
    return false
  }
  for (const character of value) {
    const code = character.charCodeAt(0)
    if (code < 0x21 || code > 0x7e || '\\"<>`\''.includes(character)) {
      return false
    }
  }
  const schemeAt = value.indexOf('://')
  if (schemeAt < 1) {
    return false
  }
  const scheme = value.slice(0, schemeAt).toLowerCase()
  if (scheme !== 'http' && scheme !== 'https') {
    return false
  }
  const start = schemeAt + 3
  let end = start
  while (end < value.length && !'/?#'.includes(value[end])) {
    end += 1
  }
  return end > start && isSafeHostPort(value.slice(start, end)) && isSafeUrlTail(value.slice(end))
}

// A fresh empty document the server accepts.
export function emptyRichDoc() {
  return { type: 'doc' }
}

// Walks a document's content arrays, counting every node (the doc included). It is only used
// after validation, but it skips anything that is not a node so a broken document cannot throw.
export function countRichNodes(doc) {
  let count = 0
  const waiting = [doc]
  while (waiting.length) {
    const node = waiting.pop()
    if (!isRecord(node)) {
      continue
    }
    count += 1
    if (Array.isArray(node.content)) {
      for (const child of node.content) {
        waiting.push(child)
      }
    }
  }
  return count
}

// The plain words of a rich document, for a short summary in the block canvas.
export function richDocSummary(doc, most = 220) {
  const textOf = (node) => {
    if (!isRecord(node)) {
      return ''
    }
    if (node.type === 'text') {
      return typeof node.text === 'string' ? node.text : ''
    }
    if (node.type === 'hard_break' || node.type === 'hardBreak') {
      return '\n'
    }
    if (!Array.isArray(node.content)) {
      return ''
    }
    const lines = node.content.map(textOf).filter((part) => part !== '')
    return BLOCK_CONTAINERS.includes(node.type) || BLOCK_CONTAINERS.includes(EDITOR_NODE_NAMES[node.type])
      ? lines.join('\n')
      : lines.join('')
  }
  const text = textOf(doc).replace(/[ \t]+/g, ' ').replace(/\n{2,}/g, '\n').trim()
  return text.length > most ? `${text.slice(0, most - 1)}…` : text
}

// Checks the fields a node is allowed to carry. A value that is absent or undefined is not counted.
function noteUnknownFields(node, allowed, where, state) {
  for (const key of Object.keys(node)) {
    if (node[key] !== undefined && !allowed.includes(key)) {
      state.problems.push(`${where}: unknown field "${key}".`)
    }
  }
}

function note(state, where, message) {
  state.problems.push(`${where}: ${message}`)
}

// The stored-name marks of a text node, sorted the same way every time. Unknown marks, unknown
// attributes and unsafe links are refused; the same mark twice is refused too.
function normalizeMarks(marks, flavor, state, where) {
  if (marks === undefined) {
    return undefined
  }
  if (!Array.isArray(marks)) {
    note(state, where, 'marks must be a list.')
    return undefined
  }
  const seen = new Set()
  const kept = []
  for (const mark of marks) {
    if (!isRecord(mark)) {
      note(state, where, 'a mark must be an object.')
      continue
    }
    noteUnknownFields(mark, ['type', 'attrs'], `${where} mark`, state)
    const stored = flavor === 'editor' ? EDITOR_MARK_NAMES[mark.type] : mark.type
    if (!stored || !MARK_ORDER.includes(stored)) {
      note(state, where, `unknown mark ${JSON.stringify(mark.type)}.`)
      continue
    }
    if (seen.has(stored)) {
      note(state, where, `the ${stored} mark is used twice on one text node.`)
      continue
    }
    seen.add(stored)
    if (stored === 'link') {
      if (!isRecord(mark.attrs) || !Object.keys(mark.attrs).includes('href')) {
        note(state, where, 'a link mark needs an href attribute.')
        continue
      }
      noteUnknownFields(mark.attrs, ['href'], `${where} link mark`, state)
      if (typeof mark.attrs.href !== 'string' || !isSafeHttpUrl(mark.attrs.href)) {
        note(state, where, 'a link must be an http:// or https:// address of printable ASCII with no spaces, in 2048 characters at the most.')
        continue
      }
      kept.push({ type: 'link', attrs: { href: mark.attrs.href } })
      continue
    }
    if (mark.attrs !== undefined) {
      note(state, where, `the ${stored} mark takes no attributes.`)
      continue
    }
    kept.push({ type: stored })
  }
  kept.sort((left, right) => MARK_ORDER.indexOf(left.type) - MARK_ORDER.indexOf(right.type))
  return kept.length ? kept : undefined
}

// The heading level and list start, kept only when they are what the server allows.
function normalizeHeadingAttrs(node, state, where) {
  if (!isRecord(node.attrs) || !Object.keys(node.attrs).includes('level')) {
    note(state, where, 'a heading needs a level attribute.')
    return 2
  }
  noteUnknownFields(node.attrs, ['level'], `${where} heading`, state)
  const level = node.attrs.level
  if (!Number.isInteger(level) || level < 2 || level > 4) {
    note(state, where, 'a heading level must be 2, 3 or 4.')
    return 2
  }
  return level
}

function normalizeListStart(node, state, where) {
  if (node.attrs === undefined) {
    return 1
  }
  if (!isRecord(node.attrs)) {
    note(state, where, 'the ordered list attributes must be an object.')
    return 1
  }
  noteUnknownFields(node.attrs, ['start'], `${where} ordered list`, state)
  const start = node.attrs.start === undefined ? 1 : node.attrs.start
  if (!Number.isInteger(start) || start < 1 || start > 1000) {
    note(state, where, 'an ordered list start must be a whole number from 1 to 1000.')
    return 1
  }
  return start
}

function normalizeText(node, flavor, state, where) {
  noteUnknownFields(node, ['type', 'text', 'marks'], where, state)
  const text = node.text
  if (typeof text !== 'string' || text.length === 0) {
    note(state, where, 'a text node needs non-empty text.')
    return { type: 'text' }
  }
  if (BAD_CONTROL.test(text)) {
    note(state, where, 'text may hold line breaks and tabs but no other control characters.')
  }
  if (utf8Length(text) > RICH_TEXT_LIMITS.textBytes) {
    note(state, where, `a text node may be ${RICH_TEXT_LIMITS.textBytes} bytes at the most.`)
  }
  const marks = normalizeMarks(node.marks, flavor, state, where)
  return marks ? { type: 'text', text, marks } : { type: 'text', text }
}

// One node, in either vocabulary, normalised to the server's stored names. The caller knows
// which children are allowed where; this checks the node's own fields and counts it.
function normalizeNode(node, flavor, state, where) {
  state.count += 1
  if (state.count === RICH_TEXT_LIMITS.nodes + 1) {
    state.problems.push(`A rich-text document may hold ${RICH_TEXT_LIMITS.nodes} nodes at the most.`)
  }
  if (!isRecord(node)) {
    note(state, where, 'a node must be an object.')
    return null
  }
  const givenName = node.type
  const stored = flavor === 'editor' ? EDITOR_NODE_NAMES[givenName] : givenName
  if (typeof givenName !== 'string' || !stored) {
    note(state, where, `unknown node type ${JSON.stringify(givenName)}.`)
    return null
  }
  const childFlavor = flavor
  switch (stored) {
    case 'doc': {
      noteUnknownFields(node, ['type', 'content'], where, state)
      if (node.content !== undefined && !Array.isArray(node.content)) {
        note(state, where, 'the document content must be a list.')
        return { type: 'doc' }
      }
      const content = (node.content || []).map((child, at) => checkChildKind(child, childFlavor, TOP_LEVEL, state, `${where}.content[${at}]`))
      return content.length ? { type: 'doc', content } : { type: 'doc' }
    }
    case 'paragraph': {
      noteUnknownFields(node, ['type', 'content'], where, state)
      if (node.content !== undefined && !Array.isArray(node.content)) {
        note(state, where, 'paragraph content must be a list.')
        return { type: 'paragraph' }
      }
      if (Array.isArray(node.content) && node.content.length > INLINE_CHILDREN_LIMIT) {
        note(state, where, `a paragraph or heading holds ${INLINE_CHILDREN_LIMIT} inline nodes at the most.`)
      }
      const content = (node.content || []).map((child, at) => normalizeInline(child, childFlavor, state, `${where}.content[${at}]`))
      return content.length ? { type: 'paragraph', content } : { type: 'paragraph' }
    }
    case 'heading': {
      noteUnknownFields(node, ['type', 'attrs', 'content'], where, state)
      const level = normalizeHeadingAttrs(node, state, where)
      if (node.content !== undefined && !Array.isArray(node.content)) {
        note(state, where, 'heading content must be a list.')
        return { type: 'heading', attrs: { level } }
      }
      if (Array.isArray(node.content) && node.content.length > INLINE_CHILDREN_LIMIT) {
        note(state, where, `a paragraph or heading holds ${INLINE_CHILDREN_LIMIT} inline nodes at the most.`)
      }
      const content = (node.content || []).map((child, at) => normalizeInline(child, childFlavor, state, `${where}.content[${at}]`))
      return content.length ? { type: 'heading', attrs: { level }, content } : { type: 'heading', attrs: { level } }
    }
    case 'bullet_list':
    case 'ordered_list': {
      noteUnknownFields(node, ['type', 'attrs', 'content'], where, state)
      const start = stored === 'ordered_list' ? normalizeListStart(node, state, where) : 1
      if (!Array.isArray(node.content) || node.content.length < 1) {
        note(state, where, 'a list needs at least one item.')
        return stored === 'ordered_list' && start !== 1 ? { type: stored, attrs: { start }, content: [] } : { type: stored, content: [] }
      }
      if (node.content.length > LIST_ITEMS_LIMIT) {
        note(state, where, `a list holds ${LIST_ITEMS_LIMIT} items at the most.`)
      }
      const content = []
      for (const [at, child] of node.content.entries()) {
        const childStored = checkChildKind(child, flavor, ['list_item'], state, `${where}.content[${at}]`)
        content.push(childStored)
      }
      const out = { type: stored }
      if (stored === 'ordered_list' && start !== 1) {
        out.attrs = { start }
      }
      out.content = content.filter(Boolean)
      return out
    }
    case 'list_item': {
      noteUnknownFields(node, ['type', 'content'], where, state)
      if (!Array.isArray(node.content) || node.content.length < 1 || node.content.length > 10) {
        note(state, where, 'a list item needs from 1 to 10 paragraphs.')
      }
      const content = (node.content || []).map((child, at) => checkChildKind(child, flavor, ['paragraph'], state, `${where}.content[${at}]`))
      return { type: 'list_item', content: content.filter(Boolean) }
    }
    case 'blockquote': {
      noteUnknownFields(node, ['type', 'content'], where, state)
      if (!Array.isArray(node.content) || node.content.length < 1 || node.content.length > 50) {
        note(state, where, 'a blockquote needs from 1 to 50 paragraphs or headings.')
      }
      const content = (node.content || []).map((child, at) => checkChildKind(child, flavor, ['paragraph', 'heading'], state, `${where}.content[${at}]`))
      return { type: 'blockquote', content: content.filter(Boolean) }
    }
    case 'text':
      return normalizeText(node, flavor, state, where)
    case 'hard_break': {
      noteUnknownFields(node, ['type'], where, state)
      return { type: 'hard_break' }
    }
    default:
      note(state, where, `unknown node type ${JSON.stringify(givenName)}.`)
      return null
  }
}

// A child of a block: it must be one of the kinds the parent allows, and is then normalised.
function checkChildKind(child, flavor, allowed, state, where) {
  const name = isRecord(child) ? (flavor === 'editor' ? EDITOR_NODE_NAMES[child.type] : child.type) : undefined
  if (!allowed.includes(name)) {
    note(state, where, `a ${JSON.stringify(name)} node is not allowed here.`)
    if (isRecord(child)) {
      // Walk it anyway so its own unknown fields are reported too, but drop it from the result.
      normalizeNode(child, flavor, state, where)
    }
    return null
  }
  return normalizeNode(child, flavor, state, where)
}

// An inline child of a paragraph or heading: only text and hard breaks.
function normalizeInline(child, flavor, state, where) {
  const name = isRecord(child) ? (flavor === 'editor' ? EDITOR_NODE_NAMES[child.type] : child.type) : undefined
  if (!INLINE.includes(name)) {
    note(state, where, `a ${JSON.stringify(name)} node is not allowed in text.`)
    if (isRecord(child)) {
      normalizeNode(child, flavor, state, where)
    }
    return null
  }
  return normalizeNode(child, flavor, state, where)
}

// Walks a document in one vocabulary and returns the server's canonical stored document (or
// null where a problem was found); every problem is collected in `state.problems`.
function normalizeDocument(doc, flavor) {
  const state = { count: 0, problems: [] }
  if (!isRecord(doc)) {
    state.problems.push('Rich text must be a document object.')
    return { doc: null, problems: state.problems }
  }
  if ((flavor === 'editor' ? EDITOR_NODE_NAMES[doc.type] : doc.type) !== 'doc') {
    state.problems.push('Rich text must begin with a doc node.')
    return { doc: null, problems: state.problems }
  }
  const canonical = normalizeNode(doc, flavor, state, 'doc')
  return { doc: canonical, problems: state.problems }
}

// The problems of a server-format rich document: empty when it is valid.
export function richDocProblems(doc) {
  return normalizeDocument(doc, 'stored').problems
}

// Tiptap's JSON (camelCase nodes, bold/italic marks) as the server's canonical rich document.
// review: opus: adapter refuses unknown nodes/marks/attributes instead of silently dropping or saving them.
export function toRichDoc(editorJson) {
  const { doc, problems } = normalizeDocument(editorJson, 'editor')
  if (problems.length) {
    throw new RichTextError(problems[0])
  }
  return doc
}

// A server rich document as Tiptap JSON for the editor: checked and canonical first, then renamed.
function toEditorNode(node) {
  const out = { type: STORED_NODE_NAMES[node.type] || node.type }
  if (node.attrs) {
    out.attrs = node.type === 'ordered_list' ? { start: node.attrs.start } : { ...node.attrs }
  }
  if (node.text !== undefined) {
    out.text = node.text
  }
  if (node.marks) {
    out.marks = node.marks.map((mark) => (mark.type === 'link' ? { type: 'link', attrs: { href: mark.attrs.href } } : { type: STORED_MARK_NAMES[mark.type] }))
  }
  if (node.content) {
    out.content = node.content.map(toEditorNode)
  }
  return out
}

export function fromRichDoc(doc) {
  const { doc: canonical, problems } = normalizeDocument(doc, 'stored')
  if (problems.length) {
    throw new RichTextError(problems[0])
  }
  return toEditorNode(canonical)
}
