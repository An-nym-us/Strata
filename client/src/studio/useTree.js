// Undo and redo for the block tree: a small stack around a Vue ref. Every committed tree command
// is one step; undoing and then committing a new change drops the steps that were ahead. The
// root is a shallow ref: a command always returns a whole new tree, and a deep proxy of every
// block would only cost time.
import { computed, shallowRef } from 'vue'

const HISTORY_LIMIT = 100

// review: opus: undo/redo stack is bounded and commits whole immutable trees; deleting or moving after undo must not corrupt history.
export function useTree(initialRoot, limit = HISTORY_LIMIT) {
  const root = shallowRef(initialRoot)
  const past = shallowRef([])
  const future = shallowRef([])
  const most = Number.isInteger(limit) && limit > 0 ? limit : HISTORY_LIMIT

  // Takes a new tree from a command as the next step. An unchanged tree makes no step.
  const commit = (next) => {
    if (next === undefined || next === null || next === root.value) {
      return false
    }
    const kept = [...past.value, root.value]
    if (kept.length > most) {
      kept.shift()
    }
    past.value = kept
    future.value = []
    root.value = next
    return true
  }

  const undo = () => {
    if (!past.value.length) {
      return false
    }
    future.value = [...future.value, root.value]
    root.value = past.value[past.value.length - 1]
    past.value = past.value.slice(0, -1)
    return true
  }

  const redo = () => {
    if (!future.value.length) {
      return false
    }
    const kept = [...past.value, root.value]
    if (kept.length > most) {
      kept.shift()
    }
    past.value = kept
    root.value = future.value[future.value.length - 1]
    future.value = future.value.slice(0, -1)
    return true
  }

  // A new document (a reload, rollback or another page): the old steps no longer belong to it.
  const reset = (next) => {
    past.value = []
    future.value = []
    root.value = next
  }

  return { root, canUndo: computed(() => past.value.length > 0), canRedo: computed(() => future.value.length > 0), commit, undo, redo, reset }
}
