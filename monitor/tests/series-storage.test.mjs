// SQL-side series thinning: a 24-hour window of 2-second samples stays within the page's point limit.
import assert from 'node:assert/strict'
import test from 'node:test'

import { SERIES_POINT_LIMIT } from '../src/series.mjs'
import { SQL_LIST_SAMPLES } from '../src/sql.mjs'
import { listSeries } from '../src/storage.mjs'

test('a 24-hour window of 2-second samples answers and reads at most the page point limit', async () => {
  const now = new Date('2026-01-02T00:00:00.000Z')
  const samples = Array.from({ length: 43200 }, (_, index) => ({
    taken_at: new Date(now.getTime() - (43199 - index) * 2000),
    data: { index },
  }))
  let readRows = 0
  let seen = null
  const pool = {
    query: async (statement, parameters) => {
      assert.equal(statement, SQL_LIST_SAMPLES)
      seen = { statement, parameters }
      const limit = parameters[4]
      assert.equal(limit, SERIES_POINT_LIMIT)
      const rows = samples.slice(0, limit)
      readRows = rows.length
      return { rows }
    },
  }
  const points = await listSeries(pool, { source: 'erp-1', kind: 'strata', minutes: 1440, now })
  assert.ok(points.length <= SERIES_POINT_LIMIT)
  assert.ok(readRows <= SERIES_POINT_LIMIT)
  assert.equal(readRows, SERIES_POINT_LIMIT)
  assert.equal(points.length, SERIES_POINT_LIMIT)
  assert.equal(points[0].taken_at, samples[0].taken_at.toISOString())
  assert.deepEqual(points[0].data, { index: 0 })
  assert.equal(seen.parameters[0], 'erp-1')
  assert.equal(seen.parameters[1], 'strata')
  assert.equal(seen.parameters[2].toISOString(), new Date(now.getTime() - 24 * 60 * 60 * 1000).toISOString())
  assert.equal(seen.parameters[3], (24 * 60 * 60 * 1000) / SERIES_POINT_LIMIT)
  assert.equal(seen.parameters[5].toISOString(), now.toISOString())
  assert.match(seen.statement, /floor\s*\(\s*EXTRACT\s*\(\s*EPOCH\s+FROM\s+\(taken_at - \$3/i)
  assert.match(seen.statement, /PARTITION BY bucket/i)
  assert.match(seen.statement, /LIMIT\s+\$5/i)
})

test('bucket width follows the requested window while the point limit stays the page bound', async () => {
  const now = new Date('2026-01-01T00:15:00.000Z')
  for (const minutes of [1, 15, 60, 360, 1440]) {
    let parameters
    const pool = {
      query: async (_statement, values) => {
        parameters = values
        return { rows: [] }
      },
    }
    assert.deepEqual(await listSeries(pool, { source: 'erp-1', kind: 'strata', minutes, now }), [])
    assert.equal(parameters[3], minutes * 30)
    assert.equal(parameters[4], SERIES_POINT_LIMIT)
    assert.equal(parameters[2].toISOString(), new Date(now.getTime() - minutes * 60 * 1000).toISOString())
  }
})
