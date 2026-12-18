// Optional PostgreSQL integration: an owned temporary server on port 54360, one collector round and one stored report.
import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { appendFileSync, readFileSync, existsSync, mkdtempSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { delimiter, join } from 'node:path'
import test from 'node:test'

import pg from 'pg'

import { collectPostgresSample } from '../src/postgres-collector.mjs'
import { SERIES_POINT_LIMIT } from '../src/series.mjs'
import { createMonitorStore } from '../src/storage.mjs'
import { sampleStrataReport } from './support/helpers.mjs'

const { Pool } = pg
const PG_ROOT = process.env.STRATA_PG_ROOT
const PG_PORT = 54360
const WATCH_PASSWORD = 'monitor-login-test-password'

// Finds the platform's PostgreSQL executable name inside an installation root.
function postgresToolPath(root, toolName) {
  return join(root, 'bin', process.platform === 'win32' ? `${toolName}.exe` : toolName)
}

// Runs initdb or pg_ctl with a useful error and the installation's bin folder first on PATH.
function runPostgresTool(root, toolName, argumentsList) {
  try {
    return execFileSync(postgresToolPath(root, toolName), argumentsList, {
      encoding: 'utf8',
      timeout: 180000,
      windowsHide: true,
      env: {
        ...process.env,
        PATH: `${join(root, 'bin')}${delimiter}${process.env.PATH ?? ''}`,
      },
    })
  } catch (error) {
    const output = [error.stderr, error.stdout].filter(Boolean).join('\n').trim()
    throw new Error(`${toolName} failed: ${output || error.message}`)
  }
}

// Says whether this installation ships the optional pg_stat_statements library.
function hasStatementsLibrary(root) {
  const fileName = process.platform === 'win32' ? 'pg_stat_statements.dll' : 'pg_stat_statements.so'
  return [join(root, 'lib', fileName), join(root, 'lib', 'postgresql', fileName)].some((candidate) => existsSync(candidate))
}

// Starts a private PostgreSQL on 54360 in a temporary folder and returns a stop-and-delete function.
function startTemporaryPostgres(root) {
  const folder = mkdtempSync(join(tmpdir(), 'strata-monitor-pg-'))
  const dataFolder = join(folder, 'data')
  const logFile = join(folder, 'postgres.log')
  const statementsPreloaded = hasStatementsLibrary(root)
  const removeFolder = () => rmSync(folder, { recursive: true, force: true, maxRetries: 20, retryDelay: 250 })
  try {
    runPostgresTool(root, 'initdb', ['-D', dataFolder, '-U', 'postgres', '--auth=trust', '--encoding=UTF8', '--locale=C'])
    const serverSettings = [`port = ${PG_PORT}`, "listen_addresses = '127.0.0.1'"]
    if (statementsPreloaded) {
      serverSettings.push("shared_preload_libraries = 'pg_stat_statements'")
    }
    appendFileSync(join(dataFolder, 'postgresql.conf'), `\n${serverSettings.join('\n')}\n`, 'utf8')
    // Without pipes: on Windows the server keeps pg_ctl's, and reading them would wait until it stops. It writes to logFile.
    try {
      execFileSync(postgresToolPath(root, 'pg_ctl'), ['-D', dataFolder, '-l', logFile, '-w', '-t', '60', 'start'], { stdio: 'ignore', timeout: 120000, windowsHide: true })
    } catch (error) {
      throw new Error(`pg_ctl could not start PostgreSQL: ${existsSync(logFile) ? readFileSync(logFile, 'utf8').slice(-2000) : error.message}`)
    }
  } catch (error) {
    try {
      runPostgresTool(root, 'pg_ctl', ['-D', dataFolder, '-m', 'immediate', '-w', '-t', '10', 'stop'])
    } catch {
      // The server may never have started; the original error is the one worth reporting.
    }
    try {
      removeFolder()
    } catch {
      // Best-effort cleanup of a server that did not start.
    }
    throw error
  }
  return {
    statementsPreloaded,
    stop() {
      try {
        runPostgresTool(root, 'pg_ctl', ['-D', dataFolder, '-m', 'fast', '-w', '-t', '60', 'stop'])
      } catch {
        // Cleanup still removes the folder below; the stop attempt was made.
      }
      removeFolder()
    },
  }
}

// Creates the optional extension only when the temporary server preloaded its library.
async function enableStatements(admin, preloaded) {
  if (!preloaded) {
    return false
  }
  try {
    await admin.query('CREATE EXTENSION IF NOT EXISTS pg_stat_statements')
    return true
  } catch {
    return false
  }
}

// Creates utility statements with a unique test secret and one permitted SELECT for rule (b) to filter.
async function addStatementCases(admin) {
  await admin.query("CREATE ROLE monitor_leak_target LOGIN PASSWORD 'initial-test-password'")
  await admin.query("ALTER ROLE monitor_leak_target PASSWORD 'hunter2'")
  await admin.query("CREATE ROLE monitor_second_target LOGIN PASSWORD 'hunter2'")
  await admin.query('SELECT 1 AS monitor_integration_probe')
}

// Checks that collected pg_stat_statements text obeys the permit-list and never carries the utility literal.
function checkStatements(sample) {
  assert.equal(sample.statements_available, true)
  assert.ok(sample.statements.length > 0)
  for (const statement of sample.statements) {
    assert.match(statement.text, /^(SELECT|INSERT|UPDATE|DELETE|WITH)/i)
    assert.ok(statement.text.length <= 300)
    assert.ok(Number.isFinite(statement.total_time_ms))
  }
  const serialized = JSON.stringify(sample)
  assert.equal(serialized.includes('hunter2'), false)
  assert.equal(/alter\s+role/i.test(serialized), false)
  assert.equal(/create\s+role/i.test(serialized), false)
}

// Queries monitor_source and monitor_sample directly and checks the stored round-trip and cascade deletion.
async function verifyStoredRows(store, historyPool, now) {
  const sourceRows = (await historyPool.query('SELECT name, kind, first_seen, last_seen FROM monitor_source ORDER BY name')).rows
  assert.deepEqual(sourceRows.map((row) => [row.name, row.kind]), [['erp-1', 'strata'], ['erp-db', 'postgres']])
  for (const row of sourceRows) {
    assert.ok(row.first_seen instanceof Date)
    assert.ok(row.last_seen instanceof Date)
  }
  const sampleRows = (await historyPool.query('SELECT source, kind, taken_at, data FROM monitor_sample ORDER BY source, kind')).rows
  assert.equal(sampleRows.length, 2)
  const strataRow = sampleRows.find((row) => row.source === 'erp-1')
  assert.equal(strataRow.kind, 'strata')
  assert.equal(strataRow.data.host.disk_total_bytes, 9000)
  const databaseRow = sampleRows.find((row) => row.source === 'erp-db')
  assert.equal(databaseRow.kind, 'postgres')
  assert.equal(databaseRow.data.in_recovery, false)
  assert.ok(databaseRow.data.database_size_bytes > 0)
  assert.ok(databaseRow.data.server.version.length > 0)
  assert.ok(databaseRow.data.cache_hit_ratio === null || typeof databaseRow.data.cache_hit_ratio === 'number')
  const overview = await store.listOverview(now, 30)
  assert.equal(overview.length, 2)
  for (const source of overview) {
    assert.equal(source.state, 'live')
    assert.ok(source.latest)
  }
  assert.equal(await store.deleteSource('erp-db'), true)
  const remaining = await historyPool.query("SELECT count(*)::integer AS count FROM monitor_sample WHERE source = 'erp-db'")
  assert.equal(remaining.rows[0].count, 0)
}

// Seeds 24 hours of 2-second samples and checks that the SQL buckets them within the page's point limit.
async function checkBoundedSeries(store, historyPool, now) {
  await historyPool.query(
    `INSERT INTO monitor_sample (source, kind, taken_at, data)
     SELECT 'erp-1', 'strata', $1::timestamptz - (sample_number * interval '2 seconds'), jsonb_build_object('index', sample_number)
     FROM generate_series(0, 43199) AS sample_number`,
    [now],
  )
  const points = await store.listSeries({ source: 'erp-1', kind: 'strata', minutes: 1440, now })
  assert.equal(points.length, SERIES_POINT_LIMIT)
  assert.equal(points[0].taken_at, new Date(now.getTime() - 43199 * 2000).toISOString())
  assert.equal(points[points.length - 1].taken_at, now.toISOString())
  for (let position = 1; position < points.length; position += 1) {
    assert.ok(Date.parse(points[position].taken_at) > Date.parse(points[position - 1].taken_at))
  }
}

test('PostgreSQL collector round, login rights and stored report on an owned server', { skip: PG_ROOT ? false : 'STRATA_PG_ROOT is not set' }, async () => {
  const server = startTemporaryPostgres(PG_ROOT)
  const pools = []
  try {
    const admin = new Pool({ host: '127.0.0.1', port: PG_PORT, user: 'postgres', database: 'postgres' })
    pools.push(admin)
    await admin.query(`CREATE ROLE monitor_login LOGIN PASSWORD '${WATCH_PASSWORD}'`)
    await admin.query('GRANT pg_monitor TO monitor_login')
    await admin.query('ALTER ROLE monitor_login SET default_transaction_read_only = on')
    await admin.query('CREATE DATABASE strata_monitor')
    const statementsActive = await enableStatements(admin, server.statementsPreloaded)
    if (statementsActive) {
      await addStatementCases(admin)
    }

    const historyPool = new Pool({ host: '127.0.0.1', port: PG_PORT, user: 'postgres', database: 'strata_monitor' })
    pools.push(historyPool)
    const store = createMonitorStore(historyPool)
    await store.initialize()
    const watchPool = new Pool({ host: '127.0.0.1', port: PG_PORT, user: 'monitor_login', password: WATCH_PASSWORD, database: 'postgres', max: 1 })
    pools.push(watchPool)
    const membership = await watchPool.query("SELECT pg_has_role(current_user, 'pg_monitor', 'member') AS member")
    assert.equal(membership.rows[0].member, true)
    const readOnly = await watchPool.query('SHOW transaction_read_only')
    assert.equal(readOnly.rows[0].transaction_read_only, 'on')

    const now = new Date()
    await store.registerWatch('erp-db', now)
    const sample = await collectPostgresSample(watchPool)
    if (statementsActive) {
      checkStatements(sample)
    }
    await store.recordWatchSample('erp-db', sample, now)
    const report = sampleStrataReport()
    report.sent_at = now.toISOString()
    await store.recordReport('erp-1', report, now)
    await verifyStoredRows(store, historyPool, now)
    await checkBoundedSeries(store, historyPool, now)
  } finally {
    for (const pool of pools) {
      await pool.end().catch(() => {})
    }
    server.stop()
  }
})
