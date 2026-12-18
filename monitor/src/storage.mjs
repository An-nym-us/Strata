// The monitor's own PostgreSQL history store: schema creation, source state, samples, series input and hourly-style retention.
import { SERIES_POINT_LIMIT } from './series.mjs'
import { summarizeSources } from './sources.mjs'
import {
  SCHEMA_STATEMENTS,
  SQL_BEGIN,
  SQL_COMMIT,
  SQL_DELETE_OLD_SAMPLES,
  SQL_DELETE_SOURCE,
  SQL_INSERT_SAMPLE,
  SQL_LIST_SAMPLES,
  SQL_LIST_SOURCES,
  SQL_REGISTER_SOURCE,
  SQL_ROLLBACK,
  SQL_TOUCH_SOURCE,
} from './sql.mjs'

export const RETENTION_BATCH_SIZE = 10000
export const RETENTION_INTERVAL_MS = 60 * 60 * 1000

// Raised when a report tries to use a name already watched as a PostgreSQL source, or the other way around.
export class SourceKindConflictError extends Error {
  constructor(name) {
    super(`source "${name}" is already registered with another kind`)
    this.name = 'SourceKindConflictError'
  }
}

// Creates any missing monitor tables and the lookup index on the hub's own database.
export async function initializeStorage(pool) {
  for (const statement of SCHEMA_STATEMENTS) {
    await pool.query(statement)
  }
}

// Runs one unit of work on a checked-out connection and rolls back on every thrown error.
async function withTransaction(pool, work) {
  const client = await pool.connect()
  try {
    await client.query(SQL_BEGIN)
    const result = await work(client)
    await client.query(SQL_COMMIT)
    return result
  } catch (error) {
    try {
      await client.query(SQL_ROLLBACK)
    } catch {
      // The original failure is the one worth reporting; a broken connection has already rolled back.
    }
    throw error
  } finally {
    client.release()
  }
}

// Registers a watched PostgreSQL without pretending it has answered yet; an existing heard time is preserved.
export async function registerWatchSource(pool, name, now) {
  const result = await pool.query(SQL_REGISTER_SOURCE, [name, 'postgres', now])
  if (result.rowCount !== 1) {
    throw new SourceKindConflictError(name)
  }
}

// Stores one sample and advances the source's last-heard time in the same transaction.
export async function recordSample(pool, source, kind, data, now) {
  await withTransaction(pool, async (client) => {
    const touched = await client.query(SQL_TOUCH_SOURCE, [source, kind, now])
    if (touched.rowCount !== 1) {
      throw new SourceKindConflictError(source)
    }
    await client.query(SQL_INSERT_SAMPLE, [source, kind, now, JSON.stringify(data)])
  })
}

// Removes a source and, through the foreign key cascade, all of its samples.
export async function deleteSource(pool, name) {
  const result = await pool.query(SQL_DELETE_SOURCE, [name])
  return result.rowCount > 0
}

// Returns every source with its liveness state and latest sample data.
export async function listOverview(pool, now, silentAfterSeconds = 30) {
  const result = await pool.query(SQL_LIST_SOURCES)
  return summarizeSources(result.rows, now, silentAfterSeconds)
}

// Returns at most SERIES_POINT_LIMIT ordered samples from the window, picking one per time bucket in SQL.
export async function listSeries(pool, { source, kind, minutes, now }) {
  const until = new Date(now)
  const cutoff = new Date(until.getTime() - minutes * 60 * 1000)
  const bucketWidthMs = (minutes * 60 * 1000) / SERIES_POINT_LIMIT
  const result = await pool.query(SQL_LIST_SAMPLES, [source, kind, cutoff, bucketWidthMs, SERIES_POINT_LIMIT, until])
  return result.rows.map((row) => ({
    taken_at: new Date(row.taken_at).toISOString(),
    data: row.data,
  }))
}

// Deletes expired samples in statements of at most 10,000 rows until the backlog is gone.
export async function pruneOldSamples(pool, now, keepDays) {
  const cutoff = new Date(new Date(now).getTime() - keepDays * 24 * 60 * 60 * 1000)
  let removed = 0
  for (;;) {
    const result = await pool.query(SQL_DELETE_OLD_SAMPLES, [cutoff, RETENTION_BATCH_SIZE])
    removed += result.rowCount
    if (result.rowCount < RETENTION_BATCH_SIZE) {
      return removed
    }
  }
}

// Packages the storage operations behind the small interface the HTTP server and schedulers use.
export function createMonitorStore(pool) {
  return {
    initialize: () => initializeStorage(pool),
    registerWatch: (name, now) => registerWatchSource(pool, name, now),
    recordReport: (name, data, now) => recordSample(pool, name, 'strata', data, now),
    recordWatchSample: (name, data, now) => recordSample(pool, name, 'postgres', data, now),
    deleteSource: (name) => deleteSource(pool, name),
    listOverview: (now, silentAfterSeconds) => listOverview(pool, now, silentAfterSeconds),
    listSeries: (request) => listSeries(pool, request),
    prune: (now, keepDays) => pruneOldSamples(pool, now, keepDays),
  }
}
