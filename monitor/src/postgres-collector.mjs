// Runs one fixed-query PostgreSQL collector round and shapes its numbers for storage and charts.
import {
  STATEMENT_ROW_LIMIT,
  STATEMENT_START_PATTERN,
  STATEMENT_TEXT_LIMIT,
  keepStatementText,
} from './pg-statements.mjs'
import {
  SQL_PG_STAT_STATEMENTS_AVAILABLE,
  SQL_POSTGRES_ACTIVITY,
  SQL_POSTGRES_CHECKPOINTS_NEW,
  SQL_POSTGRES_CHECKPOINTS_OLD,
  SQL_POSTGRES_DATABASE_STATS,
  SQL_POSTGRES_DATABASES,
  SQL_POSTGRES_RECOVERY,
  SQL_POSTGRES_REPLICATION,
  SQL_POSTGRES_SERVER,
  SQL_POSTGRES_WAITING_LOCKS,
  SQL_TOP_STATEMENTS,
} from './sql.mjs'

// Converts PostgreSQL bigint/numeric text or a number into a finite JavaScript number.
function numberOf(value) {
  const number = Number(value ?? 0)
  return Number.isFinite(number) ? number : 0
}

// Converts a PostgreSQL timestamptz value into an ISO string.
function isoTime(value) {
  if (value instanceof Date) {
    return value.toISOString()
  }
  return value === null || value === undefined ? null : new Date(value).toISOString()
}

// Sums grouped activity rows into state/wait counts and the three age figures the charts use.
function summarizeActivity(rows) {
  const byState = {}
  const byWaitEventType = {}
  let idleInTransaction = 0
  let oldestTransaction = 0
  let longestStatement = 0
  for (const row of rows) {
    const connections = numberOf(row.connections)
    byState[row.state] = (byState[row.state] ?? 0) + connections
    byWaitEventType[row.wait_event_type] = (byWaitEventType[row.wait_event_type] ?? 0) + connections
    idleInTransaction += numberOf(row.idle_in_transaction)
    oldestTransaction = Math.max(oldestTransaction, numberOf(row.oldest_transaction_seconds))
    longestStatement = Math.max(longestStatement, numberOf(row.longest_statement_seconds))
  }
  return {
    connections: { by_state: byState, by_wait_event_type: byWaitEventType, idle_in_transaction: idleInTransaction },
    oldest_transaction_seconds: oldestTransaction,
    longest_statement_seconds: longestStatement,
  }
}

// Reads checkpoints from the view provided by the server's major version.
async function readCheckpoints(queryable, versionNumber) {
  const statement = versionNumber >= 170000 ? SQL_POSTGRES_CHECKPOINTS_NEW : SQL_POSTGRES_CHECKPOINTS_OLD
  const result = await queryable.query(statement)
  const row = result.rows[0] ?? {}
  return { timed: numberOf(row.checkpoints_timed), requested: numberOf(row.checkpoints_requested) }
}

// Queries pg_stat_statements only when the extension exists in this database, then repeats the text rule in JavaScript.
async function readStatements(queryable) {
  const available = await queryable.query(SQL_PG_STAT_STATEMENTS_AVAILABLE, ['pg_stat_statements'])
  if (!available.rows[0]?.statements_available) {
    return { statements_available: false, statements: [] }
  }
  const result = await queryable.query(SQL_TOP_STATEMENTS, [
    STATEMENT_ROW_LIMIT,
    STATEMENT_TEXT_LIMIT,
    STATEMENT_START_PATTERN,
  ])
  const statements = []
  for (const row of result.rows) {
    const text = keepStatementText(row.statement_text)
    if (text !== null) {
      statements.push({
        text,
        calls: numberOf(row.calls),
        mean_time_ms: numberOf(row.mean_time_ms),
        total_time_ms: numberOf(row.total_time_ms),
      })
    }
  }
  return { statements_available: true, statements }
}

// Gathers all requested PostgreSQL statistics as one JSON-serializable sample object.
export async function collectPostgresSample(queryable) {
  const database = (await queryable.query(SQL_POSTGRES_DATABASE_STATS)).rows[0] ?? {}
  const activity = summarizeActivity((await queryable.query(SQL_POSTGRES_ACTIVITY, ['unknown', 'none', 'idle in transaction', 'active', 'client backend'])).rows)
  const locks = (await queryable.query(SQL_POSTGRES_WAITING_LOCKS)).rows[0] ?? {}
  const databases = (await queryable.query(SQL_POSTGRES_DATABASES)).rows[0] ?? {}
  const recovery = (await queryable.query(SQL_POSTGRES_RECOVERY)).rows[0] ?? {}
  const replication = (await queryable.query(SQL_POSTGRES_REPLICATION)).rows[0] ?? {}
  const server = (await queryable.query(SQL_POSTGRES_SERVER, ['server_version', 'server_version_num'])).rows[0] ?? {}
  const versionNumber = numberOf(server.server_version_number)
  const checkpoints = await readCheckpoints(queryable, versionNumber)
  const statementData = await readStatements(queryable)
  const blocksHit = numberOf(database.blocks_hit)
  const blocksRead = numberOf(database.blocks_read)
  const totalBlocks = blocksHit + blocksRead
  return {
    commits: numberOf(database.commits),
    rollbacks: numberOf(database.rollbacks),
    cache_hit_ratio: totalBlocks > 0 ? blocksHit / totalBlocks : null,
    deadlocks: numberOf(database.deadlocks),
    temp_bytes: numberOf(database.temp_bytes),
    conflicts: numberOf(database.conflicts),
    connections: activity.connections,
    oldest_transaction_seconds: activity.oldest_transaction_seconds,
    longest_statement_seconds: activity.longest_statement_seconds,
    waiting_locks: numberOf(locks.waiting_locks),
    database_size_bytes: numberOf(databases.database_size_bytes),
    frozen_xid_age: numberOf(databases.frozen_xid_age),
    in_recovery: Boolean(recovery.in_recovery),
    replication_lag_seconds: numberOf(replication.replication_lag_seconds),
    checkpoints,
    server: { version: String(server.server_version ?? ''), started_at: isoTime(server.postmaster_start_time) },
    ...statementData,
  }
}
