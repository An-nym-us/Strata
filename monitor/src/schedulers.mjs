// Background loops: collect every watched PostgreSQL every 10 seconds and prune old samples every hour.
import { WATCH_QUERY_TIMEOUT_MS } from './database.mjs'
import { collectPostgresSample } from './postgres-collector.mjs'
import { RETENTION_INTERVAL_MS } from './storage.mjs'

export const COLLECT_INTERVAL_MS = 10000
export const COLLECTOR_STOP_TIMEOUT_MS = 2000
export { RETENTION_INTERVAL_MS }

// Reads an injected clock as a fresh Date for sample timestamps.
function clockDate(clock) {
  const value = clock()
  return value instanceof Date ? value : new Date(value)
}

// Races one watched query against the collector timeout so a database that never answers cannot hold the tick.
function boundedQueryable(queryable, timeoutMs) {
  return {
    async query(statement, values) {
      let timer
      const expired = new Promise((_resolve, reject) => {
        timer = setTimeout(() => reject(new Error(`PostgreSQL watch query timed out after ${timeoutMs} ms`)), timeoutMs)
        timer.unref?.()
      })
      try {
        return await Promise.race([queryable.query(statement, values), expired])
      } finally {
        clearTimeout(timer)
      }
    },
  }
}

// Waits no longer than timeoutMs for a promise to settle, so shutdown cannot hang on a silent database.
function settleWithin(promise, timeoutMs) {
  return new Promise((resolvePromise) => {
    const timer = setTimeout(resolvePromise, timeoutMs)
    Promise.resolve(promise).then(
      () => {
        clearTimeout(timer)
        resolvePromise()
      },
      () => {
        clearTimeout(timer)
        resolvePromise()
      },
    )
  })
}

// Creates one watch loop that skips a tick while the previous round is still answering.
function startOneCollector({ watch, createPool, store, clock, log, intervalMs, queryTimeoutMs }) {
  const pool = createPool(watch)
  const queryable = boundedQueryable(pool, queryTimeoutMs)
  const state = { stopped: false, busy: false, current: Promise.resolve(), timer: null }
  const runRound = () => {
    if (state.stopped || state.busy) {
      return
    }
    state.busy = true
    state.current = (async () => {
      try {
        const data = await collectPostgresSample(queryable)
        if (!state.stopped) {
          await store.recordWatchSample(watch.name, data, clockDate(clock))
        }
      } catch (error) {
        if (!state.stopped) {
          log(`monitor: PostgreSQL watch "${watch.name}" failed: ${error.message}`)
        }
      } finally {
        state.busy = false
      }
    })()
  }
  state.timer = setInterval(runRound, intervalMs)
  runRound()
  return { pool, state }
}

// Starts all watched PostgreSQL collectors immediately and then on the fixed interval.
export function startCollectorLoops({
  watches,
  createPool,
  store,
  clock = () => new Date(),
  log = console.error,
  intervalMs = COLLECT_INTERVAL_MS,
  queryTimeoutMs = Math.max(1, Math.min(WATCH_QUERY_TIMEOUT_MS, Math.floor(intervalMs * 0.8))),
  stopTimeoutMs = Math.max(1, Math.min(COLLECTOR_STOP_TIMEOUT_MS, intervalMs)),
}) {
  const collectors = watches.map((watch) => startOneCollector({ watch, createPool, store, clock, log, intervalMs, queryTimeoutMs }))
  return {
    async stop() {
      for (const collector of collectors) {
        collector.state.stopped = true
        clearInterval(collector.state.timer)
      }
      const deadline = Date.now() + stopTimeoutMs
      const remaining = () => Math.max(0, deadline - Date.now())
      await settleWithin(Promise.allSettled(collectors.map((collector) => collector.state.current)), remaining())
      await settleWithin(Promise.allSettled(collectors.map((collector) => collector.pool.end())), remaining())
    },
  }
}

// Deletes samples older than keep_days in 10,000-row statements, immediately and then every hour.
export function startRetentionLoop({
  store,
  keepDays,
  clock = () => new Date(),
  log = console.error,
  intervalMs = RETENTION_INTERVAL_MS,
}) {
  const state = { stopped: false, busy: false, current: Promise.resolve(), timer: null }
  const runCleanup = () => {
    if (state.stopped || state.busy) {
      return
    }
    state.busy = true
    state.current = (async () => {
      try {
        const removed = await store.prune(clockDate(clock), keepDays)
        if (removed > 0 && !state.stopped) {
          log(`monitor: removed ${removed} expired samples`)
        }
      } catch (error) {
        if (!state.stopped) {
          log(`monitor: sample retention failed: ${error.message}`)
        }
      } finally {
        state.busy = false
      }
    })()
  }
  state.timer = setInterval(runCleanup, intervalMs)
  runCleanup()
  return {
    async stop() {
      state.stopped = true
      clearInterval(state.timer)
      await state.current
    },
  }
}
