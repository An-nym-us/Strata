// Retention batches and SQL-shape checks that do not need a live PostgreSQL server.
import assert from 'node:assert/strict'
import test from 'node:test'

import { COLLECT_INTERVAL_MS, startRetentionLoop } from '../src/schedulers.mjs'
import { RETENTION_BATCH_SIZE, RETENTION_INTERVAL_MS, pruneOldSamples } from '../src/storage.mjs'
import { SQL_CREATE_SAMPLE_INDEX, SQL_DELETE_OLD_SAMPLES, SQL_LIST_SOURCES } from '../src/sql.mjs'

test('retention deletes at most 10,000 rows per statement and keeps going until the backlog is gone', async () => {
  const now = new Date('2026-02-01T00:00:00.000Z')
  const calls = []
  const pool = {
    query: async (statement, parameters) => {
      calls.push({ statement, parameters })
      return { rowCount: calls.length === 1 ? 10000 : 3 }
    },
  }
  const removed = await pruneOldSamples(pool, now, 30)
  assert.equal(removed, 10003)
  assert.equal(calls.length, 2)
  for (const call of calls) {
    assert.equal(call.statement, SQL_DELETE_OLD_SAMPLES)
    assert.equal(call.parameters[1], RETENTION_BATCH_SIZE)
    assert.equal(call.parameters[1], 10000)
    assert.equal(call.parameters[0].getTime(), now.getTime() - 30 * 24 * 60 * 60 * 1000)
  }
  assert.equal(RETENTION_INTERVAL_MS, 60 * 60 * 1000)
  assert.match(SQL_DELETE_OLD_SAMPLES, /LIMIT\s+\$2/i)
  assert.match(SQL_CREATE_SAMPLE_INDEX, /\(source,\s*kind,\s*taken_at\)/i)
  assert.match(SQL_LIST_SOURCES, /FROM monitor_source AS monitored_source/i)
  assert.doesNotMatch(SQL_LIST_SOURCES, /(^|[^_\w])source\./i)
})

test('retention stops after a short final batch and reports its count', async () => {
  let calls = 0
  const pool = {
    query: async () => {
      calls += 1
      return { rowCount: 17 }
    },
  }
  const removed = await pruneOldSamples(pool, new Date('2026-02-01T00:00:00Z'), 1)
  assert.equal(removed, 17)
  assert.equal(calls, 1)
})

test('background schedule constants are 10 seconds and one hour, and cleanup runs at startup', async () => {
  assert.equal(COLLECT_INTERVAL_MS, 10000)
  assert.equal(RETENTION_INTERVAL_MS, 60 * 60 * 1000)
  let signal
  const called = new Promise((resolvePromise) => {
    signal = resolvePromise
  })
  let received
  const loop = startRetentionLoop({
    store: {
      prune: async (now, keepDays) => {
        received = { now, keepDays }
        signal()
        return 0
      },
    },
    keepDays: 30,
    clock: () => new Date('2026-01-01T00:00:00.000Z'),
    log: () => {},
    intervalMs: 60000,
  })
  await called
  await loop.stop()
  assert.equal(received.now.toISOString(), '2026-01-01T00:00:00.000Z')
  assert.equal(received.keepDays, 30)
})
