// Lists of any length on one screen: which records of a search are held in the browser, and which lines of
// the table are drawn. A search is read a chunk at a time, where the person looks; its records are found
// again by their ids, asked for once, so that the order stands still while one scrolls and is worked out once.
import { markRaw, reactive } from 'vue'

import { api } from './api.js'

export const CHUNK = 80 // records read at a time
export const MOST = 100000 // lines one can scroll through; the arrows go on to the ones after them
const KEPT = 4000 // records held of one search: those farthest from where one looks go first

// The records one search finds, from the one at `base` on. `total`: how many it finds in all, as far as is
// known; `loaded`: the records held, by their place after `base`; `ids`: those of all, once they were asked for.
export function newStretch({ domain, order, base = 0, total = 0, at = 0, records = [] }) {
  return reactive({ domain: markRaw(domain), order, base, total, more: false, loaded: new Map(records.map((record, index) => [at + index, record])), ids: null, asking: markRaw({ ids: null, chunks: new Set() }) })
}

export const lengthOf = (stretch) => Math.min(Math.max(0, stretch.total - stretch.base), MOST)

export function stretchReader(model, names) {
  // The ids of all its records. How many there are is then known too, as far as one can scroll.
  const readIds = (stretch) => {
    stretch.asking.ids = stretch.asking.ids || (async () => {
      const { ids, more } = await api.model(model, 'search', { domain: stretch.domain, limit: MOST, offset: stretch.base, order: stretch.order })
      for (const [at, record] of stretch.loaded) {
        if (record.id !== ids[at]) {
          stretch.loaded.delete(at) // others came or went since it was read
        }
      }
      stretch.ids = markRaw(ids)
      stretch.more = more
      stretch.total = more ? Math.max(stretch.total, stretch.base + ids.length) : stretch.base + ids.length
      return ids
    })().catch((problem) => {
      stretch.asking.ids = null // the next look asks again
      throw problem
    })
    return stretch.asking.ids
  }

  const letGo = (stretch, middle) => {
    if (stretch.loaded.size > KEPT) {
      for (const at of [...stretch.loaded.keys()]) {
        if (Math.abs(at - middle) > KEPT / 2) {
          stretch.loaded.delete(at)
        }
      }
    }
  }

  // Reads the records from `from` up to `to` that are not held, whole chunks at a time.
  async function need(stretch, from, to) {
    const ids = await readIds(stretch)
    const chunks = []
    for (let chunk = Math.floor(from / CHUNK); chunk * CHUNK < Math.min(to, ids.length); chunk += 1) {
      const places = Array.from({ length: Math.min(CHUNK, ids.length - chunk * CHUNK) }, (_, index) => chunk * CHUNK + index)
      if (!stretch.asking.chunks.has(chunk) && places.some((at) => !stretch.loaded.has(at))) {
        chunks.push({ chunk, places })
      }
    }
    await Promise.all(chunks.map(async ({ chunk, places }) => {
      stretch.asking.chunks.add(chunk)
      try {
        const { records } = await api.model(model, 'search', { domain: [['id', 'in', places.map((at) => ids[at])]], fields: names, limit: CHUNK, active_test: false })
        const found = new Map(records.map((record) => [record.id, record]))
        places.forEach((at) => stretch.loaded.set(at, found.get(ids[at]) || { id: ids[at], gone: true }))
      } finally {
        stretch.asking.chunks.delete(chunk)
      }
    }))
    letGo(stretch, (from + to) / 2)
  }

  return { readIds, need }
}

// A record just made, put before all others or after them.
export function putRecord(stretch, record, first) {
  const at = first ? 0 : lengthOf(stretch)
  if (first) {
    const moved = [...stretch.loaded].map(([place, one]) => [place + 1, one])
    stretch.loaded.clear()
    moved.forEach(([place, one]) => stretch.loaded.set(place, one))
  }
  stretch.loaded.set(at, record)
  stretch.total += 1
  if (stretch.ids) {
    stretch.ids = markRaw(first ? [record.id, ...stretch.ids] : [...stretch.ids, record.id])
  }
}

// The records held, in their order, with `undefined` where some are missing between two of them.
export function recordsHeld(stretch) {
  const out = []
  let last = null
  for (const at of [...stretch.loaded.keys()].sort((one, other) => one - other)) {
    if (last !== null && at > last + 1) {
      out.push(undefined)
    }
    out.push(stretch.loaded.get(at))
    last = at
  }
  return out
}

// How many lines a part of the table takes: a group has one of its own, and one at its end when it is
// longer than can be scrolled through. `part`: { group (null when nothing is grouped), stretch (null when closed) }.
const tooLong = (part) => Boolean(part.group && part.stretch && part.stretch.total > MOST)
const linesOf = (part) => (part.group ? 1 : 0) + (part.stretch ? lengthOf(part.stretch) : 0) + (tooLong(part) ? 1 : 0)
export const lineCount = (parts) => parts.reduce((sum, part) => sum + linesOf(part), 0)

// The lines from `from` up to `to`: { kind: 'group' | 'record' | 'more', key, part, at, record }. A record
// that is not held yet has none: its line is drawn empty until it is.
export function linesBetween(parts, from, to) {
  const out = []
  let start = 0
  parts.forEach((part, index) => {
    const size = linesOf(part)
    const heads = part.group ? 1 : 0
    for (let line = Math.max(from - start, 0); line < Math.min(to - start, size); line += 1) {
      const at = line - heads
      if (at < 0) {
        out.push({ kind: 'group', key: `g${index}`, part })
      } else if (at >= lengthOf(part.stretch)) {
        out.push({ kind: 'more', key: `g${index}m`, part })
      } else {
        const record = part.stretch.loaded.get(at)
        out.push({ kind: 'record', key: record ? `g${index}r${record.id}` : `g${index}at${at}`, part, at, record })
      }
    }
    start += size
  })
  return out
}

// What of each part is drawn and not held: { stretch, from, to }.
export function missingAmong(lines) {
  const found = new Map()
  for (const { kind, part, at, record } of lines) {
    if (kind === 'record' && !record) {
      const one = found.get(part.stretch) || { stretch: part.stretch, from: at, to: at }
      found.set(part.stretch, { stretch: part.stretch, from: Math.min(one.from, at), to: Math.max(one.to, at + 1) })
    }
  }
  return [...found.values()]
}
