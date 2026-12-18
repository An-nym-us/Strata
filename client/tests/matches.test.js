// Unit tests of the matches under a relation box: two quick searches keep only the newest answer, and
// a hide that has not happened yet is called off when the box is focused again.
import assert from 'node:assert/strict'
import { test } from 'node:test'

Object.defineProperty(globalThis, 'localStorage', { configurable: true, value: { getItem: () => null, setItem: () => {} } })

const { api } = await import('../src/server/api.js')
const { useMatches } = await import('../src/shared/matches.js')

const flush = async () => {
  await Promise.resolve()
  await Promise.resolve()
}

// Timers that only run when the test says so; `clearTimeout` marks one as called off.
function heldTimers() {
  const actualSet = globalThis.setTimeout
  const actualClear = globalThis.clearTimeout
  const timers = []
  globalThis.setTimeout = (run, after) => {
    const timer = { run, after, called: false, cancelled: false }
    timers.push(timer)
    return timer
  }
  globalThis.clearTimeout = (timer) => {
    if (timer && timer.called !== undefined) {
      timer.cancelled = true
    } else if (timer !== undefined) {
      actualClear(timer)
    }
  }
  return {
    timers,
    run: (after) => timers.filter((timer) => !timer.cancelled && !timer.called && timer.after === after).forEach((timer) => {
      timer.called = true
      timer.run()
    }),
    restore: () => {
      globalThis.setTimeout = actualSet
      globalThis.clearTimeout = actualClear
    },
  }
}

test('an older failed search does not clear the matches a newer one found', async () => {
  const timers = heldTimers()
  const answers = []
  const actual = api.model
  api.model = (model, action, body) => new Promise((resolve, reject) => answers.push({ resolve, reject, body }))
  try {
    const matches = useMatches(() => 'res.partner', () => [])
    matches.state.typed = 'new'
    matches.show()
    timers.run(150)
    matches.state.typed = 'newer'
    matches.ask()
    timers.run(150)
    assert.deepEqual(answers.map((one) => one.body.name), ['new', 'newer'])
    answers[1].resolve({ result: [[2, 'Newer']] })
    await flush()
    assert.deepEqual(matches.state.found, [[2, 'Newer']])
    answers[0].reject(new Error('the older search failed'))
    await flush()
    assert.deepEqual(matches.state.found, [[2, 'Newer']])
    // The newest request may replace the matches, and its own failure clears them.
    matches.ask()
    timers.run(150)
    answers[2].reject(new Error('the newest search failed'))
    await flush()
    assert.deepEqual(matches.state.found, [])
    // The older of two successful answers arriving late does not replace the newer one.
    matches.ask()
    timers.run(150)
    matches.ask()
    timers.run(150)
    answers[4].resolve({ result: [[3, 'Newest']] })
    await flush()
    answers[3].resolve({ result: [[4, 'Old']] })
    await flush()
    assert.deepEqual(matches.state.found, [[3, 'Newest']])
  } finally {
    api.model = actual
    timers.restore()
  }
})

test('focusing the box again calls off a hide that has not run yet', async () => {
  const timers = heldTimers()
  const actual = api.model
  api.model = async () => ({ result: [] })
  try {
    const matches = useMatches(() => 'res.partner', () => [])
    matches.show()
    matches.hide()
    matches.show()
    assert.equal(matches.state.open, true)
    timers.run(150)
    await flush()
    assert.equal(matches.state.open, true)
    // Without another focus the hide does close it.
    matches.hide()
    timers.run(150)
    await flush()
    assert.equal(matches.state.open, false)
  } finally {
    api.model = actual
    timers.restore()
  }
})
