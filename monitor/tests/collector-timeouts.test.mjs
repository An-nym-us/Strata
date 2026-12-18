// Watch collector timeouts: settings below the poll interval, a silent socket releasing the tick, and a bounded stop.
import assert from 'node:assert/strict'
import { EventEmitter } from 'node:events'
import test from 'node:test'

import {
  createWatchPool,
  guardWatchSockets,
  watchPoolOptions,
  WATCH_CONNECT_TIMEOUT_MS,
  WATCH_QUERY_TIMEOUT_MS,
  WATCH_SOCKET_TIMEOUT_MS,
  WATCH_STATEMENT_TIMEOUT_MS,
} from '../src/database.mjs'
import { COLLECT_INTERVAL_MS, startCollectorLoops } from '../src/schedulers.mjs'

const WATCH = { name: 'erp-db', host: 'localhost', port: 5432, database: 'postgres', user: 'monitor', password: 'test-password' }

// Rejects a test when its promise does not settle within a generous deadline.
function withDeadline(promise, milliseconds, message) {
  return new Promise((resolvePromise, reject) => {
    const timer = setTimeout(() => reject(new Error(message)), milliseconds)
    promise.then(
      (value) => {
        clearTimeout(timer)
        resolvePromise(value)
      },
      (error) => {
        clearTimeout(timer)
        reject(error)
      },
    )
  })
}

test('watched query settings time out below the 10-second poll interval', () => {
  const options = watchPoolOptions(WATCH)
  assert.equal(options.connectionTimeoutMillis, WATCH_CONNECT_TIMEOUT_MS)
  assert.equal(options.statement_timeout, WATCH_STATEMENT_TIMEOUT_MS)
  assert.equal(options.query_timeout, WATCH_QUERY_TIMEOUT_MS)
  assert.equal(options.max, 1)
  for (const timeout of [WATCH_CONNECT_TIMEOUT_MS, WATCH_STATEMENT_TIMEOUT_MS, WATCH_QUERY_TIMEOUT_MS, WATCH_SOCKET_TIMEOUT_MS]) {
    assert.ok(timeout > 0, `timeout ${timeout}`)
    assert.ok(timeout < COLLECT_INTERVAL_MS, `timeout ${timeout} is not below the poll interval`)
  }
})

test('the watch socket timeout is armed only while a query is checked out', () => {
  const pool = new EventEmitter()
  guardWatchSockets(pool, 1234)
  const timeouts = []
  let destroyed = null
  const stream = new EventEmitter()
  stream.setTimeout = (value) => timeouts.push(value)
  stream.destroy = (error) => {
    destroyed = error
  }
  const client = { connection: { stream } }
  pool.emit('connect', client)
  pool.emit('acquire', client)
  assert.deepEqual(timeouts, [1234])
  pool.emit('release', null, client)
  assert.deepEqual(timeouts, [1234, 0])
  pool.emit('acquire', client)
  stream.emit('timeout')
  assert.match(destroyed?.message ?? '', /socket timed out/)
  pool.emit('release', new Error('query failed'), client)
  assert.deepEqual(timeouts, [1234, 0, 1234])
  pool.emit('release', null, client)
  assert.deepEqual(timeouts, [1234, 0, 1234, 0])
  pool.emit('connect', {})
  pool.emit('acquire', {})
  pool.emit('release', null, {})
})

test('a watch pool is created with the socket timeout guard attached', async () => {
  const pool = createWatchPool(WATCH)
  try {
    for (const event of ['connect', 'acquire', 'release']) {
      assert.ok(pool.listenerCount(event) > 0, event)
    }
  } finally {
    await pool.end()
  }
})

test('a query that never answers times out, clears busy and lets the next tick run', async () => {
  let queryCount = 0
  let announceSecond
  const secondQuery = new Promise((resolvePromise) => {
    announceSecond = resolvePromise
  })
  const pool = {
    query: () => {
      queryCount += 1
      if (queryCount >= 2) {
        announceSecond()
      }
      return new Promise(() => {})
    },
    end: async () => {},
  }
  const recorded = []
  const loops = startCollectorLoops({
    watches: [WATCH],
    createPool: () => pool,
    store: { recordWatchSample: async (...args) => recorded.push(args) },
    intervalMs: 60,
    queryTimeoutMs: 20,
    stopTimeoutMs: 60,
    log: () => {},
  })
  try {
    await withDeadline(secondQuery, 5000, 'the collector did not run a second tick')
    assert.ok(queryCount >= 2)
    assert.equal(recorded.length, 0)
  } finally {
    await loops.stop()
  }
})

test('collector stop waits only its bounded time when queries and pools never settle', async () => {
  let announceQuery
  const queryStarted = new Promise((resolvePromise) => {
    announceQuery = resolvePromise
  })
  const pool = {
    query: () => {
      announceQuery()
      return new Promise(() => {})
    },
    end: () => new Promise(() => {}),
  }
  const loops = startCollectorLoops({
    watches: [WATCH],
    createPool: () => pool,
    store: {
      recordWatchSample: async () => {
        throw new Error('no sample may be recorded after stop')
      },
    },
    intervalMs: 60000,
    queryTimeoutMs: 60000,
    stopTimeoutMs: 30,
    log: () => {},
  })
  await queryStarted
  const startedAt = Date.now()
  await loops.stop()
  const elapsed = Date.now() - startedAt
  assert.ok(elapsed < 1000, `stop waited ${elapsed} ms`)
})
