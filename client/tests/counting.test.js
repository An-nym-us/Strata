// Unit tests of counting a view's records: to 10,000 and no further until somebody asks.
import assert from 'node:assert/strict'
import { test } from 'node:test'

Object.defineProperty(globalThis, 'localStorage', { configurable: true, value: { getItem: () => null, setItem: () => {} } })

const { api } = await import('../src/server/api.js')
const { useCount } = await import('../src/search/counting.js')

test('a count stops at 10,000, goes on when asked, and stays whole for the same question', async () => {
  const there = { big: 1234567, small: 12 }
  const limits = []
  api.model = async (model, action, { domain, limit }) => {
    limits.push(limit)
    return { count: Math.min(there[domain[0]], limit || Infinity) }
  }
  const { counted, read, show, after, all } = useCount((...asked) => api.model(...asked), 'm')
  show(await read(['small']))
  assert.deepEqual({ ...counted }, { count: 12, more: false })
  show(await read(['big']))
  assert.deepEqual({ ...counted }, { count: 10000, more: true })
  await all()
  assert.deepEqual({ ...counted }, { count: 1234567, more: false })
  show(await read(['big'], 80))
  assert.deepEqual({ ...counted }, { count: 1234567, more: false }) // the same question: it stays whole
  show(await read(['small']))
  assert.equal(counted.count, 12)
  assert.deepEqual(await useCount((...asked) => api.model(...asked), 'm').read(['big'], 10080), { count: 1234567, more: false }) // a page past 10,000
  assert.deepEqual(limits, [10001, 10001, undefined, undefined, 10001, undefined])
  limits.length = 0
  assert.equal(await after(['small'], 10, { records: [1, 2], more: false }), true) // the last page says it by itself
  assert.deepEqual([{ ...counted }, limits.length], [{ count: 12, more: false }, 0])
  const first = after(['big', 2], 0, { records: [1, 2], more: true })
  assert.deepEqual({ ...counted }, { count: 2, more: true }) // until it is known
  const second = after(['small'], 0, { records: Array(12), more: false })
  assert.deepEqual([await first, await second, { ...counted }], [false, true, { count: 12, more: false }]) // the first was overtaken
})
