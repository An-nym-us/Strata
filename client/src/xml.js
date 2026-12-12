// Reads the XML of a view into a tree of plain objects:
//   { tag: 'field', attrs: { name: 'partner_id' }, children: [...] }
// Text between elements is kept as { text: '...' } when it is more than spaces.
// The views the server sends are well-formed, so this stays small; it runs in
// the browser and in the tests alike.

const ENTITIES = { lt: '<', gt: '>', amp: '&', quot: '"', apos: "'" }

// A character written by its number past the last one Unicode has (&#99999999;) stays as it is written.
export function unescapeXml(text) {
  return text.replace(/&(#x[0-9a-fA-F]+|#[0-9]+|[a-z]+);/g, (whole, name) => {
    if (name[0] === '#') {
      const code = name[1] === 'x' ? parseInt(name.slice(2), 16) : parseInt(name.slice(1), 10)
      return code <= 0x10ffff ? String.fromCodePoint(code) : whole
    }
    return name in ENTITIES ? ENTITIES[name] : whole
  })
}

export function parseXml(source) {
  let at = 0
  const root = { tag: '#root', attrs: {}, children: [] }
  const open = [root]
  const fail = (why) => {
    throw new Error(`the view is not well-formed XML: ${why} (at character ${at})`)
  }
  while (at < source.length) {
    const next = source.indexOf('<', at)
    const text = source.slice(at, next < 0 ? source.length : next)
    if (text.trim()) {
      open[open.length - 1].children.push({ text: unescapeXml(text) })
    }
    if (next < 0) {
      break
    }
    at = next
    if (source.startsWith('<!--', at)) {
      const end = source.indexOf('-->', at)
      at = end < 0 ? source.length : end + 3
    } else if (source.startsWith('<?', at)) {
      const end = source.indexOf('?>', at)
      at = end < 0 ? source.length : end + 2
    } else if (source.startsWith('<![CDATA[', at)) {
      const end = source.indexOf(']]>', at)
      open[open.length - 1].children.push({ text: source.slice(at + 9, end < 0 ? source.length : end) })
      at = end < 0 ? source.length : end + 3
    } else if (source[at + 1] === '/') {
      const end = source.indexOf('>', at)
      if (end < 0) {
        fail('a closing tag is not closed') // reading on from the start again would never end
      }
      const tag = source.slice(at + 2, end).trim()
      const node = open.pop()
      if (!node || node.tag !== tag) {
        fail(`</${tag}> closes nothing`)
      }
      at = end + 1
    } else {
      const head = /^<([^\s/>]+)/.exec(source.slice(at))
      if (!head) {
        fail('a stray <')
      }
      const node = { tag: head[1], attrs: {}, children: [] }
      at += head[0].length
      for (;;) {
        const rest = source.slice(at)
        const space = /^\s+/.exec(rest)
        if (space) {
          at += space[0].length
          continue
        }
        if (rest.startsWith('/>')) {
          at += 2
          open[open.length - 1].children.push(node)
          break
        }
        if (rest[0] === '>') {
          at += 1
          open[open.length - 1].children.push(node)
          open.push(node)
          break
        }
        const attr = /^([^\s=/>]+)\s*=\s*("([^"]*)"|'([^']*)')/.exec(rest)
        if (!attr) {
          fail(`<${node.tag}> is not closed`)
        }
        node.attrs[attr[1]] = unescapeXml(attr[3] !== undefined ? attr[3] : attr[4])
        at += attr[0].length
      }
    }
  }
  if (open.length !== 1) {
    fail(`<${open[open.length - 1].tag}> is never closed`)
  }
  const elements = root.children.filter((child) => child.tag)
  if (elements.length !== 1) {
    fail('a view has one outermost element')
  }
  return elements[0]
}

// Every element of a tree with this tag, outermost first. `stopAt` names tags
// whose inside is not looked at (the list inside a one2many field belongs to
// another model). It keeps its own list of what is left to look at instead of
// calling itself per level, so a tree nested without end cannot run the stack out.
export const findAll = (node, tag, stopAt = []) => walk(node, stopAt).filter((child) => child.tag === tag)

// Every element inside `node`, in the order the file has them.
export function walk(node, stopAt = []) {
  const found = []
  const left = [...(node.children || [])].reverse()
  while (left.length) {
    const child = left.pop()
    if (!child.tag) {
      continue
    }
    found.push(child)
    if (!stopAt.includes(child.tag)) {
      for (let index = (child.children || []).length - 1; index >= 0; index -= 1) {
        left.push(child.children[index])
      }
    }
  }
  return found
}
