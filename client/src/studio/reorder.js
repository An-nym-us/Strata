// The Studio drag adapter. Sortable only ever reorders a local list of ids; this module checks
// the slot order before the drag and the proposed ids after it against the real tree, and turns
// a valid drop into an ordinary move command (or refuses it with a reason). The DOM list is
// never the document: the caller applies the command with the tree's own moveBlockTo.

function isRecord(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value)
}

function sameIds(left, right) {
  return left.length === right.length && left.every((id, at) => id === right[at])
}

function sameSet(left, right) {
  const set = new Set(left)
  return set.size === right.length && right.every((id) => set.has(id))
}

function refuse(reason) {
  return { ok: false, reason }
}

// A tree kit from createTreeKit: its registry, limits, lookups and accepted child kinds are used
// to verify that the destination is legal without touching the tree.
// review: opus: drag adapter is the only bridge from the DOM order to a move command; verify bad id sets and cross-slot bounds stay refused.
export function createReorderKit(kit) {
  const { acceptsChild, contains, depthOf, findBlock, heightOf, limits } = kit

  // A drop that names the dragged block and the order of its source and destination slots after
  // the drag. Returns { ok: true, move } (move may be null for a drop that changed nothing) or
  // { ok: false, reason }. `move` is { id, parentId, slot, index } for moveBlockTo.
  const planDrop = (root, drop) => {
    if (!isRecord(root)) {
      return refuse('The page has no root block.')
    }
    if (!isRecord(drop) || typeof drop.blockId !== 'string') {
      return refuse('The drag did not say which block was moved.')
    }
    const { blockId, fromParentId, fromSlot, toParentId, toSlot, fromIds, toIds } = drop
    if (!Array.isArray(fromIds) || !Array.isArray(toIds)) {
      return refuse('The drag did not name the blocks of its slots in order.')
    }
    if (new Set(fromIds).size !== fromIds.length || new Set(toIds).size !== toIds.length) {
      return refuse('A block would appear twice in a slot.')
    }
    const block = findBlock(root, blockId)
    if (!block) {
      return refuse('The dragged block is no longer in the page.')
    }
    if (blockId === root.id) {
      return refuse('The page root cannot be moved.')
    }
    const fromParent = findBlock(root, fromParentId)
    const fromList = fromParent && isRecord(fromParent.slots) && Array.isArray(fromParent.slots[fromSlot]) ? fromParent.slots[fromSlot] : null
    if (!fromList) {
      return refuse('The slot the block was dragged from is no longer there.')
    }
    if (!sameIds(fromList.map((child) => child.id), fromIds) || fromIds.filter((id) => id === blockId).length !== 1) {
      return refuse('The slot changed while the block was being dragged, so the block was put back.')
    }
    const toParent = findBlock(root, toParentId)
    const toList = toParent && isRecord(toParent.slots) && Array.isArray(toParent.slots[toSlot]) ? toParent.slots[toSlot] : null
    if (!toList) {
      return refuse('The place the block was dropped on cannot hold blocks.')
    }
    if (toParentId === blockId || contains(block, toParentId)) {
      return refuse('A block cannot be moved inside itself.')
    }
    if (!acceptsChild(toParent.type, toSlot, block.type)) {
      return refuse('That kind of block cannot go in this slot.')
    }
    const sameSlot = fromParentId === toParentId && fromSlot === toSlot
    if (sameSlot) {
      if (fromIds.length !== toIds.length || !sameSet(fromIds, toIds)) {
        return refuse('The dropped order does not match the blocks of this slot.')
      }
      if (sameIds(fromIds, toIds)) {
        return { ok: true, move: null }
      }
      return { ok: true, move: { id: blockId, parentId: toParentId, slot: toSlot, index: toIds.indexOf(blockId) } }
    }
    const destination = toList.map((child) => child.id)
    const others = toIds.filter((id) => id !== blockId)
    if (toIds.filter((id) => id === blockId).length !== 1 || others.length !== destination.length || !sameSet(others, destination)) {
      return refuse('The blocks of the drop slot changed while dragging, so nothing was moved.')
    }
    if (destination.length + 1 > limits.children) {
      return refuse(`A slot holds ${limits.children} blocks at the most.`)
    }
    if (depthOf(root, toParentId) + heightOf(block) > limits.depth) {
      return refuse(`A block tree is ${limits.depth} levels deep at the most.`)
    }
    return { ok: true, move: { id: blockId, parentId: toParentId, slot: toSlot, index: toIds.indexOf(blockId) } }
  }

  // A reorder within one slot, naming the slot's ids before and after the drag. The block that
  // moved is found from the two orders, and the drop is then checked by planDrop like any other.
  const planReorder = (root, parentId, slot, beforeIds, proposedIds) => {
    if (!isRecord(root)) {
      return refuse('The page has no root block.')
    }
    if (!Array.isArray(beforeIds) || !Array.isArray(proposedIds)) {
      return refuse('The drag did not name the blocks of the slot in order.')
    }
    if (new Set(beforeIds).size !== beforeIds.length || new Set(proposedIds).size !== proposedIds.length) {
      return refuse('A block would appear twice in the slot.')
    }
    const parent = findBlock(root, parentId)
    const children = parent && isRecord(parent.slots) && Array.isArray(parent.slots[slot]) ? parent.slots[slot] : null
    if (!children) {
      return refuse('The slot is no longer there.')
    }
    if (!sameIds(children.map((child) => child.id), beforeIds)) {
      return refuse('The slot changed while the block was being dragged, so the block was put back.')
    }
    if (beforeIds.length !== proposedIds.length || !sameSet(beforeIds, proposedIds)) {
      return refuse('The dropped order does not match the blocks of this slot.')
    }
    if (sameIds(beforeIds, proposedIds)) {
      return { ok: true, move: null }
    }
    const first = beforeIds.findIndex((id, at) => id !== proposedIds[at])
    if (first < 0) {
      return { ok: true, move: null }
    }
    // Moving either the block that left its place or the one that took it can explain the order;
    // testing each simulation picks the one move that really yields the proposed ids.
    const explains = (id) => {
      if (typeof id !== 'string') {
        return false
      }
      const rest = beforeIds.filter((other) => other !== id)
      rest.splice(proposedIds.indexOf(id), 0, id)
      return sameIds(rest, proposedIds)
    }
    let moved = explains(beforeIds[first]) ? beforeIds[first] : ''
    if (!moved && explains(proposedIds[first])) {
      moved = proposedIds[first]
    }
    if (!moved) {
      return refuse('The dropped order is not one move of a single block.')
    }
    return planDrop(root, {
      blockId: moved,
      fromParentId: parentId,
      fromSlot: slot,
      fromIds: beforeIds,
      toParentId: parentId,
      toSlot: slot,
      toIds: proposedIds,
    })
  }

  return { planDrop, planReorder }
}
