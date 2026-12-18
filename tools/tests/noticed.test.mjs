// The tools' own unit tests: PowerShell quoting for the paths noticed.mjs builds its command from, and
// the bounded time a retry gets so a hanging break cannot stall the check for hours.
import assert from 'node:assert/strict'
import test from 'node:test'

import { powerShellLiteral } from '../lib.mjs'
import { limit, retryLimit, retryTimeouts } from '../tests.mjs'

test('a path without an apostrophe, or with backslashes and spaces, is left as it is', () => {
  assert.equal(powerShellLiteral(''), '')
  assert.equal(powerShellLiteral('tools/build.bat'), 'tools/build.bat')
  assert.equal(powerShellLiteral('C:\\Strata PG\\tools'), 'C:\\Strata PG\\tools')
})

test('every apostrophe is doubled, so a path cannot end the PowerShell string', () => {
  assert.equal(powerShellLiteral("'"), "''")
  assert.equal(powerShellLiteral("C:/Strata's tools"), "C:/Strata''s tools")
  assert.equal(powerShellLiteral("''"), "''''")
  assert.equal(powerShellLiteral("a'b'c"), "a''b''c")
})

test('a normal first run keeps the generous retry time it had', () => {
  assert.deepEqual(retryTimeouts(0, false), { retry: 15_000, afterCrash: 60_000 })
  assert.deepEqual(retryTimeouts(1_000, false), { retry: 23_000, afterCrash: 80_000 })
})

test('a slow first run gets longer, but no retry passes three normal limits', () => {
  assert.equal(retryLimit, 3 * limit)
  assert.deepEqual(retryTimeouts(limit / 10, false), { retry: (limit / 10) * 8 + 15_000, afterCrash: (limit / 10) * 20 + 60_000 })
  assert.deepEqual(retryTimeouts(limit * 2, false), { retry: retryLimit, afterCrash: retryLimit })
})

test('a hung or timed-out first run does not inflate the retry time', () => {
  const atLimit = retryTimeouts(limit, false)
  assert.deepEqual(atLimit, { retry: retryLimit, afterCrash: retryLimit })
  assert.deepEqual(retryTimeouts(limit * 20, false), atLimit)
  assert.deepEqual(retryTimeouts(limit * 20, true), atLimit)
  assert.deepEqual(retryTimeouts(1_000, true), atLimit)
})
