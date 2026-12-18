// Unit tests of the Studio block tree and the website page over it: immutable insert, delete and
// move commands, limits and refusals, undo/redo, validation, the page content envelope, URL
// paths and the drag adapter that checks a proposed slot order before it becomes a move command.
import assert from 'node:assert/strict'
import { test } from 'node:test'

const { DEFAULT_LIMITS, TreeError, createTreeKit, isBlockId, newId, plainTextProblems } = await import('../src/studio/tree.js')
const { createReorderKit } = await import('../src/studio/reorder.js')
const { useTree } = await import('../src/studio/useTree.js')
const { WEBSITE_BLOCKS, assetImageUrl, blockLabel, previewClasses, propLabel } = await import('../src/website/blocks.js')
const { pageTree, pageReorder } = await import('../src/website/pageTree.js')
const { buildPageContent, contentProblems, normalizeUrlPath, pageProblems, urlPathProblems } = await import('../src/website/page.js')

// A readable 32-hex id for fixtures, from a small number.
const id = (number) => number.toString(16).padStart(32, '0')
const { acceptsChild, blocksInOrder, contains, createBlock, definitionOf, depthOf, findBlock, heightOf, indexBlocks, insertBlock, limits, moveBlockBy, moveBlockTo, removeBlock, replaceBlock, updateBlockProps, validateTree } = pageTree

let nextFixture = 100
const fresh = (type, changes) => createBlock(type, id(nextFixture++), changes)
const rootOf = (title = 'Welcome') => createBlock('site.page', id(1), { title })
const headingOf = (number, text = `Heading ${number}`) => createBlock('site.heading', id(number), { text })
const pageWith = (...blocks) => {
  let root = rootOf()
  blocks.forEach((block, at) => {
    root = insertBlock(root, id(1), 'body', block, at)
  })
  return root
}
const validAsset = { attachment_id: 7, alt: 'Team at work', decorative: false }

test('tree: new ids are 32 lowercase hex characters and do not repeat', () => {
  const ids = Array.from({ length: 30 }, () => newId())
  assert.equal(new Set(ids).size, 30)
  for (const one of ids) {
    assert.match(one, /^[0-9a-f]{32}$/)
    assert.equal(isBlockId(one), true)
  }
  for (const bad of ['', 'abc', 'A'.repeat(32), 'g'.repeat(32), `${'a'.repeat(31)}Z`, null, 7]) {
    assert.equal(isBlockId(bad), false, String(bad))
  }
})

test('tree: createBlock gives every type its exact defaults and only container types their slots', () => {
  assert.deepEqual(createBlock('site.page', id(1)), {
    id: id(1),
    type: 'site.page',
    version: 1,
    props: { title: 'Untitled page', width: 'wide' },
    slots: { body: [] },
  })
  assert.deepEqual(createBlock('site.heading', id(2)), {
    id: id(2),
    type: 'site.heading',
    version: 1,
    props: { level: 2, text: 'New heading', tone: 'ink' },
  })
  assert.deepEqual(createBlock('site.rich_text', id(3)).props.content, { type: 'doc' })
  assert.deepEqual(createBlock('site.section', id(4)), {
    id: id(4),
    type: 'site.section',
    version: 1,
    props: { tone: 'plain', width: 'wide', spacing: 'normal' },
    slots: { body: [] },
  })
  assert.deepEqual(createBlock('site.card', id(5)).props, { tone: 'plain', outlined: false })
  assert.deepEqual(createBlock('site.card', id(5)).slots, { body: [] })
  const image = createBlock('site.image', id(6))
  assert.equal('slots' in image, false)
  assert.deepEqual(image.props.width, 'content')
  assert.equal(image.props.asset.attachment_id, 0)
  // defaults are fresh objects for every block, and changes replace top-level defaults
  const first = createBlock('site.heading', id(7))
  first.props.text = 'changed'
  assert.equal(createBlock('site.heading', id(8)).props.text, 'New heading')
  const seeded = createBlock('site.image', id(9), { asset: validAsset })
  assert.deepEqual(seeded.props.asset, validAsset)
  // unknown types and malformed ids are refused
  assert.throws(() => createBlock('site.nope', id(10)), TreeError)
  assert.throws(() => createBlock('site.heading', 'not-a-block-id'), TreeError)
  assert.throws(() => createBlock('site.heading', id(11), null), TreeError)
  // "only root" and child allowlists come from the registry
  assert.equal(acceptsChild('site.page', 'body', 'site.section'), true)
  assert.equal(acceptsChild('site.section', 'body', 'site.section'), false)
  assert.equal(acceptsChild('site.card', 'body', 'site.card'), false)
  assert.equal(acceptsChild('site.page', 'body', 'site.page'), false)
  assert.equal(acceptsChild('site.heading', 'body', 'site.heading'), false)
  assert.equal(definitionOf('site.rich_text').label, 'Rich text')
  assert.throws(() => definitionOf('site.unknown'), TreeError)
})

test('tree: insertion, removal and lookup work on copies and refuse root, unknown, illegal and duplicate blocks', () => {
  const a = headingOf(2, 'A')
  const b = headingOf(3, 'B')
  const c = headingOf(4, 'C')
  let tree = rootOf()
  const untouched = tree
  tree = insertBlock(tree, id(1), 'body', a, 0)
  tree = insertBlock(tree, id(1), 'body', c, 1)
  tree = insertBlock(tree, id(1), 'body', b, 1)
  assert.deepEqual(tree.slots.body.map((block) => block.props.text), ['A', 'B', 'C'])
  assert.deepEqual(untouched.slots.body, [])
  assert.equal(insertBlock(tree, id(1), 'body', headingOf(20)).slots.body.at(-1).id, id(20))
  assert.equal(indexBlocks(tree).size, 4)
  assert.deepEqual(blocksInOrder(tree).map((block) => block.id), [id(1), id(2), id(3), id(4)])
  assert.equal(findBlock(tree, id(3)).props.text, 'B')
  assert.equal(findBlock(tree, id(77)), null)
  assert.equal(depthOf(tree, id(3)), 2)
  assert.equal(depthOf(tree, id(77)), 0)
  assert.equal(heightOf(tree), 2)
  assert.equal(contains(tree, id(4)), true)
  assert.equal(contains(tree, id(77)), false)
  // duplicate ids, unknown parents, illegal slots, bad positions and leaf parents are refused
  assert.throws(() => insertBlock(tree, id(1), 'body', headingOf(2)), TreeError)
  assert.throws(() => insertBlock(tree, id(77), 'body', headingOf(21)), TreeError)
  assert.throws(() => insertBlock(tree, id(1), 'nope', headingOf(21)), TreeError)
  assert.throws(() => insertBlock(tree, id(1), 'body', headingOf(21), 4), TreeError)
  assert.throws(() => insertBlock(tree, id(1), 'body', headingOf(21), -1), TreeError)
  assert.throws(() => insertBlock(tree, id(1), 'body', headingOf(21), 1.5), TreeError)
  assert.throws(() => insertBlock(tree, id(2), 'body', headingOf(21)), TreeError)
  assert.throws(() => insertBlock(tree, id(1), 'body', createBlock('site.page', id(21))), TreeError)
  assert.throws(() => insertBlock(tree, id(1), 'body', { ...headingOf(21), type: 'site.teleport' }), TreeError)
  assert.throws(() => insertBlock(tree, id(1), 'body', { ...headingOf(21), id: 'bad-id' }), TreeError)
  // removing copies, and the root can never be removed
  const removed = removeBlock(tree, id(3))
  assert.deepEqual(removed.slots.body.map((block) => block.id), [id(2), id(4)])
  assert.deepEqual(tree.slots.body.map((block) => block.id), [id(2), id(3), id(4)])
  assert.throws(() => removeBlock(tree, id(1)), TreeError)
  assert.throws(() => removeBlock(tree, id(77)), TreeError)
})

test('tree: moveBlockBy moves up and down inside a slot, and past an edge changes nothing', () => {
  const tree = pageWith(headingOf(2, 'A'), headingOf(3, 'B'), headingOf(4, 'C'))
  const down = moveBlockBy(tree, id(2), 1)
  assert.deepEqual(down.slots.body.map((block) => block.props.text), ['B', 'A', 'C'])
  assert.deepEqual(tree.slots.body.map((block) => block.props.text), ['A', 'B', 'C'])
  assert.deepEqual(moveBlockBy(tree, id(4), -1).slots.body.map((block) => block.props.text), ['A', 'C', 'B'])
  assert.deepEqual(moveBlockBy(down, id(3), -1).slots.body.map((block) => block.props.text), ['B', 'A', 'C'])
  assert.equal(moveBlockBy(tree, id(2), -1), tree)
  assert.equal(moveBlockBy(tree, id(4), 1), tree)
  assert.equal(moveBlockBy(tree, id(3), 0), tree)
  assert.throws(() => moveBlockBy(tree, id(1), 1), TreeError)
  assert.throws(() => moveBlockBy(tree, id(77), 1), TreeError)
  assert.throws(() => moveBlockBy(tree, id(2), 0.5), TreeError)
})

test('tree: moveBlockTo moves across legal slots and refuses illegal destinations and self-subtrees', () => {
  let tree = pageWith(headingOf(2, 'Title'), createBlock('site.section', id(3)))
  tree = insertBlock(tree, id(3), 'body', createBlock('site.card', id(4)))
  const moved = moveBlockTo(tree, id(2), id(4), 'body', 0)
  assert.deepEqual(moved.slots.body.map((block) => block.id), [id(3)])
  assert.deepEqual(findBlock(moved, id(4)).slots.body.map((block) => block.id), [id(2)])
  assert.deepEqual(tree.slots.body.map((block) => block.id), [id(2), id(3)])
  // a card, with its subtree, leaves a section for the root
  const lifted = moveBlockTo(moved, id(4), id(1), 'body', 0)
  assert.deepEqual(lifted.slots.body.map((block) => block.id), [id(4), id(3)])
  assert.deepEqual(findBlock(lifted, id(4)).slots.body.map((block) => block.id), [id(2)])
  assert.deepEqual(findBlock(lifted, id(3)).slots.body, [])
  // same-slot moveBlockTo agrees with moveBlockBy (index is the final position)
  assert.deepEqual(moveBlockTo(tree, id(2), id(1), 'body', 1), moveBlockBy(tree, id(2), 1))
  assert.deepEqual(moveBlockTo(tree, id(3), id(1), 'body', 0), moveBlockBy(tree, id(3), -1))
  // section cannot go inside a card, and no block can go into its own subtree
  assert.throws(() => moveBlockTo(moved, id(3), id(4), 'body', 0), TreeError)
  assert.throws(() => moveBlockTo(moved, id(3), id(3), 'body', 0), TreeError)
  assert.throws(() => moveBlockTo(moved, id(4), id(4), 'body', 0), TreeError)
  // unknown blocks and parents, illegal slots, leaf destinations and the root are refused
  assert.throws(() => moveBlockTo(tree, id(2), id(77), 'body', 0), TreeError)
  assert.throws(() => moveBlockTo(tree, id(77), id(1), 'body', 0), TreeError)
  assert.throws(() => moveBlockTo(tree, id(2), id(1), 'nope', 0), TreeError)
  assert.throws(() => moveBlockTo(tree, id(2), id(2), 'body', 0), TreeError)
  assert.throws(() => moveBlockTo(tree, id(1), id(3), 'body', 0), TreeError)
  // a move to where it already is changes nothing
  assert.equal(moveBlockTo(tree, id(2), id(1), 'body', 0), tree)
  // positions are clamped to the slot
  assert.deepEqual(moveBlockTo(tree, id(2), id(1), 'body', 99), moveBlockBy(tree, id(2), 1))
})

test('tree: updateBlockProps and replaceBlock edit copies, refuse unknown names and wrong ids', () => {
  let tree = pageWith(headingOf(2, 'A'), createBlock('site.section', id(3)))
  const edited = updateBlockProps(tree, id(2), { text: 'Changed', tone: 'accent' })
  assert.equal(findBlock(edited, id(2)).props.text, 'Changed')
  assert.equal(findBlock(edited, id(2)).props.tone, 'accent')
  assert.equal(findBlock(tree, id(2)).props.text, 'A')
  assert.equal(updateBlockProps(tree, id(1), { title: 'New title' }).props.title, 'New title')
  assert.throws(() => updateBlockProps(tree, id(2), { bogus: 1 }), TreeError)
  assert.throws(() => updateBlockProps(tree, id(77), { text: 'x' }), TreeError)
  assert.throws(() => updateBlockProps(tree, id(2), null), TreeError)
  const replacement = createBlock('site.heading', id(2), { text: 'Replaced', level: 3 })
  const replaced = replaceBlock(tree, id(2), replacement)
  assert.deepEqual(findBlock(replaced, id(2)), replacement)
  assert.equal(findBlock(tree, id(2)).props.text, 'A')
  assert.throws(() => replaceBlock(tree, id(2), createBlock('site.heading', id(9))), TreeError)
  assert.throws(() => replaceBlock(tree, id(2), { ...createBlock('site.heading', id(2)), id: 'bad' }), TreeError)
  // a heading inside a card can become another heading, but a section is not allowed there
  let inCard = pageWith(createBlock('site.card', id(30)))
  inCard = insertBlock(inCard, id(30), 'body', headingOf(31))
  assert.equal(replaceBlock(inCard, id(31), headingOf(31, 'New words')).slots.body[0].slots.body[0].props.text, 'New words')
  assert.throws(() => replaceBlock(inCard, id(31), createBlock('site.section', id(31))), TreeError)
  // a replacement that would add a section inside a section is refused
  let nested = pageWith(createBlock('site.section', id(3)))
  nested = insertBlock(nested, id(3), 'body', createBlock('site.card', id(4)))
  assert.throws(() => replaceBlock(nested, id(4), createBlock('site.section', id(4))), TreeError)
  assert.throws(() => replaceBlock(nested, id(77), createBlock('site.heading', id(77))), TreeError)
  // replacing the root keeps its type and id
  const newRoot = createBlock('site.page', id(1), { title: 'Other root', width: 'narrow' })
  assert.equal(replaceBlock(tree, id(1), newRoot).props.title, 'Other root')
  assert.throws(() => replaceBlock(tree, id(1), createBlock('site.heading', id(1))), TreeError)
})

test('tree: the validator accepts a complete legal page and reports each broken rule', () => {
  let tree = pageWith(
    headingOf(2, 'Title'),
    createBlock('site.rich_text', id(3), { content: { type: 'doc', content: [{ type: 'paragraph', content: [{ type: 'text', text: 'Hi', marks: [{ type: 'strong' }] }] }] } }),
    createBlock('site.image', id(4), { asset: validAsset }),
    createBlock('site.section', id(5), { tone: 'soft', width: 'narrow', spacing: 'roomy' }),
  )
  tree = insertBlock(tree, id(5), 'body', createBlock('site.card', id(6), { tone: 'soft', outlined: true }))
  tree = insertBlock(tree, id(6), 'body', headingOf(7, 'In the card'))
  assert.deepEqual(validateTree(tree, { assetIds: [7] }), { ok: true, errors: [] })
  assert.deepEqual(validateTree(tree, { assetIds: new Set([7]) }).ok, true)
  // the image must name an attachment the site has
  assert.equal(validateTree(tree).ok, true)
  assert.equal(validateTree(tree, { assetIds: [8] }).ok, false)
  // invalid props: blank heading, bad level, unknown property
  assert.equal(validateTree(updateBlockProps(tree, id(2), { text: '   ' })).ok, false)
  assert.equal(validateTree(updateBlockProps(tree, id(2), { text: '' })).ok, false)
  assert.equal(validateTree(updateBlockProps(tree, id(2), { text: 'ok', level: 5 })).ok, false)
  const withUnknownProp = JSON.parse(JSON.stringify(tree))
  withUnknownProp.slots.body[0].props.extra = true
  assert.ok(validateTree(withUnknownProp).errors.some((line) => line.includes('unknown property "extra"')))
  // images: alt is required unless decorative, and must be empty when decorative
  assert.equal(validateTree(updateBlockProps(tree, id(4), { asset: { attachment_id: 7, alt: ' ', decorative: false } }), { assetIds: [7] }).ok, false)
  assert.equal(validateTree(updateBlockProps(tree, id(4), { asset: { attachment_id: 7, alt: 'shown', decorative: true } }), { assetIds: [7] }).ok, false)
  assert.equal(validateTree(updateBlockProps(tree, id(4), { asset: { attachment_id: 7, alt: '', decorative: true } }), { assetIds: [7] }).ok, true)
  assert.equal(validateTree(updateBlockProps(tree, id(4), { asset: { attachment_id: 0, alt: 'x', decorative: false } })).ok, false)
  // a leaf with slots, a duplicated id, a bad id and a nested section are all reported
  const leafWithSlots = JSON.parse(JSON.stringify(tree))
  leafWithSlots.slots.body[0].slots = { body: [] }
  assert.equal(validateTree(leafWithSlots).ok, false)
  const duplicate = JSON.parse(JSON.stringify(tree))
  duplicate.slots.body[1].id = id(2)
  const duplicateErrors = validateTree(duplicate).errors
  assert.ok(duplicateErrors.some((line) => line.includes('used twice')))
  const badId = JSON.parse(JSON.stringify(tree))
  badId.slots.body[0].id = 'nope'
  assert.equal(validateTree(badId).ok, false)
  const nestedSection = JSON.parse(JSON.stringify(tree))
  nestedSection.slots.body[3].slots.body[0].slots.body[0] = createBlock('site.section', id(8))
  assert.ok(validateTree(nestedSection).errors.some((line) => line.includes('not allowed')))
  const unknownType = JSON.parse(JSON.stringify(tree))
  unknownType.slots.body[0].type = 'site.mystery'
  assert.ok(validateTree(unknownType).errors.some((line) => line.includes('unknown block type')))
  // wrong root types and non-object roots are refused without throwing
  assert.equal(validateTree(createBlock('site.heading', id(90))).ok, false)
  assert.equal(validateTree(null).ok, false)
  assert.equal(validateTree({}).ok, false)
  // the top-level block has the HTML form key, not only the tree props
  assert.deepEqual(validateTree(tree, { assetIds: [7] }).errors, [])
  assert.equal(WEBSITE_BLOCKS['site.heading'].label, 'Heading')
  assert.equal(blockLabel('site.heading'), 'Heading')
  assert.equal(blockLabel('site.other'), 'site.other')
  assert.equal(propLabel('tone'), 'Tone')
  assert.equal(propLabel('unknownProp'), 'unknownProp')
})

test('tree: child, node, rich-text, byte and depth limits are enforced', () => {
  // 200 children fit in one slot; the 201st insertion and a 201-child tree are refused
  let full = rootOf()
  for (let at = 0; at < 200; at += 1) {
    full = insertBlock(full, id(1), 'body', headingOf(1000 + at), at)
  }
  assert.equal(full.slots.body.length, 200)
  assert.throws(() => insertBlock(full, id(1), 'body', headingOf(5000)), /at the most/)
  const tooMany = JSON.parse(JSON.stringify(full))
  tooMany.slots.body.push(headingOf(5001))
  assert.ok(validateTree(tooMany).errors.some((line) => line.includes('at the most')))
  // node limit: 2000 blocks across the tree fit; one more is refused by insertBlock
  let big = rootOf()
  const sections = []
  for (let at = 0; at < 9; at += 1) {
    const section = createBlock('site.section', id(6000 + at))
    big = insertBlock(big, id(1), 'body', section)
    sections.push(section.id)
  }
  for (const [sectionAt, sectionId] of sections.entries()) {
    for (let at = 0; at < 200; at += 1) {
      big = insertBlock(big, sectionId, 'body', headingOf(10000 + sectionAt * 200 + at))
    }
  }
  // root 1 + 9 sections + 1800 headings = 1810; a tenth section of 189 headings makes 2000 exactly
  let tenth = createBlock('site.section', id(6009))
  big = insertBlock(big, id(1), 'body', tenth)
  for (let at = 0; at < 189; at += 1) {
    big = insertBlock(big, id(6009), 'body', headingOf(6500 + at))
  }
  assert.equal(blocksInOrder(big).length, 2000)
  assert.throws(() => insertBlock(big, id(6009), 'body', headingOf(6999)), /blocks at the most/)
  // rich text nodes across the page: each document is small, the total is over 2000
  const breaks = (count) => ({ type: 'doc', content: [{ type: 'paragraph', content: Array.from({ length: count }, () => ({ type: 'hard_break' })) }] })
  let rich = pageWith(
    createBlock('site.rich_text', id(2), { content: breaks(1000) }),
    createBlock('site.rich_text', id(3), { content: breaks(1000) }),
  )
  assert.ok(validateTree(rich).errors.some((line) => line.includes('rich-text nodes')))
  rich = updateBlockProps(rich, id(3), { content: breaks(996) })
  assert.deepEqual(validateTree(rich).errors, [])
  // encoded tree bytes: two large valid text nodes fit in 2000 rich nodes but exceed 1 MiB together
  const huge = { type: 'doc', content: Array.from({ length: 120 }, () => ({ type: 'paragraph', content: [{ type: 'text', text: 'x'.repeat(16384) }] })) }
  assert.throws(() => insertBlock(rootOf(), id(1), 'body', createBlock('site.rich_text', id(2), { content: huge })), /larger than the server accepts/)
  const wide = rootOf()
  wide.slots.body.push(createBlock('site.rich_text', id(2), { content: huge }))
  assert.equal(validateTree(wide).ok, false)
  assert.ok(validateTree(wide).errors.some((line) => line.includes('larger than the server accepts')))
  // a deeper synthetic registry exercises the depth limit that the website registry cannot reach
  const boxes = createTreeKit(
    {
      rootbox: { name: 'rootbox', label: 'Root', slots: ['body'], children: { body: ['box', 'leaf'] }, defaults: { name: 'Root' }, props: { name: { kind: 'text', min: 1, max: 20, nonBlank: true } } },
      box: { name: 'box', label: 'Box', slots: ['body'], children: { body: ['box', 'leaf'] }, defaults: { name: 'Box' }, props: { name: { kind: 'text', min: 1, max: 20, nonBlank: true } } },
      leaf: { name: 'leaf', label: 'Leaf', slots: [], defaults: { text: 'Leaf' }, props: { text: { kind: 'text', min: 1, max: 20, nonBlank: true } } },
    },
    { rootType: 'rootbox', limits: { ...DEFAULT_LIMITS, depth: 4 } },
  )
  let boxesTree = boxes.createBlock('rootbox', id(1), { name: 'root' })
  boxesTree = boxes.insertBlock(boxesTree, id(1), 'body', boxes.createBlock('box', id(2), { name: 'a' }))
  boxesTree = boxes.insertBlock(boxesTree, id(2), 'body', boxes.createBlock('box', id(3), { name: 'b' }))
  boxesTree = boxes.insertBlock(boxesTree, id(3), 'body', boxes.createBlock('box', id(4), { name: 'c' }))
  assert.deepEqual(boxes.validateTree(boxesTree).errors, [])
  assert.throws(() => boxes.insertBlock(boxesTree, id(4), 'body', boxes.createBlock('leaf', id(5))), /levels deep/)
  const tooDeep = JSON.parse(JSON.stringify(boxesTree))
  tooDeep.slots.body[0].slots.body[0].slots.body[0].slots.body.push(boxes.createBlock('leaf', id(6)))
  assert.ok(boxes.validateTree(tooDeep).errors.some((line) => line.includes('levels deep')))
  // moving into one's own subtree is refused by the generic kit, even where the type would be legal
  const boxesOrder = createReorderKit(boxes)
  const self = boxesOrder.planDrop(boxesTree, {
    blockId: id(2),
    fromParentId: id(1),
    fromSlot: 'body',
    fromIds: [id(2)],
    toParentId: id(3),
    toSlot: 'body',
    toIds: [id(3), id(2)],
  })
  assert.equal(self.ok, false)
  assert.match(self.reason, /inside itself/)
  assert.throws(() => boxes.moveBlockTo(boxesTree, id(2), id(3), 'body', 0), /inside itself/)
  // changing sizes with a synthetic limit catches the byte limit at the kit's own threshold
  const tiny = createTreeKit(WEBSITE_BLOCKS, { rootType: 'site.page', limits: { ...DEFAULT_LIMITS, tree_bytes: 300 } })
  assert.equal(tiny.validateTree(tiny.createBlock('site.page', id(1))).ok, true)
  assert.equal(tiny.validateTree(pageWith(headingOf(2, 'Some long heading text'), headingOf(3, 'More text here'))).ok, false)
})

test('tree: plainTextProblems reports the plain-text rules in bytes as the server counts them', () => {
  assert.deepEqual(plainTextProblems('Acme', { min: 1, max: 200, nonBlank: true }), [])
  assert.deepEqual(plainTextProblems('', { min: 1, max: 200, nonBlank: true }), ['must not be empty.'])
  assert.deepEqual(plainTextProblems('   ', { min: 1, max: 200, nonBlank: true }), ['must not be only spaces.'])
  assert.deepEqual(plainTextProblems('a', { max: 0 }), ['must be 0 bytes at the most.'])
  assert.deepEqual(plainTextProblems('ab', { max: 1 }), ['must be 1 bytes at the most.'])
  assert.notDeepEqual(plainTextProblems('a\u0007b', { max: 20 }), [])
  assert.notDeepEqual(plainTextProblems('a\nb', { max: 20 }), [])
  assert.notDeepEqual(plainTextProblems(7, {}), [])
  assert.deepEqual(plainTextProblems('ok\ttext', { max: 20 }), [])
  // lengths are UTF-8 bytes: two-byte letters count twice
  assert.deepEqual(plainTextProblems('é'.repeat(60), { max: 120 }), [])
  assert.notDeepEqual(plainTextProblems('é'.repeat(61), { max: 120 }), [])
  assert.deepEqual(plainTextProblems('ok', { min: 3 }), ['must be at least 3 bytes.'])
})

test('page: URL paths normalise to the stored form and report what cannot be a path', () => {
  assert.equal(normalizeUrlPath(' About/Team/ '), '/about/team')
  assert.equal(normalizeUrlPath('about'), '/about')
  assert.equal(normalizeUrlPath('/'), '/')
  assert.equal(normalizeUrlPath(''), '')
  assert.equal(normalizeUrlPath(' / '), '/')
  assert.equal(normalizeUrlPath('A//B/'), '/a//b')
  assert.equal(normalizeUrlPath('/About?x=1'), '/about?x=1')
  assert.equal(normalizeUrlPath('a b'), '/a b')
  for (const good of ['/', '/about', '/about-us', '/a/b-2/c9', '/a--b', `/${'a'.repeat(119)}`]) {
    assert.deepEqual(urlPathProblems(good), [], good)
  }
  for (const bad of ['', '/About', '/about/', '/a//b', '/a/../b', '/a b', '/about?x=1', '/a_b', 'about', '//a', '/-a', '/a-', '/a--', '/a.', '/a-/b', `/${'a'.repeat(120)}`]) {
    assert.notDeepEqual(urlPathProblems(bad), [], bad)
  }
  assert.notDeepEqual(urlPathProblems(null), [])
  assert.deepEqual(urlPathProblems(normalizeUrlPath(' About/Team/ ')), [])
})

test('page: page content has the exact envelope, and pageProblems gathers name, path and tree problems', () => {
  let root = pageWith(headingOf(2, 'Title'), createBlock('site.image', id(3), { asset: validAsset }))
  assert.deepEqual(pageProblems({ name: 'Home', urlPath: '/', root, assetIds: [7] }), [])
  assert.ok(pageProblems({ name: '  ', urlPath: '/', root, assetIds: [7] }).some((line) => line.startsWith('Page name')))
  assert.ok(pageProblems({ name: 'a'.repeat(121), urlPath: '/', root, assetIds: [7] }).some((line) => line.startsWith('Page name')))
  assert.ok(!pageProblems({ name: 'a'.repeat(120), urlPath: '/', root, assetIds: [7] }).some((line) => line.startsWith('Page name')))
  assert.ok(pageProblems({ name: 'Home', urlPath: '/Home', root, assetIds: [7] }).some((line) => line.startsWith('URL path')))
  assert.ok(pageProblems({ name: 'Home', urlPath: '/', root, assetIds: [8] }).some((line) => line.includes("site's assets")))
  root = updateBlockProps(root, id(2), { text: '' })
  assert.equal(pageProblems({ name: 'Home', urlPath: '/', root }).some((line) => line.includes('props.text')), true)

  let good = pageWith(headingOf(2, 'Title'), createBlock('site.image', id(3), { asset: validAsset }))
  const content = buildPageContent({ name: 'Home', urlPath: '/', root: good })
  assert.deepEqual(content, {
    format: 'strata.page',
    formatVersion: 1,
    name: 'Home',
    url_path: '/',
    tree: { format: 'strata.blocks', formatVersion: 1, root: good },
  })
  assert.notEqual(content.tree.root, good)
  content.tree.root.slots.body[0].props.text = 'Mutated copy'
  assert.equal(findBlock(good, id(2)).props.text, 'Title')
  assert.deepEqual(contentProblems(buildPageContent({ name: 'Home', urlPath: '/', root: good }), [7]), [])
  assert.notDeepEqual(contentProblems(null), [])
  assert.notDeepEqual(contentProblems({ ...content, format: 'strata.other' }), [])
  assert.notDeepEqual(contentProblems({ ...content, formatVersion: 2 }), [])
  assert.notDeepEqual(contentProblems({ ...content, tree: null }), [])
  assert.notDeepEqual(contentProblems({ ...content, tree: { ...content.tree, format: 'strata.other' } }), [])
  assert.notDeepEqual(contentProblems({ ...content, tree: { ...content.tree, formatVersion: 2 } }), [])
  assert.notDeepEqual(contentProblems({ ...content, tree: { ...content.tree, root: null } }), [])
  assert.notDeepEqual(contentProblems({ ...content, name: ' ' }), [])
  assert.notDeepEqual(contentProblems({ ...content, url_path: '/Bad Path' }), [])
  assert.notDeepEqual(contentProblems(buildPageContent({ name: 'Home', urlPath: '/', root: good }), [8]), [])
})

test('reorder: a valid drag proposal becomes the same move as the ordinary command, and bad ones are refused', () => {
  const tree = pageWith(headingOf(2, 'A'), headingOf(3, 'B'), headingOf(4, 'C'))
  const before = [id(2), id(3), id(4)]
  const cases = [
    { after: [id(4), id(2), id(3)], block: id(4), index: 0 },
    { after: [id(2), id(4), id(3)], block: id(3), index: 2 },
    { after: [id(3), id(4), id(2)], block: id(2), index: 2 },
    { after: [id(3), id(2), id(4)], block: id(2), index: 1 },
  ]
  for (const one of cases) {
    const plan = pageReorder.planReorder(tree, id(1), 'body', before, one.after)
    assert.equal(plan.ok, true, one.after.join(','))
    assert.deepEqual(plan.move, { id: one.block, parentId: id(1), slot: 'body', index: one.index })
    const applied = moveBlockTo(tree, plan.move.id, plan.move.parentId, plan.move.slot, plan.move.index)
    assert.deepEqual(applied.slots.body.map((block) => block.id), one.after)
    assert.deepEqual(applied, moveBlockBy(tree, one.block, one.index - before.indexOf(one.block)))
  }
  assert.deepEqual(pageReorder.planReorder(tree, id(1), 'body', before, before), { ok: true, move: null })
  const refused = [
    [id(2), id(3), id(99)],
    [id(2), id(2), id(3)],
    [id(2), id(3)],
    [id(2), id(3), id(4), id(99)],
    [id(3), id(2), id(99)],
    ['a', 'b', 'c'],
    null,
  ]
  for (const after of refused) {
    const plan = pageReorder.planReorder(tree, id(1), 'body', before, after)
    assert.equal(plan.ok, false, String(after))
    assert.equal(typeof plan.reason, 'string')
    assert.ok(plan.reason.length > 0)
  }
  // a stale "before" order, a wrong slot and a missing parent are refused too
  assert.equal(pageReorder.planReorder(tree, id(1), 'body', [id(3), id(2), id(4)], [id(4), id(2), id(3)]).ok, false)
  assert.equal(pageReorder.planReorder(tree, id(1), 'nope', before, [id(4), id(2), id(3)]).ok, false)
  assert.equal(pageReorder.planReorder(tree, id(77), 'body', before, [id(4), id(2), id(3)]).ok, false)
  // a proposed order that needs two moves is not one move
  assert.equal(pageReorder.planReorder(tree, id(1), 'body', before, [id(4), id(3), id(2)]).ok, false)
})

test('reorder: cross-slot drops are checked for legal destination, same set, self-subtree and limits', () => {
  // root [A, section [card [B]]]
  let tree = pageWith(headingOf(2, 'A'), createBlock('site.section', id(3)))
  tree = insertBlock(tree, id(3), 'body', createBlock('site.card', id(4)))
  tree = insertBlock(tree, id(4), 'body', headingOf(5, 'B'))
  // lift B out of the card into the root at position 1: root was [2, 3], becomes [2, 5, 3]
  const lift = pageReorder.planDrop(tree, { blockId: id(5), fromParentId: id(4), fromSlot: 'body', fromIds: [id(5)], toParentId: id(1), toSlot: 'body', toIds: [id(2), id(5), id(3)] })
  assert.deepEqual(lift, { ok: true, move: { id: id(5), parentId: id(1), slot: 'body', index: 1 } })
  const lifted = moveBlockTo(tree, lift.move.id, lift.move.parentId, lift.move.slot, lift.move.index)
  assert.deepEqual(lifted.slots.body.map((block) => block.id), [id(2), id(5), id(3)])
  assert.deepEqual(findBlock(lifted, id(4)).slots.body, [])
  // put A into the card's body before B → the card body becomes [A, B]
  const put = pageReorder.planDrop(tree, { blockId: id(2), fromParentId: id(1), fromSlot: 'body', fromIds: [id(2), id(3)], toParentId: id(4), toSlot: 'body', toIds: [id(2), id(5)] })
  assert.deepEqual(put, { ok: true, move: { id: id(2), parentId: id(4), slot: 'body', index: 0 } })
  assert.deepEqual(moveBlockTo(tree, put.move.id, put.move.parentId, put.move.slot, put.move.index).slots.body.map((block) => block.id), [id(3)])
  // wrong destination sets, unknown ids, duplicates, stale sources and wrong slots are refused
  const base = { blockId: id(5), fromParentId: id(4), fromSlot: 'body', fromIds: [id(5)], toParentId: id(1), toSlot: 'body', toIds: [id(2), id(5), id(3)] }
  for (const broken of [
    { ...base, toIds: [id(2), id(3)] },
    { ...base, toIds: [id(2), id(5), id(3), id(99)] },
    { ...base, toIds: [id(2), id(5), id(5), id(3)] },
    { ...base, toIds: [id(2), id(7), id(3)] },
    { ...base, toIds: [id(2), id(5)] },
    { ...base, fromIds: [id(4)] },
    { ...base, fromIds: [id(5), id(2)] },
    { ...base, toSlot: 'nope' },
    { ...base, fromParentId: id(77) },
    { ...base, toParentId: id(77) },
    { ...base, blockId: id(77) },
    { ...base, blockId: id(1) },
    { ...base, toIds: null },
  ]) {
    const plan = pageReorder.planDrop(tree, broken)
    assert.equal(plan.ok, false, JSON.stringify(broken))
    assert.ok(plan.reason.length > 0)
  }
  // a section cannot be dropped into a card's body (here the card is not inside that section)
  const outside = pageWith(createBlock('site.section', id(30)), createBlock('site.card', id(31)))
  const illegal = pageReorder.planDrop(outside, { blockId: id(30), fromParentId: id(1), fromSlot: 'body', fromIds: [id(30), id(31)], toParentId: id(31), toSlot: 'body', toIds: [id(30)] })
  assert.equal(illegal.ok, false)
  assert.match(illegal.reason, /cannot go/)
  // a section dropped into its own subtree is refused as moving inside itself
  const insideSelf = pageReorder.planDrop(tree, { blockId: id(3), fromParentId: id(1), fromSlot: 'body', fromIds: [id(2), id(3)], toParentId: id(4), toSlot: 'body', toIds: [id(5), id(3)] })
  assert.equal(insideSelf.ok, false)
  assert.match(insideSelf.reason, /inside itself/)
  // a drop that changes nothing says so without refusing
  assert.deepEqual(pageReorder.planDrop(tree, { blockId: id(5), fromParentId: id(4), fromSlot: 'body', fromIds: [id(5)], toParentId: id(4), toSlot: 'body', toIds: [id(5)] }), { ok: true, move: null })
  // the limits are the kit's: with a child limit of 2, a cross-slot drop into a full slot is refused
  const tight = createTreeKit(WEBSITE_BLOCKS, { rootType: 'site.page', limits: { ...limits, children: 2 } })
  const tightReorder = createReorderKit(tight)
  let tightTree = tight.createBlock('site.page', id(1))
  tightTree = tight.insertBlock(tightTree, id(1), 'body', tight.createBlock('site.section', id(11)))
  tightTree = tight.insertBlock(tightTree, id(1), 'body', tight.createBlock('site.heading', id(2)))
  tightTree = tight.insertBlock(tightTree, id(11), 'body', tight.createBlock('site.heading', id(3)))
  tightTree = tight.insertBlock(tightTree, id(11), 'body', tight.createBlock('site.heading', id(4)))
  const overfull = tightReorder.planDrop(tightTree, { blockId: id(3), fromParentId: id(11), fromSlot: 'body', fromIds: [id(3), id(4)], toParentId: id(1), toSlot: 'body', toIds: [id(3), id(11), id(2)] })
  assert.equal(overfull.ok, false)
  assert.match(overfull.reason, /at the most/)
  assert.equal(tightReorder.planReorder(tightTree, id(11), 'body', [id(3), id(4)], [id(4), id(3)]).ok, true)
  assert.throws(() => tight.insertBlock(tightTree, id(1), 'body', tight.createBlock('site.heading', id(6))), /at the most/)
})

test('undo/redo: committed tree commands are undone and redone, and a new change drops the redo path', () => {
  const start = rootOf()
  const history = useTree(start)
  assert.equal(history.root.value, start)
  assert.equal(history.canUndo.value, false)
  assert.equal(history.canRedo.value, false)
  assert.equal(history.undo(), false)
  assert.equal(history.redo(), false)
  const inserted = insertBlock(history.root.value, id(1), 'body', headingOf(2, 'A'))
  assert.equal(history.commit(inserted), true)
  assert.equal(history.commit(inserted), false)
  assert.equal(history.canUndo.value, true)
  const edited = updateBlockProps(history.root.value, id(2), { text: 'Changed' })
  assert.equal(history.commit(edited), true)
  assert.equal(history.commit(null), false)
  assert.equal(history.undo(), true)
  assert.deepEqual(history.root.value, inserted)
  assert.equal(history.canRedo.value, true)
  assert.equal(history.undo(), true)
  assert.deepEqual(history.root.value, start)
  assert.equal(history.canUndo.value, false)
  assert.equal(history.undo(), false)
  assert.equal(history.redo(), true)
  assert.deepEqual(history.root.value, inserted)
  assert.equal(history.redo(), true)
  assert.deepEqual(history.root.value, edited)
  assert.equal(history.canRedo.value, false)
  assert.equal(history.redo(), false)
  // going back and making a fresh change throws away what was ahead
  history.undo()
  history.undo()
  const other = insertBlock(history.root.value, id(1), 'body', headingOf(3, 'B'))
  assert.equal(history.commit(other), true)
  assert.equal(history.canRedo.value, false)
  assert.equal(history.redo(), false)
  assert.deepEqual(history.root.value.slots.body.map((block) => block.id), [id(3)])
  // undo restores the previous snapshot unchanged, and reset clears both stacks
  assert.deepEqual(history.root.value, other)
  assert.equal(history.undo(), true)
  assert.deepEqual(history.root.value, start)
  history.reset(other)
  assert.deepEqual(history.root.value, other)
  assert.equal(history.canUndo.value, false)
  assert.equal(history.canRedo.value, false)
  // the stack is capped at its limit
  const capped = useTree(start, 2)
  const one = insertBlock(start, id(1), 'body', headingOf(2, 'one'))
  const two = insertBlock(one, id(1), 'body', headingOf(3, 'two'))
  const three = insertBlock(two, id(1), 'body', headingOf(4, 'three'))
  assert.equal(capped.commit(one), true)
  assert.equal(capped.commit(two), true)
  assert.equal(capped.commit(three), true)
  assert.equal(capped.undo(), true)
  assert.deepEqual(capped.root.value, two)
  assert.equal(capped.undo(), true)
  assert.deepEqual(capped.root.value, one)
  assert.equal(capped.canUndo.value, false)
})

test('website blocks: token maps and image URLs are the literals the canvas and server use', () => {
  const heading = headingOf(2, 'Title')
  heading.props.tone = 'accent'
  assert.deepEqual(previewClasses(heading), ['wb-heading', 'wb-tone-accent'])
  assert.deepEqual(previewClasses(createBlock('site.section', id(20), { tone: 'soft', width: 'narrow', spacing: 'roomy' })), ['wb-section', 'wb-tone-soft', 'wb-width-narrow', 'wb-spacing-roomy'])
  assert.deepEqual(previewClasses(createBlock('site.card', id(21), { tone: 'soft', outlined: true })), ['wb-card', 'wb-tone-soft', 'wb-outlined'])
  assert.deepEqual(previewClasses(createBlock('site.image', id(22), { width: 'wide' })), ['wb-picture', 'wb-image-wide'])
  assert.deepEqual(previewClasses(createBlock('site.rich_text', id(23))), ['wb-richtext'])
  assert.deepEqual(previewClasses(null), [])
  assert.deepEqual(previewClasses({ type: 'site.page' }), [])
  assert.equal(assetImageUrl(1, 7), '/api/studio/sites/1/assets/7')
  assert.equal(assetImageUrl(12, 34), '/api/studio/sites/12/assets/34')
  assert.ok(Object.values(WEBSITE_BLOCKS).every((one) => typeof one.name === 'string' && typeof one.label === 'string'))
})
