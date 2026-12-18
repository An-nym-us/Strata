// Background jobs as the client shows them: how far one is, what is said when one ends, and that a window follows one to its end.
import assert from 'node:assert/strict'
import { test } from 'node:test'

globalThis.localStorage = { getItem: () => null, setItem: () => {} }
const { endedSince, isGoing, shareOf } = await import('../src/jobs/jobs.js')

const job = (id, state, more = {}) => ({ id, name: `Job ${id}`, progress: { state, done: 0, total: 0 }, problem: null, ...more })

test('jobs: how far one is, and whether it is still going', () => {
  const share = (state, done, total) => shareOf({ state, done, total })
  assert.deepEqual([share('waiting', 0, 0), share('running', 5, 20), share('running', 30, 20), share('done', 0, 0), share('failed', 5, 20)], [null, 0.25, 1, 1, 0.25])
  assert.deepEqual(['waiting', 'running', 'done', 'failed', 'stopped'].map((state) => isGoing(job(1, state))), [true, true, false, false, false])
})

test('jobs: the end of one is said once, its failing with the reason, and stopping it oneself is not news', () => {
  const before = [job(1, 'running'), job(2, 'waiting'), job(3, 'done'), job(4, 'running'), job(5, 'running')]
  const now = [job(1, 'done'), job(2, 'failed', { problem: 'No such country.' }), job(3, 'done'), job(4, 'running'), job(5, 'stopped'), job(6, 'done')]
  assert.deepEqual(endedSince(before, now), [{ text: 'Job 1: done', kind: 'ok' }, { text: 'Job 2: it did not work. No such country.', kind: 'error' }])
  assert.deepEqual(endedSince(now, now), [])
})
