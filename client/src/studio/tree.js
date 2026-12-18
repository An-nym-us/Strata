// The pure block tree shared by the Studio editors: immutable commands over a registry of block
// types (defaults, slots, allowed children), node IDs, and a validator that mirrors the server's
// structural limits. Nothing here imports Vue or touches the DOM.
import { countRichNodes, richDocProblems } from './richtext.js'

export class TreeError extends Error {
  constructor(message) {
    super(message)
    this.name = 'TreeError'
  }
}

// The server's limits, as GET /api/studio/catalog states them.
export const DEFAULT_LIMITS = {
  tree_bytes: 1048576,
  nodes: 2000,
  depth: 24,
  children: 200,
  rich_text_nodes: 2000,
  text_bytes: 16384,
  link_chars: 2048,
}

const BLOCK_KEYS = ['id', 'type', 'version', 'props', 'slots']
const encoder = new TextEncoder()

// A fresh block id: 16 random bytes from the browser's (or Node's) secure source, as 32 hex characters.
export function newId() {
  if (!globalThis.crypto || typeof globalThis.crypto.getRandomValues !== 'function') {
    throw new Error('This browser gives no secure random source to make block ids with.')
  }
  const bytes = new Uint8Array(16)
  globalThis.crypto.getRandomValues(bytes)
  return Array.from(bytes, (byte) => byte.toString(16).padStart(2, '0')).join('')
}

// 32 lowercase hex characters, as every block id must be.
export function isBlockId(value) {
  return typeof value === 'string' && /^[0-9a-f]{32}$/.test(value)
}

function isRecord(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value)
}

function cloneNode(value) {
  if (Array.isArray(value)) {
    return value.map(cloneNode)
  }
  if (isRecord(value)) {
    const out = {}
    for (const [key, item] of Object.entries(value)) {
      out[key] = cloneNode(item)
    }
    return out
  }
  return value
}

// What is wrong with a plain text value (a page name, a heading, an alt text), as short phrases
// the caller puts after the field's name. Lengths are UTF-8 bytes, as the server counts them;
// `nonBlank` refuses spaces, and tabs are the one control character a plain text may hold.
export function plainTextProblems(value, rule = {}) {
  if (typeof value !== 'string') {
    return ['must be text.']
  }
  const problems = []
  if (typeof value.isWellFormed === 'function' && !value.isWellFormed()) {
    problems.push('must be valid text.')
  }
  const bytes = encoder.encode(value).length
  if (rule.nonBlank && value.trim() === '') {
    problems.push(value === '' ? 'must not be empty.' : 'must not be only spaces.')
  } else if (rule.min && bytes < rule.min) {
    problems.push(rule.min === 1 ? 'must not be empty.' : `must be at least ${rule.min} bytes.`)
  }
  if (rule.max !== undefined && bytes > rule.max) {
    problems.push(`must be ${rule.max} bytes at the most.`)
  }
  if (/[\u0000-\u0008\u000a-\u001f\u007f]/.test(value)) {
    problems.push('must not contain control characters other than tabs.')
  }
  return problems
}

// What is wrong with an image asset property: the exact three fields, a positive attachment id,
// an alt that is blank exactly when the image is decorative, and the attachment among the site's own.
function assetProblems(value, rule, assetIds) {
  if (!isRecord(value)) {
    return ['must be an object with attachment_id, alt and decorative.']
  }
  const problems = []
  const keys = Object.keys(value)
  for (const key of keys) {
    if (!['attachment_id', 'alt', 'decorative'].includes(key)) {
      problems.push(`has an unknown field "${key}".`)
    }
  }
  for (const key of ['attachment_id', 'alt', 'decorative']) {
    if (!(key in value)) {
      problems.push(`is missing "${key}".`)
    }
  }
  if (!Number.isInteger(value.attachment_id) || value.attachment_id < 1) {
    problems.push('attachment_id must be a positive whole number.')
  }
  if (typeof value.decorative !== 'boolean') {
    problems.push('decorative must be true or false.')
  }
  if (typeof value.alt !== 'string') {
    problems.push('alt must be text.')
  } else {
    for (const said of plainTextProblems(value.alt, { max: rule.maxAlt || 300 })) {
      problems.push(`alt ${said}`)
    }
    if (value.decorative === true && value.alt !== '') {
      problems.push('alt must be empty when the image is decorative.')
    }
    if (value.decorative === false && value.alt.trim() === '') {
      problems.push('alt must not be blank unless the image is decorative.')
    }
  }
  if (assetIds && Number.isInteger(value.attachment_id) && !assetIds.has(value.attachment_id)) {
    problems.push("the attachment is not one of this site's assets.")
  }
  return problems
}

// The problems of one property value against its registry spec. `kind` is one of text, integer,
// boolean, enum, rich or asset; an unknown kind is reported rather than passed over.
function propProblems(name, spec, value, context) {
  const prefix = `props.${name}`
  const said = (problems) => problems.map((problem) => `${prefix} ${problem}`)
  switch (spec.kind) {
    case 'text':
      return said(plainTextProblems(value, spec))
    case 'integer':
      return Number.isInteger(value) && value >= spec.min && value <= spec.max
        ? []
        : [`${prefix} must be a whole number from ${spec.min} to ${spec.max}.`]
    case 'boolean':
      return typeof value === 'boolean' ? [] : [`${prefix} must be true or false.`]
    case 'enum':
      return spec.values.includes(value) ? [] : [`${prefix} must be one of ${spec.values.join(', ')}.`]
    case 'rich':
      return stated(prefix, richDocProblems(value))
    case 'asset':
      return said(assetProblems(value, spec, context.assetIds))
    default:
      return [`${prefix} has an unknown kind "${spec.kind}" in the block registry.`]
  }
}

function stated(prefix, problems) {
  return problems.map((problem) => `${prefix}: ${problem}`)
}

// Every property the definition declares is present and valid, and no property it does not declare is sent.
function checkProps(definition, props, context) {
  if (!isRecord(props)) {
    return ['props must be an object.']
  }
  const problems = []
  for (const key of Object.keys(props)) {
    if (!Object.prototype.hasOwnProperty.call(definition.props || {}, key)) {
      problems.push(`props has an unknown property "${key}".`)
    }
  }
  for (const [name, spec] of Object.entries(definition.props || {})) {
    if (!(name in props) || props[name] === undefined) {
      problems.push(`props.${name} is missing.`)
      continue
    }
    problems.push(...propProblems(name, spec, props[name], context))
  }
  return problems
}

// Checks a block's own shape: exact fields, a 32-hex id, version 1, and slots only where the
// definition declares them. Child types and limits are checked by the caller.
function blockShapeProblems(block, definition, isRoot, rootType) {
  if (!isRecord(block)) {
    return ['a block must be an object.']
  }
  const problems = []
  for (const key of Object.keys(block)) {
    if (!BLOCK_KEYS.includes(key)) {
      problems.push(`has an unknown field "${key}".`)
    }
  }
  if (!isBlockId(block.id)) {
    problems.push('id must be 32 lowercase hex characters.')
  }
  if (block.type !== definition.name) {
    problems.push(`type must be "${definition.name}".`)
  }
  if (block.version !== 1) {
    problems.push('version must be 1.')
  }
  if (!isRecord(block.props)) {
    problems.push('props must be an object.')
  }
  const wanted = definition.slots || []
  if (wanted.length) {
    if (!isRecord(block.slots)) {
      problems.push(`slots with ${wanted.join(', ')} are required for a ${definition.name} block.`)
    } else {
      for (const key of Object.keys(block.slots)) {
        if (!wanted.includes(key)) {
          problems.push(`slots has an unknown slot "${key}".`)
        }
      }
      for (const slot of wanted) {
        if (!Array.isArray(block.slots[slot])) {
          problems.push(`slots.${slot} must be a list of blocks.`)
        }
      }
    }
  } else if ('slots' in block && block.slots !== undefined) {
    problems.push('a block without slots must not have a slots field.')
  }
  if (isRoot && block.type !== rootType) {
    problems.push(`the root must be a ${rootType} block.`)
  }
  if (!isRoot && block.type === rootType) {
    problems.push(`only the root may be a ${rootType} block.`)
  }
  return problems
}

function listBlocks(root) {
  const out = []
  const walk = (block) => {
    if (!isRecord(block)) {
      return
    }
    out.push(block)
    if (isRecord(block.slots)) {
      for (const children of Object.values(block.slots)) {
        if (Array.isArray(children)) {
          for (const child of children) {
            walk(child)
          }
        }
      }
    }
  }
  walk(root)
  return out
}

function subtreeHeight(block) {
  if (!isRecord(block) || !isRecord(block.slots)) {
    return 1
  }
  let most = 1
  for (const children of Object.values(block.slots)) {
    if (Array.isArray(children)) {
      for (const child of children) {
        most = Math.max(most, 1 + subtreeHeight(child))
      }
    }
  }
  return most
}

function containsBlock(block, id) {
  if (!isRecord(block)) {
    return false
  }
  if (block.id === id) {
    return true
  }
  if (!isRecord(block.slots)) {
    return false
  }
  return Object.values(block.slots).some((children) => Array.isArray(children) && children.some((child) => containsBlock(child, id)))
}

function depthOfBlock(root, id) {
  const waiting = [{ block: root, depth: 1 }]
  while (waiting.length) {
    const { block, depth } = waiting.pop()
    if (!isRecord(block)) {
      continue
    }
    if (block.id === id) {
      return depth
    }
    if (isRecord(block.slots)) {
      for (const children of Object.values(block.slots)) {
        if (Array.isArray(children)) {
          for (const child of children) {
            waiting.push({ block: child, depth: depth + 1 })
          }
        }
      }
    }
  }
  return 0
}

// Builds one block of a registered type with fresh default props, its declared slots empty, and
// version 1. `changes` replaces top-level defaults (an image's whole asset, for example).
function createBlockFor(types, type, id = newId(), changes = {}) {
  const definition = types[type]
  if (!definition) {
    throw new TreeError(`Unknown block type "${type}".`)
  }
  if (!isBlockId(id)) {
    throw new TreeError('A block id must be 32 lowercase hex characters.')
  }
  if (!isRecord(changes)) {
    throw new TreeError('The properties given to a new block must be an object.')
  }
  const block = { id, type, version: 1, props: { ...cloneNode(definition.defaults || {}), ...cloneNode(changes) } }
  const slots = definition.slots || []
  if (slots.length) {
    block.slots = {}
    for (const slot of slots) {
      block.slots[slot] = []
    }
  }
  return block
}

// A tree kit bound to one registry: the commands, lookups and validator for that kind of tree.
// review: opus: immutable tree commands and client bounds; moves into a block's own subtree or past a limit must stay refused.
export function createTreeKit(types, options = {}) {
  const rootType = options.rootType
  const limits = { ...DEFAULT_LIMITS, ...(options.limits || {}) }
  if (!rootType || !types[rootType]) {
    throw new TreeError('A tree kit needs a rootType that is in its registry.')
  }

  const definitionOf = (type) => {
    const definition = types[type]
    if (!definition) {
      throw new TreeError(`Unknown block type "${type}".`)
    }
    return definition
  }

  const slotsOf = (definition) => definition.slots || []

  // Whether `childType` is named in the registry as a child in this slot of `parentType`.
  const acceptsChild = (parentType, slot, childType) => {
    const definition = types[parentType]
    const allowed = definition && definition.children && definition.children[slot]
    return Array.isArray(allowed) && allowed.includes(childType)
  }

  // The place a block has in the tree, with its parent and slot, or null for an unknown id.
  const locate = (root, id) => {
    const waiting = [{ block: root, parent: null, slot: '', index: 0 }]
    while (waiting.length) {
      const here = waiting.pop()
      if (!isRecord(here.block)) {
        continue
      }
      if (here.block.id === id) {
        return here
      }
      if (isRecord(here.block.slots)) {
        for (const [slot, children] of Object.entries(here.block.slots)) {
          if (!Array.isArray(children)) {
            continue
          }
          for (let at = children.length - 1; at >= 0; at -= 1) {
            waiting.push({ block: children[at], parent: here.block, slot, index: at })
          }
        }
      }
    }
    return null
  }

  const findBlock = (root, id) => {
    const found = locate(root, id)
    return found ? found.block : null
  }

  // Every block in document order (the root first), for lists of labels and neighbours.
  const blocksInOrder = (root) => listBlocks(root)

  // Every block by id, for a template that has ids to look up.
  const indexBlocks = (root) => {
    const index = new Map()
    for (const block of listBlocks(root)) {
      if (isRecord(block) && typeof block.id === 'string') {
        index.set(block.id, block)
      }
    }
    return index
  }

  const createBlock = (type, id = newId(), changes = {}) => createBlockFor(types, type, id, changes)

  const treeLength = (root) => utf8Bytes(root)

  const insertBlock = (root, parentId, slot, block, index) => {
    if (!isRecord(root)) {
      throw new TreeError('The page has no root block.')
    }
    if (!isRecord(block)) {
      throw new TreeError('A block must be an object.')
    }
    const definition = definitionOf(block.type)
    if (block.type === rootType) {
      throw new TreeError(`Only one root block may be a ${rootType} block.`)
    }
    const own = blockShapeProblems(block, definition, false, rootType)
    if (own.length) {
      throw new TreeError(own[0])
    }
    if (locate(root, block.id)) {
      throw new TreeError(`A block with id "${block.id}" is already in the tree.`)
    }
    const parent = findBlock(root, parentId)
    if (!parent) {
      throw new TreeError(`No block with id "${parentId}" was found.`)
    }
    const parentDefinition = definitionOf(parent.type)
    if (!slotsOf(parentDefinition).includes(slot)) {
      throw new TreeError(`"${slot}" is not a slot of a ${parent.type} block.`)
    }
    if (!acceptsChild(parent.type, slot, block.type)) {
      throw new TreeError(`A ${block.type} block cannot be placed in ${slot} of a ${parent.type} block.`)
    }
    const children = parent.slots[slot]
    const at = index === undefined ? children.length : index
    if (!Number.isInteger(at) || at < 0 || at > children.length) {
      throw new TreeError(`The position ${index} is outside the ${slot} slot.`)
    }
    if (children.length + 1 > limits.children) {
      throw new TreeError(`A slot holds ${limits.children} blocks at the most.`)
    }
    const nodes = listBlocks(root).length + listBlocks(block).length
    if (nodes > limits.nodes) {
      throw new TreeError(`A page holds ${limits.nodes} blocks at the most.`)
    }
    const depth = depthOfBlock(root, parentId) + subtreeHeight(block)
    if (depth > limits.depth) {
      throw new TreeError(`A block tree is ${limits.depth} levels deep at the most.`)
    }
    const copy = cloneNode(root)
    const target = locate(copy, parentId)
    target.block.slots[slot].splice(at, 0, cloneNode(block))
    if (treeLength(copy) > limits.tree_bytes) {
      throw new TreeError('The page tree is larger than the server accepts.')
    }
    return copy
  }

  const removeBlock = (root, id) => {
    if (!isRecord(root)) {
      throw new TreeError('The page has no root block.')
    }
    if (id === root.id) {
      throw new TreeError('The page root cannot be removed.')
    }
    const found = locate(root, id)
    if (!found) {
      throw new TreeError(`No block with id "${id}" was found.`)
    }
    if (!found.parent) {
      throw new TreeError('The page root cannot be removed.')
    }
    const copy = cloneNode(root)
    const here = locate(copy, id)
    here.parent.slots[here.slot].splice(here.index, 1)
    return copy
  }

  // Moves a block `offset` places within its own slot. A move past either end changes nothing.
  const moveBlockBy = (root, id, offset) => {
    if (!isRecord(root)) {
      throw new TreeError('The page has no root block.')
    }
    if (id === root.id) {
      throw new TreeError('The page root cannot be moved.')
    }
    if (!Number.isInteger(offset)) {
      throw new TreeError('A move is by a whole number of places.')
    }
    const found = locate(root, id)
    if (!found) {
      throw new TreeError(`No block with id "${id}" was found.`)
    }
    if (!found.parent) {
      throw new TreeError('The page root cannot be moved.')
    }
    const target = found.index + offset
    const siblings = found.parent.slots[found.slot]
    if (target < 0 || target >= siblings.length || target === found.index) {
      return root
    }
    const copy = cloneNode(root)
    const here = locate(copy, id)
    const list = here.parent.slots[here.slot]
    const [item] = list.splice(here.index, 1)
    list.splice(target, 0, item)
    return copy
  }

  // Moves a block to a position (its final index) in a slot of another or the same container.
  const moveBlockTo = (root, id, toParentId, toSlot, index) => {
    if (!isRecord(root)) {
      throw new TreeError('The page has no root block.')
    }
    if (id === root.id) {
      throw new TreeError('The page root cannot be moved.')
    }
    const source = locate(root, id)
    if (!source) {
      throw new TreeError(`No block with id "${id}" was found.`)
    }
    if (!source.parent) {
      throw new TreeError('The page root cannot be moved.')
    }
    const destination = findBlock(root, toParentId)
    if (!destination) {
      throw new TreeError(`No block with id "${toParentId}" was found.`)
    }
    if (toParentId === id || containsBlock(source.block, toParentId)) {
      throw new TreeError('A block cannot be moved inside itself.')
    }
    const destinationDefinition = definitionOf(destination.type)
    if (!slotsOf(destinationDefinition).includes(toSlot)) {
      throw new TreeError(`"${toSlot}" is not a slot of a ${destination.type} block.`)
    }
    if (!acceptsChild(destination.type, toSlot, source.block.type)) {
      throw new TreeError(`A ${source.block.type} block cannot be placed in ${toSlot} of a ${destination.type} block.`)
    }
    const sameSlot = source.parent.id === toParentId && source.slot === toSlot
    const destinationLength = destination.slots[toSlot].length
    const after = sameSlot ? destinationLength - 1 : destinationLength
    if (!sameSlot && destinationLength + 1 > limits.children) {
      throw new TreeError(`A slot holds ${limits.children} blocks at the most.`)
    }
    const requested = index === undefined ? after : index
    if (!Number.isInteger(requested)) {
      throw new TreeError('A position in a slot is a whole number.')
    }
    const at = Math.min(Math.max(requested, 0), after)
    if (sameSlot && at === source.index) {
      return root
    }
    const depth = depthOfBlock(root, toParentId) + subtreeHeight(source.block)
    if (depth > limits.depth) {
      throw new TreeError(`A block tree is ${limits.depth} levels deep at the most.`)
    }
    const copy = cloneNode(root)
    const here = locate(copy, id)
    const [item] = here.parent.slots[here.slot].splice(here.index, 1)
    const list = locate(copy, toParentId).block.slots[toSlot]
    list.splice(Math.min(at, list.length), 0, item)
    if (treeLength(copy) > limits.tree_bytes) {
      throw new TreeError('The page tree is larger than the server accepts.')
    }
    return copy
  }

  // Changes top-level properties of one block. Property values are checked by validateTree (so a
  // field being typed can pass through an unfinished value); unknown property names are refused.
  const updateBlockProps = (root, id, changes) => {
    if (!isRecord(changes)) {
      throw new TreeError('The property changes must be an object.')
    }
    const found = locate(root, id)
    if (!found) {
      throw new TreeError(`No block with id "${id}" was found.`)
    }
    const definition = definitionOf(found.block.type)
    for (const key of Object.keys(changes)) {
      if (!Object.prototype.hasOwnProperty.call(definition.props || {}, key)) {
        throw new TreeError(`Unknown property "${key}" for a ${found.block.type} block.`)
      }
    }
    const copy = cloneNode(root)
    const here = locate(copy, id)
    here.block.props = { ...here.block.props, ...cloneNode(changes) }
    return copy
  }

  // Replaces one block (root included) with another of the same id, in the same place.
  const replaceBlock = (root, id, block) => {
    if (!isRecord(block)) {
      throw new TreeError('A block must be an object.')
    }
    if (block.id !== id) {
      throw new TreeError('A replacement block must keep the id of the block it replaces.')
    }
    const definition = definitionOf(block.type)
    const isRoot = id === root.id
    if (isRoot && block.type !== rootType) {
      throw new TreeError(`The root must stay a ${rootType} block.`)
    }
    if (!isRoot && block.type === rootType) {
      throw new TreeError(`Only the root may be a ${rootType} block.`)
    }
    const own = blockShapeProblems(block, definition, isRoot, rootType)
    if (own.length) {
      throw new TreeError(own[0])
    }
    if (isRoot) {
      const copy = cloneNode(block)
      if (listBlocks(copy).length > limits.nodes) {
        throw new TreeError(`A page holds ${limits.nodes} blocks at the most.`)
      }
      if (treeLength(copy) > limits.tree_bytes) {
        throw new TreeError('The page tree is larger than the server accepts.')
      }
      return copy
    }
    const found = locate(root, id)
    if (!found || !found.parent) {
      throw new TreeError(`No block with id "${id}" was found.`)
    }
    if (!acceptsChild(found.parent.type, found.slot, block.type)) {
      throw new TreeError(`A ${block.type} block cannot be placed in ${found.slot} of a ${found.parent.type} block.`)
    }
    if (depthOfBlock(root, found.parent.id) + subtreeHeight(block) > limits.depth) {
      throw new TreeError(`A block tree is ${limits.depth} levels deep at the most.`)
    }
    const outside = new Set()
    for (const other of listBlocks(root)) {
      if (other.id === id || !containsBlock(found.block, other.id)) {
        outside.add(other.id)
      }
    }
    for (const inside of listBlocks(block)) {
      if (inside.id !== id && outside.has(inside.id)) {
        throw new TreeError(`A block with id "${inside.id}" is already in the tree.`)
      }
    }
    const nodes = listBlocks(root).length - listBlocks(found.block).length + listBlocks(block).length
    if (nodes > limits.nodes) {
      throw new TreeError(`A page holds ${limits.nodes} blocks at the most.`)
    }
    const copy = cloneNode(root)
    const here = locate(copy, id)
    here.parent.slots[here.slot][here.index] = cloneNode(block)
    if (treeLength(copy) > limits.tree_bytes) {
      throw new TreeError('The page tree is larger than the server accepts.')
    }
    return copy
  }

  // The full client-side check of a tree: shape, types, ids, props, allowed children, the node,
  // depth, child, rich-text node and encoded-byte limits. `assetIds` (a Set or array), when
  // given, also holds the attachments image blocks may name. Returns { ok, errors }.
  const validateTree = (root, checkOptions = {}) => {
    const state = {
      errors: [],
      nodes: 0,
      richNodes: 0,
      ids: new Set(),
      nodesSaid: false,
      depthSaid: false,
      richSaid: false,
    }
    const assetIds = checkOptions.assetIds ? (checkOptions.assetIds instanceof Set ? checkOptions.assetIds : new Set(checkOptions.assetIds)) : null
    if (!isRecord(root)) {
      return { ok: false, errors: ['The page has no root block.'] }
    }
    if (root.type !== rootType) {
      return { ok: false, errors: [`The root block must be a ${rootType} block.`] }
    }

    // One level of a block's slots: child kinds against the registry and limits, children checked in turn.
    const checkSlots = (block, definition, depth, where) => {
      const wanted = slotsOf(definition)
      if (wanted.length && !isRecord(block.slots)) {
        return
      }
      for (const slot of wanted) {
        const children = block.slots[slot]
        if (!Array.isArray(children)) {
          continue
        }
        if (children.length > limits.children) {
          state.errors.push(`${where}.${slot}: a slot holds ${limits.children} blocks at the most.`)
        }
        children.forEach((child, at) => {
          const childWhere = `${where}.${slot}[${at}]`
          const childType = isRecord(child) ? child.type : undefined
          if (!acceptsChild(block.type, slot, childType)) {
            state.errors.push(`${childWhere}: a ${JSON.stringify(childType)} block is not allowed in ${slot} of a ${block.type} block.`)
          }
          checkBlock(child, depth + 1, childWhere)
        })
      }
    }

    // One block and everything below it.
    const checkBlock = (block, depth, where) => {
      if (!isRecord(block)) {
        state.errors.push(`${where}: a block must be an object.`)
        return
      }
      state.nodes += 1
      if (state.nodes > limits.nodes && !state.nodesSaid) {
        state.nodesSaid = true
        state.errors.push(`A page holds ${limits.nodes} blocks at the most.`)
      }
      const definition = types[block.type]
      if (!definition) {
        state.errors.push(`${where}: unknown block type ${JSON.stringify(block.type)}.`)
        return
      }
      for (const problem of blockShapeProblems(block, { ...definition, name: block.type }, depth === 1, rootType)) {
        state.errors.push(`${where}: ${problem}`)
      }
      if (typeof block.id === 'string') {
        if (state.ids.has(block.id)) {
          state.errors.push(`${where}: the block id "${block.id}" is used twice.`)
        }
        state.ids.add(block.id)
      }
      if (depth > limits.depth && !state.depthSaid) {
        state.depthSaid = true
        state.errors.push(`A block tree is ${limits.depth} levels deep at the most.`)
      }
      for (const problem of checkProps(definition, block.props, { assetIds })) {
        state.errors.push(`${where}: ${problem}`)
      }
      for (const [name, spec] of Object.entries(definition.props || {})) {
        if (spec.kind === 'rich' && isRecord(block.props) && isRecord(block.props[name])) {
          state.richNodes += countRichNodes(block.props[name])
        }
      }
      if (state.richNodes > limits.rich_text_nodes && !state.richSaid) {
        state.richSaid = true
        state.errors.push(`A page holds ${limits.rich_text_nodes} rich-text nodes at the most.`)
      }
      if (isRecord(block.slots) && slotsOf(definition).length) {
        checkSlots(block, definition, depth, where)
      }
    }

    checkBlock(root, 1, 'root')
    try {
      if (encoder.encode(JSON.stringify(root)).length > limits.tree_bytes) {
        state.errors.push('The page tree is larger than the server accepts.')
      }
    } catch {
      state.errors.push('The page tree cannot be encoded as JSON.')
    }
    return { ok: state.errors.length === 0, errors: state.errors }
  }

  return {
    types,
    rootType,
    limits,
    definitionOf,
    acceptsChild,
    createBlock,
    findBlock,
    blocksInOrder,
    indexBlocks,
    insertBlock,
    removeBlock,
    moveBlockBy,
    moveBlockTo,
    updateBlockProps,
    replaceBlock,
    validateTree,
    depthOf: depthOfBlock,
    heightOf: subtreeHeight,
    contains: containsBlock,
  }
}

function utf8Bytes(value) {
  return encoder.encode(JSON.stringify(value)).length
}
